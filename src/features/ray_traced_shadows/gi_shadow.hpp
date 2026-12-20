#pragma once

#include "features/ray_traced_shadows/shadow_denoiser.hpp"
#include "passes/ray_tracing/gi_d3d12.hpp"
#include "passes/ray_tracing/shaders/gi_shared.h"

#include <d3d12.h>
#include <array>
#include <cstdint>
#include <memory>

// The sun's ray-traced shadows on the global illumination's Direct3D 12 device (docs/DEVELOPMENT.md,
// "Ray-traced shadows"): a shadow ray a pixel through the scene, then either NVIDIA's NRD SIGMA shadow
// denoiser (shadow_denoiser.hpp) or the old AMD FidelityFX Shadow Denoiser, with their memory at one render
// size (gi_shadow.hlsl, gi_shadow_ffx.hlsl, gi_shadow_filter.hlsl). For DLSS Ray Reconstruction, which
// denoises itself, the rays alone.
namespace phantom_fx::gi_shadow
{
class Shadows
{
public:
    // Makes the memory for a render size. Throws on Direct3D 12 or NRD errors.
    Shadows(ID3D12Device* device, UINT width, UINT height);

    UINT width() const { return renderWidth; }
    UINT height() const { return renderHeight; }

    // Marks a fresh start for the selected denoiser; changing `ffx` starts both over.
    void fill(gi::GIFrameConstants& constants, bool ffx);
    // Its views in the frame's tables; `output` is the shared shadow, in the unordered access
    // state while the passes run.
    void describe(gi_d3d12::Descriptors& descriptors, std::uint32_t parity, ID3D12Resource* output, bool ffx) const;
    // The rays, then the chosen denoiser's passes and its shadow into the output; the rays alone `forReconstruction`.
    // Needs the frame's scene built.
    void record(gi_d3d12::Recorder& recorder, std::uint32_t parity, const shadow_denoiser::Camera& camera, std::uint32_t frameSlot,
        const std::array<float, 3>& sunDirection, bool forReconstruction, bool ffx);
    // The rays alone, for Ray Reconstruction, without their timing or the barrier after them, to run alongside the
    // light's rays (gi_light::Light::record).
    void dispatchRaysForReconstruction(gi_d3d12::Recorder& recorder, bool ffx);

private:
    UINT renderWidth, renderHeight;
    bool ffxFresh{true}, sigmaFresh{true}, lastFfx{};

    // NVIDIA NRD SIGMA
    std::unique_ptr<shadow_denoiser::Denoiser> denoiser;
    gi_d3d12::ComPtr<ID3D12Resource> penumbra, viewZ[2], motion, normalRoughness, denoised;

    // AMD FidelityFX
    gi_d3d12::ComPtr<ID3D12Resource> masks, metadata, reprojection, history, moments[2], depths[2];
};
}
