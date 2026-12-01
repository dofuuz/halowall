#include "common.hlsli"

// Renders the edge atlas: pixel (k, slot) = color just inside window `slot` at perimeter position k.
Texture2D<float4> desktop : register(t0);  // captured desktop at 1/4 resolution, full mip chain, linear color

static const int kTaps = 8;  // per box side

// Point on the perimeter, walked clockwise from the top-left corner (t in [0, 1)),
// with the edge direction there and the normal pointing into the window.
void PerimeterFrame(float4 r, float t, out float2 p, out float2 along, out float2 inward) {
    float w = r.z - r.x, h = r.w - r.y;
    float s = t * 2 * (w + h);
    if (s < w) {
        p = float2(r.x + s, r.y); along = float2(1, 0); inward = float2(0, 1);
        return;
    }
    s -= w;
    if (s < h) {
        p = float2(r.z, r.y + s); along = float2(0, 1); inward = float2(-1, 0);
        return;
    }
    s -= h;
    if (s < w) {
        p = float2(r.z - s, r.w); along = float2(-1, 0); inward = float2(0, -1);
        return;
    }
    s -= w;
    p = float2(r.x, r.w - s); along = float2(0, -1); inward = float2(1, 0);
}

float4 main(VsOut i) : SV_Target {
    uint slot = (uint)i.pos.y;
    float4 r = rects[slot];
    if (r.z <= r.x) discard;
    float4 info = slotInfo[slot];  // x: fresh, y: tap lod, z: inset px, w: box length along the edge px

    float2 p, along, inward;
    PerimeterFrame(r, i.pos.x / AMBI_EDGE_SAMPLES, p, along, inward);

    // Box average laid out in window coordinates: (box length along the edge) x (depth band inset .. 2 * inset).
    // The taps move with the window, and each reads a texel ~1/8 of the box, so the fixed screen grid of the
    // desktop copy barely shows as the window moves (a single coarse tap made the colors pulse while dragging).
    float halfSize = min(r.z - r.x, r.w - r.y) * 0.5 - 1;
    float texel = exp2(info.y + 2);                             // tap texel in output px (desktop copy is 1/4 res)
    float keepOut = min(max(info.z, texel), halfSize);          // taps and their footprint stay inside the window
    float2 lo = r.xy + keepOut, hi = r.zw - keepOut;
    // Fibonacci lattice instead of a regular grid: every tap has its own offset against the screen grid,
    // so the small per-tap errors cancel out even on regular patterns (stripes, table rules, text lines).
    float3 c = 0;
    [unroll] for (int k = 0; k < kTaps * kTaps; ++k) {
        float u = ((k + 0.5) / (kTaps * kTaps) - 0.5) * info.w;
        float v = info.z * (1 + frac(k * 0.6180340));
        float2 q = clamp(p + along * u + inward * v, lo, hi);  // corners: fold onto the inner rect
        c += desktop.SampleLevel(linearClamp, q / screenSize, info.y).rgb;
    }
    return float4(c / (kTaps * kTaps), info.x > 0.5 ? 1.0 : emaAlpha);
}
