// The light's passes; gi_light.hpp describes them, gi_light.hlsl holds them.
#include "features/global_illumination/gi_light.hpp"

#include <algorithm>
#include <cmath>

namespace phantom_fx::gi_light
{
namespace
{
using gi_d3d12::groups;
using gi_d3d12::Kernel;

// SHaRC's suggested size: 144 MiB in its three buffers.
constexpr std::uint32_t CacheCells = 1u << 22, CacheCellsPerGroup = 256;
// Cells of up to 32 render pixels on screen, no smaller than 10 cm.
constexpr float CacheCellPixels = 32, CacheMinCellSize = 0.1f;
// SHaRC's compact keys hold 8 bits of a cell's position: past this scale, two cells of one distance could share a key.
constexpr float CacheMaxSceneScale = 64;
// They repeat every 256 cells, 25.6 m for the smallest: after a longer jump of the eye than this, metres, a cell kept from
// before it could pass for one here.
constexpr float CacheMaxEyeJump = 5;
// SHaRC sums light in whole steps of 1 / this, rounded down: the light by night is far under its usual 1 / 1000.
constexpr float CacheRadianceScale = 1e5f;
constexpr std::uint32_t CacheKeptFrames = 50;
// A path for each block of 4 x 4 render pixels, as NVIDIA's path tracing sample has it.
constexpr std::uint32_t CachePathPixels = 4;
}

Light::Light(ID3D12Device* device, UINT width, UINT height, bool isPerRenderPixel)
    : renderWidth(width), renderHeight(height), lightWidth(isPerRenderPixel ? width : (width + 1) / 2),
      lightHeight(isPerRenderPixel ? height : (height + 1) / 2), rayCount(lightWidth * lightHeight)
{
    if (!isPerRenderPixel) denoiser.emplace(device, lightWidth, lightHeight);

    const auto texture = [&](DXGI_FORMAT format, const char* what) {
        return gi_d3d12::createTexture(device, lightWidth, lightHeight, format, 1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, what);
    };
    // Only the denoiser and the light grid's render pixel picks read these: a texel each for Ray Reconstruction.
    const auto denoiserTexture = [&](DXGI_FORMAT format, const char* what) {
        return isPerRenderPixel ? gi_d3d12::createTexture(device, 1, 1, format, 1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, what) : texture(format, what);
    };
    const auto buffer = [&](std::uint64_t bytes, const char* what) { return gi_d3d12::createStorage(device, bytes, what); };

    normalRoughness = denoiserTexture(DXGI_FORMAT_R10G10B10A2_UNORM, "Creating the light's normals");
    motion = denoiserTexture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the light's motion");
    for (int i = 0; i < 2; ++i)
    {
        viewZ[i] = denoiserTexture(DXGI_FORMAT_R32_FLOAT, "Creating the light's view depth");
        noisy[i] = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the light's rays");
        denoised[i] = denoiserTexture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the denoised light");
    }
    partial = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the rays' own light");
    path = texture(DXGI_FORMAT_R32G32_UINT, "Creating the rays' directions");
    pick = denoiserTexture(DXGI_FORMAT_R8_UINT, "Creating the light's samples");
    validation = denoiserTexture(DXGI_FORMAT_R8G8B8A8_UNORM, "Creating the denoiser's validation layer");

    cacheKeys = buffer(std::uint64_t{CacheCells} * 4, "Creating the light cache");
    cacheAdded = buffer(std::uint64_t{CacheCells} * 16, "Creating the light cache's new light");
    cacheLight = buffer(std::uint64_t{CacheCells} * 16, "Creating the light cache's light");
    lightHits = buffer(std::uint64_t{rayCount} * LIGHT_HIT_QUEUES * 16, "Creating the light's hits to shade");
    lightHitPixels = buffer(std::uint64_t{rayCount} * LIGHT_HIT_QUEUES * 4, "Creating the light's hits' pixels");
    foliageKeys = buffer(std::uint64_t{GI_FOLIAGE_MEMORY_SLOTS} * 4, "Creating the foliage memory's keys");
    foliageTouched = buffer(std::uint64_t{GI_FOLIAGE_MEMORY_SLOTS} * 4, "Creating the foliage memory's ages");
    foliageAdded = buffer(std::uint64_t{GI_FOLIAGE_MEMORY_SLOTS} * 16, "Creating the foliage memory's new light");
    foliageLight = buffer(std::uint64_t{GI_FOLIAGE_MEMORY_SLOTS} * 8, "Creating the foliage memory's light");
}

void Light::fill(gi::GIFrameConstants& constants, float verticalFov, float cacheFrames)
{
    const std::array eye{constants.eye.x, constants.eye.y, constants.eye.z};
    pendingEye = eye;
    emptiesCache = lastEye && std::hypot(eye[0] - (*lastEye)[0], eye[1] - (*lastEye)[1], eye[2] - (*lastEye)[2]) > CacheMaxEyeJump;

    // A cell at distance d is between d / 2 and d over the scene scale wide.
    const float height = static_cast<float>(renderHeight), width = static_cast<float>(renderWidth);
    const float cellAngle = std::tan(verticalFov * CacheCellPixels * std::max(1.0f / height, height / (width * width)));
    const float sceneScale = std::min(1.0f / cellAngle, CacheMaxSceneScale);
    // SHaRC's nearest level is 1: the bias makes its cells the smallest.
    const float levelBias = 1.0f - std::log2(CacheMinCellSize * sceneScale);
    constants.lightLayout = {lightWidth, lightHeight, rayCount, 0};
    constants.lightCacheGrid = {sceneScale, levelBias, CacheRadianceScale, emptiesCache ? 1.0f : 0.0f};
    constants.lightCache = {CacheCells, static_cast<std::uint32_t>(std::max(cacheFrames, 1.0f)), CacheKeptFrames, cachePathStride()};
}

std::uint32_t Light::cachePathStride() const
{
    return isPerRenderPixel() ? CachePathPixels : CachePathPixels / 2;
}

void Light::describe(gi_d3d12::Descriptors& d, std::uint32_t parity) const
{
    const auto now = parity, last = 1 - parity;
    d.outputTexture(binding::Light_ViewZ, viewZ[now].Get(), DXGI_FORMAT_R32_FLOAT);
    d.outputTexture(binding::Light_NormalRoughness, normalRoughness.Get(), DXGI_FORMAT_R10G10B10A2_UNORM);
    d.outputTexture(binding::Light_Motion, motion.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    d.outputTexture(binding::Light_Noisy.at(0), noisy[0].Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    d.outputTexture(binding::Light_Noisy.at(1), noisy[1].Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    d.outputTexture(binding::Light_Denoised.at(0), denoised[0].Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    d.outputTexture(binding::Light_Denoised.at(1), denoised[1].Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    d.outputTexture(binding::Light_Partial, partial.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT);
    d.outputTexture(binding::Light_Path, path.Get(), DXGI_FORMAT_R32G32_UINT);
    d.outputBuffer(binding::LightCache_Keys, cacheKeys.Get(), 4, CacheCells);
    d.outputBuffer(binding::LightCache_Added, cacheAdded.Get(), 16, CacheCells);
    d.outputBuffer(binding::LightCache_Light, cacheLight.Get(), 16, CacheCells);
    d.outputBuffer(binding::Light_Hits, lightHits.Get(), 16, std::uint64_t{rayCount} * LIGHT_HIT_QUEUES);
    d.outputBuffer(binding::Light_HitPixels, lightHitPixels.Get(), 4, std::uint64_t{rayCount} * LIGHT_HIT_QUEUES);
    d.outputTexture(binding::Light_LastViewZ, viewZ[last].Get(), DXGI_FORMAT_R32_FLOAT);
    d.outputBuffer(binding::FoliageMemory_Keys, foliageKeys.Get(), 4, GI_FOLIAGE_MEMORY_SLOTS);
    d.outputBuffer(binding::FoliageMemory_Touched, foliageTouched.Get(), 4, GI_FOLIAGE_MEMORY_SLOTS);
    d.outputBuffer(binding::FoliageMemory_Added, foliageAdded.Get(), 4, std::uint64_t{GI_FOLIAGE_MEMORY_SLOTS} * 4);
    d.outputBuffer(binding::FoliageMemory_Light, foliageLight.Get(), 8, GI_FOLIAGE_MEMORY_SLOTS);
    d.outputTexture(binding::Light_Pick, pick.Get(), DXGI_FORMAT_R8_UINT);
    d.outputTexture(binding::Light_Validation, validation.Get(), DXGI_FORMAT_R8G8B8A8_UNORM);
}

void Light::record(gi_d3d12::Recorder& r, std::uint32_t parity, const gi_denoiser::Camera& camera, std::uint32_t frameSlot,
    bool isValidationShown, const std::function<void()>& alongsideRays)
{
    const auto now = std::chrono::steady_clock::now();
    if (lastRecord)
    {
        // NRD's low-pass filter, a fifth of a second; pauses (menus, loading) are left out.
        const double frame = std::chrono::duration<double, std::milli>(now - *lastRecord).count();
        const double samples = 0.2 * 1000.0 / smoothedFrameMilliseconds;
        if (frame < 250.0) smoothedFrameMilliseconds += (frame - smoothedFrameMilliseconds) / (1.0 + samples);
    }
    lastRecord = now;
    if (pendingEye)
    {
        lastEye = pendingEye;
        pendingEye.reset();
    }

    const auto lightPixels = [&](Kernel kernel) {
        r.dispatch(kernel, groups(lightWidth, 8), groups(lightHeight, 8));
        r.barrier();
    };

    r.mark("guides", performance::Pass::GiRays);
    r.dispatch(Kernel::ClearCounters, 1);
    r.barrier();
    // The denoiser's guides, and which render pixel of its 2 x 2 a light pixel samples: none for Ray Reconstruction.
    if (denoiser) lightPixels(Kernel::PrepareGuides);

    // A frame that empties the cache fills none of it: its rays work out their bounces' light themselves.
    if (!emptiesCache)
    {
        r.mark("light cache: paths", performance::Pass::GiRays);
        const auto stride = cachePathStride();
        r.dispatch(Kernel::UpdateLightCache, groups(lightWidth, 8 * stride), groups(lightHeight, 8 * stride));
        r.barrier();
    }
    r.mark("light cache: resolve", performance::Pass::GiRays);
    r.dispatch(Kernel::ResolveLightCache, groups(CacheCells, CacheCellsPerGroup));
    r.barrier();

    r.mark("rays and their hits' light", performance::Pass::GiRays);
    // No barrier between the rays and what runs alongside them: each dispatch's last waves leave most of the GPU
    // idle, which the others fill. The hits the rays hand off are lit in full waves after them; the albedos the hits
    // read are learned after that.
    r.dispatch(Kernel::TraceLight, groups(lightWidth, 8), groups(lightHeight, 8));
    if (alongsideRays) alongsideRays();
    r.barrier();
    // One queue after the other: both may write the same light pixel.
    for (std::uint32_t queue = 0; queue < LIGHT_HIT_QUEUES; ++queue) r.indirect(Kernel::ShadeLightHits, GI_COUNTER_SHADED_HITS + queue, 64, {queue});
    r.dispatch(Kernel::LearnAlbedo, groups(std::uint64_t{groups(lightWidth, 16)} * groups(lightHeight, 16), 64));
    r.barrier();

    r.mark("foliage memory", performance::Pass::GiRays);
    lightPixels(Kernel::ResolveLight);
    // The foliage memory takes the frame's light; its empty slots return at once.
    r.dispatch(Kernel::UpdateFoliageMemory, groups(GI_FOLIAGE_MEMORY_SLOTS, 64));
    r.barrier();

    if (denoiser)
    {
        r.mark("denoiser", performance::Pass::GiDenoiser);
        denoiser->record(r.commands(), camera, {motion.Get(), normalRoughness.Get(), viewZ[parity].Get(), noisy[0].Get(), noisy[1].Get(),
            denoised[0].Get(), denoised[1].Get(), isValidationShown ? validation.Get() : nullptr}, frameSlot,
            static_cast<float>(1000.0 / smoothedFrameMilliseconds));
        r.rebind();
    }

    r.mark("render size", performance::Pass::GiDenoiser);
    r.dispatch(Kernel::CompositeLight, groups(renderWidth, 8), groups(renderHeight, 8));
    r.barrier();
}
}
