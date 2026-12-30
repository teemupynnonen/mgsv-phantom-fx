#pragma once

#include "effects.hpp"
#include "ui_redirect.hpp"

#include <d3d11.h>
#include <cstdint>

namespace phantom_fx
{
struct Configuration;
}
namespace phantom_fx::game_shaders
{
class DrawnShader;
}

// Rain streaks and droplets (docs/RAIN.md): world-space streaks around the camera, drawn after the
// scene's grading and before the HUD while the game's weather is rainy. Its puddles are in puddles.hpp.
namespace phantom_fx::rain
{
void attach(ID3D11Device* device) noexcept;
void configure(const Configuration& configuration) noexcept;
void present() noexcept;
// Releases everything; only when no Direct3D work can run (device teardown, unload).
void detach() noexcept;
Health health();

// On the game's recording threads: notes the main G-buffer's depth for occlusion.
void targetsBound(UINT count, ID3D11RenderTargetView* const* targets, ID3D11DepthStencilView* depth) noexcept;
// The game's Map and Unmap of any buffer, the unmap before the upscaler's, which adds its jitter: keeps the main camera.
void bufferMapped(ID3D11Resource* buffer, const void* data) noexcept;
void bufferUnmapped(ID3D11Resource* buffer) noexcept;
// Before a draw, whoever draws it: the passes the puddles read from or go before (puddles.hpp).
void note(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;
// Whether this draw should be followed by the rain overlay (the grading when the upscaler replaces
// FXAA, the game's FXAA when it does not). True means onDraw must draw the pass itself and call afterDraw.
bool afterDrawWanted(game_shaders::DrawnShader& shader) noexcept;
// Draws the overlay after the game's draw on the recording context.
void afterDraw(ID3D11DeviceContext* context, game_shaders::DrawnShader& shader) noexcept;
// What `from` recorded now belongs to `into`: FinishCommandList, or a command list executed in a deferred context.
void recorded(std::uint64_t into, std::uint64_t from) noexcept;
void forget(std::uint64_t contextOrList) noexcept;
// Before the immediate context runs `list`, between the sea's and the ray tracing's: draws the puddles.
void executing(ID3D11DeviceContext* context, std::uint64_t list) noexcept;
}
