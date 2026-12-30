// The sun's ray-traced shadows; gi_shadow.hpp describes them, with NVIDIA's NRD SIGMA shadow denoiser
// (shadow_denoiser.cpp).
#include "features/ray_traced_shadows/gi_shadow.hpp"

namespace phantom_fx::gi_shadow
{
namespace
{
using gi_d3d12::groups;
using gi_d3d12::Kernel;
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
}

void Shadows::describe(gi_d3d12::Descriptors& d, std::uint32_t parity, ID3D12Resource* output) const
{
    const auto now = parity, last = 1 - parity;
    d.outputTexture(binding::Shadow_Penumbra, penumbra.Get(), DXGI_FORMAT_R16_FLOAT);
    d.outputTexture(binding::Shadow_ViewZ, viewZ[now].Get(), DXGI_FORMAT_R32_FLOAT);
    d.outputTexture(binding::Shadow_LastViewZ, viewZ[last].Get(), DXGI_FORMAT_R32_FLOAT);
    d.outputTexture(binding::Shadow_Motion, motion.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    d.outputTexture(binding::Shadow_NormalRoughness, normalRoughness.Get(), DXGI_FORMAT_R10G10B10A2_UNORM);
    d.outputTexture(binding::Shadow_Denoised, denoised.Get(), DXGI_FORMAT_R16_FLOAT);
    d.outputTexture(binding::Shadow_Output, output, DXGI_FORMAT_R16_FLOAT);
}

void Shadows::record(gi_d3d12::Recorder& r, std::uint32_t parity, const shadow_denoiser::Camera& camera, std::uint32_t frameSlot,
    const std::array<float, 3>& sunDirection, bool forReconstruction, bool multipleRays)
{
    r.mark("shadow rays", performance::Pass::SunShadowRays);
    r.dispatch(multipleRays ? Kernel::TraceSunShadowsMulti : Kernel::TraceSunShadows, groups(renderWidth, 8), groups(renderHeight, 4));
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

void Shadows::dispatchRaysForReconstruction(gi_d3d12::Recorder& r, bool multipleRays)
{
    r.dispatch(multipleRays ? Kernel::TraceSunShadowsMulti : Kernel::TraceSunShadows, groups(renderWidth, 8), groups(renderHeight, 4));
    sigmaFresh = true;
}
}
