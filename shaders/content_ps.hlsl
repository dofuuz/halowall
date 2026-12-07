#include "capture.hlsli"

// The captured frame averaged into an emission-sized texture: whole windows are the light source. Texel =
// AMBI_EMIT_SCALE^2 px in linear light, averaged over the pixels that lie inside some window and don't show our
// wallpaper (see-through windows); alpha: their share of the texel.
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

    float3 c = 0;
    uint valid = 0, total = 0;
    if (whole && all(hi - lo == AMBI_EMIT_SCALE)) {
        // Inside a window: one bilinear tap per 2x2 px. It averages them in sRGB, not linear light; measured on a
        // desktop screenshot with text the glow source changes by < 0.2% (per texel 1/255 at the 99th percentile).
        [unroll] for (int y = 0; y < AMBI_EMIT_SCALE; y += 2)
            [unroll] for (int x = 0; x < AMBI_EMIT_SCALE; x += 2) {
                float2 center = float2(lo + int2(x, y)) + 1;
                float3 raw = frame.SampleLevel(linearClamp, center / screenSize, 0).rgb;
                float3 p = ToLinear(raw);
                total += 4;
                if (ShowsWallpaper(raw, p, center)) continue;
                c += p;
                valid += 4;
            }
        c *= 4;
    } else {
        // Window borders and the screen's last row / column: per pixel.
        const int2 last = screen - 1;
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
                float3 raw = frame.Load(int3(clamp(int2(x, y), 0, last), 0)).rgb;
                float3 p = ToLinear(raw);
                if (ShowsWallpaper(raw, p, center)) continue;
                c += p;
                ++valid;
            }
    }
    return float4(valid ? c / valid : 0, (float)valid / total);
}
