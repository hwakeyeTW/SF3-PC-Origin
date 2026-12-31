#include "screen_filter.h"
#include "slang_adapter.h"
#include "display_external_copy.h"
#include "display_vs.h"
#include "display_ps.h"
#include "display_crt.h"
#include <algorithm>
#include <cmath>

namespace {
struct DisplayCB { float sw,sh,dw,dh; int smooth,pad[3]; };
// Exactly the legacy calculation, including its fractional viewport and
// slight overscan when whole dots make the wide screen wider than 16:9.
D3D11_VIEWPORT legacy_view(UINT w,UINT h,float across) {
    float dw=float(w),dh=float(h),shape=across>1?16.f/9:4.f/3;
    if (dw>dh*shape) dw=dh*shape; else dh=dw/shape;
    dw=dh*4/3*across;
    return {float(int((w-dw)/2)),float(int((h-dh)/2)),dw,dh,0,1};
}
// The original viewport starts at integer coordinates. Count its raster
// samples (pixel centers >= 0 and < extent), including any overscan that
// the backbuffer later clips. Use this extent only for status reporting.
UINT sample_extent(float extent) {
    return std::max(1u,UINT(std::ceil(std::max(0.f,extent-0.5f))));
}
}
static_assert(sizeof(DisplayCB)==32);

bool ScreenFilter::open(ID3D11Device* dev,ID3D11DeviceContext* ctx) {
    *this=ScreenFilter{};
    if (!dev || !ctx) return false;
    ctx_=ctx;
    D3D11_SAMPLER_DESC sd{}; sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    D3D11_BUFFER_DESC b{sizeof(DisplayCB),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    if (FAILED(dev->CreateVertexShader(g_display_vs,sizeof g_display_vs,nullptr,&vs_)) ||
        FAILED(dev->CreatePixelShader(g_display_ps,sizeof g_display_ps,nullptr,&ps_)) ||
        FAILED(dev->CreateSamplerState(&sd,&linear_)) ||
        FAILED(dev->CreateBuffer(&b,nullptr,&cb_))) return false;
    // Optional CRT must never prevent the original display from opening.
    if (FAILED(dev->CreatePixelShader(g_display_crt,sizeof g_display_crt,nullptr,&crt_))) crt_.Reset();
    if (FAILED(dev->CreatePixelShader(g_display_external_copy,sizeof g_display_external_copy,nullptr,&external_))) external_.Reset();
    return true;
}
ScreenFilterResult ScreenFilter::draw(ID3D11RenderTargetView* rt,ID3D11ShaderResourceView* source,
                                     UINT sw,UINT sh,UINT native_rows,UINT w,UINT h,float across,
                                     int mode,bool legacy_smooth,SlangAdapter* slang,uint64_t field,bool allow_activate) {
    ScreenFilterResult r{};
    r.requested=mode; r.legacy_smooth=legacy_smooth; r.source_w=sw; r.source_h=sh;
    if (!source || !rt || !sw || !sh || !w || !h || !ctx_ || !ps_) return r;
    r.viewport=legacy_view(w,h,across);
    r.target_w=sample_extent(r.viewport.Width); r.target_h=sample_extent(r.viewport.Height);
    auto* shader=ps_.Get();
    if (mode==1) {
        if (!crt_) r.reason=ScreenFilterResult::Unavailable;
        else if (!native_rows || r.viewport.Height<=native_rows) r.reason=ScreenFilterResult::UnsupportedSize;
        else { r.effective=1; shader=crt_.Get(); }
    } else if (mode!=0) {
        // Reject removed or invalid screen effects, with the untouched scaler.
        r.reason=ScreenFilterResult::Unavailable;
    }
    // External output covers the original integer sample extent, including clipped overscan.
    // Copy by SV_Position, not UV, to avoid a second fractional resampling.
    if (slang && !external_) {
        const auto state=slang->status();
        if (state.requested && state.phase!=SlangPhase::Failed) slang->unavailable("external display shader unavailable");
    }
    if (slang && external_) {
        if (auto* effect=slang->render(source,sw,sh,r.target_w,r.target_h,field,allow_activate)) {
            source=effect; shader=external_.Get();r.external=true;r.effective=0;r.reason=ScreenFilterResult::None;
        }
    }
    DisplayCB c{float(sw),float(sh),r.viewport.Width,r.viewport.Height,legacy_smooth?1:0,{int(native_rows),int(r.viewport.TopLeftX),int(r.viewport.TopLeftY)}};
    ctx_->UpdateSubresource(cb_.Get(),0,nullptr,&c,0,0);
    ctx_->OMSetRenderTargets(1,&rt,nullptr);
    ctx_->RSSetViewports(1,&r.viewport);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vs_.Get(),nullptr,0);ctx_->PSSetShader(shader,nullptr,0);
    ctx_->PSSetShaderResources(0,1,&source);ctx_->PSSetSamplers(0,1,linear_.GetAddressOf());
    ctx_->PSSetConstantBuffers(0,1,cb_.GetAddressOf());ctx_->Draw(3,0);
    ID3D11RenderTargetView* nr=nullptr; ID3D11ShaderResourceView* ns=nullptr;
    ctx_->OMSetRenderTargets(1,&nr,nullptr);ctx_->PSSetShaderResources(0,1,&ns);
    return r;
}
