// The rain cover's grid (rain_cover.hlsl), which the kernel, the puddles' shader and C++ share: preprocessor lines alone.
#ifndef RAIN_COVER_HLSLI
#define RAIN_COVER_HLSLI

#define RAIN_COVER_CELLS 256  // Cells across, a power of two: a cell's texel is its place in the world modulo this
#define RAIN_COVER_METRES 0.5f // A cell's side

#endif
