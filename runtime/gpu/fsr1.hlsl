// Shared RGB-only FSR1 wrapper for full-screen and separately decoded materials.
// AMD MIT license: third_party/fidelityfx-fsr1/LICENSE.txt.
#define A_GPU 1
#define A_HLSL 1
#include "../../third_party/fidelityfx-fsr1/ffx_a.h"
#define FSR_EASU_F 1
#define FSR_RCAS_F 1
Texture2D<float4> inputImage : register(t0);
RWTexture2D<float4> outputImage : register(u0);
SamplerState clampSampler : register(s0);
cbuffer Filter : register(b0) { uint4 c0,c1,c2,c3; };

AF4 FsrEasuRF(AF2 p) { return inputImage.GatherRed(clampSampler,p); }
AF4 FsrEasuGF(AF2 p) { return inputImage.GatherGreen(clampSampler,p); }
AF4 FsrEasuBF(AF2 p) { return inputImage.GatherBlue(clampSampler,p); }
AF4 FsrRcasLoadF(ASU2 p) {
    uint w,h; inputImage.GetDimensions(w,h);
    return inputImage.Load(int3(clamp(p,int2(0,0),int2(w,h)-1),0));
}
void FsrRcasInputF(inout AF1 r,inout AF1 g,inout AF1 b) {} // encoded SDR RGB
#include "../../third_party/fidelityfx-fsr1/ffx_fsr1.h"

[numthreads(8,8,1)]
void easu(uint3 id : SV_DispatchThreadID) {
    uint w,h; outputImage.GetDimensions(w,h);
    if (id.x>=w || id.y>=h) return;
    float3 rgb; FsrEasuF(rgb,id.xy,c0,c1,c2,c3);
    outputImage[id.xy]=float4(saturate(rgb),1);
}
[numthreads(8,8,1)]
void rcas(uint3 id : SV_DispatchThreadID) {
    uint w,h; outputImage.GetDimensions(w,h);
    if (id.x>=w || id.y>=h) return;
    float3 rgb; FsrRcasF(rgb.r,rgb.g,rgb.b,id.xy,c0);
    outputImage[id.xy]=float4(saturate(rgb),1);
}
