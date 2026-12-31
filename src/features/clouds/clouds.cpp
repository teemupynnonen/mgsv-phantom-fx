// Better clouds: clouds.hpp describes them.
#include "features/clouds/clouds.hpp"

#include "d3d11_helpers.hpp"
#include "features/clouds/cloud_noise.hpp"
#include "features/ray_traced_reflections/sky_capture.hpp"
#include "features/volumetric_fog/atmosphere.hpp"
#include "game_shaders.hpp"
#include "log.hpp"
#include "passes/ray_tracing/ray_tracing.hpp"
#include "performance.hpp"
#include "phantom_fx_settings.hpp"
#include "weather.hpp"
#include "phantom_shaders/cloud_shadow.hpp"
#include "phantom_shaders/cloud_view_copy.hpp"
#include "phantom_shaders/cloud_wind.hpp"
#include "phantom_shaders/clouds.hpp"
#include "phantom_shaders/clouds_composite.hpp"
#include "phantom_shaders/clouds_resolve.hpp"
#include "phantom_shaders/clouds_vs.hpp"
#if PHANTOM_FX_DEV_TOOLS
#include "hot_shader.hpp"
#endif

#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <exception>
#include <memory>
#include <stdexcept>
#include <mutex>
#include <string_view>
#include <utility>
#include <chrono>
#include <vector>

