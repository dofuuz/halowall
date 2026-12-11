#include "common.hlsli"

// One direction of a separable Gaussian blur (sigma = 2 texels) on one mip level. The vertical pass scales the level
// by its weight; at the finest weighted level it also adds the coarser ones (already scaled), B-spline upsampled, so
// glow_ps upsamples one level only.
Texture2D<float4> source : register(t0);   // blurDir, blurLevel, finestLevel: cbuffer Blur
Texture2D<float4> coarser : register(t1);  // blurred levels from finestLevel + 1 on (vertical pass at finestLevel)

float4 main(VsOut i) : SV_Target {
    uint w, h, levels;
    source.GetDimensions(blurLevel, w, h, levels);
    int2 p = int2(i.pos.xy);
    int2 last = int2(w, h) - 1;
    float3 c = 0;
    float total = 0;
    [unroll] for (int k = -6; k <= 6; ++k) {
        float weight = exp(-k * k / 8.0);
        c += weight * source.Load(int3(clamp(p + k * blurDir, 0, last), blurLevel)).rgb;
        total += weight;
    }
    c /= total;
    if (blurDir.y == 0) return float4(c, 1);
    c *= levelWeights[blurLevel >> 2][blurLevel & 3];
    if (blurLevel == finestLevel) {  // sizes halve exactly, so uv is the same for every level
        [loop] for (uint k = blurLevel + 1; k < AMBI_BLUR_LEVELS; ++k) {
            if (levelWeights[k >> 2][k & 3] > 0) c += SampleBSpline(coarser, i.uv, k - blurLevel - 1);
        }
    }
    return float4(c, 1);
}
