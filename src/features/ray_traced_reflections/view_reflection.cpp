#include "features/ray_traced_reflections/view_reflection.hpp"

#include "d3d11_helpers.hpp"
#include "features/ray_traced_reflections/reflections.hpp"
#include "passes/shader_copies.hpp"
#include "shader_bytecode.hpp"

#include <string_view>

namespace phantom_fx::view_reflection
{
namespace
{
constexpr UINT CubeMapSlot = 11;

ShaderCopies gameShaders;

// By name, as every release of the game's data has its own checksums. A lamp's cover also shows the cube map as the
// inside of the lamp, which no ray replaces.
constexpr bool paintsReflection(std::string_view name)
{
    return name.ends_with("_vr") && name.find("3dd") != std::string_view::npos && name.find("lightcover") == std::string_view::npos;
}

static_assert(paintsReflection("fox3ddf_blin_vr") && paintsReflection("tpp3ddf_blin_rustdirty_2mt_vr") && paintsReflection("tpp3ddc_blin_rustdirty_vr"));
static_assert(!paintsReflection("fox3ddf_blin") && !paintsReflection("fox3ddf_lightcover_vr") && !paintsReflection(""));
}

void pixelShaderCreated(const void* code, std::size_t size, IUnknown* shader) noexcept
{
    if (!code || !shader) return;

    try
    {
        if (paintsReflection(sourceName(std::string_view(static_cast<const char*>(code), size), "_ps.hlsl"))) gameShaders.created(shader, 0);
    }
    catch (...)
    {
    }
}

void detach() noexcept
{
    gameShaders.clear();
}

WithoutCubeMap::WithoutCubeMap(ID3D11DeviceContext* context, game_shaders::DrawnShader& shader) noexcept : context(context)
{
    // A smaller camera's view is not the rays': it keeps the cube map.
    if (!reflections::isReflecting() || !gameShaders.variantOf(shader.object()) || !viewportFillsTarget(context)) return;

    context->PSGetShaderResources(CubeMapSlot, 1, cubeMap.GetAddressOf());
    if (!cubeMap) return;

    ID3D11ShaderResourceView* none{};
    context->PSSetShaderResources(CubeMapSlot, 1, &none);
}

WithoutCubeMap::~WithoutCubeMap()
{
    if (cubeMap) context->PSSetShaderResources(CubeMapSlot, 1, cubeMap.GetAddressOf());
}

bool WithoutCubeMap::draw(const ui_redirect::DrawCall& call) const noexcept
{
    if (!cubeMap) return false;

    context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
    return true;
}
}
