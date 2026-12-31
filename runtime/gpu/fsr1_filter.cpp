// SF3-PC-Origin - original FSR1 setup constants and reusable D3D11 scratch.
#include "fsr1_filter.h"
#include <cmath>
#include <cstdint>
#include <climits>
#define A_CPU 1
#include "../../third_party/fidelityfx-fsr1/ffx_a.h"
#include "../../third_party/fidelityfx-fsr1/ffx_fsr1.h"
#include "fsr1_easu.h"
#include "fsr1_rcas.h"

namespace { struct Constants { uint32_t c0[4],c1[4],c2[4],c3[4]; }; }
static_assert(sizeof(Constants)==64);

bool Fsr1Filter::supports(UINT sw,UINT sh,UINT dw,UINT dh) {
    constexpr UINT limit=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    return sw && sh && dw>sw && dh>sh && dw<=limit && dh<=limit &&
           uint64_t(dw)<=2ull*sw && uint64_t(dh)<=2ull*sh;
}
bool Fsr1Filter::open(ID3D11Device* dev,ID3D11DeviceContext* ctx) {
    // Allow a caller to choose the ordinary texture path when optional shader
    // creation is not supported. Reset all previous state first.
    *this=Fsr1Filter{};
    if (!dev || !ctx) return false;
    dev_=dev; ctx_=ctx;
    D3D11_BUFFER_DESC b{sizeof(Constants),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    D3D11_SAMPLER_DESC s{}; s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    ready_=SUCCEEDED(dev_->CreateComputeShader(g_fsr1_easu,sizeof g_fsr1_easu,nullptr,&easu_)) &&
           SUCCEEDED(dev_->CreateComputeShader(g_fsr1_rcas,sizeof g_fsr1_rcas,nullptr,&rcas_)) &&
           SUCCEEDED(dev_->CreateBuffer(&b,nullptr,&constants_)) &&
           SUCCEEDED(dev_->CreateSamplerState(&s,&sampler_));
    return ready_;
}
bool Fsr1Filter::target(Image& out,UINT w,UINT h) {
    if (out.tex && out.w==w && out.h==h) return true;
    Image fresh; fresh.w=w; fresh.h=h;
    D3D11_TEXTURE2D_DESC d{w,h,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,
                           D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,0,0};
    if (FAILED(dev_->CreateTexture2D(&d,nullptr,&fresh.tex)) ||
        FAILED(dev_->CreateShaderResourceView(fresh.tex.Get(),nullptr,&fresh.srv)) ||
        FAILED(dev_->CreateUnorderedAccessView(fresh.tex.Get(),nullptr,&fresh.uav))) return false;
    out=std::move(fresh); return true;
}
void Fsr1Filter::dispatch(ID3D11ComputeShader* shader,ID3D11ShaderResourceView* in,Image& out,const void* c) {
    ID3D11ShaderResourceView* ns=nullptr;
    ID3D11UnorderedAccessView* nu=nullptr;
    // The display uses PS t0; remove it before reuse of the scratch UAVs.
    ctx_->PSSetShaderResources(0,1,&ns);
    ctx_->UpdateSubresource(constants_.Get(),0,nullptr,c,0,0);
    ctx_->CSSetShader(shader,nullptr,0);
    ctx_->CSSetShaderResources(0,1,&in);
    ctx_->CSSetUnorderedAccessViews(0,1,out.uav.GetAddressOf(),nullptr);
    ctx_->CSSetSamplers(0,1,sampler_.GetAddressOf());
    ctx_->CSSetConstantBuffers(0,1,constants_.GetAddressOf());
    ctx_->Dispatch((out.w+7)/8,(out.h+7)/8,1);
    // Never leave a scratch texture bound as UAV at the handoff or next pass.
    ctx_->CSSetUnorderedAccessViews(0,1,&nu,nullptr);
    ctx_->CSSetShaderResources(0,1,&ns);
    ctx_->CSSetShader(nullptr,nullptr,0);
}
bool Fsr1Filter::apply(ID3D11ShaderResourceView* source,UINT sw,UINT sh,UINT dw,UINT dh,bool rcas,float rcas_stop) {
    result_.Reset(); result_tex_.Reset();
    if (!ready_ || !source || !supports(sw,sh,dw,dh) ||
        (rcas && (!std::isfinite(rcas_stop) || rcas_stop<0.0f))) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC view{}; source->GetDesc(&view);
    if (view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || view.Texture2D.MostDetailedMip!=0 ||
        (view.Format!=DXGI_FORMAT_R8G8B8A8_UNORM && view.Format!=DXGI_FORMAT_B8G8R8X8_UNORM && view.Format!=DXGI_FORMAT_B8G8R8A8_UNORM)) return false;
    Ptr<ID3D11Resource> resource; source->GetResource(&resource);
    Ptr<ID3D11Texture2D> input; if (!resource || FAILED(resource.As(&input))) return false;
    Ptr<ID3D11Device> input_dev; input->GetDevice(&input_dev);
    D3D11_TEXTURE2D_DESC d{}; input->GetDesc(&d);
    if (input_dev.Get()!=dev_.Get() || d.Width!=sw || d.Height!=sh || d.SampleDesc.Count!=1 || d.ArraySize!=1 ||
        input.Get()==scaled_.tex.Get() || input.Get()==sharp_.tex.Get()) return false;
    if (!target(scaled_,dw,dh) || (rcas && !target(sharp_,dw,dh))) return false;
    Constants c{};
    FsrEasuCon(c.c0,c.c1,c.c2,c.c3,float(sw),float(sh),float(sw),float(sh),float(dw),float(dh));
    dispatch(easu_.Get(),source,scaled_,&c);
    Image* out=&scaled_;
    if (rcas) {
        c={}; FsrRcasCon(c.c0,rcas_stop); // exactly once, after EASU
        dispatch(rcas_.Get(),scaled_.srv.Get(),sharp_,&c); out=&sharp_;
    }
    if (FAILED(dev_->GetDeviceRemovedReason())) return false;
    result_=out->srv; result_tex_=out->tex; return true;
}
