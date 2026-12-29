#include "features/rain/puddles.hpp"

#include "command_list_notes.hpp"
#include "constant_capture.hpp"
#include "d3d11_helpers.hpp"
#include "features/rain/rain_shaders.hpp"
#include "features/rain/saved_state.hpp"
#include "features/sea/sea.hpp"
#include "game_constants.hpp"
#include "game_shaders.hpp"
#include "log.hpp"
#include "performance.hpp"
#if PHANTOM_FX_DEV_TOOLS
#include "hot_shader.hpp"
#endif

#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <exception>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace phantom_fx::rain::puddles
{
namespace
{
using Microsoft::WRL::ComPtr;
using game_constants::SceneConstants;

struct PuddleConstants
{
    float view[3][4];
    float eye[4];
    float projection[4]; // 1 / P00, 1 / P11, B, A
    float screen[4];     // The G-buffer's size, the jitter
    float water[4];      // Wetness, amount
};
static_assert(sizeof(PuddleConstants) == 112);

// What the list with the main view's upscale needs drawn before it.
struct Notes
{
    ComPtr<ID3D11ShaderResourceView> depth;
    PuddleConstants constants{};
    // From the passes before it: the moving meshes' velocity.
    ComPtr<ID3D11ShaderResourceView> moving;

    void merge(Notes later)
    {
        if (later.depth)
        {
            depth = std::move(later.depth);
            constants = later.constants;
        }
        if (later.moving) moving = std::move(later.moving);
    }
};
CommandListNotes<Notes> notes;

std::atomic<bool> showing{}, failed{};
// Set by the present, read by the recording threads.
std::atomic<float> wetness{}, amount{1.0f};
// One upscale a frame is the main view's; a second would darken the ground twice.
std::atomic<bool> isDrawn{};
std::atomic<bool> hasMask{}; // The puddles of the frame being run are drawn

// ---- Direct3D, guarded by resourceMutex ----
std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11VertexShader> wholeTarget;
ComPtr<ID3D11PixelShader> puddles;
ComPtr<ID3D11BlendState> blendWater;
ComPtr<ID3D11DepthStencilState> noDepth;
ComPtr<ID3D11Buffer> buffer;
std::array<ComPtr<ID3D11RenderTargetView>, 3> gBuffer;
// A G-buffer target as the ground left it, which the puddles read while they draw over it.
struct Copy
{
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
};
Copy normals, materials;
// The game's velocity for its moving meshes, red where one drew; only once this frame's has run.
ComPtr<ID3D11ShaderResourceView> movingMeshes;
// The game's top-down rain cover around the camera, and the fog pass's constants, which place it.
constexpr UINT CoverConstantsSize = 128;
ComPtr<ID3D11ShaderResourceView> cover;
ComPtr<ID3D11Buffer> coverConstants;
#if PHANTOM_FX_DEV_TOOLS
std::unique_ptr<HotShader> hot; // Watches puddles.ps.hlsl; a saved edit replaces `puddles` at the next draw
#endif
DrawTarget water; // How much of each pixel is water

// Call with resourceMutex held.
void ensurePipeline()
{
    if (buffer) return;

    wholeTarget = vertexShader(device.Get(), shaders::FullScreen, "rain-puddles-vertex");
    puddles = pixelShader(device.Get(), shaders::Puddles, "rain-puddles");

    // The alphas are the game's: a material's sharpness and its translucency. Of the specular target, the roughness and the
    // intensity alone; its material stays the ground's.
    constexpr UINT8 Rgb = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    constexpr UINT8 masks[]{Rgb, Rgb, D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN};
    D3D11_BLEND_DESC blend{};
    blend.IndependentBlendEnable = TRUE;
    for (std::size_t i = 0; i < std::size(masks); ++i)
        blend.RenderTarget[i] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE,
            D3D11_BLEND_OP_ADD, masks[i]};
    blend.RenderTarget[3].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    check(device->CreateBlendState(&blend, blendWater.ReleaseAndGetAddressOf()), "Creating the puddles' blend state");

    const D3D11_DEPTH_STENCIL_DESC depth{};
    check(device->CreateDepthStencilState(&depth, noDepth.ReleaseAndGetAddressOf()), "Creating the puddles' depth state");
    // Last, so it marks a complete pipeline.
    buffer = makeConstantBuffer(device.Get(), sizeof(PuddleConstants), "Creating the puddles' constants");
}

// Call with resourceMutex held.
void copyTarget(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, Copy& copy)
{
    constexpr const char* What = "Creating the puddles' copy of the G-buffer";
    const auto source = resourceOf(target);
    auto desc = textureDesc(source.Get());
    const auto was = textureDesc(copy.texture.Get());
    if (!copy.view || was.Width != desc.Width || was.Height != desc.Height || was.Format != desc.Format)
    {
        copy = {};
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags = desc.MiscFlags = 0;
        check(device->CreateTexture2D(&desc, nullptr, copy.texture.GetAddressOf()), What);
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
        check(device->CreateShaderResourceView(copy.texture.Get(), &view, copy.view.GetAddressOf()), What);
    }
    context->CopySubresourceRegion(copy.texture.Get(), 0, 0, 0, 0, source.Get(), 0, nullptr);
}

void draw(ID3D11DeviceContext* context, const Notes& noted)
{
    std::lock_guard lock(resourceMutex);
    if (!device || !gBuffer[0]) return;

    const auto size = sizeOf(noted.depth.Get());
    if (!size.first || sizeOf(gBuffer[0].Get()) != size)
    {
        logOnce("Rain: the G-buffer and its depth differ in size; no puddles drawn.");
        return;
    }
    ensurePipeline();
#if PHANTOM_FX_DEV_TOOLS
    if (!hot) hot = std::make_unique<HotShader>(PHANTOM_FX_PUDDLES_HLSL, "ps_5_0");
    if (auto fresh = hot->takePixelShader(device.Get())) puddles = std::move(fresh);
#endif

    auto constants = noted.constants;
    constants.screen[0] = static_cast<float>(size.first);
    constants.screen[1] = static_cast<float>(size.second);
    check(write(context, buffer.Get(), constants), "Writing the puddles' constants");

    const auto seaDepth = sea::surfaceDepth(size.first, size.second);
    const performance::Timed timed(context, performance::Pass::RainPuddles);
    copyTarget(context, gBuffer[1].Get(), normals);
    copyTarget(context, gBuffer[2].Get(), materials);
    ensureDrawTarget(device.Get(), water, size.first, size.second, DXGI_FORMAT_R8_UNORM, "Creating the puddles' mask");
    constexpr float dry[4]{};
    context->ClearRenderTargetView(water.target.Get(), dry);

    const SavedState saved(context);
    const WholeTargetViewport viewport(context, size.first, size.second);
    ID3D11RenderTargetView* const targets[]{gBuffer[0].Get(), gBuffer[1].Get(), gBuffer[2].Get(), water.target.Get()};
    ID3D11ShaderResourceView* const views[ViewCount]{noted.depth.Get(), seaDepth.Get(), normals.view.Get(), materials.view.Get(),
        sizeOf(movingMeshes.Get()) == size ? movingMeshes.Get() : nullptr, cover.Get()};
    ID3D11Buffer* const buffers[ConstantsCount]{buffer.Get(), coverConstants.Get()};
    // The targets first: the depth may still be bound for writing, which would refuse it as an input.
    context->OMSetRenderTargets(static_cast<UINT>(std::size(targets)), targets, nullptr);
    context->OMSetBlendState(blendWater.Get(), nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(noDepth.Get(), 0);
    context->RSSetState(nullptr);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(wholeTarget.Get(), nullptr, 0);
    context->PSSetShader(puddles.Get(), nullptr, 0);
    context->PSSetShaderResources(DepthSlot, ViewCount, views);
    context->PSSetConstantBuffers(ConstantsSlot, ConstantsCount, buffers);
    context->Draw(3, 0);
    hasMask = true;
    logOnce(std::format("Rain: puddles drawn into the G-buffer at {}x{}, {} the game's rain cover, {} its moving meshes.", size.first, size.second,
        cover && coverConstants ? "with" : "without", views[4] ? "with" : "without"));
}
}

void attach(ID3D11Device* gameDevice) noexcept
{
    std::lock_guard lock(resourceMutex);
    device = gameDevice;
}

void detach() noexcept
{
    showing = false;
    wetness = 0;
    notes.clear();
    std::lock_guard lock(resourceMutex);
#if PHANTOM_FX_DEV_TOOLS
    hot.reset();
#endif
    wholeTarget.Reset();
    puddles.Reset();
    blendWater.Reset();
    noDepth.Reset();
    buffer.Reset();
    gBuffer = {};
    normals = {};
    materials = {};
    movingMeshes.Reset();
    cover.Reset();
    coverConstants.Reset();
    water = {};
    hasMask = false;
    device.Reset();
    failed = false;
}

void present(const Rain& settings, bool isRunning, bool isRaining, float seconds) noexcept
{
    const bool isOn = isRunning && settings.puddles && !failed.load(std::memory_order_relaxed);
    // The ground keeps soaking and drying with the puddles off, so switching them on shows them as they would be.
    const float next = wetnessAfter(wetness.load(std::memory_order_relaxed), seconds, isRaining);
    wetness = next;
    amount = settings.puddleAmount;
    isDrawn = false;
    hasMask = false;
    notes.present();
    const bool shows = isOn && next > 0.0f;
    const bool stops = showing.exchange(shows) && !shows;
    if (!shows && !stops) return;

    std::lock_guard lock(resourceMutex);
    movingMeshes.Reset();
    // Not kept past their use: the game replaces its targets at a new render size.
    if (stops)
    {
        gBuffer = {};
        cover.Reset();
    }
}

bool isShowing() noexcept
{
    return showing.load(std::memory_order_relaxed);
}

bool hasFailed() noexcept
{
    return failed.load(std::memory_order_relaxed);
}

void targetsBound(ID3D11RenderTargetView* const* targets) noexcept
{
    if (!isShowing()) return;

    std::lock_guard lock(resourceMutex);
    for (std::size_t i = 0; i < gBuffer.size(); ++i)
        if (gBuffer[i].Get() != targets[i]) gBuffer[i] = targets[i];
}

void note(ID3D11DeviceContext* context, const std::optional<SceneConstants>& camera) noexcept
{
    if (!camera) return;

    try
    {
        // A smaller camera's view, as the intro's mirror, stays dry.
        if (!viewportFillsTarget(context)) return;

        constexpr UINT UpscaleDepthSlot = 2; // The upscale's inDepthBuffer
        Notes noted;
        context->PSGetShaderResources(UpscaleDepthSlot, 1, noted.depth.GetAddressOf());
        if (!noted.depth) return;

        auto& constants = noted.constants;
        for (int axis = 0; axis < 3; ++axis) std::copy_n(camera->view[axis], 3, constants.view[axis]);
        std::copy_n(camera->eye, 3, constants.eye);
        std::copy_n(camera->projectionParam, 4, constants.projection);
        if (const auto jittered = constant_capture::pixelShaderReads<SceneConstants>(context))
            std::copy_n(jittered->cameraCenterOffset, 2, constants.screen + 2);
        constants.water[0] = wetness.load(std::memory_order_relaxed);
        constants.water[1] = amount.load(std::memory_order_relaxed);
        notes.note(reinterpret_cast<std::uint64_t>(context), [&](Notes& kept) { kept.merge(std::move(noted)); });
    }
    catch (...)
    {
        logOnce("Rain: a frame was left without puddles.");
    }
}

void noteMovingMeshes(ID3D11DeviceContext* context) noexcept
{
    try
    {
        constexpr UINT ObjectVelocitySlot = 3;
        Notes noted;
        context->PSGetShaderResources(ObjectVelocitySlot, 1, noted.moving.GetAddressOf());
        notes.note(reinterpret_cast<std::uint64_t>(context), [&](Notes& kept) { kept.merge(std::move(noted)); });
    }
    catch (...)
    {
        logOnce("Rain: the moving meshes are unknown; puddles may lie on them.");
    }
}

void noteFogPass(ID3D11DeviceContext* context) noexcept
{
    try
    {
        constexpr UINT CoverSlot = 0, MaterialSlot = 4; // inInterruptTexture, cPSMaterial
        ComPtr<ID3D11ShaderResourceView> view;
        ComPtr<ID3D11Buffer> material;
        context->PSGetShaderResources(CoverSlot, 1, view.GetAddressOf());
        context->PSGetConstantBuffers(MaterialSlot, 1, material.GetAddressOf());
        if (!view || !material) return;

        D3D11_BUFFER_DESC desc{};
        material->GetDesc(&desc);
        if (desc.ByteWidth != CoverConstantsSize) return;

        ComPtr<ID3D11Buffer> copy;
        {
            std::lock_guard lock(resourceMutex);
            if (!device) return;
            if (!coverConstants)
            {
                desc = {.ByteWidth = CoverConstantsSize, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_CONSTANT_BUFFER};
                check(device->CreateBuffer(&desc, nullptr, coverConstants.GetAddressOf()), "Creating the rain cover's constants");
            }
            copy = coverConstants;
            cover = std::move(view);
        }
        // On the GPU, in the list that bound them, as the game rewrites the buffer; without the lock, which the present takes.
        context->CopyResource(copy.Get(), material.Get());
    }
    catch (...)
    {
        logOnce("Rain: the game's rain cover is unknown; puddles may lie under roofs.");
    }
}

void recorded(std::uint64_t into, std::uint64_t from) noexcept
{
    notes.recorded(into, from);
}

void forget(std::uint64_t contextOrList) noexcept
{
    notes.forget(contextOrList);
}

void executing(ID3D11DeviceContext* context, std::uint64_t list) noexcept
{
    if (!isShowing()) return;

    try
    {
        auto noted = notes.take(list);
        if (!noted) return;

        if (noted->depth && !isDrawn.exchange(true)) draw(context, *noted);
        // After: a list's velocity is drawn when the list runs.
        if (noted->moving)
        {
            std::lock_guard lock(resourceMutex);
            movingMeshes = std::move(noted->moving);
        }
    }
    catch (const std::exception& error)
    {
        failed = true;
        log(std::string("Rain: puddles are unavailable: ") + error.what());
    }
}

ComPtr<ID3D11ShaderResourceView> mask(UINT width, UINT height) noexcept
{
    if (!hasMask.load(std::memory_order_relaxed)) return nullptr;

    std::lock_guard lock(resourceMutex);
    return water.width == width && water.height == height ? water.view : nullptr;
}
}