namespace phantom_fx::clouds
{
namespace
{
using Microsoft::WRL::ComPtr;

// tpp3dfw_generativeClouds, the game's cloud pixel shader (game_shaders.hpp).
constexpr std::string_view CloudChecksum = "4e081ddecae4b78e7229ae6dec61d2ee";
// tpp3dfw_constant_sky, the painted dome drawn just before them.
constexpr std::string_view DomeChecksum = "1d8d495cfad8edf0a94795d1b83ab365";

std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11PixelShader> pixel;
// The full-screen draw: its vertex shader, and states without a depth test and without culling.
ComPtr<ID3D11VertexShader> screenVertex;
ComPtr<ID3D11DepthStencilState> noDepth;
ComPtr<ID3D11RasterizerState> noCulling;
// The slot the game binds the scene's depth at for its cloud draw, and the one the add-on's 3D noise takes.
constexpr UINT SceneDepthSlot = 13, CloudNoiseSlot = 14;
// A 64-cube of four noises (cloud_noise::bakeShape): the game's own cloud texture has eight slices.
constexpr int NoiseSize = cloud_noise::Size;
ComPtr<ID3D11Texture3D> noiseTexture;
ComPtr<ID3D11ShaderResourceView> noiseView;
// Trilinear and wrapping, over every mip: the game's samplers may stop at the first level. Bound at s12 for the draw.
constexpr UINT NoiseSamplerSlot = 12;
// The physical sky's parameters (atmosphere::skyParametersView), so the clouds have its sun and sky; empty while it is off.
constexpr UINT SkyParametersSlot = 18;
ComPtr<ID3D11SamplerState> noiseSampler;
// The ground's cloud shadow (cloud_shadow.hlsl): the sun's transmittance through the layer, over a square around the eye.
// ShadowSize and the extent match cloud_density.hlsli. Drawn once a frame before the sky; the sky's draw reads it at t16.
constexpr UINT ShadowSize = 1024, CloudShadowSlot = 16, SettingsSlot = 7;
ComPtr<ID3D11PixelShader> shadowPixel;
ComPtr<ID3D11Texture2D> shadowMap;
std::atomic<bool> shadowDrawn{}; // Whether the map holds a frame's shadow yet
ComPtr<ID3D11RenderTargetView> shadowTarget;
ComPtr<ID3D11ShaderResourceView> shadowView;
// cCloudSettings (b7) of clouds.hlsl and cloud_shadow.hlsl: the menu's quality and its tweakables.
ComPtr<ID3D11BlendState> opaqueBlend;
ComPtr<ID3D11Buffer> settingsBuffer;
struct ShaderSettings
{
    float steps, coverage, size, shadow;
    // The distance the clouds travel in this draw, in metres: the weather's wind over the time since the last draw at the game
    // clock's pace, so they keep up with fast time.
    float stepX, stepZ;
    float fog; // 1 the game's fog over the clouds, 0 none
    // Counts the draws: the march's dither turns with it, so the upscaler's history averages the grain at the clouds' edges away.
    float frame;
    float weatherCover; // CoverOf the weather, eased over about half a minute so a change of weather fills or clears the sky
    float scale; // The render's pixels across one of the march's: LowScale at half size, FullScale at full
    float skyOnly; // 1 when drawn at the dome of a sky with nothing under it (the ACC): the shaders put the eye under the layer
    float interleave; // The clouds' pixels across one of the march's target: InterleavedPixels when a frame marches one in four, else 1
};
static_assert(sizeof(ShaderSettings) % 16 == 0);
std::atomic<float> steps{192}, coverage{1}, size{1}, shadow{1};
std::atomic<bool> fullResolution{};
std::atomic<bool> interleaved{}; // One pixel in four marched a frame, the history holding the rest: Low and Medium at half size
// The clouds' drift (cloud_wind below): the distance travelled in metres, summed on the GPU from each draw's step.
// A structured buffer of two float4s, [0].xy the distance.
// The weather's wind at the cloud layer in metres a second (the sea's table, as the clouds follow the same wind), and its
// direction: the game's cloud offset (cPSMaterial c5.zw) drifts towards (-0.530, 0.848), moving 1.7 times faster in rain
// than in sun (23 against 13.5 m/s at normal time). The deck's cloud cells are wider than the game's, so its wind runs
// faster to cross the sky at the game's pace: 30 m/s in sun to 70 in rain.
constexpr float CloudWindScale = 5;
constexpr float WindDirectionX = -0.530f, WindDirectionZ = 0.848f;
// The game's clock at its normal pace, in game seconds per real second (measured: 587 in 29.4 s), what the wind's speed is
// for; and the most the drift follows it, in times the real step, so a set clock does not fling the clouds across the sky.
constexpr float NormalClockRate = 20, MostClockSpeedUp = 50, SecondsPerDay = 86400;
constexpr float WindOf(weather::Type type)
{
    switch (type)
    {
    case weather::Type::Cloudy: return 8;
    case weather::Type::Rainy: return 14;
    case weather::Type::Sandstorm: return 10;
    case weather::Type::Foggy: return 4;
    default: return 6;
    }
}
// The weather's cloud cover, 0 to 1: the game's own (its cloud material's coverage) fades to nothing as the sun sets, as its painted
// clouds did, and took the layer with it at dusk. The weather does not change at night, so neither does its cloud.
constexpr float CoverOf(weather::Type type)
{
    switch (type)
    {
    case weather::Type::Cloudy: return 0.85f;
    case weather::Type::Rainy: return 1.0f;
    case weather::Type::Sandstorm: return 0.7f;
    case weather::Type::Foggy: return 0.9f;
    default: return 0.6f;
    }
}
constexpr UINT WindSlot = 17;
ComPtr<ID3D11ComputeShader> windShader;
ComPtr<ID3D11Buffer> windState;
ComPtr<ID3D11UnorderedAccessView> windAccess;
ComPtr<ID3D11ShaderResourceView> windView;
// The drift (shaders/cloud_wind.cs.hlsl), precompiled at build time.
constexpr Shader WindShader{g_cloud_wind, sizeof(g_cloud_wind), "features/clouds/shaders/cloud_wind.cs.hlsl", "cs_5_0"};

// The field the add-on ships: gradient noise, which has no axis to line up along, its lattice bent by a warp. The preview tool
// (tools/noise-preview) bakes the same recipe, so what it shows is what the sky gets.
cloud_noise::Recipe shippingRecipe()
{
    cloud_noise::Recipe recipe;
    recipe.generator = cloud_noise::Generator::Gradient;
    recipe.warp = 0.05f;
    recipe.median = std::nanf("");
    return recipe;
}
#if PHANTOM_FX_DEV_TOOLS
std::unique_ptr<HotShader> hot; // Watches clouds.hlsl; a saved edit replaces `pixel` at the next cloud draw
std::unique_ptr<HotShader> hotShadow; // The same for cloud_shadow.hlsl and `shadowPixel`
#endif
std::atomic<bool> isOn{};
bool hasFailed{};
std::atomic<bool> drawn{}; // The add-on has drawn the clouds over the scene at least once since they were turned on
bool cloudDrawSeen{}; // The main view's cloud draw came since its last dome draw (render thread only)
std::atomic<bool> skyHasSun{true}; // The last sky draw had the sun's or moon's sprite: not fog or a sandstorm

// The march at half the render size (ShaderSettings::scale): a quarter of the pixels, each for a 2 x 2 block, and then
// clouds_composite.hlsl over the scene at full size. At full size the clouds cost 5 to 9 ms at 1080p, so that is the
// Full resolution setting's, apart from the quality's steps.
constexpr UINT LowScale = 2, FullScale = 1, InterleavedPixels = 2, LowColorSlot = 19, LowDistanceSlot = 20, HistorySlot = 21, ViewHistorySlot = 22;
ComPtr<ID3D11PixelShader> compositePixel;
// The march's history (clouds_resolve.hlsl), two targets drawn in turn, and the view it was drawn from: the march's dither turns
// every frame, and alone each frame flickered in 2 x 2 blocks.
ComPtr<ID3D11PixelShader> resolvePixel;
ComPtr<ID3D11Texture2D> history[2];
ComPtr<ID3D11RenderTargetView> historyTarget[2];
ComPtr<ID3D11ShaderResourceView> historyView[2];
// Each resolved pixel's cloud near edge, alongside its colour: the composite tests cloud against terrain with the pixel's own distance.
ComPtr<ID3D11Texture2D> historyDistance[2];
ComPtr<ID3D11RenderTargetView> historyDistanceTarget[2];
ComPtr<ID3D11ShaderResourceView> historyDistanceView[2];
UINT historyIndex{}; // The one drawn last
ComPtr<ID3D11Buffer> viewHistory;
ComPtr<ID3D11UnorderedAccessView> viewHistoryAccess;
ComPtr<ID3D11ShaderResourceView> viewHistoryView;
ComPtr<ID3D11ComputeShader> viewCopyShader;
// The view history's copy (shaders/cloud_view_copy.cs.hlsl), precompiled at build time.
constexpr Shader ViewCopyShader{g_cloud_view_copy, sizeof(g_cloud_view_copy), "features/clouds/shaders/cloud_view_copy.cs.hlsl", "cs_5_0"};
UINT lowWidth{}, lowHeight{}, lowInterleave{};
ComPtr<ID3D11Texture2D> lowColor, lowDistance;
ComPtr<ID3D11RenderTargetView> lowColorTarget, lowDistanceTarget;
ComPtr<ID3D11ShaderResourceView> lowColorView, lowDistanceView;

void ensurePipeline() noexcept
{
    if (pixel || hasFailed || !device) return;

    try
    {
        // Precompiled by fxc (cmake/phantom_shaders.cmake), not compiled here.
        if (FAILED(device->CreatePixelShader(g_cloudsPixelShader, sizeof(g_cloudsPixelShader), nullptr, pixel.GetAddressOf())))
            throw std::runtime_error("CreatePixelShader failed");
        if (FAILED(device->CreateVertexShader(g_cloudsVertexShader, sizeof(g_cloudsVertexShader), nullptr, screenVertex.GetAddressOf())))
            throw std::runtime_error("CreateVertexShader failed");
        D3D11_DEPTH_STENCIL_DESC depth{};
        check(device->CreateDepthStencilState(&depth, noDepth.GetAddressOf()), "The clouds' depth state");
        D3D11_RASTERIZER_DESC raster{};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        check(device->CreateRasterizerState(&raster, noCulling.GetAddressOf()), "The clouds' rasterizer state");

        if (FAILED(device->CreatePixelShader(g_cloudsCompositePixelShader, sizeof(g_cloudsCompositePixelShader), nullptr, compositePixel.GetAddressOf())))
            throw std::runtime_error("CreatePixelShader failed for the composite");
        if (FAILED(device->CreatePixelShader(g_cloudsResolvePixelShader, sizeof(g_cloudsResolvePixelShader), nullptr, resolvePixel.GetAddressOf())))
            throw std::runtime_error("CreatePixelShader failed for the history");
        viewCopyShader = computeShader(device.Get(), ViewCopyShader, "cloud-view-history");
        D3D11_BUFFER_DESC viewDesc{};
        viewDesc.ByteWidth = 6 * 16;
        viewDesc.Usage = D3D11_USAGE_DEFAULT;
        viewDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        viewDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        viewDesc.StructureByteStride = 16;
        const float noView[24]{};
        const D3D11_SUBRESOURCE_DATA viewData{noView, 0, 0};
        check(device->CreateBuffer(&viewDesc, &viewData, viewHistory.GetAddressOf()), "The clouds' view history");
        check(device->CreateUnorderedAccessView(viewHistory.Get(), nullptr, viewHistoryAccess.GetAddressOf()), "The clouds' view history access");
        check(device->CreateShaderResourceView(viewHistory.Get(), nullptr, viewHistoryView.GetAddressOf()), "The clouds' view history view");
        if (FAILED(device->CreatePixelShader(g_cloudShadowPixelShader, sizeof(g_cloudShadowPixelShader), nullptr, shadowPixel.GetAddressOf())))
            throw std::runtime_error("CreatePixelShader failed for the cloud shadow");
        D3D11_TEXTURE2D_DESC shadowDesc{};
        shadowDesc.Width = shadowDesc.Height = ShadowSize;
        shadowDesc.MipLevels = shadowDesc.ArraySize = 1;
        shadowDesc.Format = DXGI_FORMAT_R8_UNORM;
        shadowDesc.SampleDesc.Count = 1;
        shadowDesc.Usage = D3D11_USAGE_DEFAULT;
        shadowDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        shadowDesc.MiscFlags = SharedWithD3D12;
        check(device->CreateTexture2D(&shadowDesc, nullptr, shadowMap.GetAddressOf()), "The cloud shadow map");
        check(device->CreateRenderTargetView(shadowMap.Get(), nullptr, shadowTarget.GetAddressOf()), "The cloud shadow map's target");
        check(device->CreateShaderResourceView(shadowMap.Get(), nullptr, shadowView.GetAddressOf()), "The cloud shadow map's view");
        D3D11_BLEND_DESC blend{};
        blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        check(device->CreateBlendState(&blend, opaqueBlend.GetAddressOf()), "The cloud shadow map's blend state");

        settingsBuffer = makeConstantBuffer(device.Get(), sizeof(ShaderSettings), "Creating the clouds' settings");
        windShader = computeShader(device.Get(), WindShader, "cloud-wind");
        D3D11_BUFFER_DESC windDesc{};
        windDesc.ByteWidth = 4 * 16; // cloud_wind.cs.hlsl: the drift and the world's cloud light
        windDesc.Usage = D3D11_USAGE_DEFAULT;
        windDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        windDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        windDesc.StructureByteStride = 16;
        const float zeros[16]{};
        const D3D11_SUBRESOURCE_DATA windData{zeros, 0, 0};
        check(device->CreateBuffer(&windDesc, &windData, windState.GetAddressOf()), "The clouds' wind");
        check(device->CreateUnorderedAccessView(windState.Get(), nullptr, windAccess.GetAddressOf()), "The clouds' wind access");
        check(device->CreateShaderResourceView(windState.Get(), nullptr, windView.GetAddressOf()), "The clouds' wind view");

        // The 3D volume, once: the shape the game's 2D atlas cannot give the clouds.
        constexpr int NoiseChannels = 4;
        const auto levels = cloud_noise::mips(cloud_noise::bakeShape(shippingRecipe()), NoiseSize, NoiseChannels);
        D3D11_TEXTURE3D_DESC noise{};
        noise.Width = noise.Height = noise.Depth = NoiseSize;
        noise.MipLevels = static_cast<UINT>(levels.size());
        noise.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        noise.Usage = D3D11_USAGE_IMMUTABLE;
        noise.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<D3D11_SUBRESOURCE_DATA> data;
        for (std::size_t level = 0; level < levels.size(); ++level)
        {
            const UINT side = static_cast<UINT>(NoiseSize >> level);
            data.push_back({levels[level].data(), side * NoiseChannels, side * side * NoiseChannels});
        }
        check(device->CreateTexture3D(&noise, data.data(), noiseTexture.GetAddressOf()), "The clouds' 3D noise");
        check(device->CreateShaderResourceView(noiseTexture.Get(), nullptr, noiseView.GetAddressOf()), "The clouds' 3D noise view");
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        check(device->CreateSamplerState(&sampler, noiseSampler.GetAddressOf()), "The clouds' noise sampler");
#if PHANTOM_FX_DEV_TOOLS
        if (!hot) hot = std::make_unique<HotShader>(PHANTOM_FX_CLOUDS_HLSL, "ps_5_0");
        if (!hotShadow) hotShadow = std::make_unique<HotShader>(PHANTOM_FX_CLOUD_SHADOW_HLSL, "ps_5_0");
#endif
    }
    catch (const std::exception& error)
    {
        hasFailed = true;
        log(std::string("Clouds: ") + error.what());
    }
}

// Whether the draw is the main view's: the viewport covers the render target, and the scene's depth the game binds is
// as large. A smaller camera (a mirror) keeps the dome draw, which needs no depth.
bool isMainView(ID3D11DeviceContext* context)
{
    UINT count = 1;
    D3D11_VIEWPORT viewport{};
    context->RSGetViewports(&count, &viewport);
    ComPtr<ID3D11RenderTargetView> target;
    context->OMGetRenderTargets(1, target.GetAddressOf(), nullptr);
    ComPtr<ID3D11ShaderResourceView> depth;
    context->PSGetShaderResources(SceneDepthSlot, 1, depth.GetAddressOf());
    if (!count || !target || !depth) return false;

    ComPtr<ID3D11Resource> targetResource, depthResource;
    target->GetResource(targetResource.GetAddressOf());
    depth->GetResource(depthResource.GetAddressOf());
    ComPtr<ID3D11Texture2D> targetTexture, depthTexture;
    if (FAILED(targetResource.As(&targetTexture)) || FAILED(depthResource.As(&depthTexture))) return false;

    D3D11_TEXTURE2D_DESC targetDesc{}, depthDesc{};
    targetTexture->GetDesc(&targetDesc);
    depthTexture->GetDesc(&depthDesc);

    return targetDesc.SampleDesc.Count == 1 && depthDesc.SampleDesc.Count == 1 && viewport.TopLeftX == 0 && viewport.TopLeftY == 0
        && static_cast<UINT>(viewport.Width) == targetDesc.Width && static_cast<UINT>(viewport.Height) == targetDesc.Height
        && depthDesc.Width == targetDesc.Width && depthDesc.Height == targetDesc.Height;
}

// One triangle over the target with the clouds' pixel shader, the game's other states kept: its blend, its render target.
void drawOverScene(ID3D11DeviceContext* context)
{
    ComPtr<ID3D11VertexShader> gameVertex;
    ComPtr<ID3D11InputLayout> gameLayout;
    D3D11_PRIMITIVE_TOPOLOGY gameTopology{};
    ComPtr<ID3D11DepthStencilState> gameDepth;
    UINT stencilReference{};
    ComPtr<ID3D11RasterizerState> gameRaster;
    context->VSGetShader(gameVertex.GetAddressOf(), nullptr, nullptr);
    context->IAGetInputLayout(gameLayout.GetAddressOf());
    context->IAGetPrimitiveTopology(&gameTopology);
    context->OMGetDepthStencilState(gameDepth.GetAddressOf(), &stencilReference);
    context->RSGetState(gameRaster.GetAddressOf());

    context->VSSetShader(screenVertex.Get(), nullptr, 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->OMSetDepthStencilState(noDepth.Get(), 0);
    context->RSSetState(noCulling.Get());
    context->Draw(3, 0);

    context->VSSetShader(gameVertex.Get(), nullptr, 0);
    context->IASetInputLayout(gameLayout.Get());
    context->IASetPrimitiveTopology(gameTopology);
    context->OMSetDepthStencilState(gameDepth.Get(), stencilReference);
    context->RSSetState(gameRaster.Get());
}

// The half-size targets, made again when the render size changes. `historyReset` says the history textures were made again. Call
// with resourceMutex held.
bool ensureLowTargets(UINT width, UINT height, UINT scale, UINT interleave, bool& historyReset)
{
    historyReset = false;
    const UINT wantedWidth = (width + scale - 1) / scale, wantedHeight = (height + scale - 1) / scale;
    if (lowColor && wantedWidth == lowWidth && wantedHeight == lowHeight && interleave == lowInterleave) return true;
    const bool sizeChanged = !lowColor || wantedWidth != lowWidth || wantedHeight != lowHeight;

    lowColor.Reset();
    lowDistance.Reset();
    lowColorTarget.Reset();
    lowDistanceTarget.Reset();
    lowColorView.Reset();
    lowDistanceView.Reset();
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = wantedWidth;
    desc.Height = wantedHeight;
    desc.MipLevels = desc.ArraySize = 1;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (sizeChanged)
    {
        for (UINT i = 0; i < 2; ++i)
        {
            history[i].Reset();
            historyTarget[i].Reset();
            historyView[i].Reset();
            historyDistance[i].Reset();
            historyDistanceTarget[i].Reset();
            historyDistanceView[i].Reset();
        }
        historyIndex = 0;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        for (UINT i = 0; i < 2; ++i)
            if (FAILED(device->CreateTexture2D(&desc, nullptr, history[i].GetAddressOf()))
                || FAILED(device->CreateRenderTargetView(history[i].Get(), nullptr, historyTarget[i].GetAddressOf()))
                || FAILED(device->CreateShaderResourceView(history[i].Get(), nullptr, historyView[i].GetAddressOf())))
                return false;
        desc.Format = DXGI_FORMAT_R32_FLOAT;
        for (UINT i = 0; i < 2; ++i)
            if (FAILED(device->CreateTexture2D(&desc, nullptr, historyDistance[i].GetAddressOf()))
                || FAILED(device->CreateRenderTargetView(historyDistance[i].Get(), nullptr, historyDistanceTarget[i].GetAddressOf()))
                || FAILED(device->CreateShaderResourceView(historyDistance[i].Get(), nullptr, historyDistanceView[i].GetAddressOf())))
                return false;
        historyReset = true;
    }
    // The march's own targets: a pixel for each it marches in a frame. An interleave change only remakes these; the history is kept.
    desc.Width = (wantedWidth + interleave - 1) / interleave;
    desc.Height = (wantedHeight + interleave - 1) / interleave;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, lowColor.GetAddressOf()))) return false;
    desc.Format = DXGI_FORMAT_R32_FLOAT;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, lowDistance.GetAddressOf()))) return false;
    if (FAILED(device->CreateRenderTargetView(lowColor.Get(), nullptr, lowColorTarget.GetAddressOf()))
        || FAILED(device->CreateRenderTargetView(lowDistance.Get(), nullptr, lowDistanceTarget.GetAddressOf()))
        || FAILED(device->CreateShaderResourceView(lowColor.Get(), nullptr, lowColorView.GetAddressOf()))
        || FAILED(device->CreateShaderResourceView(lowDistance.Get(), nullptr, lowDistanceView.GetAddressOf())))
        return false;

    lowWidth = wantedWidth;
    lowHeight = wantedHeight;
    lowInterleave = interleave;
    log("Clouds: marched at " + std::to_string(lowWidth) + " x " + std::to_string(lowHeight) + (interleave > 1 ? ", one pixel in four a frame." : "."));
    return true;
}

