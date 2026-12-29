#define NOMINMAX
#include "screen_filter.h"
#include "slang_adapter.h"
#include <windows.h>
#include <wrl/client.h>
#include <chrono>
#include <thread>
#include <vector>
#include <stdexcept>
#include <cstdio>
#include <algorithm>
using Microsoft::WRL::ComPtr;
using Pixels=std::vector<uint32_t>;
void check(bool b,const char* why){if(!b)throw std::runtime_error(why);}
void hr(HRESULT h){check(SUCCEEDED(h),"D3D11 HRESULT");}
struct Image{ComPtr<ID3D11Texture2D> tex;ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11RenderTargetView> rt;};
struct Gpu{
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    Gpu(){hr(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));}
    Image image(UINT w,UINT h,DXGI_FORMAT f,const Pixels* p=nullptr,bool target=true){
        Image x;D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;d.Format=f;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|(target?D3D11_BIND_RENDER_TARGET:0);
        D3D11_SUBRESOURCE_DATA init{p?p->data():nullptr,w*4,0};hr(dev->CreateTexture2D(&d,p?&init:nullptr,&x.tex));hr(dev->CreateShaderResourceView(x.tex.Get(),nullptr,&x.srv));if(target)hr(dev->CreateRenderTargetView(x.tex.Get(),nullptr,&x.rt));return x;
    }
    Pixels read(ID3D11Texture2D* t){D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ComPtr<ID3D11Texture2D> b;hr(dev->CreateTexture2D(&d,nullptr,&b));ctx->CopyResource(b.Get(),t);D3D11_MAPPED_SUBRESOURCE m{};hr(ctx->Map(b.Get(),0,D3D11_MAP_READ,0,&m));Pixels p(size_t(d.Width)*d.Height);for(UINT y=0;y<d.Height;y++)std::memcpy(p.data()+y*d.Width,(char*)m.pData+y*m.RowPitch,d.Width*4);ctx->Unmap(b.Get(),0);return p;}
    Pixels read(ID3D11ShaderResourceView* v){check(v,"null output");ComPtr<ID3D11Resource> raw;v->GetResource(&raw);ComPtr<ID3D11Texture2D> t;hr(raw.As(&t));return read(t.Get());}
};
void wait(SlangAdapter& a,SlangPhase phase){
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    while(std::chrono::steady_clock::now()<deadline){auto s=a.status();if(s.phase==phase)return;if(s.phase==SlangPhase::Failed)throw std::runtime_error(s.error);std::this_thread::sleep_for(std::chrono::milliseconds(10));}
    throw std::runtime_error("background wait timeout");
}
int wmain(int argc,wchar_t** argv){
    try{
        check(argc==5,"usage: test.exe valid-root missing-root tampered-root known-duplicate-dll");
        Gpu g;const UINT sw=32,sh=24,tw=64,th=48;Pixels p(sw*sh);for(UINT y=0;y<sh;y++)for(UINT x=0;x<sw;x++)p[y*sw+x]=0xff000000u|((x*7+40)&255)|(((y*9+30)&255)<<8)|(((x*5+y*3+50)&255)<<16);
        auto in=g.image(sw,sh,DXGI_FORMAT_R8G8B8A8_UNORM,&p,false);
        SlangAdapter a;check(a.open(g.dev.Get(),g.ctx.Get(),argv[1]),"open");a.request(true);check(a.status().requested&&!a.status().active,"initial loading");
        // Wait until the first actual compilation is in flight, then cancel/re-request.
        wait(a,SlangPhase::Compiling);auto first=a.status().generation;
        a.request(false);check(!a.render(in.srv.Get(),sw,sh,tw,th,0)&&!a.status().requested,"cancel");a.request(true);wait(a,SlangPhase::Ready);check(a.status().generation>first&&a.status().compile_count>=2,"stale compile superseded");
        auto snt=g.image(8,8,DXGI_FORMAT_R8G8B8A8_UNORM);
        g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);D3D11_VIEWPORT sent{1,2,5,6,0,1};g.ctx->RSSetViewports(1,&sent);auto v=snt.srv.Get();g.ctx->PSSetShaderResources(3,1,&v);
        check(!a.render(in.srv.Get(),sw,sh,tw,th,1,false)&&a.status().phase==SlangPhase::Ready&&!a.status().active,"generated frame cannot publish ready generation");
        auto* out=a.render(in.srv.Get(),sw,sh,tw,th,1);check(out,"active draw");
        check(a.render(in.srv.Get(),sw,sh,tw,th,1,false)&&a.status().active,"existing stateless chain applies to generated image");
        D3D11_VIEWPORT rv{};UINT n=1;g.ctx->RSGetViewports(&n,&rv);ComPtr<ID3D11ShaderResourceView> back;g.ctx->PSGetShaderResources(3,1,&back);D3D11_PRIMITIVE_TOPOLOGY top{};g.ctx->IAGetPrimitiveTopology(&top);
        check(n==1&&std::memcmp(&rv,&sent,sizeof sent)==0&&back.Get()==v&&top==D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP,"immediate sentinel changed");
        g.ctx->ClearState();
        auto original=g.read(out);check(std::any_of(original.begin(),original.end(),[](auto c){return c!=0xff000000u;}),"default CRT black");
        check(g.read(a.render(in.srv.Get(),sw,sh,tw,th,1))==original,"A/A deterministic");check(g.read(in.tex.Get())==p,"source changed");
        auto s=a.status();check(s.phase==SlangPhase::Active&&s.params.size()==13,"active metadata");
        auto old=s.compile_count;auto id=s.generation;
        auto warp=std::find_if(s.params.begin(),s.params.end(),[](auto& x){return x.id=="warpX";});check(warp!=s.params.end()&&warp->initial==0.031f,"authentic default");
        check(!a.set_param(id-1,"brightBoost",0),"stale slider");check(!a.set_param(id,"brightBoost",0.023f),"off-step rejection");
        check(a.set_param(id,"brightBoost",0),"brightness setter");auto dark=g.read(a.render(in.srv.Get(),sw,sh,tw,th,1));
        check(std::all_of(dark.begin(),dark.end(),[](auto c){return c==0xff000000u;}),"zero brightness independent black oracle");
        check(a.set_param(id,"brightBoost",1,true),"reset");check(a.set_param(id,"warpX",warp->maximum),"inclusive warp maximum");
        auto endpoint=a.status();auto set_warp=std::find_if(endpoint.params.begin(),endpoint.params.end(),[](auto& x){return x.id=="warpX";});
        check(set_warp!=endpoint.params.end()&&set_warp->value==warp->maximum,"inclusive maximum getter");
        check(a.render(in.srv.Get(),sw,sh,tw,th,1),"maximum warp draw");
        check(a.set_param(id,"warpX",warp->initial,true),"off-grid default reset");
        check(g.read(a.render(in.srv.Get(),sw,sh,tw,th,1))==original&&a.status().compile_count==old,"parameter reset no compile");
        check(a.set_param(id,"shape",0),"shape boundary");check(a.render(in.srv.Get(),sw,sh,tw,th,1),"shape boundary draw");check(a.set_param(id,"shape",2,true),"shape reset");
        Pixels bg=p;for(auto& c:bg)c=(c&0xff00ff00u)|((c&255u)<<16)|((c>>16)&255u);
        auto bi=g.image(sw,sh,DXGI_FORMAT_B8G8R8X8_UNORM,&bg,false);check(g.read(a.render(bi.srv.Get(),sw,sh,tw,th,1))==original,"RGBA/BGRX source equivalent");
        ScreenFilter screen;check(screen.open(g.dev.Get(),g.ctx.Get()),"screen open");
        auto canvas=g.image(63,51,DXGI_FORMAT_R8G8B8A8_UNORM);const float black[]={0,0,0,1};g.ctx->ClearRenderTargetView(canvas.rt.Get(),black);
        auto result=screen.draw(canvas.rt.Get(),in.srv.Get(),sw,sh,sh,63,51,1.34f,0,false,&a,1);check(result.external,"screen bridge active");
        auto canvasPixels=g.read(canvas.tex.Get());auto texture=g.read(a.render(in.srv.Get(),sw,sh,result.target_w,result.target_h,1));
        for(UINT y=0;y<51;y++)for(UINT x=0;x<63;x++){int px=int(x)-int(result.viewport.TopLeftX),py=int(y)-int(result.viewport.TopLeftY);uint32_t expect=0xff000000u;
            if(px>=0&&py>=0&&UINT(px)<result.target_w&&UINT(py)<result.target_h)expect=texture[size_t(py)*result.target_w+px];check(canvasPixels[y*63+x]==expect,"fractional crop exact");}
        check(!a.render(in.srv.Get(),sw,sh,4097,48,1)&&a.status().phase==SlangPhase::Failed,"oversize fallback");
        auto failed=a.status();for(int i=0;i<3;i++)check(!a.render(in.srv.Get(),sw,sh,4097,48,1),"quarantine no draw");
        check(a.status().generation==failed.generation&&a.status().compile_count==failed.compile_count,"quarantine no retry");
        a.request(false);a.request(true);wait(a,SlangPhase::Compiling);
        a.shutdown();check(a.status().phase==SlangPhase::Original&&!a.status().active,"in-flight shutdown joined");
        check(a.open(g.dev.Get(),g.ctx.Get(),argv[2]),"reopen after shutdown");
        a.request(true);a.unavailable("external display shader unavailable");
        check(a.status().phase==SlangPhase::Failed&&!a.status().active&&!a.render(in.srv.Get(),sw,sh,tw,th,1),"external copy failure fallback");

        a.request(false);a.shutdown();SlangAdapter missing;check(missing.open(g.dev.Get(),g.ctx.Get(),argv[2]),"missing root optional open");
        missing.request(true);auto end=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(missing.status().phase!=SlangPhase::Failed&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(10));
        check(missing.status().phase==SlangPhase::Failed&&missing.status().failure==SlangFailure::Package&&!slang_runtime_help(missing.status().failure)&&!missing.render(in.srv.Get(),sw,sh,tw,th,0),"missing package safe fallback");
        // Compare both old built-in effects at identical target dimensions.
        for(int mode:{0,1}) {
            g.ctx->ClearRenderTargetView(canvas.rt.Get(),black);
            auto base=screen.draw(canvas.rt.Get(),in.srv.Get(),sw,sh,sh,63,51,1.34f,mode,false,nullptr,1);
            auto before=g.read(canvas.tex.Get());
            g.ctx->ClearRenderTargetView(canvas.rt.Get(),black);
            auto fallback=screen.draw(canvas.rt.Get(),in.srv.Get(),sw,sh,sh,63,51,1.34f,mode,false,&missing,1);
            check(!fallback.external&&fallback.effective==base.effective&&g.read(canvas.tex.Get())==before,
                "failed runtime preserves previous built-in pixels");
        }
        missing.shutdown();
        check(missing.open(g.dev.Get(),g.ctx.Get(),argv[3]),"tampered root optional open");missing.request(true);
        end=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(missing.status().phase!=SlangPhase::Failed&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(10));
        check(missing.status().phase==SlangPhase::Failed&&missing.status().failure==SlangFailure::Package&&!slang_runtime_help(missing.status().failure)&&missing.status().compile_count==0&&!missing.render(in.srv.Get(),sw,sh,tw,th,0),"tampered DLL hash rejected before compile");
        missing.shutdown();
        // Deliberately preload only a byte-exact approved DLL copy at a different
        // path. This is not a malicious payload or system mutation.
        HMODULE duplicate=LoadLibraryExW(argv[4],nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        check(duplicate!=nullptr,"preload known-good duplicate for identity negative");
        check(missing.open(g.dev.Get(),g.ctx.Get(),argv[1]),"identity test optional open");missing.request(true);
        end=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(missing.status().phase!=SlangPhase::Failed&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(10));
        check(missing.status().phase==SlangPhase::Failed&&missing.status().failure==SlangFailure::ModuleIdentity&&
            missing.status().compile_count==0&&!slang_runtime_help(missing.status().failure)&&!missing.render(in.srv.Get(),sw,sh,tw,th,0),
            "preloaded different file identity rejected before shader compilation");
        missing.shutdown();FreeLibrary(duplicate);
        check(missing.open(g.dev.Get(),g.ctx.Get(),argv[1]),"retry after duplicate release");missing.request(true);wait(missing,SlangPhase::Ready);
        check(missing.render(in.srv.Get(),sw,sh,tw,th,1)&&missing.status().failure==SlangFailure::None,"approved module retry succeeded");
        missing.shutdown();check(!missing.open(nullptr,nullptr,argv[1]),"null device admission");missing.request(true);
        check(missing.status().phase==SlangPhase::Failed,"unsupported device visible failed status");missing.shutdown();
        std::puts("PASS product adapter: CRT oracle, A/A, RGBA/BGRX, state sentinel, cancellation, parameter defaults, no rebuild, fractional crop, bounded/missing/tampered handling, in-flight shutdown/reopen, module identity negative/retry and quarantine");return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}
}
