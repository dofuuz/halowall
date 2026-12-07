#include "common.hlsli"

// Experiment (M13): smooths the content texture per texel (ping-pong, no blend state). The topmost window at the
// texel picks the blend (slotInfo.x, as for its edge samples); alpha stores which window that was (slot + 1), and a
// texel that now belongs to another window takes the new color as is. Texels without valid pixels keep their color.
Texture2D<float4> content : register(t0);  // latest upload (content_ps)
Texture2D<float4> previous : register(t1);

float4 main(VsOut i) : SV_Target {
    const int3 p = int3(i.pos.xy, 0);
    const float4 raw = content.Load(p);
    const float4 old = previous.Load(p);
    const int top = TopSlotAt(EmitToScreen(i.pos.xy));
    if (top < 0) return float4(raw.a > 0 ? raw.rgb : old.rgb, 0);  // no window: emit_ps doesn't read it
    float blend = slotInfo[top].x;
    if (blend > 0 && old.a != top + 1) blend = 2;  // another window's color: don't fade from it
    if (blend > 1) return float4(raw.rgb, top + 1);
    return float4(lerp(old.rgb, raw.rgb, blend * raw.a), top + 1);
}
