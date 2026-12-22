// Ray-traced reflections on Direct3D 11; reflections.hpp describes it.
#include "features/ray_traced_reflections/reflections.hpp"

#include "d3d11_helpers.hpp"
#include "features/ray_traced_reflections/forward_surfaces.hpp"
#include "features/path_tracing/path_tracing_shaders.hpp"
#include "frame_latch.hpp"
#include "log.hpp"
#include "passes/ray_tracing/ray_tracing.hpp"
#include "passes/sun_light_pass.hpp"
#include "performance.hpp"

#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace phantom_fx::reflections
{
using fxcore::FrameLatch;
namespace
{
using Microsoft::WRL::ComPtr;
using game_shaders::GamePass;

constexpr UINT MaskDepthSlot = 0; // The reflections' mask's inDepthImage
// The blend's additions (shaders::ReflectionBlend): the depths, the reflection map, the reflections and glass's weights; its
// constants.
constexpr UINT BlendViewSlot = 3, BlendViews = 5, BlendParameterSlot = 1;
constexpr ComputeSlots PassSlots{.buffers = 1, .views = 2, .accesses = 1};

struct Parameters
{
    std::uint32_t width, height;
    float reflections, padding;
};

struct BlendParameters
{
    float reflections, padding[3];
};

// How strongly the reflections are added.
struct Wanted
{
    float reflections{};
};

FrameLatch<Wanted> latch;
std::atomic<bool> wanted{}, pipelineFailed{};

// The scene's depth each context's reflection mask read, for the blend it records next.
std::mutex depthMutex;
std::unordered_map<ID3D11DeviceContext*, ComPtr<ID3D11ShaderResourceView>> sceneDepths;

// ---- Direct3D, guarded by resourceMutex ----
std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11ComputeShader> addShader;
ComPtr<ID3D11PixelShader> blendShader;
ComPtr<ID3D11Buffer> parameterBuffer, blendParameters;
ComputeTexture specularWithReflections;

// Makes the shaders once from their precompiled bytecode (compiled from source in a dev build); call with resourceMutex held. Returns false when they are unavailable.
bool ensurePipeline()
{
    if (blendShader) return true;
    if (!device || pipelineFailed) return false;

    try
    {
        parameterBuffer = makeConstantBuffer(device.Get(), sizeof(Parameters), "Creating the reflections' constants");
        addShader = computeShader(device.Get(), shaders::AddReflections, "reflections-add");
        blendParameters = makeConstantBuffer(device.Get(), sizeof(BlendParameters), "Creating the reflections' blend constants");

        // Last, so it marks a complete pipeline.
        blendShader = pixelShader(device.Get(), shaders::ReflectionBlend, "reflections-blend");
        return true;
    }
    catch (const std::exception& error)
    {
        pipelineFailed = true;
        log(std::string("Ray-traced reflections are unavailable: ") + error.what());
        return false;
    }
}
}

void attach(ID3D11Device* gameDevice) noexcept
{
    std::lock_guard lock(resourceMutex);
    device = gameDevice;
    if (wanted) ensurePipeline();
}

void detach() noexcept
{
    {
        std::lock_guard lock(depthMutex);
        sceneDepths.clear();
    }

    std::lock_guard lock(resourceMutex);
    addShader.Reset();
    blendShader.Reset();
    parameterBuffer.Reset();
    blendParameters.Reset();
    specularWithReflections = {};
    device.Reset();
    pipelineFailed = false;
}

void configure(const Configuration& configuration) noexcept
{
    const bool on = configuration.effects.runs(Effect::RayTracedReflections);
    latch.set({configuration.settings.rayTracedReflections.strength});
    wanted = on;
    if (!on) return;

    std::lock_guard lock(resourceMutex);
    ensurePipeline();
}

void present() noexcept
{
    latch.present();
}

bool isReflecting() noexcept
{
    return ray_tracing::isReflecting() && !sun_light_pass::failed();
}

bool isTracingSurfaces() noexcept
{
    return isReflecting() && ray_tracing::isForReconstruction();
}

float reflectionStrength() noexcept
{
    return latch.frame().reflections;
}

Health health()
{
    if (!wanted) return {};
    if (pipelineFailed) return Health::unavailable("Ray-traced reflections are unavailable (see PhantomFX.log).");
    if (sun_light_pass::failed()) return Health::unavailable("The sun light pass's shaders are unavailable (see PhantomFX.log).");
    auto tracing = ray_tracing::health();
    if (tracing.kind == Health::Kind::Fine && !ray_tracing::isReflecting()) return Health::waiting("Waiting for the first traced reflections.");

    return tracing;
}

ID3D11ShaderResourceView* addReflections(ID3D11DeviceContext* context, ID3D11ShaderResourceView* specular, std::pair<UINT, UINT> size)
{
    if (!isReflecting() || !specular || sizeOf(specular) != size) return nullptr;

    auto* reflection = ray_tracing::reflection(size.first, size.second);
    if (!reflection) return nullptr;

    try
    {
        std::lock_guard lock(resourceMutex);
        if (!ensurePipeline()) return nullptr;

        const auto [width, height] = size;
        if (specularWithReflections.width != width || specularWithReflections.height != height)
            specularWithReflections = makeComputeTexture(device.Get(), width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the specular light with reflections");

        check(write(context, parameterBuffer.Get(), Parameters{width, height, latch.frame().reflections}), "Writing the reflections' constants");
        const performance::Timed timed(context, performance::Pass::AddReflections);
        const SavedComputeState saved(context, PassSlots);
        ID3D11ShaderResourceView* inputs[]{specular, reflection};
        auto* output = specularWithReflections.access.Get();
        context->CSSetConstantBuffers(0, 1, parameterBuffer.GetAddressOf());
        context->CSSetShaderResources(0, 2, inputs);
        context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
        context->CSSetShader(addShader.Get(), nullptr, 0);
        context->Dispatch(groups(width), groups(height), 1);
        logOnce("Reflections: the resolve adds the traced reflections.");

        return specularWithReflections.view.Get();
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Reflections: the resolve keeps the game's specular light: ") + error.what());
        return nullptr;
    }
}

void note(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (!wanted.load(std::memory_order_relaxed) || call.indexed || call.count != 3 || call.instances != 1) return;

    try
    {
        const auto* row = shader.row();
        if (!row || row->pass != GamePass::ReflectionMask) return;

        ComPtr<ID3D11ShaderResourceView> depth;
        context->PSGetShaderResources(MaskDepthSlot, 1, depth.GetAddressOf());
        std::lock_guard lock(depthMutex);
        sceneDepths[context] = std::move(depth);
    }
    catch (...)
    {
    }
}

bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (!wanted.load(std::memory_order_relaxed) || call.indexed || call.count != 3 || call.instances != 1) return false;

    try
    {
        const auto* row = shader.row();
        if (!row || row->pass != GamePass::ReflectionAdd || !isReflecting()) return false;

        ComPtr<ID3D11RenderTargetView> target;
        context->OMGetRenderTargets(1, target.GetAddressOf(), nullptr);
        const auto [width, height] = sizeOf(target.Get());
        const auto surfaceDepth = ray_tracing::surfaceDepth(width, height);
        auto* reflectionMap = ray_tracing::reflectionMap(width, height);
        auto* reflection = ray_tracing::reflection(width, height);
        if (!surfaceDepth || !reflectionMap || !reflection) return false;

        // Untraced surfaces keep an old frame's weights: none then.
        const auto surfaceWeights = isTracingSurfaces() ? forward_surfaces::surfaceWeights(width, height) : nullptr;

        // Without the mask's depth, the rays take every surface.
        ComPtr<ID3D11ShaderResourceView> sceneDepth;
        {
            std::lock_guard lock(depthMutex);
            if (const auto found = sceneDepths.find(context); found != sceneDepths.end()) sceneDepth = std::move(found->second);
        }

        std::lock_guard lock(resourceMutex);
        if (!ensurePipeline()) return false;

        check(write(context, blendParameters.Get(), BlendParameters{latch.frame().reflections}), "Writing the reflections' blend constants");
        ComPtr<ID3D11PixelShader> gameShader;
        ComPtr<ID3D11ShaderResourceView> gameViews[BlendViews];
        ComPtr<ID3D11Buffer> gameParameters;
        context->PSGetShader(gameShader.GetAddressOf(), nullptr, nullptr);
        context->PSGetConstantBuffers(BlendParameterSlot, 1, gameParameters.GetAddressOf());
        for (UINT i = 0; i < BlendViews; ++i) context->PSGetShaderResources(BlendViewSlot + i, 1, gameViews[i].GetAddressOf());

        ID3D11ShaderResourceView* views[BlendViews]{sceneDepth.Get(), surfaceDepth.Get(), reflectionMap, reflection, surfaceWeights.Get()};
        context->PSSetShader(blendShader.Get(), nullptr, 0);
        context->PSSetConstantBuffers(BlendParameterSlot, 1, blendParameters.GetAddressOf());
        context->PSSetShaderResources(BlendViewSlot, BlendViews, views);
        context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);

        for (UINT i = 0; i < BlendViews; ++i) views[i] = gameViews[i].Get();
        context->PSSetShaderResources(BlendViewSlot, BlendViews, views);
        context->PSSetConstantBuffers(BlendParameterSlot, 1, gameParameters.GetAddressOf());
        context->PSSetShader(gameShader.Get(), nullptr, 0);
        logOnce(sceneDepth ? "Reflections: the game's reflection blend takes the rays' hits, and the screen-space reflections on water."
                           : "Reflections: the game's reflection blend takes the rays' hits.");

        return true;
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Reflections: the screen-space reflections stay the game's: ") + error.what());
        return false;
    }
}
}
