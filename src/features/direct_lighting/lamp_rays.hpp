#pragma once

#include "passes/ray_tracing/gi_d3d12.hpp"

#include <d3d12.h>
#include <cstdint>

// Direct lighting on the ray-traced scene's Direct3D 12 device (docs/DEVELOPMENT.md, "Ray-traced reflections and
// direct lighting"): the point and spot lights' light (direct_light.hlsl).
namespace phantom_fx::lamp_rays
{
// The shared textures the passes read and write, as gi_renderer.cpp opened them; null for a pass not traced.
struct Textures
{
    ID3D12Resource* guideNormals{};
    ID3D12Resource* lampMasks{}; // Null without masked spots
    ID3D12Resource* guideMaterial{};
    ID3D12Resource* guideLobe{};
    ID3D12Resource* specularTable{};
    ID3D12Resource* lampDiffuse{};
    ID3D12Resource* lampSpecular{};
};

// Their views in the frame's tables.
void describe(gi_d3d12::Descriptors& descriptors, const Textures& textures);
// The lamps' light at the render size. Needs the frame's scene built.
void recordLamps(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
// The same without its timing or the barrier after it, to run alongside the light's rays (gi_light::Light::record).
void dispatchLamps(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
// Without Ray Reconstruction (radiance_denoiser.hpp): the denoised light back into the lamps' light, after the
// denoiser ran.
void recordLampDenoiseApply(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
}
