#pragma once

#include "features/ray_traced_lights/local_lights.hpp"
#include "phantom_fx_settings.hpp"

#include <d3d11.h>
#include <span>

// Direct lighting on Direct3D 11 (docs/DEVELOPMENT.md, "Ray-traced reflections and direct lighting"): while the global illumination runs,
// the ray-traced scene's kick traces the sun and the point and spot lights too (lamp_rays.hpp), and the game's
// own make way for them:
//
// - the sun pass is lit by the rays' shadow alone (sun_light_pass.cpp);
// - the lamps' light is added once at the draw point, in place of each traced light drawn again
//   (addLampLight, local_lights.cpp).
namespace phantom_fx::direct_lighting
{
void attach(ID3D11Device* device) noexcept;
// Releases everything; only when no Direct3D work can run (device teardown, unload).
void detach() noexcept;
// Applies from the frame recorded after the next present.
void configure(const Configuration& configuration) noexcept;
// For the budget: waiting for the ray-traced scene, or unavailable.
Health health();

// ---- The immediate context ----
// At the kick (ray_tracing.cpp): the masked spots' masks (TracedLight::mask) into the atlas the lamps' rays
// sample, each mask once, a tile each, given to their lights (light_choice::LocalLight::maskTile). Past
// GI_LAMP_MASK_TILES masks, a spot is lit unmasked (logged). Null without masks.
ID3D11Texture2D* packMasks(ID3D11DeviceContext* immediate, std::span<local_lights::TracedLight> lights) noexcept;
// At the draw point (local_lights.cpp): the lamps' light the last kick traced (ray_tracing::lampLight) added
// to the light targets, the diffuse's and the specular's; false while direct lighting does not light them.
bool addLampLight(ID3D11DeviceContext* immediate, ID3D11RenderTargetView* diffuse, ID3D11RenderTargetView* specular) noexcept;
}