// The clouds' march into the half-size targets, then the composite over the game's target with its blend. False when the
// targets could not be made: the march's pixels are half-size blocks, so it cannot simply run at full size.
bool drawAtHalfSize(ID3D11DeviceContext* context, UINT scale, UINT interleave)
{
    ComPtr<ID3D11RenderTargetView> gameTarget;
    ComPtr<ID3D11DepthStencilView> gameDepthView;
    context->OMGetRenderTargets(1, gameTarget.GetAddressOf(), gameDepthView.GetAddressOf());
    if (!gameTarget || !compositePixel || !resolvePixel || !viewHistoryView) return false;
    ComPtr<ID3D11Resource> targetResource;
    gameTarget->GetResource(targetResource.GetAddressOf());
    ComPtr<ID3D11Texture2D> targetTexture;
    if (FAILED(targetResource.As(&targetTexture))) return false;
    D3D11_TEXTURE2D_DESC targetDesc{};
    targetTexture->GetDesc(&targetDesc);
    bool historyReset = false;
    {
        std::lock_guard lock(resourceMutex);
        if (!ensureLowTargets(targetDesc.Width, targetDesc.Height, scale, interleave, historyReset)) return false;
    }
    if (historyReset && viewHistory)
    {
        // New history textures hold nothing: tell the resolve so it starts from this frame rather than reading them.
        const float noView[24]{};
        context->UpdateSubresource(viewHistory.Get(), 0, nullptr, noView, 0, 0);
    }

    UINT viewports = 1;
    D3D11_VIEWPORT gameViewport{};
    context->RSGetViewports(&viewports, &gameViewport);
    ComPtr<ID3D11BlendState> gameBlend;
    FLOAT blendFactor[4]{};
    UINT sampleMask{};
    context->OMGetBlendState(gameBlend.GetAddressOf(), blendFactor, &sampleMask);

    ID3D11RenderTargetView* const lowTargets[]{lowColorTarget.Get(), lowDistanceTarget.Get()};
    context->OMSetRenderTargets(2, lowTargets, nullptr);
    const D3D11_VIEWPORT marchViewport{0, 0, static_cast<float>((lowWidth + interleave - 1) / interleave),
        static_cast<float>((lowHeight + interleave - 1) / interleave), 0, 1};
    context->RSSetViewports(1, &marchViewport);
    context->OMSetBlendState(opaqueBlend.Get(), nullptr, 0xffffffff);
    context->PSSetShader(pixel.Get(), nullptr, 0);
    drawOverScene(context);

    // The history: this frame's march blended into the last, at the same size.
    ID3D11ShaderResourceView* gameViews[5]{};
    context->PSGetShaderResources(LowColorSlot, 5, gameViews);
    const UINT next = historyIndex ^ 1;
    ID3D11RenderTargetView* const resolveTargets[]{historyTarget[next].Get(), historyDistanceTarget[next].Get()};
    context->OMSetRenderTargets(2, resolveTargets, nullptr);
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(lowWidth), static_cast<float>(lowHeight), 0, 1};
    context->RSSetViewports(1, &viewport);
    ID3D11ShaderResourceView* const resolveViews[]{lowColorView.Get(), lowDistanceView.Get(), historyView[historyIndex].Get(),
        viewHistoryView.Get(), historyDistanceView[historyIndex].Get()};
    context->PSSetShaderResources(LowColorSlot, 5, resolveViews);
    context->PSSetShader(resolvePixel.Get(), nullptr, 0);
    drawOverScene(context);

    ID3D11RenderTargetView* restoreTarget = gameTarget.Get();
    context->OMSetRenderTargets(1, &restoreTarget, gameDepthView.Get());
    context->RSSetViewports(1, &gameViewport);
    context->OMSetBlendState(gameBlend.Get(), blendFactor, sampleMask);
    ID3D11ShaderResourceView* const lowViews[]{historyView[next].Get(), historyDistanceView[next].Get(), nullptr, nullptr, nullptr};
    context->PSSetShaderResources(LowColorSlot, 5, lowViews);
    context->PSSetShader(compositePixel.Get(), nullptr, 0);
    drawOverScene(context);
    context->PSSetShaderResources(LowColorSlot, 5, gameViews);
    historyIndex = next;

    // This frame's view, for the next frame's history.
    if (viewCopyShader && viewHistoryAccess)
    {
        ComPtr<ID3D11Buffer> scene;
        context->PSGetConstantBuffers(2, 1, scene.GetAddressOf());
        SavedComputeState saved(context, {.buffers = 3, .accesses = 1});
        ID3D11Buffer* const buffers[3]{nullptr, nullptr, scene.Get()};
        context->CSSetConstantBuffers(0, 3, buffers);
        auto* access = viewHistoryAccess.Get();
        context->CSSetUnorderedAccessViews(0, 1, &access, nullptr);
        context->CSSetShader(viewCopyShader.Get(), nullptr, 0);
        context->Dispatch(1, 1, 1);
    }
    for (auto* view : gameViews)
        if (view) view->Release();
    context->PSSetShader(pixel.Get(), nullptr, 0);
    return true;
}


