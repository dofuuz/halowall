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

SamplerState linearClamp : register(s0);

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
