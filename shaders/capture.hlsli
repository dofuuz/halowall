#include "common.hlsli"

// Reading the captured frame (edge_sample_ps, content_ps).
Texture2D<float4> frame : register(t0);  // captured frame, full resolution: 8-bit sRGB or, in HDR mode, FP16 scRGB
Texture2D<float4> glow : register(t1);   // last rendered glow, i.e. what the wallpaper shows now

static const float kSeeThrough = 3.0 / 255.0;  // tap matches our wallpaper (sRGB): 8-bit steps + dither + lag

// True if a tap (2x2 average around `center`, linear as LoadLinear gives it) looks like our wallpaper there.
bool ShowsWallpaper(float3 c, float2 center) {
    float3 g = saturate(glow.SampleLevel(linearClamp, center / screenSize, 0).rgb);
    if (hdrOutput) g = pow(g, 2.2);  // composite_ps pre-compensates the HDR mode with this curve
    float3 d = abs(LinearToSrgb(c) - LinearToSrgb(g));
    return max(d.r, max(d.g, d.b)) < kSeeThrough;
}

float3 SrgbToLinear(float3 c) {
    return c <= 0.04045 ? c / 12.92 : pow(abs((c + 0.055) / 1.055), 2.4);
}

// One frame pixel in linear light, 1 = SDR white. HDR highlights are scaled down to that, keeping their hue;
// wide-gamut colors (negative components) are clipped to sRGB.
float3 LoadLinear(int2 p, int2 last) {
    float3 c = frame.Load(int3(clamp(p, 0, last), 0)).rgb;
    if (scRgbScale <= 0) return SrgbToLinear(c);
    c = clamp(c * scRgbScale, 0, 1000);
    return c / max(1, max(c.r, max(c.g, c.b)));
}
