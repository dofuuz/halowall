#include "common.hlsli"

// 4x4 box filter of the captured frame into the quarter-resolution, linear-light desktop copy.
Texture2D<float4> frame : register(t0);  // B8G8R8A8_UNORM, sRGB-encoded

float3 SrgbToLinear(float3 c) {
    return c <= 0.04045 ? c / 12.92 : pow(abs((c + 0.055) / 1.055), 2.4);
}

float4 main(VsOut i) : SV_Target {
    uint w, h;
    frame.GetDimensions(w, h);
    const int2 last = int2(w, h) - 1;
    const int2 base = int2(i.pos.xy) * 4;
    // Every pixel is linearized before averaging. (Bilinear taps would average sRGB values first; that
    // nonlinearity made the copy, and so the glow, change with how content edges fall on the fixed 4 px grid,
    // e.g. pulse as a window with text or stripes moved by single pixels.)
    float3 c = 0;
    [unroll] for (int y = 0; y < 4; ++y)
        [unroll] for (int x = 0; x < 4; ++x)
            c += SrgbToLinear(frame.Load(int3(min(base + int2(x, y), last), 0)).rgb);
    return float4(c / 16, 1);
}
