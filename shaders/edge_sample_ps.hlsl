#include "common.hlsli"

// Samples the window edges of a captured frame: pixel (k, slot) = color just inside window `slot` at
// perimeter position k (linear light). Alpha: share of the taps that show the window itself, not our wallpaper
// through it (a window that hasn't drawn yet, or a fully transparent area); only those are averaged.
Texture2D<float4> frame : register(t0);  // captured frame, full resolution: 8-bit sRGB or, in HDR mode, FP16 scRGB
Texture2D<float4> glow : register(t1);   // last rendered glow, i.e. what the wallpaper shows now

static const int kTaps = 256;  // per edge sample, each averaging 2x2 pixels
static const float kSeeThrough = 3.0 / 255.0;  // tap matches our wallpaper (sRGB): 8-bit steps + dither + lag

// True if a tap (2x2 average around `center`, linear as LoadLinear gives it) looks like our wallpaper there.
bool ShowsWallpaper(float3 c, float2 center) {
    float3 g = saturate(glow.SampleLevel(linearClamp, center / screenSize, 0).rgb);
    if (hdrOutput) g = pow(g, 2.2);  // composite_ps pre-compensates the HDR mode with this curve
    float3 d = abs(LinearToSrgb(c) - LinearToSrgb(g));
    return max(d.r, max(d.g, d.b)) < kSeeThrough;
}

float3 SrgbToLinear(float3 c) {
    return c <= 0.04045 ? c / 12.92 : pow(abs((c + 0.055) / 1.055), 2.4);
}

// One frame pixel in linear light, 1 = SDR white. HDR highlights are scaled down to that, keeping their hue;
// wide-gamut colors (negative components) are clipped to sRGB.
float3 LoadLinear(int2 p, int2 last) {
    float3 c = frame.Load(int3(clamp(p, 0, last), 0)).rgb;
    if (scRgbScale <= 0) return SrgbToLinear(c);
    c = clamp(c * scRgbScale, 0, 1000);
    return c / max(1, max(c.r, max(c.g, c.b)));
}

// Point on the perimeter of a w x h window, relative to its top-left corner, walked clockwise
// (t in [0, 1)), with the edge direction there and the normal pointing into the window.
void PerimeterFrame(float w, float h, float t, out float2 p, out float2 along, out float2 inward) {
    float s = t * 2 * (w + h);
    if (s < w) {
        p = float2(s, 0); along = float2(1, 0); inward = float2(0, 1);
        return;
    }
    s -= w;
    if (s < h) {
        p = float2(w, s); along = float2(0, 1); inward = float2(-1, 0);
        return;
    }
    s -= h;
    if (s < w) {
        p = float2(w - s, h); along = float2(-1, 0); inward = float2(0, -1);
        return;
    }
    s -= w;
    p = float2(0, h - s); along = float2(0, -1); inward = float2(1, 0);
}

float4 main(VsOut i) : SV_Target {
    uint slot = (uint)i.pos.y;
    float4 r = rects[slot];
    if (r.z <= r.x) discard;
    float4 info = slotInfo[slot];  // z: inset px, w: box length along the edge px

    // Everything below is in whole pixels relative to the window's top-left corner. Windows move by whole
    // pixels together with their content, so a window that only moves reads exactly the same pixels every
    // frame: its edge colors can't change (sampling on a fixed screen grid made the glow flicker during drags).
    const int2 origin = int2(r.xy);
    const int2 size = int2(r.zw - r.xy);
    float2 p, along, inward;
    PerimeterFrame(size.x, size.y, i.pos.x / AMBI_EDGE_SAMPLES, p, along, inward);

    // Box: (box length along the edge) x (depth band inset .. 2 * inset), taps on a Fibonacci lattice,
    // kept inside the inset-shrunk window so nothing outside the window is read. Near a corner the box slides
    // back along its edge to stay whole (clamping its taps instead squeezed them onto a 2 px line).
    const int keepOut = (int)ceil(min(info.z, min(size.x, size.y) * 0.5 - 1));
    const int2 lo = max(keepOut, 0), hi = max(size - 2 - keepOut, lo);
    // (A box longer than the band's edge is centered on it.)
    const float2 mid = (lo + hi) * 0.5;
    p = lerp(p, clamp(p, min(lo + info.w * 0.5, mid), max(hi - info.w * 0.5, mid)), abs(along));
    const int2 last = int2(screenSize) - 1;
    float3 c = 0;
    int n = 0;
    [loop] for (int k = 0; k < kTaps; ++k) {
        float u = ((k + 0.5) / kTaps - 0.5) * info.w;
        float v = info.z * (1 + frac(k * 0.6180340));
        int2 q = origin + clamp((int2)floor(p + along * u + inward * v), lo, hi);
        // 2x2 pixels, each linearized before averaging; clamped to the screen for windows partly off it.
        float3 t = LoadLinear(q, last) + LoadLinear(q + int2(1, 0), last) + LoadLinear(q + int2(0, 1), last) +
                   LoadLinear(q + int2(1, 1), last);
        if (ShowsWallpaper(t / 4, float2(q + 1))) continue;
        c += t;
        ++n;
    }
    return float4(n ? c / (4 * n) : 0, (float)n / kTaps);
}
