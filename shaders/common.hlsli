#include "shared.h"

// Must match GpuParams in renderer.cpp.
cbuffer Params : register(b0) {
    float2 screenSize;    // output size in px
    float  intensity;
    float  saturation;
    float  compression;   // k: color' = color * (1 + 0.18k) / (1 + k * luminance), per window before the blur
    float  scRgbScale;    // captured frame is scRGB (HDR mode): factor that makes SDR white 1; 0 = 8-bit sRGB
    uint   windowCount;   // valid entries in zOrder
    uint   hdrOutput;     // 1: HDR mode (10-bit back buffer, see composite_ps)
    float  inset;         // band along window edges left out of the colors, output px
    uint3  pad;
    float4 levelWeights[AMBI_MAX_LEVELS / 4];  // glow = sum of blurred levels times these
    uint4  zOrder[AMBI_MAX_WINDOWS / 4];       // slot indices, topmost window first
    float4 rects[AMBI_MAX_WINDOWS];     // l, t, r, b in output px; r <= l means empty slot
    float4 slotInfo[AMBI_MAX_WINDOWS];  // x: blend toward new colors (1 = none, 0 = frozen, 2 = fresh window),
                                        // y: presence 0..1, zw: unused
    float4 contentRects[AMBI_MAX_WINDOWS];  // rects as of the last upload (what the content texture shows)
};

// Must match BlurParams in renderer.cpp.
cbuffer Blur : register(b1) {
    int2  blurDir;    // blur_ps: (1, 0) or (0, 1)
    uint  blurLevel;    // blur_ps: mip level it reads
    uint  finestLevel;  // the finest weighted level: blur_ps adds the coarser ones to it, glow_ps reads it
};

SamplerState linearClamp : register(s0);

// Cubic B-spline filtering from 4 bilinear taps, so magnified coarse levels show no bilinear kinks.
float3 SampleBSpline(Texture2D<float4> tex, float2 uv, uint level) {
    uint w, h, levels;
    tex.GetDimensions(level, w, h, levels);
    float2 size = float2(w, h);
    float2 st = uv * size - 0.5;
    float2 i = floor(st);
    float2 f = st - i;
    float2 f2 = f * f, f3 = f2 * f;
    float2 w0 = (1 - 3 * f + 3 * f2 - f3) / 6;
    float2 w1 = (4 - 6 * f2 + 3 * f3) / 6;
    float2 w2 = (1 + 3 * f + 3 * f2 - 3 * f3) / 6;
    float2 w3 = f3 / 6;
    float2 g0 = w0 + w1, g1 = w2 + w3;
    float2 uv0 = (i - 0.5 + w1 / g0) / size;  // between texels i-1 and i
    float2 uv1 = (i + 1.5 + w3 / g1) / size;  // between texels i+1 and i+2
    return g0.y * (g0.x * tex.SampleLevel(linearClamp, uv0, level).rgb +
                   g1.x * tex.SampleLevel(linearClamp, float2(uv1.x, uv0.y), level).rgb) +
           g1.y * (g0.x * tex.SampleLevel(linearClamp, float2(uv0.x, uv1.y), level).rgb +
                   g1.x * tex.SampleLevel(linearClamp, uv1, level).rgb);
}

float3 LinearToSrgb(float3 c) {
    c = saturate(c);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

// Topmost window whose rect holds point p (output px), or -1.
int TopSlotAt(float2 p) {
    [loop] for (uint k = 0; k < windowCount; ++k) {
        uint slot = zOrder[k >> 2][k & 3];
        float4 r = rects[slot];
        if (all(p >= r.xy) && all(p < r.zw)) return (int)slot;
    }
    return -1;
}

// A window's rect without the band along its edges; at least 8 px stay in the middle of a small window.
float4 InnerRect(float4 r) {
    float2 d = clamp((r.zw - r.xy) * 0.5 - 4, 0, inset);
    return float4(r.xy + d, r.zw - d);
}

// Emission / content texel -> output px (texel centers for pos.xy of a pixel shader).
float2 EmitToScreen(float2 t) {
    return (t - AMBI_EMIT_PAD) * AMBI_EMIT_SCALE;
}

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};
