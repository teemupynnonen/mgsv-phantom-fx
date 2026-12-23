#pragma once

#include "game_shaders.hpp"
#include "ui_redirect.hpp"

#include <d3d11.h>
#include <wrl/client.h>
#include <cstddef>

// The surroundings the game paints on its shiny materials (docs/DEVELOPMENT.md, "The painted reflections"): the G-buffer
// shaders named *_vr blend one cube map, the same everywhere, into the albedo. While the reflections are traced their
// draws leave it out, and the rays reflect at the weight it had (passes/ray_tracing/shaders/guides.cs.hlsl).
namespace phantom_fx::view_reflection
{
// As the game creates a pixel shader; `code` is the game's own.
void pixelShaderCreated(const void* code, std::size_t size, IUnknown* shader) noexcept;
// Lets the shaders go; only when no Direct3D work can run (device teardown, unload).
void detach() noexcept;

// Around a draw: the cube map unbound where the rays take its place, and bound again after.
class WithoutCubeMap
{
public:
    WithoutCubeMap(ID3D11DeviceContext* context, game_shaders::DrawnShader& shader) noexcept;
    ~WithoutCubeMap();
    WithoutCubeMap(const WithoutCubeMap&) = delete;
    WithoutCubeMap& operator=(const WithoutCubeMap&) = delete;

    // The game's own draw would come after the cube map is back: draws it here instead. False where nothing was unbound.
    bool draw(const ui_redirect::DrawCall& call) const noexcept;

private:
    ID3D11DeviceContext* context;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> cubeMap;
};
}
