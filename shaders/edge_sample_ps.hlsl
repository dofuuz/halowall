#include "common.hlsli"

// Renders the edge atlas: pixel (k, slot) = color just inside window `slot` at perimeter position k.
Texture2D<float4> desktop : register(t0);  // captured desktop at 1/4 resolution, full mip chain, linear color

// Perimeter walked clockwise from the top-left corner; t in [0, 1).
float2 PerimeterPoint(float4 r, float t) {
    float w = r.z - r.x, h = r.w - r.y;
    float s = t * 2 * (w + h);
    if (s < w) return float2(r.x + s, r.y);
    s -= w;
    if (s < h) return float2(r.z, r.y + s);
    s -= h;
    if (s < w) return float2(r.z - s, r.w);
    s -= w;
    return float2(r.x, r.w - s);
}

float3 SampleInside(float4 r, float2 p, float inset, float lod) {
    // Nearest point on the rect shrunk by `inset`, so the blurred footprint stays inside the window.
    float2 q = clamp(p, r.xy + inset, r.zw - inset);
    return desktop.SampleLevel(linearClamp, q / screenSize, lod).rgb;
}

float4 main(VsOut i) : SV_Target {
    uint slot = (uint)i.pos.y;
    float4 r = rects[slot];
    if (r.z <= r.x) discard;
    float4 info = slotInfo[slot];

    float2 p = PerimeterPoint(r, i.pos.x / AMBI_EDGE_SAMPLES);
    float maxInset = min(r.z - r.x, r.w - r.y) * 0.5 - 1;
    float3 c = 0.5 * (SampleInside(r, p, min(info.z, maxInset), info.y) +
                      SampleInside(r, p, min(info.z * 2, maxInset), info.y));
    return float4(c, info.x > 0.5 ? 1.0 : emaAlpha);
}
