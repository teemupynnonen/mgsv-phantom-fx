#include "features/rain/rain.hpp"

#include "clock.hpp"
#include "camera.hpp"
#include "d3d11_helpers.hpp"
#include "features/rain/rain_shaders.hpp"
#include "features/upscaling/upscaler.hpp"
#include "frame_latch.hpp"
#include "game_constants.hpp"
#include "game_shaders.hpp"
#include "log.hpp"
#include "performance.hpp"
#include "phantom_fx_settings.hpp"
#include "ui_redirect.hpp"
#include "weather.hpp"

#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

namespace phantom_fx::rain
{
using fxcore::FrameLatch;
namespace
{
using Microsoft::WRL::ComPtr;
using game_constants::SceneConstants;
using game_shaders::GamePass;

// The overlay's own slots: a constant buffer at b8 in both stages and the scene depth at t8.
constexpr UINT ConstantsSlot = 8, DepthSlot = 8;
// Drops drawn at density 1, and the most at density 3.
constexpr float BaseDrops = 20000.0f, MaxDrops = 60000.0f;

// The wind's direction in the world, normalised.
constexpr float WindX = 0.349f, WindZ = 0.937f;

struct RainConstants
{
    float params[4]; // amount, density, length, speed
    float screen[4]; // target width, height, depth width, height
    float motion[4]; // time, brightness, wind x, wind z
    float projection[4]; // P00, P11, A, B
    float view[3][4];
    float eye[4];
};
static_assert(sizeof(RainConstants) == 128);

struct Wanted
{
    Rain settings;
    bool isRunning{};
};

FrameLatch<Wanted> latch;
// From each present on, for the frames recorded after it: the effect runs and rain is showing.
std::atomic<bool> isRunning{}, hasPipelineFailed{};
std::atomic<float> amount{}, seconds{};
LONGLONG lastPresent{};

// The main camera, without the upscaler's jitter. The post passes reuse its registers in their own
// constants, so it is kept from the game's write.
std::mutex cameraMutex;
std::optional<SceneConstants> mainCamera;
float cameraArea{}; // The largest view written since the last present: a mirror's is smaller
thread_local ID3D11Resource* mappedScene{};
thread_local const void* mappedSceneData{};

// ---- Direct3D, guarded by resourceMutex ----
std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11VertexShader> streakVertex;
ComPtr<ID3D11PixelShader> streakPixel;
ComPtr<ID3D11BlendState> additive;
ComPtr<ID3D11DepthStencilState> noDepth;
ComPtr<ID3D11RasterizerState> noCull;
ComPtr<ID3D11Buffer> constants;
ComPtr<ID3D11Resource> depthResource;
ComPtr<ID3D11ShaderResourceView> depthView;

// Makes the shaders and states once; call with resourceMutex held.
bool ensurePipeline()
{
    if (streakPixel) return true;
    if (!device || hasPipelineFailed.load(std::memory_order_relaxed)) return false;

    try
    {
        streakVertex = vertexShader(device.Get(), shaders::StreaksVertex, "rain-streaks-vertex");
        streakPixel = pixelShader(device.Get(), shaders::StreaksPixel, "rain-streaks-pixel");
        constants = makeConstantBuffer(device.Get(), sizeof(RainConstants), "Creating the rain's constants");

        D3D11_BLEND_DESC blend{};
        auto& target = blend.RenderTarget[0];
        target.BlendEnable = TRUE;
        target.SrcBlend = D3D11_BLEND_ONE;
        target.DestBlend = D3D11_BLEND_ONE;
        target.BlendOp = D3D11_BLEND_OP_ADD;
        target.SrcBlendAlpha = D3D11_BLEND_ONE;
        target.DestBlendAlpha = D3D11_BLEND_ONE;
        target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        check(device->CreateBlendState(&blend, additive.GetAddressOf()), "Creating the rain's blend state");

        D3D11_DEPTH_STENCIL_DESC depth{};
        check(device->CreateDepthStencilState(&depth, noDepth.GetAddressOf()), "Creating the rain's depth state");

        D3D11_RASTERIZER_DESC raster{};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        check(device->CreateRasterizerState(&raster, noCull.GetAddressOf()), "Creating the rain's rasterizer state");

        log("Rain: the streaks overlay is ready.");
        return true;
    }
    catch (const std::exception& error)
    {
        hasPipelineFailed = true;
        log(std::string("Rain: unavailable: ") + error.what());
        return false;
    }
}

// The bindings the overlay changes, the game's put back when this goes out of scope.
class SavedState
{
public:
    explicit SavedState(ID3D11DeviceContext* context) : context(context)
    {
        context->IAGetInputLayout(layout.GetAddressOf());
        context->IAGetPrimitiveTopology(&topology);
        context->VSGetShader(vertex.GetAddressOf(), nullptr, nullptr);
        context->VSGetConstantBuffers(ConstantsSlot, 1, vertexConstants.GetAddressOf());
        context->PSGetShader(pixel.GetAddressOf(), nullptr, nullptr);
        context->PSGetShaderResources(DepthSlot, 1, depth.GetAddressOf());
        context->PSGetConstantBuffers(ConstantsSlot, 1, constants.GetAddressOf());
        context->OMGetBlendState(blend.GetAddressOf(), blendFactor, &sampleMask);
        context->OMGetDepthStencilState(depthState.GetAddressOf(), &stencilReference);
        context->OMGetRenderTargets(TargetCount, targets, depthView.GetAddressOf());
        context->RSGetState(rasterizer.GetAddressOf());
    }

