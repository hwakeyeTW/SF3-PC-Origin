#include "screen_filter.h"
#include "display_vs.h"
#include "display_ps.h"
#include "display_copy.h"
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
// New FSR path requires whole destination pixels and fits the same intended
// aspect within the client. It leaves the legacy viewport entirely untouched.
D3D11_VIEWPORT integral_view(D3D11_VIEWPORT v,UINT w,UINT h) {
    const float fit=std::min({1.f,float(w)/v.Width,float(h)/v.Height});
    UINT dw=std::clamp(UINT(std::lround(v.Width*fit)),1u,w);
    UINT dh=std::clamp(UINT(std::lround(v.Height*fit)),1u,h);
    return {float((w-dw)/2),float((h-dh)/2),float(dw),float(dh),0,1};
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
    // Optional modes must never prevent the original display from opening.
    if (FAILED(dev->CreatePixelShader(g_display_copy,sizeof g_display_copy,nullptr,&copy_))) copy_.Reset();
    if (FAILED(dev->CreatePixelShader(g_display_crt,sizeof g_display_crt,nullptr,&crt_))) crt_.Reset();
    fsr_.open(dev,ctx);
    return true;
}
ScreenFilterResult ScreenFilter::draw(ID3D11RenderTargetView* rt,ID3D11ShaderResourceView* source,
                                     UINT sw,UINT sh,UINT native_rows,UINT w,UINT h,float across,
                                     int mode,bool legacy_smooth,uint64_t generation) {
    ScreenFilterResult r{};
    r.requested=mode; r.legacy_smooth=legacy_smooth; r.source_w=sw; r.source_h=sh;
    if (!source || !rt || !sw || !sh || !w || !h || !ctx_ || !ps_) return r;
    r.viewport=legacy_view(w,h,across);
    auto target=integral_view(r.viewport,w,h);
    r.target_w=UINT(target.Width); r.target_h=UINT(target.Height);
    auto* srv=source; auto* shader=ps_.Get(); UINT draw_w=sw,draw_h=sh;
    if (mode==1) {
        if (!crt_) r.reason=ScreenFilterResult::Unavailable;
        else if (!native_rows || r.viewport.Height<=native_rows) r.reason=ScreenFilterResult::UnsupportedSize;
        else { r.effective=1; shader=crt_.Get(); }
    } else if (mode==2 || mode==3) {
        if (!Fsr1Filter::supports(sw,sh,r.target_w,r.target_h)) r.reason=ScreenFilterResult::UnsupportedSize;
        else if (!copy_ || !fsr_.available()) r.reason=ScreenFilterResult::Unavailable;
        else {
            const bool cached=fsr_.result() && cached_source_.Get()==source && cached_generation_==generation &&
                cached_sw_==sw && cached_sh_==sh && cached_w_==r.target_w && cached_h_==r.target_h && cached_mode_==mode;
            if (cached || fsr_.apply(source,sw,sh,r.target_w,r.target_h,mode==3)) {
                r.effective=mode; r.reused=cached;
                if (!cached) { r.easu_passes=1; r.rcas_passes=mode==3?1:0; }
                cached_source_=source; cached_generation_=generation; cached_sw_=sw; cached_sh_=sh;
                cached_w_=r.target_w; cached_h_=r.target_h; cached_mode_=mode;
                srv=fsr_.result(); shader=copy_.Get(); r.viewport=target;
                draw_w=r.target_w; draw_h=r.target_h;
            } else { cached_source_.Reset(); r.reason=ScreenFilterResult::Unavailable; }
        }
    }
    DisplayCB c{float(draw_w),float(draw_h),r.viewport.Width,r.viewport.Height,legacy_smooth?1:0,{int(native_rows),0,0}};
    ctx_->UpdateSubresource(cb_.Get(),0,nullptr,&c,0,0);
    ctx_->OMSetRenderTargets(1,&rt,nullptr);
    ctx_->RSSetViewports(1,&r.viewport);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vs_.Get(),nullptr,0);ctx_->PSSetShader(shader,nullptr,0);
    ctx_->PSSetShaderResources(0,1,&srv);ctx_->PSSetSamplers(0,1,linear_.GetAddressOf());
    ctx_->PSSetConstantBuffers(0,1,cb_.GetAddressOf());ctx_->Draw(3,0);
    ID3D11RenderTargetView* nr=nullptr; ID3D11ShaderResourceView* ns=nullptr;
    ctx_->OMSetRenderTargets(1,&nr,nullptr);ctx_->PSSetShaderResources(0,1,&ns);
    return r;
}
