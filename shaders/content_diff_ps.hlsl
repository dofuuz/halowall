#include "common.hlsli"

// Experiment (M13), change detection: like diff_ps, on the content texture. Survives (and is counted by an
// occlusion query) only where a texel differs visibly from the one used for the last rendered glow.
Texture2D<float4> current : register(t0);
Texture2D<float4> baseline : register(t1);

static const float kThreshold = 2.0 / 255.0;  // in sRGB, i.e. roughly "visible"

float4 main(VsOut i) : SV_Target {
    const int3 p = int3(i.pos.xy, 0);
    const float4 c = current.Load(p), b = baseline.Load(p);
    if (c.a <= 0 && b.a <= 0) discard;  // nothing of a window here
    const int top = TopSlotAt(EmitToScreen(i.pos.xy));
    if (top < 0 || slotInfo[top].x <= 0) discard;  // no window, or its colors are frozen
    float3 d = abs(LinearToSrgb(c.rgb) - LinearToSrgb(b.rgb));
    if (max(d.r, max(d.g, d.b)) < kThreshold && abs(c.a - b.a) < 0.05) discard;
    return 1;
}
