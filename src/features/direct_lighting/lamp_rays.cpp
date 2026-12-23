// Direct lighting on Direct3D 12; lamp_rays.hpp describes it.
#include "features/direct_lighting/lamp_rays.hpp"

#include "performance.hpp"

namespace phantom_fx::lamp_rays
{
using gi_d3d12::groups;
using gi_d3d12::Kernel;

void describe(gi_d3d12::Descriptors& d, const Textures& textures)
{
    if (textures.guideNormals) d.texture(binding::Guide_NormalRoughness, textures.guideNormals, DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (textures.lampMasks) d.texture(binding::LampMasks, textures.lampMasks, DXGI_FORMAT_R8G8B8A8_UNORM);
    if (textures.guideMaterial) d.texture(binding::Guide_Material, textures.guideMaterial, DXGI_FORMAT_R8G8B8A8_UNORM);
    if (textures.guideLobe) d.texture(binding::Guide_Lobe, textures.guideLobe, DXGI_FORMAT_R8G8B8A8_UNORM);
    if (textures.specularTable) d.texture(binding::SpecularTable, textures.specularTable, DXGI_FORMAT_R8G8B8A8_UNORM);
    if (textures.lampDiffuse) d.outputTexture(binding::LampDiffuse, textures.lampDiffuse, DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (textures.lampSpecular) d.outputTexture(binding::LampSpecular, textures.lampSpecular, DXGI_FORMAT_R16G16B16A16_FLOAT);
}

void dispatchLamps(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.dispatch(Kernel::TraceLampLight, groups(width, 8), groups(height, 8));
}

void recordLampDenoiseApply(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.dispatch(Kernel::ApplyLampDenoise, groups(width, 8), groups(height, 8));
    r.barrier();
}

void recordLamps(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.mark("direct lighting lamps", performance::Pass::LampLight);
    dispatchLamps(r, width, height);
    r.barrier();
}
}
