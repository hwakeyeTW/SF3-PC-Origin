// Synthetic offscreen test linked against actual runtime/gpu/screen_filter.cpp
// and fsr1_filter.cpp objects. No window, game, audio, or product media.
#define NOMINMAX
#include <d3d11_1.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>
#include "screen_filter.h"
#include "display_vs.h"
#include "display_ps.h"

using Microsoft::WRL::ComPtr;
static void check(bool ok,const char* text) { if (!ok) throw std::runtime_error(text); }
static void hr(HRESULT n,const char* text) { if (FAILED(n)) { std::fprintf(stderr,"%s: %08lx\n",text,(unsigned long)n); throw std::runtime_error(text); } }
#define HR(x) hr((x),#x)
using Pixels=std::vector<uint32_t>;
static uint32_t rgba(unsigned r,unsigned g,unsigned b) { return r|(g<<8)|(b<<16)|0xff000000; }
struct Size { unsigned w,h; };
struct View { unsigned x,y,w,h; };
static View integral(D3D11_VIEWPORT v) { return {unsigned(v.TopLeftX),unsigned(v.TopLeftY),unsigned(std::ceil(v.Width-.5f)),unsigned(std::ceil(v.Height-.5f))}; }
struct Image { Size s; ComPtr<ID3D11Texture2D> tex; ComPtr<ID3D11ShaderResourceView> srv; ComPtr<ID3D11RenderTargetView> rt; };
struct Draw { ScreenFilterResult status; Pixels p; };
static Pixels crop(const Pixels& p,Size c,View v) {
    Pixels a; for(unsigned y=0;y<v.h;++y) a.insert(a.end(),p.begin()+size_t(y+v.y)*c.w+v.x,p.begin()+size_t(y+v.y)*c.w+v.x+v.w); return a;
}
static void bars(const Pixels& p,Size c,View v) {
    for(unsigned y=0;y<c.h;++y) for(unsigned x=0;x<c.w;++x)
        if(x<v.x||x>=v.x+v.w||y<v.y||y>=v.y+v.h) check(p[size_t(y)*c.w+x]==rgba(0,0,0),"letterbox changed");
}
static unsigned changes(const Pixels& a,const Pixels& b) {
    check(a.size()==b.size(),"pixel count mismatch"); unsigned n=0;for(size_t i=0;i<a.size();++i)n+=a[i]!=b[i];return n;
}
static unsigned error(const Pixels& p,uint32_t e) {
    unsigned n=0;for(auto c:p)for(unsigned s=0;s<32;s+=8)n=std::max(n,unsigned(std::abs(int((c>>s)&255)-int((e>>s)&255))));return n;
}
static Pixels fixture(Size s) {
    Pixels p(size_t(s.w)*s.h);for(unsigned y=0;y<s.h;++y)for(unsigned x=0;x<s.w;++x) {
        bool d=2*x>3*y+5,z=(x/7+y/5)%2;
        p[size_t(y)*s.w+x]=d?rgba(45+x*2,65+y*2,96+z*26):rgba(170+z*28,38+y*2,45+x);
    }return p;
}
class Harness {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11DeviceContext1> ctx1;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> cb;
    ScreenFilter screen;
    Fsr1Filter reference;
    Image image(Size s,UINT bind,DXGI_FORMAT format,const Pixels* p=nullptr) {
        Image a{};a.s=s;D3D11_TEXTURE2D_DESC d{s.w,s.h,1,1,format,{1,0},D3D11_USAGE_DEFAULT,bind,0,0};
        D3D11_SUBRESOURCE_DATA x{p?p->data():nullptr,s.w*4,0};
        HR(dev->CreateTexture2D(&d,p?&x:nullptr,&a.tex));
        if(bind&D3D11_BIND_SHADER_RESOURCE) HR(dev->CreateShaderResourceView(a.tex.Get(),nullptr,&a.srv));
        if(bind&D3D11_BIND_RENDER_TARGET) HR(dev->CreateRenderTargetView(a.tex.Get(),nullptr,&a.rt));return a;
    }
    Pixels read(ID3D11Texture2D* t) {
        D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> stage;HR(dev->CreateTexture2D(&d,nullptr,&stage));ctx->CopyResource(stage.Get(),t);
        D3D11_MAPPED_SUBRESOURCE m{};HR(ctx->Map(stage.Get(),0,D3D11_MAP_READ,0,&m));Pixels p(size_t(d.Width)*d.Height);
        for(unsigned y=0;y<d.Height;++y)std::memcpy(p.data()+size_t(y)*d.Width,(char*)m.pData+size_t(y)*m.RowPitch,size_t(d.Width)*4);
        ctx->Unmap(stage.Get(),0);return p;
    }
public:
    explicit Harness(bool warp) {
        D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0},got{};
        HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,0,levels,2,D3D11_SDK_VERSION,&dev,&got,&ctx));
        HR(ctx.As(&ctx1));ComPtr<IDXGIDevice> dx;ComPtr<IDXGIAdapter> adapter; DXGI_ADAPTER_DESC d{};
        HR(dev.As(&dx));HR(dx->GetAdapter(&adapter));HR(adapter->GetDesc(&d));char n[512]{};
        WideCharToMultiByte(CP_UTF8,0,d.Description,-1,n,sizeof n,nullptr,nullptr);
        std::printf("API=D3D11 driver=%s feature_level=0x%x adapter=%s\n",warp?"WARP (software)":"HARDWARE",unsigned(got),n);
        check(screen.open(dev.Get(),ctx.Get()),"production screen open failed");check(reference.open(dev.Get(),ctx.Get()),"shared FSR unavailable");
        HR(dev->CreateVertexShader(g_display_vs,sizeof g_display_vs,nullptr,&vs));HR(dev->CreatePixelShader(g_display_ps,sizeof g_display_ps,nullptr,&ps));
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        HR(dev->CreateSamplerState(&sd,&sampler));D3D11_BUFFER_DESC b{32,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};HR(dev->CreateBuffer(&b,nullptr,&cb));
    }
    Image upload(Size s,const Pixels& p,bool bgra=false) {
        check(p.size()==size_t(s.w)*s.h,"input dims");Pixels bytes=p;
        if (bgra)for(auto& x:bytes)x=(x&0xff00ff00u)|((x&255u)<<16)|((x>>16)&255u);
        return image(s,D3D11_BIND_SHADER_RESOURCE,bgra?DXGI_FORMAT_B8G8R8X8_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM,&bytes);
    }
    // Separate exact pre-change graphics route; no dependence on screen
    // module's legacy viewport or routing decisions.
    Pixels legacy(const Image& in,Size c,float across,bool smooth) {
        Image out=image(c,D3D11_BIND_RENDER_TARGET,DXGI_FORMAT_R8G8B8A8_UNORM);const float black[]={0,0,0,1};ctx->ClearRenderTargetView(out.rt.Get(),black);
        float dw=float(c.w),dh=float(c.h),shape=across>1?16.f/9:4.f/3;
        if(dw>dh*shape)dw=dh*shape;else dh=dw/shape;dw=dh*4/3*across;
        D3D11_VIEWPORT vp{float(int((c.w-dw)/2)),float(int((c.h-dh)/2)),dw,dh,0,1};
        struct CB {float sw,sh,dw,dh;int smooth,pad[3];} data{float(in.s.w),float(in.s.h),dw,dh,smooth?1:0,{}};
        ctx->UpdateSubresource(cb.Get(),0,nullptr,&data,0,0);ctx->OMSetRenderTargets(1,out.rt.GetAddressOf(),nullptr);ctx->RSSetViewports(1,&vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
        auto* srv=in.srv.Get();ctx->PSSetShaderResources(0,1,&srv);ctx->PSSetSamplers(0,1,sampler.GetAddressOf());ctx->PSSetConstantBuffers(0,1,cb.GetAddressOf());ctx->Draw(3,0);
        ID3D11RenderTargetView* nr=nullptr;ID3D11ShaderResourceView* ns=nullptr;ctx->OMSetRenderTargets(1,&nr,nullptr);ctx->PSSetShaderResources(0,1,&ns);return read(out.tex.Get());
    }
    Draw run(const Image& in,Size c,float across,unsigned nativeRows,int mode,bool smooth,uint64_t gen,bool mark=false) {
        Image out=image(c,D3D11_BIND_RENDER_TARGET,DXGI_FORMAT_R8G8B8A8_UNORM);const float black[]={0,0,0,1};ctx->ClearRenderTargetView(out.rt.Get(),black);
        auto s=screen.draw(out.rt.Get(),in.srv.Get(),in.s.w,in.s.h,nativeRows,c.w,c.h,across,mode,smooth,gen);
        if(mark) { const float magenta[]={1,0,1,1};const D3D11_RECT r{0,0,3,2};ctx1->ClearView(out.rt.Get(),magenta,&r,1); }
        return {s,read(out.tex.Get())};
    }
    Pixels direct(const Image& src,Size dest,bool rc) {
        check(reference.apply(src.srv.Get(),src.s.w,src.s.h,dest.w,dest.h,rc),"direct shared service rejected valid sizes");
        return read(reference.texture());
    }
    void service_contract(const Image& src) {
        check(!reference.apply(src.srv.Get(),src.s.w,src.s.h,src.s.w,src.s.h,false)&&!reference.result()&&!reference.texture(),"failed result was not cleared");
        check(reference.apply(src.srv.Get(),src.s.w,src.s.h,src.s.w*2,src.s.h*2,false),"first material-scale apply");
        auto* borrowed=reference.result();
        check(!reference.apply(borrowed,src.s.w*2,src.s.h*2,src.s.w*4,src.s.h*4,false)&&!reference.result(),"scratch alias accepted");
        check(reference.apply(src.srv.Get(),src.s.w,src.s.h,src.s.w*2,src.s.h*2,false),"retry failed");
        auto intermediate=image({src.s.w*2,src.s.h*2},D3D11_BIND_SHADER_RESOURCE,DXGI_FORMAT_R8G8B8A8_UNORM);
        ctx->CopyResource(intermediate.tex.Get(),reference.texture());
        check(reference.apply(intermediate.srv.Get(),intermediate.s.w,intermediate.s.h,src.s.w*4,src.s.h*4,true),"separate intermediate cascade failed");
        D3D11_TEXTURE2D_DESC d{};reference.texture()->GetDesc(&d);check(d.Width==src.s.w*4&&d.Height==src.s.h*4,"cascade dims wrong");
        auto p=read(reference.texture());check(std::all_of(p.begin(),p.end(),[](uint32_t x){return x>>24==255;}),"shared opaque alpha failed");
        check(!reference.apply(src.srv.Get(),src.s.w+1,src.s.h,src.s.w*2,src.s.h*2,false)&&!reference.result(),"source dimensions not validated");
        Size dest{src.s.w*2,src.s.h*2};
        auto weak=direct(src,dest,true); // unchanged whole-screen call contract
        const auto explicit_rcas=[&](float stop) {
            check(reference.apply(src.srv.Get(),src.s.w,src.s.h,dest.w,dest.h,true,stop),"explicit RCAS stop rejected");
            return read(reference.texture());
        };
        check(weak==explicit_rcas(1.0f),"default sharpening no longer weak");
        auto medium=explicit_rcas(0.5f),strong=explicit_rcas(0.2f);
        check(changes(weak,medium)&&changes(weak,strong)&&changes(medium,strong),"RCAS strengths were not distinct");
        for(float stop:{-0.2f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
            (void)explicit_rcas(1.0f);
            check(!reference.apply(src.srv.Get(),src.s.w,src.s.h,dest.w,dest.h,true,stop)&&
                  !reference.result()&&!reference.texture(),"invalid RCAS stop accepted or stale output exposed");
        }
        std::puts("PASS shared service invalid-result clearing, source dimension, no alias, caller-owned 2x+2x cascade/opaque result");
    }
    void cleared() { ctx->ClearState(); }
};
static void test(Harness& h) {
    Size s{64,48};Pixels pattern=fixture(s),constant(size_t(s.w)*s.h,rgba(80,123,177));
    auto src=h.upload(s,pattern),mono=h.upload(s,constant),bgra=h.upload(s,pattern,true);uint64_t gen=1;
    const Size canvases[]={{80,48},{64,36},{112,72},{160,96},{111,67},{180,112}};
    for(Size c:canvases) {
        auto sharp=h.legacy(src,c,1,false),smooth=h.legacy(src,c,1,true);
        check(h.run(src,c,1,s.h,0,false,gen++).p==sharp&&h.run(src,c,1,s.h,0,true,gen++).p==smooth,"legacy mismatch");
        auto e=h.run(src,c,1,s.h,2,false,gen++); auto r=h.run(src,c,1,s.h,3,true,gen++);
        auto v=integral(e.status.viewport);Size d{e.status.target_w,e.status.target_h};bool supported=Fsr1Filter::supports(s.w,s.h,d.w,d.h);
        if(supported) {
            check(e.status.effective==2&&r.status.effective==3&&e.status.easu_passes==1&&e.status.rcas_passes==0&&r.status.easu_passes==1&&r.status.rcas_passes==1,"dispatch counts wrong");
            check(crop(e.p,c,v)==h.direct(src,d,false)&&crop(r.p,c,integral(r.status.viewport))==h.direct(src,d,true),"viewport resampled after FSR");
            check(changes(e.p,sharp)&&changes(e.p,smooth)&&changes(r.p,e.p),"no filter effect");
            check(h.run(bgra,c,1,s.h,2,false,gen++).p==e.p,"BGRX/RGBA mismatch");
            for(int m:{2,3}) {
                auto a=h.run(mono,c,1,s.h,m,false,gen++);check(error(crop(a.p,c,integral(a.status.viewport)),constant[0])<=1,"constant edges not clamped");
                auto with=h.run(src,c,1,s.h,m,false,gen++,true);Pixels unmarked=m==2?e.p:r.p;
                for(unsigned y=0;y<2;++y)for(unsigned x=0;x<3;++x)unmarked[size_t(y)*c.w+x]=rgba(255,0,255);
                check(with.p==unmarked,"host overlay filtered");
            }
            bars(e.p,c,v);bars(r.p,c,integral(r.status.viewport));
            // No fresh source or setting: cache holds. ClearState is what the
            // host calls on a resize; draw() must rebind state after it.
            const auto g=gen++;auto a=h.run(src,c,1,s.h,3,true,g);h.cleared();auto again=h.run(src,c,1,s.h,3,true,g);
            check(again.status.reused&&!again.status.easu_passes&&!again.status.rcas_passes&&again.p==a.p,"paused redraw recomputed or changed");
            auto fresh=h.run(src,c,1,s.h,3,true,gen++);check(!fresh.status.reused&&fresh.status.easu_passes==1&&fresh.status.rcas_passes==1&&fresh.p==a.p,"fresh source not dispatched");
        } else {
            check(e.status.effective==0&&r.status.effective==0&&e.status.reason==ScreenFilterResult::UnsupportedSize&&r.status.reason==ScreenFilterResult::UnsupportedSize,"incorrect fallback status");
            check(e.p==sharp&&r.p==smooth&&!e.status.easu_passes&&!r.status.easu_passes&&!r.status.rcas_passes,"fallback not last legacy scaler");
        }
        std::printf("PASS source=%ux%u canvas=%ux%u target=%ux%u effective=%d/%d reason=%d/%d passes=%u+%u/%u+%u changed=%u/%u\n",s.w,s.h,c.w,c.h,d.w,d.h,e.status.effective,r.status.effective,(int)e.status.reason,(int)r.status.reason,e.status.easu_passes,e.status.rcas_passes,r.status.easu_passes,r.status.rcas_passes,changes(e.p,sharp),changes(r.p,e.p));
    }
    Size ws{64,36},wc{128,64};auto wide=h.upload(ws,fixture(ws));auto w=h.run(wide,wc,4.f/3,36,3,false,gen++);auto v=integral(w.status.viewport);
    check(w.status.effective==3&&w.status.easu_passes==1&&w.status.rcas_passes==1,"wide dispatch");bars(w.p,wc,v);
    auto wide_ref=h.direct(wide,{w.status.target_w,w.status.target_h},true);
    for(unsigned y=0;y<unsigned(w.status.viewport.Height);++y) for(unsigned x=0;x<unsigned(w.status.viewport.Width);++x)
        check(w.p[size_t(y+v.y)*wc.w+x+v.x]==wide_ref[size_t(y)*w.status.target_w+x],"wide interior was resampled");
    std::printf("PASS wide viewport=%u,%u %ux%u\n",v.x,v.y,v.w,v.h);
    // Real 320+54+54-wide-dot geometry: default framing crops the
    // horizontal overscan, never shrinking the entire picture (including Y).
    Size os{428,240}; auto overscan=h.upload(os,fixture(os));
    auto white=h.upload(os,Pixels(size_t(os.w)*os.h,rgba(255,255,255)));
    for(Size canvas: {Size{640,360},Size{641,361},Size{700,360},Size{640,400}}) {
        auto baseline=h.run(white,canvas,428.f/320,240,0,false,gen++);
        for (int mode: {2,3}) {
            auto result=h.run(overscan,canvas,428.f/320,240,mode,false,gen++);
            auto solid=h.run(white,canvas,428.f/320,240,mode,false,gen++);
            const auto& vp=result.status.viewport;const auto& legacy=baseline.status.viewport;
            check(vp.TopLeftX==legacy.TopLeftX&&vp.TopLeftY==legacy.TopLeftY&&vp.Width==legacy.Width&&vp.Height==legacy.Height,"wide active changed legacy viewport");
            check(result.status.effective==mode&&result.status.easu_passes==1&&result.status.rcas_passes==(mode==3),"wide not dispatched");
            check(solid.p==baseline.p,"wide active introduced or removed bars");
            Size dest{result.status.target_w,result.status.target_h};auto ref=h.direct(overscan,dest,mode==3);
            for(unsigned y=0;y<canvas.h;++y) for(unsigned x=0;x<canvas.w;++x) {
                const int px=int(x)-int(vp.TopLeftX),py=int(y)-int(vp.TopLeftY);
                // The hardware's fractional right/bottom viewport clip is the
                // authority (some backends clip the fractional edge column).
                uint32_t expected=rgba(0,0,0);
                if(baseline.p[size_t(y)*canvas.w+x]!=expected) {
                    check(px>=0&&py>=0&&unsigned(px)<dest.w&&unsigned(py)<dest.h,"visible pixel outside FSR surface");
                    expected=ref[size_t(py)*dest.w+px];
                }
                check(result.p[size_t(y)*canvas.w+x]==expected,"wide visible texel/edge crop shifted");
            }
        }
    }
    std::puts("PASS overscanned/fractional wide FSR/RCAS framing and every visible texel; unchanged legacy bars");
    Size c{160,96};auto crt=h.run(mono,c,1,24,1,true,gen++);v=integral(crt.status.viewport);auto p=crop(crt.p,c,v);
    check(crt.status.effective==1&&!crt.status.easu_passes&&!crt.status.rcas_passes,"CRT wrongly filtered");bars(crt.p,c,v);
    check(p[0]==constant[0]&&p[2*v.w]!=p[0]&&p[3*v.w]!=p[0]&&p[4*v.w]==p[0]&&p[7*v.w]==p[3*v.w],"CRT native pitch");
    for(unsigned y=0;y<v.h;++y)for(unsigned x=0;x<v.w;++x)check(p[size_t(y)*v.w+x]==p[size_t(y%4)*v.w],"CRT unstable phase");
    auto low_res=h.run(src,{40,24},1,24,1,true,gen++);check(low_res.status.effective==0&&low_res.p==h.legacy(src,{40,24},1,true),"CRT low resolution fallback");
    auto with=h.run(mono,c,1,24,1,true,gen++,true);auto marked=crt.p;for(unsigned y=0;y<2;++y)for(unsigned x=0;x<3;++x)marked[size_t(y)*c.w+x]=rgba(255,0,255);check(marked==with.p,"CRT overlay filtered");
    std::printf("PASS CRT native=24 source=48 viewport=96 pitch4 red=%u,%u,%u,%u\n",p[0]&255,p[v.w]&255,p[2*v.w]&255,p[3*v.w]&255);
    h.service_contract(src);
}
int main(int argc,char** argv) {
    try {check(argc==1||(argc==2&&std::string(argv[1])=="--warp"),"usage: test_screen_filter [--warp]");Harness h(argc==2);test(h);std::puts("ALL PASS ACTUAL PRODUCTION MODULES - synthetic offscreen only");return 0;}
    catch(const std::exception& e) {std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}
}
