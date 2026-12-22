#pragma once

#include "game_shaders.hpp"
#include "phantom_fx_settings.hpp"
#include "ui_redirect.hpp"

#include <d3d11.h>
#include <span>
#include <utility>

// Ray-traced reflections on Direct3D 11 (docs/DEVELOPMENT.md, "Ray-traced reflections and direct lighting"). While
// the global illumination runs, the ray-traced scene's kick traces the reflections too (reflection_rays.hpp), in
// Ray-traced quality one hit or in Path-traced quality the paths through what they reflect, and the game's own make
// way for them:
//
// - the resolve adds the reflections to the game's specular light (addReflections), and the rain's resolve
//   leaves its sky's reflection out (indirect_light_pass.cpp);
// - the sun pass leaves the sky's reflection out, and indoors the sky's specular pass is skipped (sun_light_pass.cpp);
// - the game's blend of its screen-space reflections takes the rays' hits in their place, but where a surface was
//   drawn in front of the G-buffer's: water, which the rays do not see, keeps them, and glass has its own (forward_surfaces.hpp) (draw).
namespace phantom_fx::reflections
{
void attach(ID3D11Device* device) noexcept;
// Releases everything; only when no Direct3D work can run (device teardown, unload).
void detach() noexcept;
// Applies from the frame recorded after the next present.
void configure(const Configuration& configuration) noexcept;
void present() noexcept;
// For the budget: waiting for what it needs, or unavailable.
Health health();
// The reflections take the place of the game's: the last kick traced them, and the sun pass can leave its sky reflection
// out. On any thread.
bool isReflecting() noexcept;
// The reflections of glass, mirrors and rivers are traced too: only while DLSS Ray Reconstruction denoises them.
bool isTracingSurfaces() noexcept;
// The menu's strength of the reflections.
float reflectionStrength() noexcept;

// ---- Recording, on the game's render and worker threads ----
// The resolve (indirect_light_pass.cpp): the game's `specular` light with the traced reflections added, at
// `size`; null keeps the game's.
ID3D11ShaderResourceView* addReflections(ID3D11DeviceContext* context, ID3D11ShaderResourceView* specular, std::pair<UINT, UINT> size);
// Before a draw, whoever draws it: the scene's depth the screen-space reflections' mask reads.
void note(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;
// The game's blend of its reflections over the scene, drawn here while reflections run; returns true when the
// game's draw must be skipped.
bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;
}