    ~SavedState()
    {
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(topology);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->VSSetConstantBuffers(ConstantsSlot, 1, vertexConstants.GetAddressOf());
        context->PSSetShader(pixel.Get(), nullptr, 0);
        context->PSSetShaderResources(DepthSlot, 1, depth.GetAddressOf());
        context->PSSetConstantBuffers(ConstantsSlot, 1, constants.GetAddressOf());
        context->OMSetBlendState(blend.Get(), blendFactor, sampleMask);
        context->OMSetDepthStencilState(depthState.Get(), stencilReference);
        context->OMSetRenderTargets(TargetCount, targets, depthView.Get());
        context->RSSetState(rasterizer.Get());

        for (auto* target : targets)
            if (target) target->Release();
    }

    SavedState(const SavedState&) = delete;
    SavedState& operator=(const SavedState&) = delete;

private:
    static constexpr UINT TargetCount = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;

    ID3D11DeviceContext* context;

    ComPtr<ID3D11InputLayout> layout;
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11Buffer> vertexConstants;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11ShaderResourceView> depth;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11BlendState> blend;
    float blendFactor[4]{};
    UINT sampleMask{};
    ComPtr<ID3D11DepthStencilState> depthState;
    UINT stencilReference{};
    ID3D11RenderTargetView* targets[TargetCount]{};
    ComPtr<ID3D11DepthStencilView> depthView;
    ComPtr<ID3D11RasterizerState> rasterizer;
};

void drawStreaks(ID3D11DeviceContext* context) noexcept
{
    try
    {
        ComPtr<ID3D11VertexShader> vertex;
        ComPtr<ID3D11PixelShader> pixel;
        ComPtr<ID3D11BlendState> blend;
        ComPtr<ID3D11DepthStencilState> depthState;
        ComPtr<ID3D11RasterizerState> rasterizer;
        ComPtr<ID3D11Buffer> buffer;
        ComPtr<ID3D11ShaderResourceView> sceneDepth;
        std::optional<SceneConstants> camera;
        {
            std::lock_guard lock(cameraMutex);
            camera = mainCamera;
        }
        if (!camera) return;

        {
            std::lock_guard lock(resourceMutex);
            if (!ensurePipeline()) return;
            if (!depthView && depthResource && device)
            {
                ComPtr<ID3D11Texture2D> texture;
                if (SUCCEEDED(depthResource.As(&texture)) && texture)
                {
                    D3D11_TEXTURE2D_DESC desc{};
                    texture->GetDesc(&desc);
                    if ((desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) && desc.Format == DXGI_FORMAT_R32G8X24_TYPELESS)
                    {
                        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
                        viewDesc.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
                        viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                        viewDesc.Texture2D.MipLevels = 1;
                        device->CreateShaderResourceView(texture.Get(), &viewDesc, depthView.GetAddressOf());
                    }
                }
            }

            vertex = streakVertex;
            pixel = streakPixel;
            blend = additive;
            depthState = noDepth;
            rasterizer = noCull;
            buffer = constants;
            sceneDepth = depthView;
        }
        if (!sceneDepth) return;

        const auto face = latch.frame();
        if (!face.isRunning || face.settings.on == false) return;

        const auto [depthWidth, depthHeight] = sizeOf(sceneDepth.Get());
        if (!depthWidth || !depthHeight) return;

        ComPtr<ID3D11RenderTargetView> currentTarget;
        ID3D11RenderTargetView* target{};
        UINT width{}, height{};
        if (ui_redirect::isUpscaling())
        {
            const auto output = ui_redirect::output();
            if (!output.target) return;

            target = output.target.Get();
            width = output.width;
            height = output.height;
        }
        else
        {
            context->OMGetRenderTargets(1, currentTarget.GetAddressOf(), nullptr);
            if (!currentTarget) return;

            target = currentTarget.Get();
            const auto size = sizeOf(currentTarget.Get());
            width = size.first;
            height = size.second;
        }
        if (!width || !height) return;

        RainConstants values{};
        values.params[0] = amount.load(std::memory_order_relaxed);
        values.params[1] = face.settings.density;
        values.params[2] = face.settings.length;
        values.params[3] = face.settings.speed;
        values.screen[0] = static_cast<float>(width);
        values.screen[1] = static_cast<float>(height);
        values.screen[2] = static_cast<float>(depthWidth);
        values.screen[3] = static_cast<float>(depthHeight);
        values.motion[0] = seconds.load(std::memory_order_relaxed);
        values.motion[1] = face.settings.brightness;
        values.motion[2] = WindX;
        values.motion[3] = WindZ;
        values.projection[0] = camera->projection[0][0];
        values.projection[1] = camera->projection[1][1];
        values.projection[2] = camera->projection[2][2];
        values.projection[3] = camera->projection[2][3];
        for (int axis = 0; axis < 3; ++axis) std::copy_n(camera->view[axis], 3, values.view[axis]);
        std::copy_n(camera->eye, 3, values.eye);
        check(write(context, buffer.Get(), values), "Writing the rain's constants");

        const performance::Timed timed(context, performance::Pass::Rain);
        const SavedState saved(context);
        const WholeTargetViewport viewport(context, width, height);
        const auto count = static_cast<UINT>(std::clamp(face.settings.density * BaseDrops, 0.0f, MaxDrops));
        if (!count) return;

        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->VSSetConstantBuffers(ConstantsSlot, 1, buffer.GetAddressOf());
        context->PSSetShader(pixel.Get(), nullptr, 0);
        context->PSSetConstantBuffers(ConstantsSlot, 1, buffer.GetAddressOf());
        context->OMSetBlendState(blend.Get(), nullptr, 0xFFFFFFFF);
        context->OMSetDepthStencilState(depthState.Get(), 0);
        context->RSSetState(rasterizer.Get());
        context->OMSetRenderTargets(1, &target, nullptr);
        context->PSSetShaderResources(DepthSlot, 1, sceneDepth.GetAddressOf());
        context->DrawInstanced(6, count, 0, 0);
        logOnce("Rain: drew " + std::to_string(count) + " drops at " + std::to_string(width) + "x" + std::to_string(height) + ", eye "
            + std::to_string(values.eye[0]) + " " + std::to_string(values.eye[1]) + " " + std::to_string(values.eye[2]) + ".");
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Rain: a frame was left without streaks: ") + error.what());
    }
    catch (...)
    {
        logOnce("Rain: a frame was left without streaks.");
    }
}
}

void attach(ID3D11Device* gameDevice) noexcept
{
    std::lock_guard lock(resourceMutex);
    device = gameDevice;
    if (latch.latest().isRunning) ensurePipeline();
}

void detach() noexcept
{
    isRunning = false;
    amount = 0;
    {
        std::lock_guard lock(resourceMutex);
        streakVertex.Reset();
        streakPixel.Reset();
        additive.Reset();
        noDepth.Reset();
        noCull.Reset();
        constants.Reset();
        depthResource.Reset();
        depthView.Reset();
        device.Reset();
        hasPipelineFailed = false;
    }
    {
        std::lock_guard lock(cameraMutex);
        mainCamera.reset();
        cameraArea = 0;
    }
    lastPresent = 0;
    seconds = 0;
}

void configure(const Configuration& configuration) noexcept
{
    latch.set({configuration.settings.rain, configuration.effects.runs(Effect::Rain)});
    if (!latch.latest().isRunning) return;

    std::lock_guard lock(resourceMutex);
    ensurePipeline();
}

void present() noexcept
{
    const auto current = latch.present();
    isRunning = current.isRunning;
    {
        std::lock_guard lock(cameraMutex);
        cameraArea = 0;
    }

    const auto ticks = clock::ticksNow();
    const double elapsed = lastPresent && !weather::isGamePaused() ? std::clamp(clock::millisecondsOf(ticks - lastPresent) / 1000.0, 0.0, 0.1) : 0.0;
    lastPresent = ticks;

    const auto sky = weather::state();
    const bool rainy = current.isRunning && current.settings.on && sky.available && sky.requested && *sky.requested == weather::Type::Rainy;
    float showing = amount.load(std::memory_order_relaxed);
    const float target = rainy ? 1.0f : 0.0f;
    showing += (target - showing) * std::min(static_cast<float>(elapsed / 0.8), 1.0f);
    if (!rainy && showing < 0.002f) showing = 0.0f;
    amount = showing;

    if (!weather::isGamePaused())
    {
        double now = seconds.load(std::memory_order_relaxed) + elapsed;
        if (now > 3600.0) now = std::fmod(now, 3600.0);
        seconds = static_cast<float>(now);
    }
}

Health health()
{
    if (!latch.latest().isRunning) return {};
    if (hasPipelineFailed.load(std::memory_order_relaxed)) return Health::unavailable("Rain is unavailable (see PhantomFX.log).");

    return {};
}

void targetsBound(UINT count, ID3D11RenderTargetView* const* targets, ID3D11DepthStencilView* depth) noexcept
{
    if (!isRunning.load(std::memory_order_relaxed) || !depth) return;

    try
    {
        if (!isGBuffer(count, targets, depth)) return;

        const auto resource = resourceOf(depth);
        if (!resource) return;

        std::lock_guard lock(resourceMutex);
        if (!device || resource == depthResource) return;

        depthResource = resource;
        depthView.Reset();
    }
    catch (...)
    {
    }
}

void bufferMapped(ID3D11Resource* buffer, const void* data) noexcept
{
    if (!data || !isRunning.load(std::memory_order_relaxed) || amount.load(std::memory_order_relaxed) <= 0.0f) return;

    D3D11_RESOURCE_DIMENSION dimension{};
    buffer->GetType(&dimension);
    if (dimension != D3D11_RESOURCE_DIMENSION_BUFFER) return;

    D3D11_BUFFER_DESC desc{};
    static_cast<ID3D11Buffer*>(buffer)->GetDesc(&desc);
    if (desc.ByteWidth != sizeof(SceneConstants) || !(desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) return;

    mappedScene = buffer;
    mappedSceneData = data;
}

void bufferUnmapped(ID3D11Resource* buffer) noexcept
{
    if (!mappedScene || buffer != mappedScene) return;

    const auto& scene = *static_cast<const SceneConstants*>(mappedSceneData);
    mappedScene = nullptr;
    mappedSceneData = nullptr;
    if (camera::classify(scene) != camera::SceneView::MainCamera) return;

    std::lock_guard lock(cameraMutex);
    const float area = scene.width * scene.height;
    if (area < cameraArea) return;

    cameraArea = area;
    mainCamera = scene;
}

bool afterDrawWanted(game_shaders::DrawnShader& shader) noexcept
{
    if (!isRunning.load(std::memory_order_relaxed) || amount.load(std::memory_order_relaxed) <= 0.001f) return false;

    const auto* row = shader.row();
    if (!row) return false;

    const bool replaces = upscaler::replaces();
    if (row->pass == GamePass::Grade) return replaces;
    if (row->pass == GamePass::Fxaa) return !replaces;

    return false;
}

void afterDraw(ID3D11DeviceContext* context, game_shaders::DrawnShader& shader) noexcept
{
    if (!afterDrawWanted(shader)) return;

    drawStreaks(context);
}
}
