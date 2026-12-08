#include "common.hlsli"

// Next emission level (sizes halve exactly): the level above filtered [1 3 3 1] / 8 per axis, 4 bilinear taps.
// Wider than a 2x2 average, so fine patterns such as text lines don't alias into the coarse levels, where they made
// the glow rise and fall with the window's position.
Texture2D<float4> source : register(t0);  // one level of the emission

float4 main(VsOut i) : SV_Target {
    uint w, h;
    source.GetDimensions(w, h);
    const float2 texel = 1.0 / float2(w, h);
    const float2 center = i.pos.xy * 2 * texel;  // between the 2x2 source texels
    // A tap 0.75 texels out weighs the two texels it falls between 1:3 (outer:inner).
    float3 c = source.SampleLevel(linearClamp, center + float2(-0.75, -0.75) * texel, 0).rgb +
               source.SampleLevel(linearClamp, center + float2(0.75, -0.75) * texel, 0).rgb +
               source.SampleLevel(linearClamp, center + float2(-0.75, 0.75) * texel, 0).rgb +
               source.SampleLevel(linearClamp, center + float2(0.75, 0.75) * texel, 0).rgb;
    return float4(c * 0.25, 1);
}
