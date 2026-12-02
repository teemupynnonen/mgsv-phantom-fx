#pragma once

#include "effects.hpp"
#include "phantom_fx_settings.hpp"
#include "ui_redirect.hpp"

#include <d3d11.h>
#include <wrl/client.h>
#include <cstddef>
#include <filesystem>

namespace phantom_fx::game_shaders
{
class DrawnShader;
}

// Relief on the ground: the terrain's G-buffer draws (NewTerrain_PackedMaterial_ps and its near variant) drawn with the game's
// shader rebuilt, plus parallax occlusion mapping through each material's heights (shaders/terrain_material.hlsli). The heights
// are an atlas a map, beside the add-on in PhantomFX/Terrain (height_atlas.hpp); a map without one is drawn by the game.
namespace phantom_fx::terrain_parallax
{
// Where the atlases are: the add-on's folder.
void initialize(const std::filesystem::path& addonDirectory) noexcept;
void attach(ID3D11Device* device) noexcept;
void configure(const Configuration& configuration) noexcept;
void present() noexcept;
// Releases everything; only when no Direct3D work can run (device teardown, unload).
void detach() noexcept;
Health health();

// ---- On the game's threads ----
// As the game creates a pixel shader, from its own code: the two the feature draws in place of.
void pixelShaderCreated(const void* code, std::size_t size, IUnknown* shader) noexcept;
// A terrain draw, drawn with the relief in the game's place; false to leave it to the game.
bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;
// What the relief drew this frame, for a pass at a depth of this size (shaders/terrain_material.hlsli): x how much of the sun its
// stones take (the sun pass), y the depth the terrain drew it at, z how much nearer the eye the relief stands than that depth, in
// metres of view depth (GTVBAO). Null when the main view drew no relief since the last present.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> surface(UINT width, UINT height) noexcept;
}
