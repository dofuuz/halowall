#include "common.hlsli"

// Upscales the glow to the back buffer, encodes it and dithers to hide banding on black.
Texture2D<float4> glow : register(t0);

// Interleaved gradient noise (Jimenez 2014).
float Noise(float2 p) {
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float4 main(VsOut i) : SV_Target {
    float3 c = LinearToSrgb(glow.SampleLevel(linearClamp, i.uv, 0).rgb);
    float noise = Noise(i.pos.xy) - 0.5;
    if (!hdrOutput) return float4(c + noise / 255.0, 1);
    // HDR mode: Windows decodes an sRGB back buffer with the piecewise sRGB curve, an SDR monitor shows it with a ~2.2
    // power curve, which is darker in the dim tail. Pre-compensate so both modes look the same.
    // Dithered as strongly as in SDR mode before the curve (less near 0, so black stays 0), plus one 10-bit step for
    // the back buffer's own rounding, which is coarser than that near black.
    c += noise * min(2 * c, 1 / 255.0);
    c = LinearToSrgb(pow(c, 2.2));
    c += (Noise(i.pos.yx + 37) - 0.5) / 1023.0;
    return float4(c, 1);
}
