// Direct lighting on Direct3D 11; direct_lighting.hpp describes it.
#include "features/direct_lighting/direct_lighting.hpp"

#include "d3d11_helpers.hpp"
#include "features/direct_lighting/direct_lighting_shaders.hpp"
#include "log.hpp"
#include "passes/ray_tracing/ray_tracing.hpp"
#include "passes/ray_tracing/shaders/gi_shared.h"
#include "performance.hpp"

#include <algorithm>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace phantom_fx::direct_lighting
{
namespace
{
using Microsoft::WRL::ComPtr;

struct MaskParameters
{
    std::uint32_t tile, padding[3];
};

std::atomic<bool> wanted{}, pipelineFailed{};

// ---- Direct3D, guarded by resourceMutex ----
std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11ComputeShader> maskShader;
ComPtr<ID3D11VertexShader> fullScreenShader;
ComPtr<ID3D11PixelShader> lampShader;
ComPtr<ID3D11Buffer> maskParameters;
ComPtr<ID3D11SamplerState> maskSampler;
ComPtr<ID3D11BlendState> added;
// The masks' atlas: GI_LAMP_MASK_TILES tiles across, shared with Direct3D 12.
ComputeTexture maskAtlas;

// Makes the shaders once from their precompiled bytecode (compiled from source in a dev build); call with resourceMutex held. Returns false when they are unavailable.
bool ensurePipeline()
{
    if (lampShader) return true;
    if (!device || pipelineFailed) return false;

    try
    {
        maskShader = computeShader(device.Get(), shaders::MaskCopy, "light-masks");
        maskParameters = makeConstantBuffer(device.Get(), sizeof(MaskParameters), "Creating the masks' constants");
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        check(device->CreateSamplerState(&sampler, maskSampler.ReleaseAndGetAddressOf()), "Creating the masks' sampler");

        fullScreenShader = vertexShader(device.Get(), shaders::FullScreen, "light-full-screen");
        // Added as the game adds its lights' light, its alpha (the lights' shadow share) kept.
        D3D11_BLEND_DESC adding{};
        adding.RenderTarget[0].BlendEnable = TRUE;
        adding.RenderTarget[0].SrcBlend = adding.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        adding.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
        adding.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        adding.RenderTarget[0].BlendOp = adding.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        adding.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        check(device->CreateBlendState(&adding, added.ReleaseAndGetAddressOf()), "Creating the lamps' blend");
        // Last, so it marks a complete pipeline.
        lampShader = pixelShader(device.Get(), shaders::AddLampLight, "light-add-lamp-light");
        return true;
    }
    catch (const std::exception& error)
    {
        pipelineFailed = true;
        log(std::string("Direct lighting is unavailable: ") + error.what());
        return false;
    }
}

// The masks' tiles into the atlas; call with resourceMutex held.
void copyMasks(ID3D11DeviceContext* immediate, const std::vector<ID3D11ShaderResourceView*>& masks)
{
    if (!maskAtlas.texture)
        maskAtlas = makeComputeTexture(device.Get(), GI_LAMP_MASK_TILES * GI_LAMP_MASK_SIZE, GI_LAMP_MASK_SIZE, DXGI_FORMAT_R8G8B8A8_UNORM,
            "Creating the masks' atlas", SharedWithD3D12);

    const SavedComputeState saved(immediate, {.buffers = 1, .views = 1, .accesses = 1, .samplers = 1});
    immediate->CSSetShader(maskShader.Get(), nullptr, 0);
    immediate->CSSetConstantBuffers(0, 1, maskParameters.GetAddressOf());
    immediate->CSSetSamplers(0, 1, maskSampler.GetAddressOf());
    immediate->CSSetUnorderedAccessViews(0, 1, maskAtlas.access.GetAddressOf(), nullptr);
    for (std::uint32_t tile = 0; tile < masks.size(); ++tile)
    {
        check(write(immediate, maskParameters.Get(), MaskParameters{tile}), "Writing the masks' constants");
        immediate->CSSetShaderResources(0, 1, &masks[tile]);
        immediate->Dispatch(groups(GI_LAMP_MASK_SIZE), groups(GI_LAMP_MASK_SIZE), 1);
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
    std::lock_guard lock(resourceMutex);
    maskShader.Reset();
    fullScreenShader.Reset();
    lampShader.Reset();
    maskParameters.Reset();
    maskSampler.Reset();
    added.Reset();
    maskAtlas = {};
    device.Reset();
    pipelineFailed = false;
}

void configure(const Configuration& configuration) noexcept
{
    const bool on = configuration.effects.runs(Effect::DirectLighting);
    wanted = on;
    if (!on) return;

    std::lock_guard lock(resourceMutex);
    ensurePipeline();
}

Health health()
{
    if (!wanted) return {};
    if (pipelineFailed) return Health::unavailable("Direct lighting is unavailable (see PhantomFX.log).");
    auto tracing = ray_tracing::health();
    if (tracing.kind == Health::Kind::Fine && !ray_tracing::isDirectLighting()) return Health::waiting("Waiting for the first traced light.");

    return tracing;
}

ID3D11Texture2D* packMasks(ID3D11DeviceContext* immediate, std::span<local_lights::TracedLight> lights) noexcept
{
    try
    {
        // The atlas's masks in tile order, and each light's tile, from 1.
        std::vector<ID3D11ShaderResourceView*> masks;
        std::vector<ComPtr<ID3D11Resource>> textures;
        std::vector<std::uint32_t> tiles(lights.size());
        std::size_t unmasked{};
        for (std::size_t i = 0; i < lights.size(); ++i)
        {
            if (!lights[i].mask) continue;

            const auto texture = resourceOf(lights[i].mask.Get());
            const auto found = std::ranges::find(textures, texture);
            if (found != textures.end()) tiles[i] = static_cast<std::uint32_t>(found - textures.begin()) + 1;
            else if (masks.size() < GI_LAMP_MASK_TILES)
            {
                masks.push_back(lights[i].mask.Get());
                textures.push_back(texture);
                tiles[i] = static_cast<std::uint32_t>(masks.size());
            }
            else ++unmasked;
        }

        if (masks.empty()) return nullptr;

        if (unmasked)
            logOnce("Direct lighting: more than " + std::to_string(GI_LAMP_MASK_TILES) + " masks in a frame; " + std::to_string(unmasked)
                + " masked spots past them are lit unmasked.");

        std::lock_guard lock(resourceMutex);
        if (!ensurePipeline()) return nullptr;

        copyMasks(immediate, masks);
        for (std::size_t i = 0; i < lights.size(); ++i) lights[i].light.maskTile = tiles[i];

        return maskAtlas.texture.Get();
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Direct lighting: the masked spots are lit unmasked: ") + error.what());
        return nullptr;
    }
}

bool addLampLight(ID3D11DeviceContext* immediate, ID3D11RenderTargetView* diffuse, ID3D11RenderTargetView* specular) noexcept
{
    try
    {
        const auto [width, height] = sizeOf(diffuse);
        const auto lamps = ray_tracing::lampLight(width, height);
        if (!lamps) return false;

        std::lock_guard lock(resourceMutex);
        if (!ensurePipeline()) return false;

        const performance::Timed timed(immediate, performance::Pass::AddDirectLighting);
        ID3D11RenderTargetView* targets[]{diffuse, specular};
        ID3D11ShaderResourceView* inputs[]{lamps->diffuse, lamps->specular};
        const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        immediate->IASetInputLayout(nullptr);
        immediate->VSSetShader(fullScreenShader.Get(), nullptr, 0);
        immediate->GSSetShader(nullptr, nullptr, 0);
        immediate->PSSetShader(lampShader.Get(), nullptr, 0);
        immediate->PSSetShaderResources(0, 2, inputs);
        immediate->OMSetRenderTargets(2, targets, nullptr);
        immediate->OMSetBlendState(added.Get(), nullptr, 0xFFFFFFFF);
        immediate->RSSetState(nullptr);
        immediate->RSSetViewports(1, &viewport);
        immediate->Draw(3, 0);
        ID3D11ShaderResourceView* unbound[2]{};
        immediate->PSSetShaderResources(0, 2, unbound);

        return true;
    }
    catch (...)
    {
        return false;
    }
}
}