// The shadow map, drawn with the game's own cloud constants (still bound for its cloud draw): one triangle over a square
// target. The game's render target, viewport, blend and the rest are put back after.
void renderShadowMap(ID3D11DeviceContext* context)
{
    if (!shadowPixel || !shadowTarget || !screenVertex || !opaqueBlend) return;

    ComPtr<ID3D11RenderTargetView> gameTarget;
    ComPtr<ID3D11DepthStencilView> gameDepthView;
    context->OMGetRenderTargets(1, gameTarget.GetAddressOf(), gameDepthView.GetAddressOf());
    UINT viewports = 1;
    D3D11_VIEWPORT gameViewport{};
    context->RSGetViewports(&viewports, &gameViewport);
    ComPtr<ID3D11BlendState> gameBlend;
    FLOAT blendFactor[4]{};
    UINT sampleMask{};
    context->OMGetBlendState(gameBlend.GetAddressOf(), blendFactor, &sampleMask);
    ComPtr<ID3D11PixelShader> gamePixel;
    context->PSGetShader(gamePixel.GetAddressOf(), nullptr, nullptr);

    // The map is not read while it is drawn.
    ID3D11ShaderResourceView* none = nullptr;
    context->PSSetShaderResources(CloudShadowSlot, 1, &none);
    auto* target = shadowTarget.Get();
    context->OMSetRenderTargets(1, &target, nullptr);
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(ShadowSize), static_cast<float>(ShadowSize), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->OMSetBlendState(opaqueBlend.Get(), nullptr, 0xffffffff);
    context->PSSetShader(shadowPixel.Get(), nullptr, 0);
    drawOverScene(context);

    ID3D11RenderTargetView* restoreTarget = gameTarget.Get();
    context->OMSetRenderTargets(1, &restoreTarget, gameDepthView.Get());
    context->RSSetViewports(1, &gameViewport);
    context->OMSetBlendState(gameBlend.Get(), blendFactor, sampleMask);
    context->PSSetShader(gamePixel.Get(), nullptr, 0);
    auto* view = shadowView.Get();
    context->PSSetShaderResources(CloudShadowSlot, 1, &view);
    shadowDrawn.store(true, std::memory_order_relaxed);
}
}

