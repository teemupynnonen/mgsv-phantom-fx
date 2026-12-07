#pragma once

#include "effects.hpp"
#include "phantom_fx_settings.hpp"
#include "ui_redirect.hpp"

#include <d3d11.h>
#include <cstddef>
#include <filesystem>

namespace phantom_fx::game_shaders
{
class DrawnShader;
}

// Relief on buildings: the game's plain model G-buffer draws (fox3ddf_blin_ps) whose normal map has heights, drawn with the
// game's shader rebuilt, plus parallax occlusion mapping through those heights (shaders/blin.ps.hlsl); and with its own toggle,
// the ground decals (NewTerrain_Decal_ps, shaders/decal.ps.hlsl) likewise. The heights are a file a
// normal map, named by its path hash, beside the add-on in PhantomFX/assets/height-maps/decals (height_map.hpp); a draw whose normal map has none is
// drawn by the game.
namespace phantom_fx::model_parallax
{
// Where the height files are: the add-on's folder.
void initialize(const std::filesystem::path& addonDirectory) noexcept;
void attach(ID3D11Device* device) noexcept;
void configure(const Configuration& configuration) noexcept;
// On the render thread: names the normal maps the draws met since the last present.
void present() noexcept;
// Releases everything; only when no Direct3D work can run (device teardown, unload).
void detach() noexcept;
Health health();

// ---- On the game's threads ----
// As the game creates a pixel shader, from its own code: the one the feature draws in place of.
void pixelShaderCreated(const void* code, std::size_t size, IUnknown* shader) noexcept;
// A model draw, drawn with the relief in the game's place; false to leave it to the game.
bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;
}
