#include "features/rain/puddle_reflections.hpp"

#include "d3d11_helpers.hpp"
#include "features/rain/puddles.hpp"
#include "features/rain/rain_shaders.hpp"
#include "features/ray_traced_reflections/reflections.hpp"
#include "game_shaders.hpp"
#include "log.hpp"
#include "performance.hpp"
#if PHANTOM_FX_DEV_TOOLS
#include "hot_shader.hpp"
#endif

#include <wrl/client.h>
#include <exception>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

namespace phantom_fx::rain::puddle_reflections
{
namespace
{
using Microsoft::WRL::ComPtr;
using game_shaders::GamePass;

constexpr UINT MaskDepthSlot = 0, MaskNormalSlot = 2; // The reflections' mask's inputs
constexpr UINT ViewSlot = 3, ViewCount = 3;           // The blend's additions: the depth, the normals, the water

struct Surfaces
{
    ComPtr<ID3D11ShaderResourceView> depth, normals;
};

std::mutex mutex;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11PixelShader> blend;
bool failed{};
// What each context's reflection mask read, for the blend it records next.
std::unordered_map<ID3D11DeviceContext*, Surfaces> surfaces;
#if PHANTOM_FX_DEV_TOOLS
std::unique_ptr<HotShader> hot; // Watches puddle_reflections.ps.hlsl; a saved edit replaces `blend` at the next draw
#endif

bool isWanted(const ui_redirect::DrawCall& call)
{
    return puddles::isShowing() && !call.indexed && call.count == 3 && call.instances == 1;
}

// The blend's shader; null when it could not be made (logged). Call with `mutex` held.
ID3D11PixelShader* ensureBlend()
{
    if (!device || failed) return nullptr;

    try
    {
        if (!blend) blend = pixelShader(device.Get(), shaders::PuddleReflections, "rain-puddle-reflections");
#if PHANTOM_FX_DEV_TOOLS
        if (!hot) hot = std::make_unique<HotShader>(PHANTOM_FX_PUDDLE_REFLECTIONS_HLSL, "ps_5_0");
        if (auto fresh = hot->takePixelShader(device.Get())) blend = std::move(fresh);
#endif
    }
    catch (const std::exception& error)
    {
        failed = true;
        log(std::string("Rain: the puddles mirror no more than the sky: ") + error.what());
        return nullptr;
    }

    return blend.Get();
}
}

void attach(ID3D11Device* gameDevice) noexcept
{
    std::lock_guard lock(mutex);
    device = gameDevice;
}

void detach() noexcept
{
    std::lock_guard lock(mutex);
#if PHANTOM_FX_DEV_TOOLS
    hot.reset();
#endif
    surfaces.clear();
    blend.Reset();
    device.Reset();
    failed = false;
}

void note(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (!isWanted(call)) return;

    try
    {
        const auto* row = shader.row();
        if (!row || row->pass != GamePass::ReflectionMask) return;

        Surfaces read;
        context->PSGetShaderResources(MaskDepthSlot, 1, read.depth.GetAddressOf());
        context->PSGetShaderResources(MaskNormalSlot, 1, read.normals.GetAddressOf());
        std::lock_guard lock(mutex);
        surfaces[context] = std::move(read);
    }
    catch (...)
    {
        logOnce("Rain: a frame's puddles mirror no more than the sky.");
    }
}

bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    // The traced reflections, which mirror the puddles too, take the same draw.
    if (!isWanted(call) || reflections::isReflecting()) return false;

    try
    {
        const auto* row = shader.row();
        if (!row || row->pass != GamePass::ReflectionAdd) return false;

        Surfaces read;
        ComPtr<ID3D11PixelShader> ours;
        {
            std::lock_guard lock(mutex);
            if (const auto found = surfaces.find(context); found != surfaces.end())
            {
                read = std::move(found->second);
                surfaces.erase(found);
            }
            ours = ensureBlend();
        }
        if (!ours || !read.depth || !read.normals) return false;

        ComPtr<ID3D11RenderTargetView> target;
        context->OMGetRenderTargets(1, target.GetAddressOf(), nullptr);
        const auto [width, height] = sizeOf(target.Get());
        const auto water = puddles::recordedMask(width, height);
        if (!water || sizeOf(read.depth.Get()) != std::pair(width, height)) return false;

        const performance::Timed timed(context, performance::Pass::RainPuddles);
        ComPtr<ID3D11PixelShader> gameShader;
        ComPtr<ID3D11ShaderResourceView> gameViews[ViewCount];
        context->PSGetShader(gameShader.GetAddressOf(), nullptr, nullptr);
        for (UINT i = 0; i < ViewCount; ++i) context->PSGetShaderResources(ViewSlot + i, 1, gameViews[i].GetAddressOf());

        ID3D11ShaderResourceView* views[ViewCount]{read.depth.Get(), read.normals.Get(), water.Get()};
        context->PSSetShader(ours.Get(), nullptr, 0);
        context->PSSetShaderResources(ViewSlot, ViewCount, views);
        context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);

        for (UINT i = 0; i < ViewCount; ++i) views[i] = gameViews[i].Get();
        context->PSSetShaderResources(ViewSlot, ViewCount, views);
        context->PSSetShader(gameShader.Get(), nullptr, 0);
        logOnce("Rain: the puddles mirror what is on screen.");

        return true;
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Rain: the puddles mirror no more than the sky: ") + error.what());
        return false;
    }
}
}
