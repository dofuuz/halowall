#include "common.hlsli"

// Edge atlas update: blends the latest edge samples into the smoothed atlas (blend state: src alpha).
Texture2D<float4> samples : register(t0);

float4 main(VsOut i) : SV_Target {
    uint slot = (uint)i.pos.y;
    if (rects[slot].z <= rects[slot].x) discard;
    return float4(samples.Load(int3(i.pos.xy, 0)).rgb, slotInfo[slot].x);  // x: blend (1 = take as is)
}
