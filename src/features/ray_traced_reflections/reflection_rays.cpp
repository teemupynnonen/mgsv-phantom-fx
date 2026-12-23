// Ray-traced reflections on Direct3D 12; reflection_rays.hpp describes it.
#include "features/ray_traced_reflections/reflection_rays.hpp"

#include "performance.hpp"

namespace phantom_fx::reflection_rays
{
using gi_d3d12::groups;
using gi_d3d12::Kernel;

void describe(gi_d3d12::Descriptors& d, const Textures& textures)
{
    if (textures.guideNormals) d.texture(binding::Guide_NormalRoughness, textures.guideNormals, DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (textures.guideSpecular) d.texture(binding::Guide_SpecularAlbedo, textures.guideSpecular, DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (textures.reflection) d.outputTexture(binding::Reflection, textures.reflection, DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (textures.reflectionDistance) d.outputTexture(binding::ReflectionDistance, textures.reflectionDistance, DXGI_FORMAT_R16_FLOAT);
    if (textures.reflectionMap) d.outputTexture(binding::ReflectionMap, textures.reflectionMap, DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (textures.surfaceDepth) d.texture(binding::SurfaceDepth, textures.surfaceDepth, DXGI_FORMAT_R32_FLOAT);
    if (textures.surfaceNormal) d.texture(binding::SurfaceNormal, textures.surfaceNormal, DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (textures.surfaceReflection) d.outputTexture(binding::SurfaceReflection, textures.surfaceReflection, DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (textures.forwardShadow) d.outputTexture(binding::ForwardShadow, textures.forwardShadow, DXGI_FORMAT_R16_FLOAT);
}

void recordReflections(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.mark("ray-traced reflections", performance::Pass::Reflections);
    r.dispatch(Kernel::TraceReflections, groups(width, 8), groups(height, 8));
    r.barrier();
}

void recordReflectionDenoisePrepare(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.dispatch(Kernel::PrepareReflectionDenoise, groups(width, 8), groups(height, 8));
    r.barrier();
}

void recordReflectionDenoiseApply(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.dispatch(Kernel::ApplyReflectionDenoise, groups(width, 8), groups(height, 8));
    r.barrier();
}

void recordSurfaceReflectionDenoisePrepare(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.dispatch(Kernel::PrepareSurfaceReflectionDenoise, groups(width, 8), groups(height, 8));
    r.barrier();
}

void recordSurfaceReflectionDenoiseApply(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.dispatch(Kernel::ApplySurfaceReflectionDenoise, groups(width, 8), groups(height, 8));
    r.barrier();
}

void recordSurfaceReflections(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.mark("glass reflections", performance::Pass::Reflections);
    r.dispatch(Kernel::TraceSurfaceReflections, groups(width, 8), groups(height, 8));
    r.barrier();
}
}
