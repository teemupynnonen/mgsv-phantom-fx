#pragma once

#include "passes/ray_tracing/gi_d3d12.hpp"

#include <d3d12.h>
#include <cstdint>

// Ray-traced reflections on the ray-traced scene's Direct3D 12 device (docs/DEVELOPMENT.md, "Ray-traced
// reflections"): the reflections' rays (reflections.hlsl).
namespace phantom_fx::reflection_rays
{
// The shared textures the passes read and write, as gi_renderer.cpp opened them; null for a pass not traced.
struct Textures
{
    ID3D12Resource* guideNormals{};
    ID3D12Resource* guideSpecular{};
    ID3D12Resource* reflection{};
    ID3D12Resource* reflectionDistance{};
    ID3D12Resource* reflectionMap{};
    ID3D12Resource* surfaceDepth{}; // Glass and mirrors (forward_surfaces.hpp); null while not traced
    ID3D12Resource* surfaceNormal{};
    ID3D12Resource* surfaceReflection{};
    ID3D12Resource* forwardShadow{}; // The sun's visibility at the surface, for the composite (u97)
};

// Their views in the frame's tables.
void describe(gi_d3d12::Descriptors& descriptors, const Textures& textures);
// The reflections, which read the light's cache: after its passes.
void recordReflections(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
// Without Ray Reconstruction (radiance_denoiser.hpp): the NRD denoiser's inputs, after the trace and its guides; and
// its denoised output, back into the game's reflections and reflection map after it ran.
void recordReflectionDenoisePrepare(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
void recordReflectionDenoiseApply(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
// The forward surfaces' reflections' guides and input, after TraceSurfaceReflections; and its denoised output, back into
// g_SurfaceReflection after the denoiser ran.
void recordSurfaceReflectionDenoisePrepare(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
void recordSurfaceReflectionDenoiseApply(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
// Those of glass and mirrors: in the frame's tables, after the game drew them.
void recordSurfaceReflections(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
}
