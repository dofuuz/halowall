#include "common.hlsli"

// Emission buffer (1 texel = AMBI_EMIT_SCALE output px, AMBI_EMIT_PAD texels of margin around the screen):
// every window is a light source filled with its edge colors; the blur passes spread the light outward.
// The interior is filled too, so the glow never dips at the window edge.
Texture2D<float4> atlas : register(t0);

// Perimeter position of the edge point nearest to p (inside or outside the rect);
// matches PerimeterFrame in edge_sample_ps.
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

float4 main(VsOut i) : SV_Target {
    // This texel's footprint in output px.
    float2 lo = (floor(i.pos.xy) - AMBI_EMIT_PAD) * AMBI_EMIT_SCALE;
    float2 hi = lo + AMBI_EMIT_SCALE;

    // Front to back: each window lights the part of the texel not yet taken by windows above it
    // (exact for edges, approximate where several edges cross one texel; the blur hides that).
    float3 c = 0;
    float covered = 0;
    [loop] for (uint k = 0; k < windowCount; ++k) {
        uint slot = zOrder[k >> 2][k & 3];
        float4 r = rects[slot];
        float2 olo = max(lo, r.xy), ohi = min(hi, r.zw);
        float2 overlap = max(ohi - olo, 0);
        // Presence fades a window's light in and out (shown/hidden); a fading window also lets the
        // windows below it shine through.
        float coverage = overlap.x * overlap.y / (AMBI_EMIT_SCALE * AMBI_EMIT_SCALE) * slotInfo[slot].y;
        if (coverage <= 0) continue;

        // Average the window's color over the covered part of the texel (2x2 points that move with the window
        // edge), not at the texel center: where neighbouring edges differ in color, a single point on the fixed
        // grid made the glow pulse as the window moved.
        float v = (slot + 0.5) / AMBI_MAX_WINDOWS;
        float3 e = 0;
        [unroll] for (int k = 0; k < 4; ++k) {
            float2 q = olo + overlap * float2((k & 1) ? 0.75 : 0.25, (k & 2) ? 0.75 : 0.25);
            e += atlas.SampleLevel(linearWrapU, float2(PerimeterParam(r, q), v), 0).rgb;
        }
        e *= 0.25;
        e = max(lerp(dot(e, kLuma).xxx, e, saturation), 0);
        // Tone compression of the window's color, before the blur, so its whole glow (tail included) scales.
        // Anchored at middle gray: a color of that luminance keeps it, brighter ones are dimmed and dimmer ones
        // lifted, all toward it as compression grows. Intensity comes after it, so it scales every color alike.
        const float kMidGray = 0.18;  // linear luminance (sRGB ~118)
        e *= intensity * (1 + compression * kMidGray) / (1 + compression * dot(e, kLuma));
        c += e * coverage * (1 - covered);
        covered += coverage * (1 - covered);
        if (covered > 0.999) break;
    }
    return float4(c, 1);
}
