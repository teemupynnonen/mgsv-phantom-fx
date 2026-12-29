#pragma once

#include "passes/ray_tracing/gi_renderer.hpp"

#include <d3d11.h>
#include <string>
#include <vector>

// Reads the game's particle draws (Prim_Poly_*): where each glow is, its colour and its size.
namespace phantom_fx::sprite_record
{
// Before the game creates its shaders.
void install() noexcept;
// Copies every particle draw recorded from now on.
void start() noexcept;
// On the immediate context, some frames after start(): stops, and describes the glows within `radius` of `point`, nearest first.
std::string finish(ID3D11DeviceContext* immediate, const float (&point)[3], float radius);

// Prototype: a point light at every red warning glow. A factor on its light, 0 for off, and the furthest any may reach;
// the rest of its look is FrameLight's (gi_common.hlsli), which reloads as it is saved.
struct GlowLight
{
    float intensity{1}, range{20};
};
// The scene's models as the game last placed them: what the glows sit on.
void setModels(const std::vector<scene_description::ModelInstance>& models, const std::vector<scene_description::CharacterInstance>& characters) noexcept;
void setGlowLights(const GlowLight& light) noexcept;
// On the immediate context, once a frame: the lights of the glows drawn a few frames ago.
std::vector<gi_renderer::LocalLight> takeGlowLights(ID3D11DeviceContext* immediate) noexcept;
// How many lights the last call gave, and how each glow's alpha went.
std::string glowLights();
}
