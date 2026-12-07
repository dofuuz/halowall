#include "common.hlsli"

// Reading the captured frame (content_ps).
Texture2D<float4> frame : register(t0);  // captured frame, full resolution: 8-bit sRGB or, in HDR mode, FP16 scRGB
Texture2D<float4> glow : register(t1);   // last rendered glow, i.e. what the wallpaper shows now

static const float kSeeThrough = 3.0 / 255.0;  // tap matches our wallpaper (sRGB): 8-bit steps + dither + lag

float3 SrgbToLinear(float3 c) {
    return c <= 0.04045 ? c / 12.92 : pow(abs((c + 0.055) / 1.055), 2.4);
}

// A frame value (pixel, or a bilinear tap) in linear light, 1 = SDR white. HDR highlights are scaled down to that,
// keeping their hue; wide-gamut colors (negative components) are clipped to sRGB.
float3 ToLinear(float3 raw) {
    if (scRgbScale <= 0) return SrgbToLinear(raw);
    float3 c = clamp(raw * scRgbScale, 0, 1000);
    return c / max(1, max(c.r, max(c.g, c.b)));
}

// True if a frame value at `center` (output px) looks like our wallpaper there. Compared in sRGB: 8-bit frames as
// they are, so the common case needs no conversion.
bool ShowsWallpaper(float3 raw, float3 c, float2 center) {
    float3 g = saturate(glow.SampleLevel(linearClamp, center / screenSize, 0).rgb);
    if (hdrOutput) g = pow(g, 2.2);  // composite_ps pre-compensates the HDR mode with this curve
    float3 d = abs((scRgbScale <= 0 ? raw : LinearToSrgb(c)) - LinearToSrgb(g));
    return max(d.r, max(d.g, d.b)) < kSeeThrough;
}
