#include "material2d.h"
#include <algorithm>
#include <utility>
using namespace material2d;

void Material2dCache::clear() {
    entries_.clear(); key_bytes_=0; shelf_={}; ++stats_.resets;
}
void Material2dCache::select(ID3D11Device* dev,ID3D11DeviceContext* ctx,int mode,int scale) {
    int factor=scale>=4?4:scale>=2?2:0;
    mode=material_filter::active(mode)&&factor?mode:0;
    if(dev_!=dev || ctx_!=ctx) {
        clear();atlas_.Reset();view_.Reset();fsr_=Fsr1Filter{};fsr_tried_=false;
        dev_=dev;ctx_=ctx;mode_=-1;factor_=-1; // force atlas reinitialization even for same setting
    }
    if(mode_==mode && factor_==factor) return;
    plane_.Reset();plane_view_.Reset();plane_pixels_.clear();plane_w_=plane_h_=0;
    if(mode_||mode)clear();
    mode_=mode;factor_=factor;
    if(!mode_) {
        atlas_.Reset();view_.Reset();
        fsr_=Fsr1Filter{};fsr_tried_=false;
        return;
    }
    // Release FSR scratch when switching away from FSR.
    if(mode_<3){fsr_=Fsr1Filter{};fsr_tried_=false;}
    if(!view_) {
        D3D11_TEXTURE2D_DESC d{UINT(kAtlas),UINT(kAtlas),1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
            D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
        if(FAILED(dev_->CreateTexture2D(&d,nullptr,&atlas_))||
           FAILED(dev_->CreateShaderResourceView(atlas_.Get(),nullptr,&view_))) {
            atlas_.Reset();view_.Reset();++stats_.failures;
        }
    }
}
bool Material2dCache::image(int w,int h,const uint32_t* pixels,Ptr<ID3D11Texture2D>& tex,Ptr<ID3D11ShaderResourceView>& srv) {
    D3D11_TEXTURE2D_DESC d{UINT(w),UINT(h),1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
        pixels?D3D11_USAGE_IMMUTABLE:D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
    D3D11_SUBRESOURCE_DATA data{pixels,UINT(w*4),0};
    return SUCCEEDED(dev_->CreateTexture2D(&d,pixels?&data:nullptr,&tex))&&
           SUCCEEDED(dev_->CreateShaderResourceView(tex.Get(),nullptr,&srv));
}
bool Material2dCache::store(ID3D11Texture2D* target,const Key& k,const Rect& r,Pixels p) {
    int w=k.w(),h=k.h();
    if(k.algorithm<=2) {
        auto filter=k.algorithm==1?scale2x:mmpx;
        p=filter(p,w,h);w*=2;h*=2;
        if(k.factor==4){p=filter(p,w,h);w*=2;h*=2;}
        if(p.size()!=size_t(r.w)*r.h||w!=r.w||h!=r.h)return false;
        D3D11_BOX dst{UINT(r.x),UINT(r.y),0,UINT(r.x+r.w),UINT(r.y+r.h),1};
        ctx_->UpdateSubresource(target,0,&dst,p.data(),UINT(w*4),0);
        return true;
    }
    if(!extend_opaque(p,w,h))return false;
    if(!fsr_tried_){fsr_tried_=true;fsr_.open(dev_,ctx_);}
    if(!fsr_.available())return false;
    Ptr<ID3D11Texture2D> src;Ptr<ID3D11ShaderResourceView> input;
    if(!image(w,h,p.data(),src,input))return false;
    const auto stop=material_filter::rcas_stop(k.algorithm);
    if(!fsr_.apply(input.Get(),w,h,w*2,h*2,material_filter::sharpen_stage(k.algorithm,k.factor,2),stop))return false;
    w*=2;h*=2;
    if(k.factor==4) {
        // The common FSR result is borrowed and reused, so copy it before
        // chaining another 2x stage, not reading a simultaneous UAV.
        Ptr<ID3D11Texture2D> mid;Ptr<ID3D11ShaderResourceView> mview;
        if(!image(w,h,nullptr,mid,mview))return false;
        ctx_->CopyResource(mid.Get(),fsr_.texture());
        if(!fsr_.apply(mview.Get(),w,h,w*2,h*2,material_filter::sharpen_stage(k.algorithm,k.factor,4),stop))return false;
        w*=2;h*=2;
    }
    if(w!=r.w||h!=r.h||!fsr_.texture())return false;
    ctx_->CopySubresourceRegion(target,0,UINT(r.x),UINT(r.y),0,fsr_.texture(),0,nullptr);
    return true;
}
ID3D11ShaderResourceView* Material2dCache::foreground(const std::vector<uint32_t>& lines,const std::vector<uint8_t>& vram,
                                                      const std::vector<uint8_t>& cram,int w,int h) {
    if(!mode_||!material2d::foreground(lines,vram,cram,w,h,plane_next_))return nullptr;
    if(plane_view_&&plane_w_==w&&plane_h_==h&&plane_pixels_==plane_next_){
        ++stats_.foreground_hits;return plane_view_.Get();
    }
    if(!plane_view_||plane_w_!=w||plane_h_!=h){
        plane_.Reset();plane_view_.Reset();
        if(!image(w*factor_,h*factor_,nullptr,plane_,plane_view_)){++stats_.failures;return nullptr;}
        plane_w_=w;plane_h_=h;
    }
    Key k;k.size=uint32_t(w)|(uint32_t(h)<<16);k.algorithm=mode_;k.factor=factor_;
    if(!store(plane_.Get(),k,{0,0,w*factor_,h*factor_},plane_next_)){
        plane_pixels_.clear();++stats_.failures;return nullptr;
    }
    plane_pixels_.swap(plane_next_);++stats_.foreground_uploads;return plane_view_.Get();
}
Material2dCache::Outcome Material2dCache::bind(Vdp1Shape& s,const std::vector<uint8_t>& vram,const PaletteContext& palette,PaletteDependencies& deps) {
    Key k;
    if(!make_key(s,vram,mode_,factor_,k,&palette)||(k.palette.valid&&k.dependencies.none()))return Outcome::Unsupported;
    auto digest=hash(k);
    auto tag=[&](const Rect& r) {
        s.mode|=kMarked;
        s.sink[0]=float(r.x);s.sink[1]=float(r.y);
        s.sink[2]=float(k.factor);s.sink[3]=k.palette.valid?1.f:0.f;
    };
    for(const auto& e:entries_) {
        // Digest is only a lookup accelerator; exact content equality is
        // required, including differently loaded CLUT and end/mask semantics.
        if(e.hash==digest&&e.key==k){tag(e.rect);++stats_.hits;if(k.palette.valid){++stats_.indexed_hits;deps|=k.dependencies;}return Outcome::Ok;}
    }
    const auto charge=k.bytes()+sizeof(Entry)-sizeof(Key);
    Shelf next=shelf_;Rect r;
    if(entries_.size()>=kEntryLimit||key_bytes_+charge>kKeyLimit||
       !next.reserve(k.w()*factor_,k.h()*factor_,r))return Outcome::Full;
    Pixels pixels;
    if(!decode(k,pixels))return Outcome::Unsupported;
    if(!store(atlas_.Get(),k,r,std::move(pixels)))return Outcome::Failed;
    tag(r);if(k.palette.valid){++stats_.indexed_uploads;deps|=k.dependencies;}
    entries_.push_back({std::move(k),r,digest,charge});
    shelf_=next;key_bytes_+=charge;++stats_.uploads;return Outcome::Ok;
}
bool Material2dCache::prepare(Vdp1Pass& p,const PaletteContext& palette,PaletteDependencies* accepted) {
    PaletteDependencies deps;
    const bool old=!entries_.empty();
    auto one=[&]() {
        bool crowded=false;deps.reset(); // an atlas retry replaces all binds for this pass
        for(auto& s:p.shapes) {
            s.mode&=~kMarked;
            if(!mode_||!view_||!p.vram||!eligible(s,factor_))continue;
            auto result=bind(s,*p.vram,palette,deps);
            if(result==Outcome::Unsupported)++stats_.rejected;
            else if(result==Outcome::Failed)++stats_.failures;
            else if(result==Outcome::Full){++stats_.full;crowded=true;}
        }
        return crowded;
    };
    // No dispatch has used this pass yet, so retry all shape bindings after
    // cache reset; never invalidate an atlas region during a submitted pass.
    if(one()&&old){clear();one();}
    if(accepted)*accepted=deps;
    return deps.any();
}
