#include "common.hlsli"

// 4x4 box filter of the captured frame into the quarter-resolution, linear-light desktop copy.
Texture2D<float4> frame : register(t0);  // B8G8R8A8_UNORM, sRGB-encoded

float3 SrgbToLinear(float3 c) {
    return c <= 0.04045 ? c / 12.92 : pow(abs((c + 0.055) / 1.055), 2.4);
}

float4 main(VsOut i) : SV_Target {
    float2 size;
    frame.GetDimensions(size.x, size.y);
    const float2 texel = 1.0 / size;
    // Four bilinear taps, each averaging a 2x2 block, together cover the 4x4 source block.
    float3 c = 0;
    [unroll] for (int y = -1; y <= 1; y += 2)
        [unroll] for (int x = -1; x <= 1; x += 2)
            c += SrgbToLinear(frame.SampleLevel(linearClamp, i.uv + float2(x, y) * texel, 0).rgb);
    return float4(c * 0.25, 1);
}
