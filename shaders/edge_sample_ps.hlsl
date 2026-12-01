#include "common.hlsli"

// Samples the window edges of a captured frame: pixel (k, slot) = color just inside window `slot` at
// perimeter position k (linear light).
Texture2D<float4> frame : register(t0);  // captured frame, full resolution, B8G8R8A8_UNORM (sRGB-encoded)
Texture2D<float4> glow : register(t1);   // our last rendered glow (1/4 res, linear): what the desktop shows

static const int kTaps = 256;  // per edge sample, each averaging 2x2 pixels

float3 SrgbToLinear(float3 c) {
    return c <= 0.04045 ? c / 12.92 : pow(abs((c + 0.055) / 1.055), 2.4);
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
    // kept inside the inset-shrunk window so corners fold inward and nothing outside the window is read.
    const int keepOut = (int)ceil(min(info.z, min(size.x, size.y) * 0.5 - 1));
    const int2 lo = max(keepOut, 0), hi = max(size - 2 - keepOut, lo);
    const int2 last = int2(screenSize) - 1;
    float3 c = 0;
    float judged = 0, ours = 0;  // see-through test: pixels that are exactly what we output there
    [loop] for (int k = 0; k < kTaps; ++k) {
        float u = ((k + 0.5) / kTaps - 0.5) * info.w;
        float v = info.z * (1 + frac(k * 0.6180340));
        int2 q = origin + clamp((int2)floor(p + along * u + inward * v), lo, hi);
        // 2x2 pixels, each linearized before averaging; clamped to the screen for windows partly off it.
        c += SrgbToLinear(frame.Load(int3(clamp(q, 0, last), 0)).rgb);
        c += SrgbToLinear(frame.Load(int3(clamp(q + int2(1, 0), 0, last), 0)).rgb);
        c += SrgbToLinear(frame.Load(int3(clamp(q + int2(0, 1), 0, last), 0)).rgb);
        c += SrgbToLinear(frame.Load(int3(clamp(q + int2(1, 1), 0, last), 0)).rgb);

        // Our output is dithered with a fixed per-pixel pattern, so the exact bytes we put on screen are known.
        // A see-through window shows them unchanged; real content, even a flat color, almost never matches
        // pixel after pixel. (Comparing colors alone fails: the glow under a flat window has its color.)
        int2 pq = clamp(q, 0, last);
        float3 captured = frame.Load(int3(pq, 0)).rgb * 255;
        float3 expected = round(saturate(CompositeValue(glow, pq + 0.5)) * 255);
        if (max(max(captured.r, captured.g), max(captured.b, max(expected.r, max(expected.g, expected.b)))) > 6) {
            judged += 1;  // near black, everything matches: not judged
            float3 d = abs(captured - expected);
            ours += max(d.r, max(d.g, d.b)) <= 1.5 ? 1 : 0;
        }
    }
    // alpha: share of judged pixels that are not ours: 0 = the window shows our glow (see-through, e.g. Window
    // Peek), ~1 = its own content, -1 = too dark to tell.
    float seeThrough = judged < kTaps / 8 ? -1 : 1 - ours / judged;
    return float4(c / (4 * kTaps), seeThrough);
}
