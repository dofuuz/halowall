#include "capture.hlsli"

// The captured frame averaged into an emission-sized texture: whole windows are the light source. Texel =
// AMBI_EMIT_SCALE^2 px in linear light, averaged over the pixels that lie inside some window (but not in the band
// along its edges: title bars, scroll bars) and don't show our wallpaper (see-through windows); alpha: their share
// of the texel.
static const uint kMaxPartial = 8;  // windows that only partly cover a texel, checked per pixel

float4 main(VsOut i) : SV_Target {
    const int2 lo = int2(floor(EmitToScreen(floor(i.pos.xy))));
    const int2 screen = int2(screenSize);
    if (any(lo < 0) || any(lo >= screen)) return 0;  // margin: nothing captured there
    const int2 hi = min(lo + AMBI_EMIT_SCALE, screen);

    // Windows touching the texel, topmost first, down to one that covers it whole (the rest is hidden). A pixel counts
    // if the topmost window holding it holds it in its inner rect (outside the band along its edges, see InnerRect).
    uint partial[kMaxPartial];
    uint n = 0;
    bool covered = false;  // the last window in `partial` covers the texel
    [loop] for (uint k = 0; k < windowCount && !covered; ++k) {
        uint slot = zOrder[k >> 2][k & 3];
        float4 r = rects[slot];
        if (any(float2(hi) <= r.xy) || any(float2(lo) >= r.zw)) continue;
        covered = all(float2(lo) >= r.xy) && all(float2(hi) <= r.zw);
        if (n < kMaxPartial) partial[n++] = slot;
        else covered = false;  // too many: the pixels under none of the listed ones don't count
    }
    if (n == 0) return 0;
    // Every pixel counts: the covering window's inner rect holds the texel, and nothing above it has a band here
    // (without bands, windows above only add pixels that count anyway).
    bool whole = false;
    if (covered) {
        float4 ir = InnerRect(rects[partial[n - 1]]);
        whole = all(float2(lo) >= ir.xy) && all(float2(hi) <= ir.zw) && (n == 1 || inset <= 0);
    }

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
                bool inside = false;
                for (uint j = 0; j < n; ++j) {
                    float4 r = rects[partial[j]];
                    if (any(center < r.xy) || any(center >= r.zw)) continue;
                    float4 ir = InnerRect(r);
                    inside = all(center >= ir.xy) && all(center < ir.zw);
                    break;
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
