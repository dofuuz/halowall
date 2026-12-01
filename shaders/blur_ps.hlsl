#include "common.hlsli"

// One direction of a separable Gaussian blur (sigma = 2 texels) on one mip level.
Texture2D<float4> source : register(t0);

cbuffer Blur : register(b1) {
    int2 blurDir;    // (1, 0) or (0, 1)
    uint blurLevel;  // mip level read from `source`
    uint pad1;
};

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
    return float4(c / total, 1);
}
