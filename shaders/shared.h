// Constants shared by C++ and HLSL.
#ifndef AMBI_SHARED_H
#define AMBI_SHARED_H

#define AMBI_MAX_WINDOWS 32    // glow sources tracked at once

// Bloom: windows emit light into a low-res buffer that is blurred at several scales.
#define AMBI_EMIT_SCALE 8      // output px per emission texel
#define AMBI_EMIT_PAD 32       // emission texels beyond each screen edge (off-screen parts of windows still emit)
#define AMBI_BLUR_LEVELS 7     // blurred mip levels summed into the glow
#define AMBI_MAX_LEVELS 8      // cbuffer room for level weights (multiple of 4)

// Change detection compares the content texture at this mip: 2^3 emission texels = 64 output px per side.
#define AMBI_PROBE_LEVEL 3

#endif
