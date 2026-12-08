#include "common.hlsli"

// Emission buffer (1 texel = AMBI_EMIT_SCALE output px, AMBI_EMIT_PAD texels of margin around the screen):
// every window is a light source filled with its own content; the blur passes spread the light outward.
Texture2D<float4> content : register(t0);  // smoothed content texture (content_ema_ps)

// Share of the texel [lo, hi) that rect r covers.
float Overlap(float2 lo, float2 hi, float4 r) {
    float2 overlap = max(min(hi, r.zw) - max(lo, r.xy), 0);
    return overlap.x * overlap.y / (AMBI_EMIT_SCALE * AMBI_EMIT_SCALE);
}

float4 main(VsOut i) : SV_Target {
    // This texel's footprint in output px.
    float2 lo = (floor(i.pos.xy) - AMBI_EMIT_PAD) * AMBI_EMIT_SCALE;
    float2 hi = lo + AMBI_EMIT_SCALE;
    uint cw, ch;
    content.GetDimensions(cw, ch);
    const float2 contentSize = float2(cw, ch);

    // Front to back: each window lights the part of the texel not yet taken by windows above it
    // (exact for one window edge, approximate where several cross one texel; the blur hides that).
    float3 c = 0;
    float covered = 0;
    [loop] for (uint k = 0; k < windowCount; ++k) {
        uint slot = zOrder[k >> 2][k & 3];
        float4 r = rects[slot];
        // Presence fades a window's light in and out (shown/hidden); a fading window also lets the
        // windows below it shine through.
        float coverage = Overlap(lo, hi, r) * slotInfo[slot].y;
        if (coverage <= 0) continue;

        // The window's own content as of the last upload: its inner part (without the band along the edges, see
        // InnerRect) stretched over the whole window, so this texel reads the same place relative to the window.
        // Clamped into the on-screen part (parts off the screen extend the nearest content). Entirely off: none.
        float4 cr = InnerRect(contentRects[slot]);
        float2 slo = max(cr.xy, 0), shi = min(cr.zw, screenSize);
        if (any(shi <= slo)) continue;
        // Bilinear between texel centers, kept between the centers of the first and last texels the inner part
        // touches (the texels around it hold the band or other windows). A nearest read jumped a whole texel as the
        // stretch moved against the grid, and the glow flickered while the window was dragged.
        float2 tlo = floor(slo / AMBI_EMIT_SCALE) + 0.5;
        float2 thi = ceil(shi / AMBI_EMIT_SCALE) - 0.5;
        float2 src = cr.xy + ((lo + hi) * 0.5 - r.xy) / max(r.zw - r.xy, 1) * (cr.zw - cr.xy);
        float2 t = clamp(src / AMBI_EMIT_SCALE, tlo, thi) + AMBI_EMIT_PAD;
        float3 e = content.SampleLevel(linearClamp, t / contentSize, 0).rgb;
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
