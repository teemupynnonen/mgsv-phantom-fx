#pragma once

#include "common.hpp"

// A CPU model of the sun shadow denoiser master shipped: AMD's FidelityFX Shadow Denoiser (MIT) with the add-on's
// changes, from git master's src/features/ray_traced_shadows/shaders/gi_shadow.hlsl, gi_shadow_filter.hlsl and
// third_party/ffx_denoiser_shadows: the 8x4 ray masks, the temporal pass on 8x8 tiles (the 17x17 neighbourhood on
// the pixel's own surface, the 2x2 history taps), three a-trous passes 1, 2 and 4 pixels apart and the contrast.
// Its history starts over only when the renderer is made: camera cuts kept it, as in the game.
namespace denoiser_compare
{
class FfxModel
{
public:
    // The denoised shadow, 1 where the sun reaches.
    Plane<float> denoise(const Frame& frame);

private:
    bool fresh{true};
    Plane<Vec2> history;       // After the first filter: mean and variance
    Plane<Vec3> lastMoments;   // Mean, squares, samples
    Plane<float> lastViewZ;
};
}
