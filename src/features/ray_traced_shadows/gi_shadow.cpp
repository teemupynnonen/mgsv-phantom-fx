// The sun's ray-traced shadows; gi_shadow.hpp describes them. The default denoiser is NVIDIA's NRD SIGMA
// shadow denoiser (shadow_denoiser.cpp); the old AMD FidelityFX Shadow Denoiser (FidelityFX SDK 1.1.4,
// gi_shadow_ffx.hlsl and gi_shadow_filter.hlsl) stays beside it for live comparison.
#include "features/ray_traced_shadows/gi_shadow.hpp"

namespace phantom_fx::gi_shadow
{
namespace
{
using gi_d3d12::groups;
using gi_d3d12::Kernel;

// The FidelityFX denoiser's tiles: the ray masks' 8x4 pixels, the tile classification's 8x8.
constexpr UINT MaskTileWidth = 8, MaskTileHeight = 4, Tile = 8;
}

Shadows::Shadows(ID3D12Device* device, UINT width, UINT height) : renderWidth(width), renderHeight(height)
{
    const auto texture = [&](DXGI_FORMAT format, const char* what) {
        return gi_d3d12::createTexture(device, width, height, format, 1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, what);
    };

    penumbra = texture(DXGI_FORMAT_R16_FLOAT, "Creating the shadow penumbra");
    motion = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the shadow motion");
    normalRoughness = texture(DXGI_FORMAT_R10G10B10A2_UNORM, "Creating the shadow normals");
    denoised = texture(DXGI_FORMAT_R16_FLOAT, "Creating the denoised shadow");
    for (int i = 0; i < 2; ++i) viewZ[i] = texture(DXGI_FORMAT_R32_FLOAT, "Creating the shadow view depth");
    denoiser = std::make_unique<shadow_denoiser::Denoiser>(device, width, height);

    const std::uint64_t maskTiles = std::uint64_t{groups(width, MaskTileWidth)} * groups(height, MaskTileHeight);
    const std::uint64_t tiles = std::uint64_t{groups(width, Tile)} * groups(height, Tile);
    masks = gi_d3d12::createStorage(device, maskTiles * 4, "Creating the shadow rays' masks");
    metadata = gi_d3d12::createStorage(device, tiles * 4, "Creating the shadow tiles");
    reprojection = texture(DXGI_FORMAT_R16G16_FLOAT, "Creating the shadow denoiser's reprojection");
    history = texture(DXGI_FORMAT_R16G16_FLOAT, "Creating the shadow history");
    for (int i = 0; i < 2; ++i)
    {
        moments[i] = texture(DXGI_FORMAT_R11G11B10_FLOAT, "Creating the shadow moments");
        depths[i] = texture(DXGI_FORMAT_R32_FLOAT, "Creating the shadow depth");
    }
}

void Shadows::fill(gi::GIFrameConstants& constants, bool ffx)
{
    if (ffx != lastFfx)
    {
        lastFfx = ffx;
        ffxFresh = sigmaFresh = true;
    }
    constants.shadowParams.w = ffxFresh ? 1.0f : 0.0f;
}

void Shadows::describe(gi_d3d12::Descriptors& d, std::uint32_t parity, ID3D12Resource* output, bool ffx) const
{
    const auto now = parity, last = 1 - parity;
    if (ffx)
    {
        const auto maskTiles = std::uint64_t{groups(renderWidth, MaskTileWidth)} * groups(renderHeight, MaskTileHeight);
        const auto tiles = std::uint64_t{groups(renderWidth, Tile)} * groups(renderHeight, Tile);
        d.outputBuffer(binding::Shadow_Masks, masks.Get(), 4, maskTiles);
        d.outputBuffer(binding::Shadow_TileMetadata, metadata.Get(), 4, tiles);
        d.outputTexture(binding::Shadow_Reprojection, reprojection.Get(), DXGI_FORMAT_R16G16_FLOAT);
        d.outputTexture(binding::Shadow_History, history.Get(), DXGI_FORMAT_R16G16_FLOAT);
        d.outputTexture(binding::Shadow_Moments.at(0), moments[now].Get(), DXGI_FORMAT_R11G11B10_FLOAT);
        d.outputTexture(binding::Shadow_Moments.at(1), moments[last].Get(), DXGI_FORMAT_R11G11B10_FLOAT);
        d.outputTexture(binding::Shadow_Depths.at(0), depths[now].Get(), DXGI_FORMAT_R32_FLOAT);
        d.outputTexture(binding::Shadow_Depths.at(1), depths[last].Get(), DXGI_FORMAT_R32_FLOAT);
    }
    else
    {
        d.outputTexture(binding::Shadow_Penumbra, penumbra.Get(), DXGI_FORMAT_R16_FLOAT);
        d.outputTexture(binding::Shadow_ViewZ, viewZ[now].Get(), DXGI_FORMAT_R32_FLOAT);
        d.outputTexture(binding::Shadow_LastViewZ, viewZ[last].Get(), DXGI_FORMAT_R32_FLOAT);
        d.outputTexture(binding::Shadow_Motion, motion.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
        d.outputTexture(binding::Shadow_NormalRoughness, normalRoughness.Get(), DXGI_FORMAT_R10G10B10A2_UNORM);
        d.outputTexture(binding::Shadow_Denoised, denoised.Get(), DXGI_FORMAT_R16_FLOAT);
    }
    d.outputTexture(binding::Shadow_Output, output, DXGI_FORMAT_R16_FLOAT);
}

void Shadows::record(gi_d3d12::Recorder& r, std::uint32_t parity, const shadow_denoiser::Camera& camera, std::uint32_t frameSlot,
    const std::array<float, 3>& sunDirection, bool forReconstruction, bool ffx)
{
    r.mark("shadow rays", performance::Pass::SunShadowRays);
    if (ffx)
    {
        r.dispatch(Kernel::TraceSunShadowsFFX, groups(renderWidth, MaskTileWidth), groups(renderHeight, MaskTileHeight));
        r.barrier();
        if (forReconstruction)
        {
            ffxFresh = true;
            return;
        }

        // The temporal pass, then three spatial passes 1, 2 and 4 pixels apart.
        r.mark("shadow denoiser", performance::Pass::SunShadowDenoiser);
        r.dispatch(Kernel::ClassifyShadowTilesFFX, groups(renderWidth, Tile), groups(renderHeight, Tile));
        r.barrier();
        for (std::uint32_t pass = 0; pass < 3; ++pass)
        {
            r.dispatch(Kernel::FilterShadowsFFX, groups(renderWidth, Tile), groups(renderHeight, Tile), {pass, 1u << pass});
            r.barrier();
        }
        ffxFresh = false;
        return;
    }

    r.dispatch(Kernel::TraceSunShadows, groups(renderWidth, 8), groups(renderHeight, 4));
    r.barrier();
    if (forReconstruction)
    {
        sigmaFresh = true;
        return;
    }

    r.mark("shadow denoiser", performance::Pass::SunShadowDenoiser);
    shadow_denoiser::Camera frameCamera = camera;
    frameCamera.restart = frameCamera.restart || sigmaFresh;
    denoiser->record(r.commands(), frameCamera,
        {penumbra.Get(), normalRoughness.Get(), viewZ[parity].Get(), motion.Get(), denoised.Get()}, frameSlot, sunDirection);
    r.rebind();
    sigmaFresh = false;

    // NRD's SIGMA output is packed (square root); the sun pass reads the shadow itself.
    r.dispatch(Kernel::UnpackShadow, groups(renderWidth, 8), groups(renderHeight, 8));
    r.barrier();
}

void Shadows::dispatchRaysForReconstruction(gi_d3d12::Recorder& r, bool ffx)
{
    if (ffx)
    {
        r.dispatch(Kernel::TraceSunShadowsFFX, groups(renderWidth, MaskTileWidth), groups(renderHeight, MaskTileHeight));
        ffxFresh = true;
    }
    else
    {
        r.dispatch(Kernel::TraceSunShadows, groups(renderWidth, 8), groups(renderHeight, 4));
        sigmaFresh = true;
    }
}
}
