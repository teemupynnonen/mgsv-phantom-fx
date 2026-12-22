#include "features/global_illumination/light_combine.hpp"

#include "d3d11_helpers.hpp"
#include "features/global_illumination/light_combine_shaders.hpp"
#include "frame_latch.hpp"
#include "log.hpp"
#include "passes/indirect_light_pass.hpp"
#include "passes/ray_tracing/ray_tracing.hpp"
#include "passes/relief_target.hpp"
#include "performance.hpp"

#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace phantom_fx::light_combine
{
using fxcore::FrameLatch;
namespace
{
using Microsoft::WRL::ComPtr;

// The light's strength, and whether the resolve shows it alone (the diagnostics).
struct Wanted
{
    float strength{1};
    bool shownAlone{};
};

FrameLatch<Wanted> latch;
std::atomic<bool> wantedRunning{}, pipelineFailed{};

// ---- Direct3D, guarded by resourceMutex ----
std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11ComputeShader> addLightShader;
ComPtr<ID3D11Buffer> parameterBuffer;
DrawTarget gameProbeLight;
visibility_bitmask::Progress progress{"Global illumination"};
// The last combine's traced light and strength, and the present it was recorded before.
ComPtr<ID3D11ShaderResourceView> lastLight;
float lastStrength{};
std::uint64_t lastCombine{};
std::atomic<std::uint64_t> presents{};
// A combine older than this many presents is not this frame's.
constexpr std::uint64_t AmbientFrames = 2;
// The combine's inputs: the four lights, and the relief with the depth to find its pixels by.
constexpr ComputeSlots CombineSlots{.buffers = 1, .views = 6, .accesses = 2};

// Makes the shader once from its precompiled bytecode (compiled from source in a dev build); call with resourceMutex held. Returns false when it is unavailable.
bool ensurePipeline()
{
    if (addLightShader) return true;
    if (!device || pipelineFailed) return false;

    try
    {
        parameterBuffer = makeConstantBuffer(device.Get(), sizeof(visibility_bitmask::Parameters), "Creating the combine constants");
        // Last, so it marks a complete pipeline.
        addLightShader = computeShader(device.Get(), shaders::AddLight, "gi-add");

        return true;
    }
    catch (const std::exception& error)
    {
        pipelineFailed = true;
        log(std::string("The global illumination's combine is unavailable: ") + error.what());

        return false;
    }
}

}

void attach(ID3D11Device* gameDevice) noexcept
{
    std::lock_guard lock(resourceMutex);
    device = gameDevice;
    if (wantedRunning) ensurePipeline();
}

void detach() noexcept
{
    std::lock_guard lock(resourceMutex);
    addLightShader.Reset();
    parameterBuffer.Reset();
    gameProbeLight = {};
    lastLight.Reset();
    device.Reset();
    pipelineFailed = false;
}

void configure(const Configuration& configuration) noexcept
{
    const auto& diagnostics = configuration.diagnostics;
    const bool running = configuration.effects.runs(Effect::GlobalIllumination);
    latch.set({configuration.settings.globalIllumination.strength, diagnostics.showGlobalIllumination || diagnostics.showTracedScene});
    wantedRunning = running;
    if (!running) return;

    std::lock_guard lock(resourceMutex);
    ensurePipeline();
}

void present() noexcept
{
    latch.present();
    presents.fetch_add(1, std::memory_order_relaxed);
}

void drawProbeLightAside(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call)
{
    std::lock_guard lock(resourceMutex);
    if (!ensurePipeline()) return;

    ID3D11RenderTargetView* gameTargets[2]{};
    ComPtr<ID3D11DepthStencilView> gameDepth;
    context->OMGetRenderTargets(2, gameTargets, gameDepth.GetAddressOf());
    std::array<ComPtr<ID3D11RenderTargetView>, 2> heldTargets;
    for (int i = 0; i < 2; ++i) heldTargets[i].Attach(gameTargets[i]);

    // The game draws it with blending off, into the light targets.
    const auto size = sizeOf(gameTargets[0]);
    ensureDrawTarget(device.Get(), gameProbeLight, size.first, size.second, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the game's probe light");
    const performance::Timed timed(context, performance::Pass::GiProbeLight);
    context->OMSetRenderTargets(1, gameProbeLight.target.GetAddressOf(), gameDepth.Get());
    context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);
    context->OMSetRenderTargets(2, gameTargets, gameDepth.Get());
}

Health health()
{
    if (!wantedRunning) return {};

    auto tracing = ray_tracing::health();
    if (tracing.kind != Health::Kind::Fine) return tracing;

    std::lock_guard lock(resourceMutex);
    return progress.health(pipelineFailed || indirect_light_pass::failed());
}

bool combine(ID3D11DeviceContext* context, ID3D11ShaderResourceView* diffuse, ID3D11ShaderResourceView* specular, ID3D11ShaderResourceView* light,
    ID3D11ShaderResourceView* depth, std::pair<UINT, UINT> size, bool dimsSpecular, visibility_bitmask::Target& lit,
    visibility_bitmask::Target& occludedSpecular)
{
    const auto settings = latch.frame();

    std::lock_guard lock(resourceMutex);
    if (!ensurePipeline()) return false;
    if (!light || !size.first || sizeOf(diffuse) != size || sizeOf(specular) != size) return progress.wait("the lighting textures differ in size");

    const auto [width, height] = size;
    visibility_bitmask::ensureTarget(device.Get(), lit, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the lit diffuse light");
    visibility_bitmask::ensureTarget(device.Get(), occludedSpecular, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the occluded specular light");
    // Before the first upscale at this size, nothing is taken out.
    const bool hasProbeLight = gameProbeLight.width == width && gameProbeLight.height == height;
    const visibility_bitmask::Parameters parameters{{width, height}, 0, visibility_bitmask::MaxRadiusShare * static_cast<float>(height), 1,
        settings.strength, settings.shownAlone ? 0.0f : 1.0f, dimsSpecular ? 1.0f : 0.0f};
    check(write(context, parameterBuffer.Get(), parameters), "Writing the combine constants");

    // The relief's sky (passes/relief_target.hpp), with the depth to find its pixels by; none leaves the traced light whole.
    const auto relief = depth ? relief_target::drawn(width, height) : nullptr;

    const performance::Timed timed(context, performance::Pass::GiCombine);
    const SavedComputeState saved(context, CombineSlots);
    context->CSSetConstantBuffers(0, 1, parameterBuffer.GetAddressOf());
    ID3D11ShaderResourceView* inputs[]{diffuse, light, hasProbeLight ? gameProbeLight.view.Get() : nullptr, specular, relief.Get(), relief ? depth : nullptr};
    ID3D11UnorderedAccessView* outputs[]{lit.access.Get(), occludedSpecular.access.Get()};
    context->CSSetShaderResources(0, static_cast<UINT>(std::size(inputs)), inputs);
    context->CSSetUnorderedAccessViews(0, 2, outputs, nullptr);
    context->CSSetShader(addLightShader.Get(), nullptr, 0);
    context->Dispatch(groups(width), groups(height), 1);
    progress.ran();

    if (hasProbeLight && !settings.shownAlone)
    {
        lastLight = light;
        lastStrength = settings.strength;
        lastCombine = presents.load(std::memory_order_relaxed);
    }

    return true;
}

std::optional<Ambient> ambient()
{
    std::lock_guard lock(resourceMutex);
    if (!lastLight || !gameProbeLight.view || presents.load(std::memory_order_relaxed) - lastCombine > AmbientFrames) return std::nullopt;

    return Ambient{lastLight, gameProbeLight.view, lastStrength};
}
}
