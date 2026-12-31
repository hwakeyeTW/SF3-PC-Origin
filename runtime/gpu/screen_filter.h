// SF3-PC-Origin - final viewport, after the VDP2 picture and before host UI.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
class SlangAdapter;

struct ScreenFilterResult {
    enum Reason { None, UnsupportedSize, Unavailable };
    int requested=0, effective=0; // 0=legacy scaler, 1=CRT
    bool legacy_smooth=false;
    bool external=false;
    Reason reason=None;
    UINT source_w=0,source_h=0,target_w=0,target_h=0;
    D3D11_VIEWPORT viewport{};
};

class ScreenFilter {
public:
    bool open(ID3D11Device* dev,ID3D11DeviceContext* ctx);
    bool external_available() const { return external_.Get()!=nullptr; }
    // The caller owns clearing the backbuffer and drawing host UI afterwards.
    // Detail/render scale is never altered here.
    ScreenFilterResult draw(ID3D11RenderTargetView*,ID3D11ShaderResourceView*,
                            UINT sw,UINT sh,UINT native_rows,UINT w,UINT h,
                            float across,int mode,bool legacy_smooth,SlangAdapter* slang=nullptr,uint64_t field=0,bool allow_activate=true);
private:
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11DeviceContext> ctx_;
    Ptr<ID3D11VertexShader> vs_;
    Ptr<ID3D11PixelShader> ps_,crt_,external_;
    Ptr<ID3D11SamplerState> linear_;
    Ptr<ID3D11Buffer> cb_;
};
