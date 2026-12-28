// SF3-PC-Origin - the finished picture to the window.
Texture2D<float4> picture : register(t0);
SamplerState linear_clamp : register(s0);
cbuffer Display : register(b0) { float2 source; float2 dest; int smooth_dots; int3 pad; };
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD; };

V vs(uint id : SV_VertexID) {
    V o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
// Dots stay dots: the blend between two of them is one pixel of the window wide, so an uneven scale does not
// make some dots wider than others. With smooth_dots the blend is as wide as a dot.
float4 ps(V i) : SV_Target {
    float2 at = i.uv * source, dot0 = floor(at - 0.5) + 0.5, f = at - dot0;
    if (!smooth_dots) f = saturate((f - 0.5) * max(dest / source, 1) + 0.5);
    return float4(picture.SampleLevel(linear_clamp, (dot0 + f) / source, 0).rgb, 1);
}

// FSR1 has already produced the exact integral viewport. No second scaler.
float4 ps_copy(V i) : SV_Target {
    int2 p = clamp(int2(i.uv * source), int2(0,0), int2(source)-1);
    return float4(picture.Load(int3(p,0)).rgb,1);
}

// CRT scanlines only. pad.x is the emulated visible row count, not the
// supersampled texture height. Keep the last legacy display scaler underneath.
float4 ps_crt(V i) : SV_Target {
    float4 c=ps(i);
    float rowPitch=dest.y/max(float(pad.x),1.0);
    float phase=frac(i.uv.y*pad.x);
    float strength=0.30*saturate(rowPitch-1.0);
    return float4(c.rgb*(1.0-strength*smoothstep(0.4,0.9,phase)),1);
}
