#include "common.hlsli"

// Glow field (reduced resolution): the finest weighted level, which blur_ps made the weighted sum of all of them,
// B-spline upsampled (intensity and tone compression are applied to each window's color in emit_ps).
Texture2D<float4> blurred : register(t0);  // AMBI_BLUR_LEVELS mips; finestLevel: cbuffer Blur

float4 main(VsOut i) : SV_Target {
    uint w, h, levels;
    blurred.GetDimensions(0, w, h, levels);
    float2 uv = (i.uv * screenSize / AMBI_EMIT_SCALE + AMBI_EMIT_PAD) / float2(w, h);
    return float4(SampleBSpline(blurred, uv, finestLevel), 1);
}
