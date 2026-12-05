#include "common.hlsli"

// Edge atlas update: blends the latest edge samples into the smoothed atlas (blend state: src alpha).
// Only the taps that show the window count (sample alpha): a see-through sample keeps the color it had.
Texture2D<float4> samples : register(t0);

float4 main(VsOut i) : SV_Target {
    uint slot = (uint)i.pos.y;
    if (rects[slot].z <= rects[slot].x) discard;
    float4 s = samples.Load(int3(i.pos.xy, 0));
    float blend = slotInfo[slot].x;
    // Fresh window: take the samples as they are; see-through ones are black (the row may hold the last window's).
    if (blend > 1) return float4(s.rgb, 1);
    return float4(s.rgb, blend * s.a);
}
