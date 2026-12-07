#include "capture.hlsli"

// Experiment (M13): the captured frame averaged into an emission-sized texture, so whole windows can be the light
// source instead of their edge samples. Texel = AMBI_EMIT_SCALE^2 px in linear light, averaged over the pixels that
// lie inside some window and don't show our wallpaper (as in edge_sample_ps); alpha: their share of the texel.
static const uint kMaxPartial = 8;  // windows that only partly cover a texel, checked per pixel

float4 main(VsOut i) : SV_Target {
    const int2 lo = int2(floor(EmitToScreen(floor(i.pos.xy))));
    const int2 screen = int2(screenSize);
    if (any(lo < 0) || any(lo >= screen)) return 0;  // margin: nothing captured there
    const int2 hi = min(lo + AMBI_EMIT_SCALE, screen);

    // Windows touching the texel; one covering it whole makes every pixel count.
    uint partial[kMaxPartial];
    uint n = 0;
    bool whole = false;
    [loop] for (uint k = 0; k < windowCount && !whole; ++k) {
        uint slot = zOrder[k >> 2][k & 3];
        float4 r = rects[slot];
        if (any(float2(hi) <= r.xy) || any(float2(lo) >= r.zw)) continue;
        if (all(float2(lo) >= r.xy) && all(float2(hi) <= r.zw)) whole = true;
        else if (n < kMaxPartial) partial[n++] = slot;
    }
    if (!whole && n == 0) return 0;

    const int2 last = screen - 1;
    float3 c = 0;
    uint valid = 0, total = 0;
    [loop] for (int y = lo.y; y < hi.y; ++y)
        [loop] for (int x = lo.x; x < hi.x; ++x) {
            ++total;
            float2 center = float2(x, y) + 0.5;
            bool inside = whole;
            for (uint j = 0; j < n && !inside; ++j) {
                float4 r = rects[partial[j]];
                inside = all(center >= r.xy) && all(center < r.zw);
            }
            if (!inside) continue;
            float3 p = LoadLinear(int2(x, y), last);
            if (ShowsWallpaper(p, center)) continue;
            c += p;
            ++valid;
        }
    return float4(valid ? c / valid : 0, (float)valid / total);
}
