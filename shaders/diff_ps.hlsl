#include "common.hlsli"

// Change detection: survives (and is counted by an occlusion query) only where an edge sample
// differs visibly from the one used for the last rendered glow.
Texture2D<float4> current : register(t0);
Texture2D<float4> baseline : register(t1);

static const float kThreshold = 2.0 / 255.0;  // in sRGB, i.e. roughly "visible"

float4 main(VsOut i) : SV_Target {
    uint slot = (uint)i.pos.y;
    if (rects[slot].z <= rects[slot].x) discard;
    if (slotInfo[slot].x <= 0) discard;  // colors frozen (ghost, Window Peek, Snap Layouts): changes don't matter
    int3 p = int3(i.pos.xy, 0);
    float3 d = abs(LinearToSrgb(current.Load(p).rgb) - LinearToSrgb(baseline.Load(p).rgb));
    if (max(d.r, max(d.g, d.b)) < kThreshold) discard;
    return 1;
}