Health health()
{
    if (!isOn.load(std::memory_order_relaxed)) return {};
    if (hasFailed) return Health::unavailable("The clouds are unavailable (see PhantomFX.log).");
    if (!drawn.load(std::memory_order_relaxed)) return Health::waiting("The clouds show where the game draws its sky.");

    return {};
}

ID3D11Texture2D* shadowTexture() noexcept
{
    return isOn.load(std::memory_order_relaxed) && shadowDrawn.load(std::memory_order_relaxed) ? shadowMap.Get() : nullptr;
}

void attach(ID3D11Device* gameDevice) noexcept
{
    std::lock_guard lock(resourceMutex);
    device = gameDevice;
    ensurePipeline();
}

void configure(const Configuration& configuration) noexcept
{
    const auto& settings = configuration.settings.clouds;
    const bool on = configuration.effects.runs(Effect::Clouds);
    isOn.store(on, std::memory_order_relaxed);
    const float qualitySteps = settings.quality == CloudQuality::Low ? 64.0f
        : settings.quality == CloudQuality::Medium ? 128.0f
        : settings.quality == CloudQuality::Ultra ? 256.0f
        : 192.0f;
    steps.store(qualitySteps, std::memory_order_relaxed);
    coverage.store(settings.coverage, std::memory_order_relaxed);
    size.store(settings.size, std::memory_order_relaxed);
    shadow.store(settings.shadow, std::memory_order_relaxed);
    fullResolution.store(settings.fullResolution, std::memory_order_relaxed);
    interleaved.store(!settings.fullResolution && (settings.quality == CloudQuality::Low || settings.quality == CloudQuality::Medium), std::memory_order_relaxed);
    if (!on) return;

    std::lock_guard lock(resourceMutex);
    ensurePipeline();
}

