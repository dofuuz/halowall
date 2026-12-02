#include "common.hlsli"

// Upscales the glow to the back buffer, encodes sRGB and dithers to hide banding on black.
Texture2D<float4> glow : register(t0);

// Interleaved gradient noise (Jimenez 2014).
float Noise(float2 p) {
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float4 main(VsOut i) : SV_Target {
    float3 c = LinearToSrgb(glow.SampleLevel(linearClamp, i.uv, 0).rgb);
    c += (Noise(i.pos.xy) - 0.5) / 255.0;
    return float4(c, 1);
}
