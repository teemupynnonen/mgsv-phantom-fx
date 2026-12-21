#pragma once

#include "common.hpp"

// A CPU model of NVIDIA NRD 4.18's SIGMA_SHADOW as feat/nrd-sigma-shadow drives it (shadow_denoiser.cpp): its
// passes as Shaders/SIGMA_*.cs.hlsl run them, with SigmaSettings' defaults (5 stabilized frames, plane distance
// 0.02) and the inputs gi_shadow.hlsl writes. Written from NRD's shaders for comparison only; not NVIDIA's code.
// Simplified: the Copy pass is the last frame's buffers read directly, a view depth's low 3 bits are not
// shared with the history length, and the first blur pass's penumbra output at skipped pixels holds its input.
namespace denoiser_compare
{
class SigmaModel
{
public:
    // The denoised shadow (SIGMA_BackEnd_UnpackShadow of OUT_SHADOW_TRANSLUCENCY), 1 where the sun reaches.
    Plane<float> denoise(const Frame& frame);

    // The penumbra TraceSunShadows writes to IN_PENUMBRA.
    static float packPenumbra(const Frame& frame, int x, int y);

private:
    std::uint32_t frameIndex{};
    Plane<float> output;        // OUT_SHADOW_TRANSLUCENCY, packed (square root): the next frame's history
    Plane<float> historyViewZ;  // The permanent history length's view depth
    Plane<float> historyLength;
};
}