void detach() noexcept
{
    std::lock_guard lock(resourceMutex);
    pixel.Reset();
    settingsBuffer.Reset();
    windShader.Reset();
    windView.Reset();
    windAccess.Reset();
    windState.Reset();
    shadowPixel.Reset();
    shadowView.Reset();
    shadowTarget.Reset();
    shadowMap.Reset();
    shadowDrawn.store(false, std::memory_order_relaxed);
    opaqueBlend.Reset();
    noiseView.Reset();
    noiseTexture.Reset();
    noiseSampler.Reset();
    compositePixel.Reset();
    resolvePixel.Reset();
    viewCopyShader.Reset();
    viewHistory.Reset();
    viewHistoryAccess.Reset();
    viewHistoryView.Reset();
    for (UINT i = 0; i < 2; ++i)
    {
        history[i].Reset();
        historyTarget[i].Reset();
        historyView[i].Reset();
        historyDistance[i].Reset();
        historyDistanceTarget[i].Reset();
        historyDistanceView[i].Reset();
    }
    lowColor.Reset();
    lowDistance.Reset();
    lowColorTarget.Reset();
    lowDistanceTarget.Reset();
    lowColorView.Reset();
    lowDistanceView.Reset();
    lowWidth = lowHeight = lowInterleave = 0;
    screenVertex.Reset();
    noDepth.Reset();
    noCulling.Reset();
#if PHANTOM_FX_DEV_TOOLS
    hot.reset();
    hotShadow.reset();
#endif
    device.Reset();
    isOn.store(false, std::memory_order_relaxed);
    drawn.store(false, std::memory_order_relaxed);
    cloudDrawSeen = false;
    skyHasSun.store(true, std::memory_order_relaxed);
    hasFailed = false;
}

