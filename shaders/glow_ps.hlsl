#include "common.hlsli"

// Glow field (rendered at reduced resolution): every window lights the area around it
// with the edge color nearest to each pixel.
Texture2D<float4> atlas : register(t0);

static const float kSpreadWeights[5] = {0.1, 0.2, 0.4, 0.2, 0.1};

// Perimeter position of the edge point closest to p; matches PerimeterPoint in edge_sample_ps.
float PerimeterParam(float4 r, float2 p) {
    float w = r.z - r.x, h = r.w - r.y;
    float2 hs = float2(w, h) * 0.5;
    float2 rel = p - (r.xy + hs);
    float2 b = clamp(p, r.xy, r.zw);
    float s;
    if (abs(rel.y) - hs.y > abs(rel.x) - hs.x)
        s = rel.y < 0 ? b.x - r.x : w + h + (r.z - b.x);   // top / bottom
    else
        s = rel.x > 0 ? w + (b.y - r.y) : 2 * w + h + (r.w - b.y);  // right / left
    return s / (2 * (w + h));
}

float3 Saturate(float3 c, float s) {
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    return max(lerp(l.xxx, c, s), 0);
}

float4 main(VsOut i) : SV_Target {
    float2 p = i.uv * screenSize;
    float3 acc = 0;
    [loop] for (uint k = 0; k < AMBI_MAX_WINDOWS; ++k) {
        float4 r = rects[k];
        if (r.z <= r.x) continue;

        // Signed distance to the rounded window rect.
        float2 hs = (r.zw - r.xy) * 0.5;
        float2 q = abs(p - (r.xy + hs)) - (hs - cornerRadius);
        float d = length(max(q, 0)) + min(max(q.x, q.y), 0) - cornerRadius;
        if (d <= 0) continue;  // inside: hidden by the window itself

        float x = d / glowRadius;
        float f = (expFalloff > 0.5 ? exp(-x) : 1 / (1 + x * x)) * intensity * (1 - smoothstep(2.5, 4.0, x));
        if (f <= 0) continue;

        // A point at distance d receives light from roughly 2d of the edge: widen the color average
        // along the perimeter with distance (diffuse look instead of rays from the nearest edge point).
        float t = PerimeterParam(r, p);
        float v = (k + 0.5) / AMBI_MAX_WINDOWS;
        float spread = d / (2 * ((r.z - r.x) + (r.w - r.y)));
        float3 c = 0;
        [unroll] for (int j = -2; j <= 2; ++j)
            c += kSpreadWeights[j + 2] * atlas.SampleLevel(linearWrapU, float2(t + j * 0.5 * spread, v), 0).rgb;
        c = Saturate(c, saturation);
        acc = 1 - (1 - acc) * (1 - saturate(c * f));  // screen blend: overlaps never blow out
    }
    return float4(acc, 1);
}
