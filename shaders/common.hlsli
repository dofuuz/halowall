#include "shared.h"

// Must match GpuParams in renderer.cpp.
cbuffer Params : register(b0) {
    float2 screenSize;    // output size in px
    float  intensity;
    float  saturation;
    float  compression;   // light' = light / (1 + compression * luminance)
    float  unused0;
    uint   windowCount;   // valid entries in zOrder
    uint   pad0;
    float4 levelWeights[AMBI_MAX_LEVELS / 4];  // glow = sum of blurred levels times these
    uint4  zOrder[AMBI_MAX_WINDOWS / 4];       // slot indices, topmost window first
    float4 rects[AMBI_MAX_WINDOWS];     // l, t, r, b in output px; r <= l means empty slot
    float4 slotInfo[AMBI_MAX_WINDOWS];  // x: blend toward new edge colors (1 = none, 0 = frozen), y: presence 0..1,
                                        // z: inset px, w: sampling box length along the edge px
};

SamplerState linearClamp : register(s0);
SamplerState linearWrapU : register(s1);  // wraps along the perimeter

float3 LinearToSrgb(float3 c) {
    c = saturate(c);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

// Interleaved gradient noise (Jimenez 2014).
float Noise(float2 p) {
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

// What composite_ps writes at output pixel center `pc` (before 8-bit rounding): the glow upscaled, sRGB-encoded
// and dithered. The edge pass recomputes it to recognize our own pixels in the capture.
float3 CompositeValue(Texture2D<float4> glow, float2 pc) {
    return LinearToSrgb(glow.SampleLevel(linearClamp, pc / screenSize, 0).rgb) + (Noise(pc) - 0.5) / 255.0;
}

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};
