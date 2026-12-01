#include "common.hlsli"

// Upscales the glow to the back buffer, encodes sRGB and dithers to hide banding on black.
Texture2D<float4> glow : register(t0);

float4 main(VsOut i) : SV_Target {
    return float4(CompositeValue(glow, i.pos.xy), 1);
}
