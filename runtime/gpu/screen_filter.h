// SF3-PC-Origin - final viewport, after the VDP2 picture and before host UI.
#pragma once
#include "fsr1_filter.h"
#include <cstdint>

struct ScreenFilterResult {
    enum Reason { None, UnsupportedSize, Unavailable };
    int requested=0, effective=0; // 0=legacy scaler, 1=CRT, 2=EASU, 3=EASU+weakRCAS
    bool legacy_smooth=false;
    Reason reason=None;
    UINT source_w=0,source_h=0,target_w=0,target_h=0;
    D3D11_VIEWPORT viewport{};
    unsigned easu_passes=0,rcas_passes=0; // actual dispatches on this draw, zero on reuse
    bool reused=false;
};

class ScreenFilter {
public:
    bool open(ID3D11Device* dev,ID3D11DeviceContext* ctx);
    // The caller owns clearing the backbuffer and drawing host UI afterwards.
    // Generation advances when source pixels are produced, not at every menu
    // redraw. Detail/render scale is never altered here.
    ScreenFilterResult draw(ID3D11RenderTargetView*,ID3D11ShaderResourceView*,
                            UINT sw,UINT sh,UINT native_rows,UINT w,UINT h,
                            float across,int mode,bool legacy_smooth,uint64_t generation);
private:
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11DeviceContext> ctx_;
    Ptr<ID3D11VertexShader> vs_;
    Ptr<ID3D11PixelShader> ps_,copy_,crt_;
    Ptr<ID3D11SamplerState> linear_;
    Ptr<ID3D11Buffer> cb_;
    Fsr1Filter fsr_;
    Ptr<ID3D11ShaderResourceView> cached_source_; // pins identity over a paused redraw
    uint64_t cached_generation_=0;
    UINT cached_w_=0,cached_h_=0,cached_sw_=0,cached_sh_=0;
    int cached_mode_=0;
};
