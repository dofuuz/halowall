#include "shared.h"

// Must match GpuParams in renderer.cpp.
cbuffer Params : register(b0) {
    float2 screenSize;    // output size in px
    float  glowRadius;    // px
    float  intensity;
    float  saturation;
    float  cornerRadius;  // px
    float  emaAlpha;      // blend toward newly sampled edge colors
    float  expFalloff;    // 1: exp(-d/R), 0: 1 / (1 + (d/R)^2)
    float4 rects[AMBI_MAX_WINDOWS];     // l, t, r, b in output px; r <= l means empty slot
    float4 slotInfo[AMBI_MAX_WINDOWS];  // x: fresh (1 = no smoothing), y: mip lod of the desktop copy, z: inset px
};

SamplerState linearClamp : register(s0);
SamplerState linearWrapU : register(s1);  // wraps along the perimeter

float3 LinearToSrgb(float3 c) {
    c = saturate(c);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};
