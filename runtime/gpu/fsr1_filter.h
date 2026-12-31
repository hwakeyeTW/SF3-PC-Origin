// SF3-PC-Origin - shared GPU-only FSR1 RGB processing, not alpha or priority.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

class Fsr1Filter {
public:
    bool open(ID3D11Device* dev, ID3D11DeviceContext* ctx);
    // Isolated, non-sRGB, single-sampled RGBA8/BGRX8/BGRA8 image; both axes
    // strictly upscale by at most 2x. Every pass writes opaque RGBA8. Caller
    // owns coverage/priority and must unbind any input RTV/UAV before dispatch.
    // Result is a borrowed scratch view, valid until next apply/open. For a
    // chained 2x+2x operation copy it into the caller's own intermediate first.
    // Failure invalidates the result instead of exposing stale scratch.
    // RCAS is optional; its attenuation in stops is finite and nonnegative.
    // Existing callers use the default weak (1.0 stop) sharpening.
    bool apply(ID3D11ShaderResourceView* source, UINT source_w, UINT source_h,
               UINT dest_w, UINT dest_h, bool rcas, float rcas_stop=1.0f);
    static bool supports(UINT sw, UINT sh, UINT dw, UINT dh);
    bool available() const { return ready_; }
    ID3D11ShaderResourceView* result() const { return result_.Get(); }
    ID3D11Texture2D* texture() const { return result_tex_.Get(); }
private:
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Image { Ptr<ID3D11Texture2D> tex; Ptr<ID3D11ShaderResourceView> srv;
                   Ptr<ID3D11UnorderedAccessView> uav; UINT w=0,h=0; };
    bool target(Image&,UINT,UINT);
    void dispatch(ID3D11ComputeShader*,ID3D11ShaderResourceView*,Image&,const void* constants);
    Ptr<ID3D11Device> dev_;
    Ptr<ID3D11DeviceContext> ctx_;
    Ptr<ID3D11ComputeShader> easu_,rcas_;
    Ptr<ID3D11SamplerState> sampler_;
    Ptr<ID3D11Buffer> constants_;
    Image scaled_,sharp_;
    Ptr<ID3D11ShaderResourceView> result_;
    Ptr<ID3D11Texture2D> result_tex_;
    bool ready_=false;
};