void note(const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (call.indexed || call.count != 3 || !isOn.load(std::memory_order_relaxed)) return;

    if (const auto* row = shader.row(); row && row->pass == game_shaders::GamePass::Sky)
        skyHasSun.store(row->hasSprite, std::memory_order_relaxed);
}

bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (!call.indexed) return false;

    const auto* row = shader.row();
    if (!row || row->pass != game_shaders::GamePass::SkyDome) return false;

    // The game's painted dome (tpp3dfw_constant_sky) carries its own wisps of cloud, which would show through the deck as a second,
    // soft layer; the deck is the sky's clouds, so the dome is left out.
    bool atDome = false;
    if (DomeChecksum == row->checksum)
    {
        if (!isOn.load(std::memory_order_relaxed)) return false;
        if (!isMainView(context) || std::exchange(cloudDrawSeen, false)) return true;
        // Fog draws the dome alone too, as the ACC does, but hides the clouds: the game's dome stays, without a deck or its shadow.
        if (!skyHasSun.load(std::memory_order_relaxed))
        {
            shadowDrawn.store(false, std::memory_order_relaxed);
            return false;
        }
        // The main view's cloud draw did not come after the last dome: the ACC draws the dome alone (frame log, 2026-11-29), and
        // left out with nothing in its place the sky had no clouds. The deck is drawn here instead. The game's cloud material is not
        // bound at this draw: without the physical sky the light is the one the world's last cloud draw kept (cloud_wind.cs.hlsl).
        atDome = true;
    }
    else if (CloudChecksum != row->checksum) return false;

    if (!isOn.load(std::memory_order_relaxed))
    {
        static bool noted{};
        if (!noted) log("Clouds: the game's cloud draw is left alone; the switch is off.");
        noted = true;
        return false;
    }

    static bool replaced{}, replacedDome{};
    if (atDome ? !replacedDome : !replaced)
        log(atDome ? "Clouds: the sky has no cloud draw of its own here; the clouds are drawn with its dome."
                   : "Clouds: the game's cloud draw is replaced.");
    (atDome ? replacedDome : replaced) = true;
    // Read before any state changes: the dome after it is left out only while this view's cloud draw keeps coming.
    const bool mainView = atDome || isMainView(context);
    if (mainView && !atDome) cloudDrawSeen = true;

    ComPtr<ID3D11PixelShader> gamePixel;
    context->PSGetShader(gamePixel.GetAddressOf(), nullptr, nullptr);
    {
        std::lock_guard lock(resourceMutex);
#if PHANTOM_FX_DEV_TOOLS
        if (hot)
            if (auto fresh = hot->takePixelShader(device.Get())) pixel = std::move(fresh);
        if (hotShadow)
            if (auto fresh = hotShadow->takePixelShader(device.Get())) shadowPixel = std::move(fresh);
#endif
        if (!pixel) return false;
        context->PSSetShader(pixel.Get(), nullptr, 0);
    }

    // The menu's quality and tweakables, for the draw and the shadow map it draws first. The march's scale is read once, so the
    // shaders and the targets agree on it.
    const UINT marchScale = fullResolution.load(std::memory_order_relaxed) ? FullScale : LowScale;
    const UINT interleave = interleaved.load(std::memory_order_relaxed) ? InterleavedPixels : 1;
    ComPtr<ID3D11Buffer> gameSettings;
    context->PSGetConstantBuffers(SettingsSlot, 1, gameSettings.GetAddressOf());
    {
        static std::chrono::steady_clock::time_point lastDraw{};
        static std::uint32_t drawCount = 0, mainDrawCount = 0;
        static float weatherCover = -1;
        const auto now = std::chrono::steady_clock::now();
        const float elapsed = lastDraw.time_since_epoch().count() && !weather::isGamePaused() ? std::chrono::duration<float>(now - lastDraw).count() : 0;
        const float seconds = std::min(elapsed, 0.1f);
        lastDraw = now;
        const float coverTarget = CoverOf(weather::state().requested.value_or(weather::Type::Sunny));
        weatherCover = weatherCover < 0 ? coverTarget : weatherCover + (coverTarget - weatherCover) * std::min(seconds / 30, 1.0f);
        // The game's clock sets the pace: normal time drifts them at the wind's own speed, faster time (a sleep, the cigar) faster, a
        // stopped clock not at all. A jump of the clock (set from the menu, or a mission's) is capped so they do not leap.
        // The ACC's clock does not advance, so there the wind follows real time, unless the game is paused; a longer stall
        // (a load or a menu) is capped so the deck does not leap.
        static float lastClock = -1;
        const auto sky = weather::state();
        float driftSeconds = atDome ? std::min(elapsed, 0.5f) : seconds;
        if (sky.available)
        {
            float passed = lastClock < 0 ? 0 : sky.clock - lastClock;
            if (passed < -SecondsPerDay / 2) passed += SecondsPerDay; // Past midnight
            if (!atDome) driftSeconds = seconds > 0 ? std::clamp(passed / NormalClockRate, 0.0f, seconds * MostClockSpeedUp) : 0;
            lastClock = sky.clock;
        }
        else lastClock = -1;
        const float travel = driftSeconds * CloudWindScale * WindOf(weather::state().requested.value_or(weather::Type::Sunny));
        // Main-view draws have their own phase so a mirror or other auxiliary draw does not skip one of the four pixels marched.
        const float cloudFrame = static_cast<float>((mainView ? mainDrawCount++ : drawCount++) % 1024);
        const ShaderSettings values{steps.load(std::memory_order_relaxed), coverage.load(std::memory_order_relaxed),
            size.load(std::memory_order_relaxed), shadow.load(std::memory_order_relaxed),
            travel * WindDirectionX, travel * WindDirectionZ, 1.0f, cloudFrame, weatherCover,
            static_cast<float>(marchScale), atDome ? 1.0f : 0.0f, static_cast<float>(interleave)};
        std::lock_guard lock(resourceMutex);
        if (settingsBuffer && !FAILED(write(context, settingsBuffer.Get(), values)))
        {
            auto* buffer = settingsBuffer.Get();
            context->PSSetConstantBuffers(SettingsSlot, 1, &buffer);

            // The drift: the change in the game's cloud offset since the last draw, at the slider's rate.
            if (windShader && windAccess)
            {
                ComPtr<ID3D11Buffer> material, object;
                context->PSGetConstantBuffers(4, 1, material.GetAddressOf());
                context->PSGetConstantBuffers(5, 1, object.GetAddressOf());
                SavedComputeState saved(context, {.buffers = 8, .accesses = 1});
                ID3D11Buffer* const buffers[8]{nullptr, nullptr, nullptr, nullptr, material.Get(), object.Get(), nullptr, buffer};
                context->CSSetConstantBuffers(0, 8, buffers);
                auto* access = windAccess.Get();
                context->CSSetUnorderedAccessViews(0, 1, &access, nullptr);
                context->CSSetShader(windShader.Get(), nullptr, 0);
                context->Dispatch(1, 1, 1);
            }
        }
    }
    ID3D11ShaderResourceView* gameWind = nullptr;
    context->PSGetShaderResources(WindSlot, 1, &gameWind);
    auto* windRead = windView.Get();
    context->PSSetShaderResources(WindSlot, 1, &windRead);

    // The 3D noise replaces whatever the game had at the slot for the draw and the sky capture.
    ID3D11ShaderResourceView* gameNoise = nullptr;
    context->PSGetShaderResources(CloudNoiseSlot, 1, &gameNoise);
    auto* noise = noiseView.Get();
    context->PSSetShaderResources(CloudNoiseSlot, 1, &noise);
    ID3D11SamplerState* gameSampler = nullptr;
    context->PSGetSamplers(NoiseSamplerSlot, 1, &gameSampler);
    auto* sampler = noiseSampler.Get();
    context->PSSetSamplers(NoiseSamplerSlot, 1, &sampler);
    ID3D11ShaderResourceView* gameSky = nullptr;
    context->PSGetShaderResources(SkyParametersSlot, 1, &gameSky);
    auto* sky = atmosphere::skyParametersView();
    context->PSSetShaderResources(SkyParametersSlot, 1, &sky);

    // The main view: over the whole scene, reading its depth, so the clouds meet the terrain, the aircraft and the eye.
    // Anything else (a mirror) keeps the dome, drawn as the game does, without the depth.
    if (screenVertex && mainView)
    {
        performance::Timed timed(context, performance::Pass::CloudShadow);
        // Only the rays read the map: without them the ground keeps the game's own cloud shadows.
        if (ray_tracing::active()) renderShadowMap(context);
        else shadowDrawn.store(false, std::memory_order_relaxed);
        timed.next(performance::Pass::Clouds);
        context->PSSetShader(pixel.Get(), nullptr, 0);
        if (!drawAtHalfSize(context, marchScale, interleave))
        {
            static bool noted{};
            if (!noted) log("Clouds: the half-size targets could not be made; the clouds are left out.");
            noted = true;
        }
        drawn.store(true, std::memory_order_relaxed);
    }
    else context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
    // The rays see the sky the player sees: capture the dome draw too, with the add-on's pixel shader still bound. Not the dome's
    // own draw: its vertex shader's outputs are not the cloud draw's, which the pixel shader reads.
    if (!atDome) sky_capture::capture(context, call);
    ID3D11ShaderResourceView* noShadow = nullptr;
    context->PSSetShaderResources(CloudShadowSlot, 1, &noShadow);
    context->PSSetShaderResources(CloudNoiseSlot, 1, &gameNoise);
    if (gameNoise) gameNoise->Release();
    context->PSSetSamplers(NoiseSamplerSlot, 1, &gameSampler);
    if (gameSampler) gameSampler->Release();
    context->PSSetShaderResources(SkyParametersSlot, 1, &gameSky);
    if (gameSky) gameSky->Release();
    context->PSSetShaderResources(WindSlot, 1, &gameWind);
    if (gameWind) gameWind->Release();
    context->PSSetShader(gamePixel.Get(), nullptr, 0);
    context->PSSetConstantBuffers(SettingsSlot, 1, gameSettings.GetAddressOf());

    return true;
}
}
