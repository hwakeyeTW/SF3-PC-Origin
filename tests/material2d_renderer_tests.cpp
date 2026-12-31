// Native D3D11 material lifecycle tests; entirely synthetic graphics/state.
#include "../runtime/gpu/renderer.h"
#include "../runtime/gpu/between.h"
#include "vdp1_main.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
// Fixture-free machine stubs for bars.cpp; no game state is accessed.
uint8_t g_wram_l[0x100000]{},g_wram_h[0x100000]{};
uint32_t sh2_io_read(uint32_t,int){return 0;}
const char* sh2_name_at(uint32_t){return nullptr;}
bool boxes_ground(const VideoState&,int,int&,int&){return false;}
using Microsoft::WRL::ComPtr;
static int checks=0;
static void check(bool yes){assert(yes);++checks;}
static void set_reg(VideoState& s,int line,int off,uint16_t v){
    auto& word=s.regs[size_t(line)*72+(off>>2)];
    word=(off&2)?(word&0xffff0000u)|v:(word&0x0000ffffu)|(uint32_t(v)<<16);
}
static void set_reg(VideoState& s,int off,uint16_t v){for(int y=0;y<256;++y)set_reg(s,y,off,v);}
static void palette(VideoState& s,int index,uint16_t word){s.cram[index*2]=uint8_t(word>>8);s.cram[index*2+1]=uint8_t(word);}
static Vdp1Shape sprite(int x,int y,int fmt,int tex) {
    Vdp1Shape s{};s.mode=uint32_t(fmt)<<3;s.tex=tex;s.size=8|(8<<16);
    s.a[0]=s.d[0]=x;s.b[0]=s.c[0]=x+7;s.a[1]=s.b[1]=y;s.c[1]=s.d[1]=y+7;
    s.sys[0]=319;s.sys[1]=223;return s;
}
static Vdp1Pass fill(int fb=0) {
    Vdp1Pass p;p.fb=fb;Vdp1Shape s{};s.mode=4<<16;s.c[0]=511;s.c[1]=255;p.shapes.push_back(s);return p;
}
static Vdp1Pass art() {
    auto p=fill();p.vram=std::make_shared<std::vector<uint8_t>>(0x80000);
    auto& v=*p.vram;
    const uint16_t colours[]={0,0x801f,0x83e0,0xfc00};
    for(int y=0;y<8;++y)for(int x=0;x<8;++x){
        uint8_t c=x==y?2:x<y?1:3;size_t i=y*8+x;
        v[0x100+i]=c;
        auto col=colours[c];v[0x200+i*2]=uint8_t(col>>8);v[0x201+i*2]=uint8_t(col);
    }
    p.shapes.push_back(sprite(2,2,4,0x100));p.shapes.push_back(sprite(14,2,5,0x200));return p;
}
static VideoState state() {
    VideoState s;s.width=32;s.height=24;s.own_sprites=true;s.shown=0;
    s.vram.resize(0x80000);s.cram.resize(4096);s.regs.resize(256*72);
    set_reg(s,0,0x8000);set_reg(s,0xe0,0x3020);set_reg(s,0xec,0x40);set_reg(s,0xf0,4);
    palette(s,1,0x801f);palette(s,2,0x83e0);palette(s,3,0xfc00);
    s.vdp1.passes.push_back(art());return s;
}
struct Readback {
    unsigned w,h;
    std::vector<uint32_t> raw,fine;
    Frame frame;
    size_t indexed()const{return std::count_if(fine.begin(),fine.end(),[](uint32_t v){return (v&255)==255;});}
    size_t direct()const{return std::count_if(fine.begin(),fine.end(),[](uint32_t v){return (v&511)==256;});}
};
static Readback draw(Renderer& r,VideoState& s,const std::string& path,int scale=2) {
    Readback a{};check(r.draw(s,scale,0,0));check(r.read(a.frame));check(r.material_probe(s,path.c_str()));
    std::ifstream f(path+".material.bin",std::ios::binary);unsigned wh[2]{};
    f.read((char*)wh,sizeof(wh));a.w=wh[0];a.h=wh[1];check(a.w==512u*scale&&a.h==256u*scale);
    size_t n=size_t(a.w)*a.h;a.raw.resize(n);a.fine.resize(n);
    f.read((char*)a.raw.data(),n*4);f.read((char*)a.fine.data(),n*4);check(bool(f));
    return a;
}
static void changed_only_at_markers(const Readback& orig,const Readback& filtered,int scale=2) {
    check(orig.raw==filtered.raw);
    int changed=0;
    for(int y=0;y<orig.frame.h;++y)for(int x=0;x<orig.frame.w;++x){
        size_t i=size_t(y)*orig.frame.w+x,j=size_t(y)*filtered.w+x+kSide*scale;
        if(orig.frame.px[i]!=filtered.frame.px[i]){
            ++changed;uint32_t m=filtered.fine[j];check((m&511)==256||(m&255)==255);
        }
    }
    check(changed>0);
}
static void clear_shader(ID3D11Device* d,ID3D11DeviceContext* c) {
    ComPtr<ID3D11ComputeShader> shader;check(SUCCEEDED(d->CreateComputeShader(g_vdp1_main,sizeof g_vdp1_main,nullptr,&shader)));
    constexpr uint32_t direct=0x100|0xff000000, indexed=255|0x12345600, glyph=120|0x81230000;
    std::vector<uint32_t> input(16*16);for(size_t i=0;i<input.size();++i)input[i]=i%3==0?direct:i%3==1?indexed:glyph;
    D3D11_TEXTURE2D_DESC td{16,16,1,1,DXGI_FORMAT_R32_UINT,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS,0,0};
    D3D11_SUBRESOURCE_DATA data{input.data(),64,0};ComPtr<ID3D11Texture2D> tex,staging;
    ComPtr<ID3D11UnorderedAccessView> uav;check(SUCCEEDED(d->CreateTexture2D(&td,&data,&tex)));check(SUCCEEDED(d->CreateUnorderedAccessView(tex.Get(),nullptr,&uav)));
    td.Usage=D3D11_USAGE_STAGING;td.BindFlags=0;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;check(SUCCEEDED(d->CreateTexture2D(&td,nullptr,&staging)));
    D3D11_BUFFER_DESC bd{32,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};ComPtr<ID3D11Buffer> cb;check(SUCCEEDED(d->CreateBuffer(&bd,nullptr,&cb)));
    for(int reset : {2,1}){
        int args[8]={1,64,64,0,reset,0,0,0};c->UpdateSubresource(cb.Get(),0,nullptr,args,0,0);
        c->CSSetShader(shader.Get(),nullptr,0);c->CSSetConstantBuffers(0,1,cb.GetAddressOf());
        ID3D11UnorderedAccessView* views[2]={nullptr,uav.Get()};c->CSSetUnorderedAccessViews(0,2,views,nullptr);c->Dispatch(2,2,1);
        ID3D11UnorderedAccessView* zero[2]={};c->CSSetUnorderedAccessViews(0,2,zero,nullptr);
        c->CopyResource(staging.Get(),tex.Get());D3D11_MAPPED_SUBRESOURCE m{};check(SUCCEEDED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)));
        for(int y=0;y<16;++y){auto* row=(const uint32_t*)((const uint8_t*)m.pData+y*m.RowPitch);for(int x=0;x<16;++x){
            int i=y*16+x;uint32_t want=i%3==2?glyph:i%3==0&&reset==2?direct:0;check(row[x]==want);
        }}
        c->Unmap(staging.Get(),0);
    }
}
// Two retained framebuffers have disjoint palette dependencies. Real
// compute dispatch + readback exercises invalidation without a new VDP1 pass.
static Vdp1Pass art_bank(int fb,int add) {
    auto p=art();p.fb=fb;
    for(int i=0;i<64;++i)(*p.vram)[0x100+i]+=uint8_t(add);
    return p;
}
static void independent_palettes(ID3D11Device* d,ID3D11DeviceContext* c,const std::string& dir) {
    Renderer r;check(r.open(d,c));r.texture2d=1;
    auto s=state();for(int i=1;i<=3;++i)palette(s,i+6,i==1?0x801f:i==2?0x83e0:0xfc00);
    s.vdp1.passes.push_back(art_bank(1,6));
    auto a=draw(r,s,dir+"/dual-a");s.shown=1;auto b=draw(r,s,dir+"/dual-b");
    check(a.indexed()>0&&b.indexed()>0&&a.direct()>0&&b.direct()>0);
    palette(s,250,0x8777);
    auto unrel_b=draw(r,s,dir+"/unrelated-b");s.shown=0;auto unrel_a=draw(r,s,dir+"/unrelated-a");
    check(unrel_b.fine==b.fine&&unrel_b.raw==b.raw&&unrel_b.frame.px==b.frame.px);
    check(unrel_a.fine==a.fine&&unrel_a.raw==a.raw&&unrel_a.frame.px==a.frame.px);
    // One referenced change affects only FB0; no redraw of either buffer.
    palette(s,1,0x8a10);s.shown=1;auto still_b=draw(r,s,dir+"/still-b");
    s.shown=0;auto retired_a=draw(r,s,dir+"/retired-a");
    check(still_b.fine==b.fine&&still_b.raw==b.raw&&still_b.frame.px==b.frame.px);
    check(!retired_a.indexed()&&retired_a.raw==a.raw&&retired_a.direct()==a.direct());
    for(size_t j=0;j<a.fine.size();++j)if((a.fine[j]&511)==256)check(a.fine[j]==retired_a.fine[j]);
    palette(s,7,0x8b10);s.shown=1;auto retired_b=draw(r,s,dir+"/retired-b");
    check(!retired_b.indexed()&&retired_b.raw==b.raw&&retired_b.direct()==b.direct());
    // A complete fill retires old deps; a new shape on FB0 references 7..9.
    s.vdp1.passes.push_back(art_bank(0,0));s.shown=0;check(draw(r,s,dir+"/old-deps").indexed()>0);
    s.vdp1.passes.push_back(art_bank(0,6));auto new_a=draw(r,s,dir+"/new-deps");
    palette(s,1,0x8a11);auto filled=draw(r,s,dir+"/retired-deps-stay");
    check(filled.fine==new_a.fine&&filled.raw==new_a.raw&&filled.indexed()>0);
    // Partial fill must NOT discard still-live dependency set.
    auto tiny=fill();tiny.shapes[0].a[0]=2;tiny.shapes[0].a[1]=2;tiny.shapes[0].c[0]=3;tiny.shapes[0].c[1]=3;
    s.vdp1.passes.push_back(tiny);auto partial=draw(r,s,dir+"/partial-fill");check(partial.indexed()>0&&partial.indexed()<filled.indexed());
    palette(s,8,0x840f);auto partial_retired=draw(r,s,dir+"/partial-relevant");
    check(!partial_retired.indexed()&&partial_retired.raw==partial.raw);
    // Atlas eviction is not a framebuffer lifetime event. Fill FB0 with a
    // live indexed sprite, churn direct entries on FB1, then mutate FB0's used word.
    s.vdp1.passes.push_back(art_bank(0,0));auto before=draw(r,s,dir+"/evict-before");check(before.indexed()>0);
    auto burst=fill(1);burst.vram=std::make_shared<std::vector<uint8_t>>(0x80000);
    for(unsigned j=0;j<260;++j) {
        unsigned at=0x400+j*128;auto& v=*burst.vram;
        for(unsigned k=0;k<64;++k){uint16_t word=uint16_t(0x8000|((j+32*k)&0x7fff));v[at+2*k]=uint8_t(word>>8);v[at+2*k+1]=uint8_t(word);}
        burst.shapes.push_back(sprite(2,2,5,at));
    }
    s.vdp1.passes.push_back(std::move(burst));s.shown=0;auto evicted=draw(r,s,dir+"/evicted-hidden");
    check(evicted.fine==before.fine&&evicted.raw==before.raw&&evicted.indexed()>0);
    palette(s,250,0x8c33);auto after_unrelated=draw(r,s,dir+"/evicted-unrelated");
    check(after_unrelated.fine==before.fine);
    palette(s,1,0x801f);auto cleared=draw(r,s,dir+"/evicted-relevant");
    check(!cleared.indexed()&&cleared.raw==before.raw&&cleared.direct()==before.direct());
    // Switch to invalid registers on both retained framebuffers.
    s.vdp1.passes.push_back(art_bank(0,0));s.vdp1.passes.push_back(art_bank(1,6));
    s.shown=0;auto valid_a=draw(r,s,dir+"/valid-a");s.shown=1;auto valid_b=draw(r,s,dir+"/valid-b");
    check(valid_a.indexed()>0&&valid_b.indexed()>0);
    set_reg(s,23,0xe6,0x10);auto invalid_b=draw(r,s,dir+"/invalid-b");s.shown=0;
    auto invalid_a=draw(r,s,dir+"/invalid-a");check(!invalid_a.indexed()&&!invalid_b.indexed());
    check(invalid_a.raw==valid_a.raw&&invalid_b.raw==valid_b.raw&&invalid_a.direct()==valid_a.direct()&&invalid_b.direct()==valid_b.direct());
}
// Independent strength regression: use the real cache, isolated textures and the
// same D3D11 shared service, with a separately explicit 2x/4x schedule.
static void material_rcas_strengths(ID3D11Device* d,ID3D11DeviceContext* c,const std::string& dir) {
    auto pixels=[&](ID3D11Texture2D* tex,int x,int y,int w,int h) {
        D3D11_TEXTURE2D_DESC desc{UINT(w),UINT(h),1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
            D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
        ComPtr<ID3D11Texture2D> read;check(SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&read)));
        D3D11_BOX box{UINT(x),UINT(y),0,UINT(x+w),UINT(y+h),1};
        c->CopySubresourceRegion(read.Get(),0,0,0,0,tex,0,&box);
        D3D11_MAPPED_SUBRESOURCE map{};check(SUCCEEDED(c->Map(read.Get(),0,D3D11_MAP_READ,0,&map)));
        material2d::Pixels p(size_t(w)*h);
        for(int yy=0;yy<h;++yy) {
            auto* row=reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(map.pData)+yy*map.RowPitch);
            std::copy_n(row,w,p.begin()+size_t(yy)*w);
        }
        c->Unmap(read.Get(),0);return p;
    };
    auto input=[&](int w,int h,const uint32_t* p,ComPtr<ID3D11Texture2D>& t,ComPtr<ID3D11ShaderResourceView>& s) {
        D3D11_TEXTURE2D_DESC desc{UINT(w),UINT(h),1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
            D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
        D3D11_SUBRESOURCE_DATA data{p,UINT(w*4),0};
        check(SUCCEEDED(d->CreateTexture2D(&desc,p?&data:nullptr,&t)));
        check(SUCCEEDED(d->CreateShaderResourceView(t.Get(),nullptr,&s)));
    };
    auto s=state();auto pc=material2d::palette_context(s.regs,s.cram,s.height,true);
    Fsr1Filter ref;check(ref.open(d,c));Material2dCache cache;
    for(int factor:{2,4}){
        material2d::Pixels old[2];
        Renderer baseline,filtered;check(baseline.open(d,c)&&filtered.open(d,c));
        auto a=state();auto original=draw(baseline,a,dir+"/rcas-original-"+std::to_string(factor),factor);
        for(int mode:{4,5,6}) {
            const float stop=mode==4?1.f:mode==5?.5f:.2f;
            cache.select(d,c,mode,factor);check(cache.entries()==0);
            auto pass=art();check(cache.prepare(pass,pc)&&cache.entries()==2);
            ComPtr<ID3D11Resource> resource;cache.view()->GetResource(&resource);
            ComPtr<ID3D11Texture2D> atlas;check(SUCCEEDED(resource.As(&atlas)));
            // art() starts with a fill; the remaining two shapes are known
            // indexed and direct RGB555 draws from the same synthetic image.
            for(int i=1;i<=2;++i) {
                auto& shape=pass.shapes[i];material2d::Key key;material2d::Pixels native;
                check(material2d::make_key(shape,*pass.vram,mode,factor,key,&pc)&&material2d::decode(key,native));
                check(material2d::extend_opaque(native,key.w(),key.h()));
                int w=key.w(),h=key.h();
                ComPtr<ID3D11Texture2D> src,mid;ComPtr<ID3D11ShaderResourceView> sv,mv;
                input(w,h,native.data(),src,sv);
                check(ref.apply(sv.Get(),w,h,w*2,h*2,factor==2,stop));
                if(factor==4){
                    input(w*2,h*2,nullptr,mid,mv);c->CopyResource(mid.Get(),ref.texture());
                    check(ref.apply(mv.Get(),w*2,h*2,w*4,h*4,true,stop));
                }
                auto observed=pixels(atlas.Get(),int(shape.sink[0]),int(shape.sink[1]),w*factor,h*factor);
                check(observed==pixels(ref.texture(),0,0,w*factor,h*factor));
                if(mode>4)check(observed!=old[i-1]); // distinct on this fixture
                old[i-1]=std::move(observed);
            }
            const auto stats=cache.stats();pass=art();check(cache.prepare(pass,pc)&&cache.entries()==2&&cache.stats().hits==stats.hits+2);
            auto b=state();filtered.texture2d=mode;
            auto result=draw(filtered,b,dir+"/rcas-"+std::to_string(mode)+"-"+std::to_string(factor),factor);
            check(result.indexed()>0&&result.direct()>0);
            changed_only_at_markers(original,result,factor);
        }
    }
}
static void generated_slot(ID3D11Device* d,ID3D11DeviceContext* c,const std::string& dir) {
    Renderer r;check(r.open(d,c));r.texture2d=1;
    auto s=state();auto first=draw(r,s,dir+"/generated-source");
    Vdp1Pass copy;copy.fb=2;copy.from=0;s.vdp1.passes.push_back(copy);s.shown=2;
    auto second=draw(r,s,dir+"/generated-copy");
    check(first.raw==second.raw&&first.fine==second.fine&&first.frame.px==second.frame.px);
    palette(s,250,0x8777);auto unrelated=draw(r,s,dir+"/generated-unrelated");
    check(unrelated.fine==second.fine);
    palette(s,1,0xffff);auto retired=draw(r,s,dir+"/generated-relevant");
    check(!retired.indexed()&&retired.direct()==second.direct()&&retired.raw==second.raw);
    s.shown=0;auto source=draw(r,s,dir+"/generated-source-relevant");
    check(source.fine==retired.fine);
    r.texture2d=0;s.shown=2;auto cleared=draw(r,s,dir+"/generated-cleared");
    check(!cleared.indexed()&&!cleared.direct()&&cleared.raw==second.raw);
    r.texture2d=1;s.epoch++;s.shown=0;auto loaded=draw(r,s,dir+"/generated-epoch");
    check(!loaded.indexed()&&!loaded.direct());
    s.vdp1.passes.push_back(art());auto recovered=draw(r,s,dir+"/generated-recovered");
    check(recovered.indexed()>0&&recovered.direct()>0);
}
static void timeline_epoch() {
    Between b;VideoState out;
    auto s=state();s.field=100;s.epoch=8;s.even=true;
    auto& p=s.vdp1.passes.back();p.order={0,1,2};
    check(!b.step(s,0,out)&&b.now&&b.now->good&&!b.last);
    auto old=b.now;s.field++;s.vdp1.passes.clear();
    b.step(s,0,out);check(b.now==old);
    s.field++;s.shown=1;auto pass=art();pass.fb=1;pass.order={0,1,2};
    s.vdp1.passes.push_back(pass);b.step(s,0,out);
    check(b.last==old&&b.now&&b.now->good); // authentic same-epoch control
    s.field++;s.epoch++;s.vdp1.passes.clear(); // load but field number is consecutive
    check(!b.step(s,0,out)&&!b.last&&b.now&&!b.now->good);
    s.field++;pass.order={~0u,~0u,~0u};s.vdp1.passes.push_back(pass);
    check(!b.step(s,0,out)&&b.now&&!b.now->good); // restored list has no fresh DMA provenance
    s.field++;s.shown=0;s.vdp1.passes.clear();pass.fb=0;pass.order={0,1,2};
    s.vdp1.passes.push_back(pass);check(!b.step(s,0,out)&&b.now&&b.now->good);
}
int main(int argc,char** argv) {
    std::string dir=argc>1?argv[1]:"build/material-gpu-tests";std::filesystem::create_directories(dir);
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;D3D_FEATURE_LEVEL fl=D3D_FEATURE_LEVEL_11_0;
    check(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,&fl,1,D3D11_SDK_VERSION,&d,nullptr,&c)));
    Renderer orig,filtered;check(orig.open(d.Get(),c.Get()));check(filtered.open(d.Get(),c.Get()));
    auto a=state(),b=a;filtered.texture2d=1;
    auto nearest=draw(orig,a,dir+"/original"), first=draw(filtered,b,dir+"/first");
    check(first.direct()>0&&first.indexed()>0&&!nearest.direct()&&!nearest.indexed());changed_only_at_markers(nearest,first);
    // Palette change WITHOUT any VDP1 pass: drop only indexed overrides.
    palette(a,1,0xffff);palette(b,1,0xffff);
    auto changed_near=draw(orig,a,dir+"/palette-original"), changed=draw(filtered,b,dir+"/palette-change");
    check(changed.indexed()==0&&changed.direct()==first.direct()&&changed.raw==first.raw);
    for(size_t j=0;j<first.fine.size();++j)if((first.fine[j]&511)==256)check(first.fine[j]==changed.fine[j]);
    changed_only_at_markers(changed_near,changed);
    // Redraw under valid new palette, then introduce nonuniform relevant regs
    // with no VDP1 pass again; direct material should still be retained.
    a.vdp1.passes.push_back(art());b.vdp1.passes.push_back(art());
    nearest=draw(orig,a,dir+"/again-original");auto again=draw(filtered,b,dir+"/again");check(again.indexed()>0&&again.direct()>0);
    set_reg(a,23,0xe6,0x10);set_reg(b,23,0xe6,0x10);
    auto nonuniform_near=draw(orig,a,dir+"/nonuniform-original"),nonuniform=draw(filtered,b,dir+"/nonuniform");
    check(nonuniform.indexed()==0&&nonuniform.direct()==again.direct()&&nonuniform.raw==again.raw);
    changed_only_at_markers(nonuniform_near,nonuniform);
    // A mode change without redrawing cannot retain old material colours.
    filtered.texture2d=0;auto removed=draw(filtered,b,dir+"/mode-original");check(!removed.indexed()&&!removed.direct()&&removed.frame.px==nonuniform_near.frame.px);
    // Restore uniform palette and redraw; subsequent state-load-style whole
    // fill invalidates both colour sidebands while retaining native fill rules.
    set_reg(a,23,0xe6,0);set_reg(b,23,0xe6,0);filtered.texture2d=2;
    a.vdp1.passes.push_back(art());b.vdp1.passes.push_back(art());
    auto after_near=draw(orig,a,dir+"/after-original"),after=draw(filtered,b,dir+"/after-mode");
    check(after.indexed()>0||after.direct()>0);
    a.vdp1.passes.push_back(fill());b.vdp1.passes.push_back(fill());
    auto clear_near=draw(orig,a,dir+"/fill-original"), cleared=draw(filtered,b,dir+"/fill");
    check(!cleared.indexed()&&!cleared.direct()&&cleared.raw==clear_near.raw&&cleared.frame.px==clear_near.frame.px);
    auto larger=draw(filtered,b,dir+"/scale-change",4);check(!larger.indexed()&&!larger.direct());
    // The actual reset shader leaves glyph coverage on *both* encoded types
    // of material clear, including the reserved 255 low byte.
    clear_shader(d.Get(),c.Get());
    independent_palettes(d.Get(),c.Get(),dir);
    generated_slot(d.Get(),c.Get(),dir);
    timeline_epoch();
    // Same-mode cache reinitialization on a new device/context.
    Material2dCache cache;auto p=art();auto st=state();auto pc=material2d::palette_context(st.regs,st.cram,st.height,true);
    cache.select(d.Get(),c.Get(),1,2);check(cache.prepare(p,pc)&&cache.view()&&cache.entries()==2);
    const auto before_cache=cache.stats();palette(st,250,0x8777);
    auto unrelated_pc=material2d::palette_context(st.regs,st.cram,st.height,true);
    material2d::PaletteDependencies cached_deps;p=art();
    check(cache.prepare(p,unrelated_pc,&cached_deps)&&cached_deps.count()==3&&cache.entries()==2);
    check(cache.stats().uploads==before_cache.uploads&&cache.stats().indexed_hits==before_cache.indexed_hits+1);

    ComPtr<ID3D11Device> d2;ComPtr<ID3D11DeviceContext> c2;
    check(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,&fl,1,D3D11_SDK_VERSION,&d2,nullptr,&c2)));
    cache.select(d2.Get(),c2.Get(),1,2);p=art();check(cache.prepare(p,pc)&&cache.view()&&cache.entries()==2);
    // Renderer reopen is also a retained-marker/device lifetime boundary.
    Renderer reopened;check(reopened.open(d.Get(),c.Get()));reopened.texture2d=1;auto old_state=state();
    check(draw(reopened,old_state,dir+"/old-device").indexed()>0);
    check(reopened.open(d2.Get(),c2.Get()));
    auto reopened_blank=draw(reopened,old_state,dir+"/reopened-empty");
    check(!reopened_blank.indexed()&&!reopened_blank.direct());
    old_state.vdp1.passes.push_back(art());
    check(draw(reopened,old_state,dir+"/reopened-new").indexed()>0);

    // Real D3D compositor and one-entry foreground cache. The test image crosses an 8x8 cell edge.
    auto fg=state();fg.vdp1.passes.clear();fg.vdp1.passes.push_back(fill());fg.width=16;fg.height=8;
    set_reg(fg,0x20,1);set_reg(fg,0x28,0x10);set_reg(fg,0x30,0xc000);set_reg(fg,0x40,2);
    set_reg(fg,0x78,1);set_reg(fg,0x7c,1);set_reg(fg,0xf8,4);
    fg.vram[0x4001]=2;fg.vram[0x4003]=4;
    for(int y=1;y<7;y++)for(int x=2;x<14;x++)
        fg.vram[(x<8?64:128)+y*8+(x&7)]=x==y+3?2:x<=y+3?1:3;
    // The back colour is otherwise the top map word (both zero here).
    auto frame=[&](Renderer& rr,VideoState& s,int hide=0){
        Frame f;check(rr.draw(s,4,0,0,hide));check(rr.read(f));return f.px;};
    Renderer fr,fo;check(fr.open(d.Get(),c.Get())&&fo.open(d.Get(),c.Get()));
    auto nearfg=frame(fo,fg);
    for(int mode=1;mode<=4;mode++){
        fr.texture2d=mode;auto image=frame(fr,fg);
        check(image!=nearfg&&frame(fr,fg)==image); // repeat, same content
        for(int y=0;y<32;y++)for(int x=0;x<64;x++)if(y/4<1||y/4>6||x/4<2||x/4>13)
            check(image[y*64+x]==nearfg[y*64+x]); // transparent neighbour never paints
        check(frame(fr,fg,1)==frame(fo,fg,1)); // disappearance never changes another layer
    }
    auto before=frame(fr,fg);palette(fg,1,0xffff);check(frame(fr,fg)!=before); // palette animation
    fg.vram[64+2*8+3]=3;auto newer=frame(fr,fg);fg.vram[64+2*8+3]=1;check(frame(fr,fg)!=newer);
    set_reg(fg,7,0x70,1);check(frame(fr,fg)==frame(fo,fg)); // non-uniform source: no stale active image
    set_reg(fg,7,0x70,0);fr.texture2d=0;check(frame(fr,fg)==frame(fo,fg)); // selected Original

    material_rcas_strengths(d.Get(),c.Get(),dir);
    std::printf("Synthetic renderer/lifecycle checks PASS %d\n",checks);
}
