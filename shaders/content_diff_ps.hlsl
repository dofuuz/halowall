#include "common.hlsli"

// Change detection on the content texture in blocks of 2^AMBI_PROBE_LEVEL texels (64 px): survives (and is counted
// by an occlusion query) only where a block's average differs visibly from the one behind the last rendered glow. Small changes
// such as a blinking caret don't count; ones that add up (typing) do once they show, since the baseline only moves
// on renders.
Texture2D<float4> current : register(t0);
Texture2D<float4> baseline : register(t1);

static const float kThreshold = 2.0 / 255.0;  // in sRGB, i.e. roughly "visible"

float4 main(VsOut i) : SV_Target {
    // Averaged here: GenerateMips cost up to several ms per upload on the N100.
    static const int kBlock = 1 << AMBI_PROBE_LEVEL;
    const int2 base = int2(i.pos.xy) * kBlock;
    float4 c = 0, b = 0;
    [loop] for (int y = 0; y < kBlock; ++y)
        [unroll] for (int x = 0; x < kBlock; ++x) {
            c += current.Load(int3(base + int2(x, y), 0));
            b += baseline.Load(int3(base + int2(x, y), 0));
        }
    c /= kBlock * kBlock;
    b /= kBlock * kBlock;
    if (c.a <= 0 && b.a <= 0) discard;  // nothing of a window here
    const int top = TopSlotAt(EmitToScreen(i.pos.xy * (1 << AMBI_PROBE_LEVEL)));
    if (top < 0 || slotInfo[top].x <= 0) discard;  // no window, or its colors are frozen
    float3 d = abs(LinearToSrgb(c.rgb) - LinearToSrgb(b.rgb));
    if (max(d.r, max(d.g, d.b)) < kThreshold && abs(c.a - b.a) < 0.05) discard;
    return 1;
}
