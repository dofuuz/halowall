#include "common.hlsli"

// Glow field (reduced resolution): weighted sum of the blurred emission levels, then tone compression.
Texture2D<float4> blurred : register(t0);  // AMBI_BLUR_LEVELS mips

// Cubic B-spline filtering from 4 bilinear taps, so magnified coarse levels show no bilinear kinks.
float3 SampleBSpline(float2 uv, uint level) {
    uint w, h, levels;
    blurred.GetDimensions(level, w, h, levels);
    float2 size = float2(w, h);
    float2 st = uv * size - 0.5;
    float2 i = floor(st);
    float2 f = st - i;
    float2 f2 = f * f, f3 = f2 * f;
    float2 w0 = (1 - 3 * f + 3 * f2 - f3) / 6;
    float2 w1 = (4 - 6 * f2 + 3 * f3) / 6;
    float2 w2 = (1 + 3 * f + 3 * f2 - 3 * f3) / 6;
    float2 w3 = f3 / 6;
    float2 g0 = w0 + w1, g1 = w2 + w3;
    float2 uv0 = (i - 0.5 + w1 / g0) / size;  // between texels i-1 and i
    float2 uv1 = (i + 1.5 + w3 / g1) / size;  // between texels i+1 and i+2
    return g0.y * (g0.x * blurred.SampleLevel(linearClamp, uv0, level).rgb +
                   g1.x * blurred.SampleLevel(linearClamp, float2(uv1.x, uv0.y), level).rgb) +
           g1.y * (g0.x * blurred.SampleLevel(linearClamp, float2(uv0.x, uv1.y), level).rgb +
                   g1.x * blurred.SampleLevel(linearClamp, uv1, level).rgb);
}

float4 main(VsOut i) : SV_Target {
    uint w, h, levels;
    blurred.GetDimensions(0, w, h, levels);
    float2 uv = (i.uv * screenSize / AMBI_EMIT_SCALE + AMBI_EMIT_PAD) / float2(w, h);

    float3 c = 0;
    [unroll] for (uint k = 0; k < AMBI_BLUR_LEVELS; ++k) {
        float weight = levelWeights[k >> 2][k & 3];
        if (weight > 0) c += weight * SampleBSpline(uv, k);
    }
    c *= intensity;
    c /= 1 + compression * dot(c, kLuma);  // keeps hue; bright windows and overlaps stop blowing out
    return float4(c, 1);
}
