#pragma once

#include "features/rain/settings.hpp"
#include "game_constants.hpp"

#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <optional>

// Puddles on level ground while it rains (docs/RAIN.md): blended into the G-buffer on the immediate context, after the ground
// and its decals and before the list whose upscale kicks the ray tracing, so every light and reflection sees them.
namespace phantom_fx::rain::puddles
{
// How wet the ground is after `seconds` more: it fills in half a minute of rain and dries in a minute and a half.
constexpr float wetnessAfter(float wetness, float seconds, bool isRaining)
{
    const float next = wetness + (isRaining ? seconds / 30.0f : -seconds / 90.0f);
    return next < 0.0f ? 0.0f : next > 1.0f ? 1.0f : next;
}

// How hard drops land on the water after `seconds` more: they start and stop over three seconds.
constexpr float fallingAfter(float falling, float seconds, bool isRaining)
{
    const float next = falling + (isRaining ? seconds : -seconds) / 3.0f;
    return next < 0.0f ? 0.0f : next > 1.0f ? 1.0f : next;
}

void attach(ID3D11Device* device) noexcept;
void detach() noexcept;
// Each present: the rain's settings, whether it rains, and the game's seconds since the last.
void present(const Rain& settings, bool isRunning, bool isRaining, float seconds) noexcept;
// Whether puddles are drawn in the frames recorded now.
bool isShowing() noexcept;
bool hasFailed() noexcept;

// ---- Recording, on the game's render and worker threads ----
// The main G-buffer's targets.
void targetsBound(ID3D11RenderTargetView* const* targets) noexcept;
// Before a draw: the main view's indirect upscale, whose list the puddles go before. `camera` is without the jitter.
void note(ID3D11DeviceContext* context, const std::optional<game_constants::SceneConstants>& camera) noexcept;
// The pass that reads the moving meshes' velocity.
void noteMovingMeshes(ID3D11DeviceContext* context) noexcept;
void recorded(std::uint64_t into, std::uint64_t from) noexcept;
void forget(std::uint64_t contextOrList) noexcept;

// Before the immediate context runs `list`, after the sea's and before the ray tracing's.
void executing(ID3D11DeviceContext* context, std::uint64_t list) noexcept;
// How much of each pixel is water in the frame being run, at this size; null without puddles.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> mask(UINT width, UINT height) noexcept;
// The same for a draw being recorded, which runs after the puddles are drawn; null while none show.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> recordedMask(UINT width, UINT height) noexcept;
}
