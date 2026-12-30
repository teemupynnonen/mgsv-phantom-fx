#pragma once

#include "ui_redirect.hpp"

#include <d3d11.h>

namespace phantom_fx::game_shaders
{
class DrawnShader;
}

// What the puddles mirror without traced reflections (docs/RAIN.md): the game's blend of its screen-space reflections drawn by a
// shader that searches the screen for the puddles itself (shaders/puddle_reflections.ps.hlsl).
namespace phantom_fx::rain::puddle_reflections
{
void attach(ID3D11Device* device) noexcept;
void detach() noexcept;

// ---- On the game's recording threads ----
// Before a draw, whoever draws it: the depth and normals the reflections' mask reads.
void note(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;
// A draw owner: the game's blend; false for any other, or to leave it to the game.
bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;
}
