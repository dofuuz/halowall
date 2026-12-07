#include "common.hlsli"

// Change detection on the content texture, at mip AMBI_PROBE_LEVEL (blocks of 64 px): survives (and is counted by
// an occlusion query) only where a block differs visibly from the one behind the last rendered glow. Small changes
// such as a blinking caret don't count; ones that add up (typing) do once they show, since the baseline only moves
// on renders.
Texture2D<float4> current : register(t0);
Texture2D<float4> baseline : register(t1);

static const float kThreshold = 2.0 / 255.0;  // in sRGB, i.e. roughly "visible"

float4 main(VsOut i) : SV_Target {
    const int3 p = int3(i.pos.xy, AMBI_PROBE_LEVEL);
    const float4 c = current.Load(p), b = baseline.Load(p);
    if (c.a <= 0 && b.a <= 0) discard;  // nothing of a window here
    const int top = TopSlotAt(EmitToScreen(i.pos.xy * (1 << AMBI_PROBE_LEVEL)));
    if (top < 0 || slotInfo[top].x <= 0) discard;  // no window, or its colors are frozen
    float3 d = abs(LinearToSrgb(c.rgb) - LinearToSrgb(b.rgb));
    if (max(d.r, max(d.g, d.b)) < kThreshold && abs(c.a - b.a) < 0.05) discard;
    return 1;
}
