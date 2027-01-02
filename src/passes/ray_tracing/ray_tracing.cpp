// The ray-traced scene's frame on Direct3D 11; ray_tracing.hpp describes the route.
#include "features/clouds/clouds.hpp"
#include "passes/ray_tracing/ray_tracing.hpp"

#include "camera.hpp"
#include "clock.hpp"
#include "command_list_notes.hpp"
#include "constant_capture.hpp"
#include "d3d11_helpers.hpp"
#include "dev_tools.hpp"
#if PHANTOM_FX_DEV_TOOLS
#include "dev/sprite_record.hpp"
#include "features/strand_hair/capture.hpp"
#endif
#include "features/global_illumination/gi_lighting.hpp"
#include "features/direct_lighting/lamp_rays.hpp"
#include "features/direct_lighting/direct_lighting.hpp"
#include "features/ray_traced_reflections/forward_surfaces.hpp"
#include "features/ray_traced_reflections/reflection_rays.hpp"
#include "features/ray_traced_reflections/reflections.hpp"
#include "features/ray_traced_reflections/sky_capture.hpp"
#include "features/ray_traced_lights/lamp_shadow_rays.hpp"
#include "features/ray_traced_lights/local_lights.hpp"
#include "features/sea/sea.hpp"
#include "features/strand_hair/render.hpp"
#include "frame_latch.hpp"
#include "game_constants.hpp"
#include "log.hpp"
#include "passes/indirect_light_pass.hpp"
#include "passes/ray_tracing/engine_scene.hpp"
#include "passes/ray_tracing/gi_inputs.hpp"
#include "passes/ray_tracing/gi_renderer.hpp"
#include "passes/ray_tracing/gi_textures.hpp"
#include "passes/ray_tracing/kick_traces.hpp"
#include "passes/ray_tracing/shaders/gi_shared.h"
#include "passes/ray_tracing/trace.hpp"
#include "performance.hpp"
#include "remaster/remaster.hpp"
#include "resource_dump.hpp"
#include "phantom_shaders/rt_guides.hpp"
#include "phantom_shaders/rt_pack.hpp"

#include <Windows.h>
#include <d3d11_4.h>
#include <wrl/client.h>
#include <DirectXPackedVector.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace phantom_fx::ray_tracing
{
using fxcore::FrameLatch;
namespace
{
using Microsoft::WRL::ComPtr;
using game_constants::SceneConstants;

struct Options
{
    kick_traces::Asked asked;
    // With the shadows: the game's shadow map adds its shadow near the camera, so the rays leave it cut-out
    // geometry without its texture there. Without, they take that geometry as letting half the sun through.
    bool withShadowMap{};
    bool usesMicromaps{}; // Read when the renderer starts: it needs another Direct3D 12 runtime
    int lightRays{4};   // The point and spot lights' shadow rays a pixel
    int sunRays{1};     // The sun's shadow rays a pixel: 1, 2 or 4
    float sunSize{0.53f}; // The sun's angular diameter for the shadows and the light's hits, in degrees
    int lightPixelRays{2}; // The light's rays a light pixel (a 2 x 2 of render pixels): 1, 2 or 4
    int reflectionRays{1}; // Reflections' rays a render pixel: 1, 2 or 4
    int lampRays{2}; // Lights direct lighting's lamps pick a render pixel, each with a shadow ray: 1, 2 or 4
    bool usesShortLightRays{true}; // The light's rays look LightRayReach metres (gi_renderer.cpp), not without end
    float lightCacheReach{4}; // Diagnostics: from how far a light ray's first hit takes its light from the cache, in cells (0: never)
    float hashMaxSamples{16};  // Diagnostics: the frames a cell of the cache averages over
    unsigned lightAblation{};  // Diagnostics: what the light's rays leave out, to time the rest (gi_light.hlsl)
    bool debugShadows{}; // Diagnostics: the shadow debug view and probe (shadowDebug, shadowProbe), with the shadows
    bool shadowStarts{}; // Diagnostics: the debug view shows where the shadow rays leave each pixel
    bool twoSidedShadows{}; // Diagnostics: every surface blocks rays towards lights from both sides, as until 2026-10-26
    bool mainViewCastsSun{}; // Diagnostics: a model's main-view-only meshes block the sun where it has a sun stand-in (GI_GEOMETRY_STOOD_IN)
    std::uint32_t standInLamps{}; // Diagnostics: sun stand-ins against lamp rays, 0 as shipped, 1 passed, 2 blocking (StopsShadowRay)
    gi_renderer::LightDebugView lightDebugView{}; // Diagnostics: over the image (lightDebug)

    bool logOften{};   // Diagnostics: the light's statistics logged every few frames (as each readback returns), not every ten seconds
    bool selfLit{true}; // Self-lit meshes light what is around them (Direct lighting's switch)
    bool tracesRoughHits{}; // In path-traced mode, a rough surface's reflection traces its hits' light, not the cache's
    bool pathTracedReflections{}; // Reflections continue through bounces; without, one ray and the light cache
};

// MotionBlurCameraVelocity reads the game's velocity for its moving meshes here, right after the
// G-buffer (docs/DEVELOPMENT.md, "Velocity").
constexpr UINT ObjectVelocitySlot = 3;

constexpr Shader PackCode{g_rt_pack, sizeof(g_rt_pack), "passes/ray_tracing/shaders/pack.cs.hlsl", "cs_5_0"};
constexpr Shader GuideCode{g_rt_guides, sizeof(g_rt_guides), "passes/ray_tracing/shaders/guides.cs.hlsl", "cs_5_0"};

struct PackParameters
{
    float view[3][4];
    std::uint32_t width, height, hasAlbedo, hasSpecular;
    std::uint32_t hasSea, hasStrands, padding[2];
};

struct GuideParameters
{
    float view[3][4];
    float projectionParam[4];
    float jitter[2];
    std::uint32_t width, height, hasAlbedo, hasSpecular, hasTables;
    float skyReflectionFloor;
    std::uint32_t hasSea, isReflecting, padding[2];
};

// The light the global illumination keeps in its caches is the game's before exposure, scaled by
// this: the game's auto-exposure changes quickly, and caches holding exposed light lagged behind it
// and overshot (a white screen). The output takes the frame's exposure (gi_renderer::Frame::outputScale).
constexpr float LightScale = 1.0f / 1024;
// The most radiance a self-lit mesh lights others with, in the game's units: the sun's light. Their intensities are set
// for how they look (up to 221,182, a bulb's bloom); their rooms are lit by the lamps placed beside them.
constexpr float MostEmission = 20000;
// The share of that intensity a self-lit mesh lights others with; 0.003 showed no difference in play, and the full value was a little strong.
constexpr float SelfLitShare = 0.5f;

// The sky's light as PsWork holds it, before exposure, and the exposure the pass had; whether the
// probe's light stands in for it (the game gave no sky).
struct Sky
{
    std::array<std::array<float, 16>, 3> matrices{};
    float exposure{};
    bool fromProbe{};
};

// The sun's colour before exposure (cPSLight c1), and the exposure the sun pass had.
struct Sun
{
    std::array<float, 3> direction{}, color{};
    float exposure{};
    float skyReflectionFloor{}; // cPSLight c2.z
};

// What a deferred context, then its command list, recorded that the kick and the wait need.
struct Notes
{
    bool kick{}, wait{};
    ComPtr<ID3D11ShaderResourceView> depth, normals, albedo, velocity;
    std::optional<Sky> sky;
    std::optional<Sun> sun;
    // The game's shadow map range from the sun pass inside it: cPSLight c8.x, c8.y, c6.x, and 1.
    std::optional<std::array<float, 4>> shadowRange;

    void merge(Notes later)
    {
        kick |= later.kick;
        wait |= later.wait;
        if (later.depth) depth = std::move(later.depth);
        if (later.normals) normals = std::move(later.normals);
        if (later.albedo) albedo = std::move(later.albedo);
        if (later.velocity) velocity = std::move(later.velocity);
        if (later.sky) sky = later.sky;
        if (later.sun) sun = later.sun;
        if (later.shadowRange) shadowRange = later.shadowRange;
    }
};

// A shared texture with the views Direct3D 11 uses.
using SharedTexture = ComputeTexture;

FrameLatch<Options> latch;
// `posing`: without it, the strand hair alone is posed each frame (poseStrands).
// The scene runs (for the light, the shadows or the point and spot lights), the light runs, the sun's
// shadows run, the point and spot lights' shadows run.
std::atomic<bool> enabled{}, posing{}, lighting{}, shadowing{}, localShadowing{}, asksDirectLighting{}, reflectingFrame{}, failed{};

CommandListNotes<Notes> notes;
std::atomic<bool> wantsStrands{};
bool arePosed{}; // This frame's strands, with executionMutex

// ---- The immediate context's side, guarded by executionMutex ----
std::mutex executionMutex;
ComPtr<ID3D11Device5> device;
ComPtr<ID3D11DeviceContext4> immediate;
ID3D11DeviceContext* nativeImmediate{};
ComPtr<ID3D11Fence> fence;
HANDLE fenceHandle{};
std::uint64_t fenceValue{}, lightSignalled{}, lightWaited{};
std::uint32_t kicks{};
std::optional<SceneConstants> sceneCamera, previousCamera;
// The game's velocity for its moving meshes, whether a list that drew it ran since the last present and
// before the kick (only then does it hold this frame's), and its shared copy for the shadow denoiser.
ComPtr<ID3D11ShaderResourceView> objectVelocity;
bool objectVelocityDrawn{};
ComPtr<ID3D11Texture2D> objectVelocityCopy;
std::optional<Sky> sky;
// The last sun pass's sun, while each frame has one: a frame without (indoors) has no sun. Until
// 2026-10-26 it was kept, and the main menu's daytime sun lit a night-time hospital through its windows.
std::optional<Sun> sun;
bool sunSincePresent{};
std::array<float, 4> shadowRange{};
ComPtr<ID3D11ShaderResourceView> normals, albedo;
ComPtr<ID3D11ComputeShader> packShader, guideShader;
ComPtr<ID3D11Buffer> packParameters, guideParameters;
// DLSS Ray Reconstruction's guides at the render size, and the kick that made them; the traced materials'
// guides (guideMaterial, guideLobe), the materials' specular colours and the game's specular table with them,
// shared like the others.
ComputeTexture guideNormals, guideDiffuse, guideSpecular, guideMaterial, guideLobe, materialSpecular, specularTable;
std::uint32_t guidesKick{};
// The frames Ray Reconstruction denoised, counted by reconstructed(), and the count the last kick saw.
std::atomic<std::uint64_t> reconstructions{};
std::uint64_t reconstructionsAtKick{};
// Shared copies of the game's terrain heightmap (gi_renderer::Terrain).
ComPtr<ID3D11Texture2D> terrainPages, terrainHeights;
SharedTexture depthOut, normalOut, albedoOut;
std::string failure;
std::atomic<std::uint64_t> lastKick{}; // GetTickCount64 of the last frame lit
#if PHANTOM_FX_DEV_TOOLS
// Diagnostics: a debug case's pixel for the probes, as x << 32 | y + 1 (0 for the screen's centre).
std::atomic<std::uint64_t> probePixel{};
#endif
// Diagnostics: the kicks' CPU time in performance counter ticks, and the kicks, since the last log.
std::atomic<std::int64_t> kickTicks{};
std::atomic<std::uint64_t> kicksSinceLog{};
// And its steps' (the rest is the work after the renderer's); how often the terrain's converter
// constants and heightmap changed, and the converter last used.
enum KickStep { InputsStep, ModelsStep, TexturesStep, TerrainStep, SignalStep, RenderStep, KickSteps };
std::array<std::atomic<std::int64_t>, KickSteps> kickStepTicks{};
std::atomic<std::uint32_t> converterChanges{}, heightmapChanges{};
std::array<std::atomic<float>, 8> lastConverter{};
// Diagnostics: the kicks whose shadow denoiser had the game's velocity for its moving meshes, and not.
std::atomic<std::uint64_t> kicksWithObjectVelocity{}, kicksWithoutObjectVelocity{};
// Diagnostics: the kicks whose camera's viewport is smaller than the depth they pack, as a smaller view's
// is (the rays would trace from the intro's mirror); the contexts' or lists' notes and the cameras
// (gi_inputs) never handed over.
std::atomic<std::uint64_t> kicksFromSmallerView{}, expiredNotes{}, expiredCameras{};

// The light the resolve reads and the shadow the sun pass reads, made at the render size on
// whichever thread asks first. Taken after executionMutex when both are.
std::mutex lightMutex;
ComPtr<ID3D11Device> lightDevice;
SharedTexture output, shadowOutput, shadowDebugOutput, lightDebugOutput, reflectionMapOutput, reflectionOutput, reflectionDistanceOutput, lampDiffuseOutput,
    lampSpecularOutput;
// What the last kick traced, for the threads that read its results.
std::atomic<kick_traces::KickTraces> lastTraces{};
static_assert(std::atomic<kick_traces::KickTraces>::is_always_lock_free);
// depthOut's view, for the recording threads (surfaceDepth).
ComPtr<ID3D11ShaderResourceView> publishedDepth;
bool shadowWritten{}, shadowDebugWritten{}; // Direct3D 12 has traced into shadowOutput, shadowDebugOutput
bool lightDebugWritten{}; // And into lightDebugOutput

SharedTexture makeShared(ID3D11Device* creator, UINT width, UINT height, DXGI_FORMAT format, const char* what)
{
    return makeComputeTexture(creator, width, height, format, what, SharedWithD3D12);
}

std::uint64_t keyOf(ID3D11DeviceContext* context)
{
    return reinterpret_cast<std::uint64_t>(context);
}

// Call with executionMutex held.
void fail(const std::string& reason)
{
    failed = true;
    failure = reason;
    log("Global illumination stopped: " + reason);
    gi_inputs::setActive(false);
    engine_scene::setActive(false);
    gi_renderer::stop();
    gi_textures::reset();
}

// Call with executionMutex held.
void ensurePipeline()
{
    if (packShader)
    {
        if (!gi_renderer::started()) gi_renderer::start(device.Get(), fenceHandle, latch.latest().usesMicromaps);
        return;
    }

    packShader = computeShader(device.Get(), PackCode, "gi-pack");
    packParameters = makeConstantBuffer(device.Get(), sizeof(PackParameters), "Creating the G-buffer pack's constants");
    guideShader = computeShader(device.Get(), GuideCode, "reconstruction-guides");
    guideParameters = makeConstantBuffer(device.Get(), sizeof(GuideParameters), "Creating the Ray Reconstruction guides' constants");

    check(device->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)), "Creating the shared fence");
    check(fence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &fenceHandle), "Sharing the fence");
    gi_renderer::start(device.Get(), fenceHandle, latch.latest().usesMicromaps);
}

// The G-buffer into the shared textures, on the immediate context; call with executionMutex held.
void pack(ID3D11ShaderResourceView* depth, const SceneConstants& scene)
{
    const auto [width, height] = sizeOf(depth);
    if (depthOut.width != width || depthOut.height != height)
    {
        depthOut = makeShared(device.Get(), width, height, DXGI_FORMAT_R32_FLOAT, "Creating the shared depth");
        {
            std::lock_guard lock(lightMutex);
            publishedDepth = depthOut.view;
        }

        normalOut = makeShared(device.Get(), width, height, DXGI_FORMAT_R10G10B10A2_UNORM, "Creating the shared normals");
        albedoOut = makeShared(device.Get(), width, height, DXGI_FORMAT_R8G8B8A8_UNORM, "Creating the shared albedo");
        log("Global illumination at " + std::to_string(width) + "x" + std::to_string(height) + ".");
    }

    const bool hasAlbedo = albedo && sizeOf(albedo.Get()) == std::pair{width, height};
    PackParameters parameters{};
    for (int row = 0; row < 3; ++row) std::memcpy(parameters.view[row], scene.view[row], sizeof(parameters.view[row]));
    parameters.width = width;
    parameters.height = height;
    parameters.hasAlbedo = hasAlbedo;
    const auto specular = indirect_light_pass::specularTarget(width, height);
    parameters.hasSpecular = specular != nullptr;
    const auto seaDepth = sea::surfaceDepth(width, height);
    parameters.hasSea = seaDepth != nullptr;
    const auto strands = strand_hair::render::drawn(width, height);
    parameters.hasStrands = strands ? 1 : 0;
    check(write(immediate.Get(), packParameters.Get(), parameters), "Writing the G-buffer pack's constants");

    ID3D11ShaderResourceView* inputs[]{depth, normals.Get(), hasAlbedo ? albedo.Get() : nullptr, specular.Get(), seaDepth.Get(), strands.record.Get()};
    ID3D11UnorderedAccessView* outputs[]{depthOut.access.Get(), normalOut.access.Get(), albedoOut.access.Get()};
    immediate->CSSetShader(packShader.Get(), nullptr, 0);
    immediate->CSSetConstantBuffers(0, 1, packParameters.GetAddressOf());
    immediate->CSSetShaderResources(0, 6, inputs);
    immediate->CSSetUnorderedAccessViews(0, 3, outputs, nullptr);
    immediate->Dispatch(groups(width), groups(height), 1);
    ID3D11ShaderResourceView* noInputs[6]{};
    ID3D11UnorderedAccessView* noOutputs[3]{};
    immediate->CSSetShaderResources(0, 6, noInputs);
    immediate->CSSetUnorderedAccessViews(0, 3, noOutputs, nullptr);
    immediate->CSSetShader(nullptr, nullptr, 0);
}

// DLSS Ray Reconstruction's guides from the G-buffer, at the depth's size; on the immediate context, call
// with executionMutex held.
void makeGuides(ID3D11ShaderResourceView* depth, const SceneConstants& scene, float skyReflectionFloor, bool isReflecting)
{
    const auto [width, height] = sizeOf(depth);
    if (guideNormals.width != width || guideNormals.height != height)
    {
        // Ray Reconstruction reads them on Direct3D 12 (ray_reconstruction.hpp).
        guideNormals = makeShared(device.Get(), width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the Ray Reconstruction normals");
        guideDiffuse = makeShared(device.Get(), width, height, DXGI_FORMAT_R8G8B8A8_UNORM, "Creating the Ray Reconstruction diffuse albedo");
        guideSpecular = makeShared(device.Get(), width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the Ray Reconstruction specular albedo");
        guideMaterial = makeShared(device.Get(), width, height, DXGI_FORMAT_R8G8B8A8_UNORM, "Creating the traced materials' guide");
        guideLobe = makeShared(device.Get(), width, height, DXGI_FORMAT_R8G8B8A8_UNORM, "Creating the lobe guide");
        materialSpecular = makeShared(device.Get(), 256, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the materials' specular colours");
        specularTable = makeShared(device.Get(), 64, 256, DXGI_FORMAT_R8G8B8A8_UNORM, "Creating the game's specular table");
    }

    const auto specular = indirect_light_pass::specularTarget(width, height);
    const auto tables = indirect_light_pass::materialTables();
    const bool hasAlbedo = albedo && sizeOf(albedo.Get()) == std::pair{width, height};
    GuideParameters parameters{};
    for (int row = 0; row < 3; ++row) std::memcpy(parameters.view[row], scene.view[row], sizeof(parameters.view[row]));
    std::memcpy(parameters.projectionParam, scene.projectionParam, sizeof(parameters.projectionParam));
    parameters.jitter[0] = scene.cameraCenterOffset[0];
    parameters.jitter[1] = scene.cameraCenterOffset[1];
    parameters.width = width;
    parameters.height = height;
    parameters.hasAlbedo = hasAlbedo;
    parameters.hasSpecular = specular != nullptr;
    parameters.hasTables = tables.lobe && tables.fresnel && tables.materials;
    parameters.skyReflectionFloor = skyReflectionFloor;
    parameters.isReflecting = isReflecting;
    const auto seaDepth = sea::surfaceDepth(width, height);
    parameters.hasSea = seaDepth != nullptr;
    check(write(immediate.Get(), guideParameters.Get(), parameters), "Writing the Ray Reconstruction guides' constants");

    ID3D11ShaderResourceView* inputs[]{depth, normals.Get(), hasAlbedo ? albedo.Get() : nullptr, specular.Get(), tables.fresnel.Get(), tables.materials.Get(),
        seaDepth.Get(), tables.lobe.Get()};
    ID3D11UnorderedAccessView* outputs[]{guideNormals.access.Get(), guideDiffuse.access.Get(), guideSpecular.access.Get(), guideMaterial.access.Get(),
        guideLobe.access.Get(), materialSpecular.access.Get(), specularTable.access.Get()};
    immediate->CSSetShader(guideShader.Get(), nullptr, 0);
    immediate->CSSetConstantBuffers(0, 1, guideParameters.GetAddressOf());
    immediate->CSSetShaderResources(0, static_cast<UINT>(std::size(inputs)), inputs);
    immediate->CSSetUnorderedAccessViews(0, static_cast<UINT>(std::size(outputs)), outputs, nullptr);
    immediate->Dispatch(groups(width), groups(height), 1);
    ID3D11ShaderResourceView* noInputs[std::size(inputs)]{};
    ID3D11UnorderedAccessView* noOutputs[std::size(outputs)]{};
    immediate->CSSetShaderResources(0, static_cast<UINT>(std::size(noInputs)), noInputs);
    immediate->CSSetUnorderedAccessViews(0, static_cast<UINT>(std::size(noOutputs)), noOutputs, nullptr);
    immediate->CSSetShader(nullptr, nullptr, 0);
}

// Copies the most detailed level of a view's texture into a shared copy for Direct3D 12, made again
// when its size or format changes; the view's format for Direct3D 12's view. Call with executionMutex held.
bool copyShared(ID3D11ShaderResourceView* view, ComPtr<ID3D11Texture2D>& copy, DXGI_FORMAT& format)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
    view->GetDesc(&viewDesc);
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> source;
    view->GetResource(resource.GetAddressOf());
    if (viewDesc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || FAILED(resource.As(&source))) return false;

    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    const UINT mip = viewDesc.Texture2D.MostDetailedMip;
    D3D11_TEXTURE2D_DESC made{};
    made.Width = std::max(desc.Width >> mip, 1u);
    made.Height = std::max(desc.Height >> mip, 1u);
    made.MipLevels = made.ArraySize = 1;
    made.Format = desc.Format;
    made.SampleDesc.Count = 1;
    made.Usage = D3D11_USAGE_DEFAULT;
    made.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    made.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;

    D3D11_TEXTURE2D_DESC have{};
    if (copy) copy->GetDesc(&have);
    if (!copy || have.Width != made.Width || have.Height != made.Height || have.Format != made.Format)
    {
        copy.Reset();
        if (FAILED(device->CreateTexture2D(&made, nullptr, copy.GetAddressOf()))) return false;
    }

    immediate->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, source.Get(), D3D11CalcSubresource(mip, 0, desc.MipLevels), nullptr);
    format = viewDesc.Format;
    return true;
}

// The game's terrain heightmap into its shared copies, and its constants, for the frame. Call with
// executionMutex held.
void copyTerrain(const engine_scene::TerrainInputs& inputs, gi_renderer::Frame& frame)
{
    static std::array<ID3D11ShaderResourceView*, 2> lastViews{};
    if (const std::array views{inputs.pages.Get(), inputs.heights.Get()}; views != lastViews)
    {
        if (lastViews[0]) ++heightmapChanges;
        lastViews = views;
    }

    static std::optional<std::array<float, 8>> previous;
    if (previous && *previous != inputs.converter) ++converterChanges;
    previous = inputs.converter;
    for (std::size_t i = 0; i < 8; ++i) lastConverter[i] = inputs.converter[i];

    gi_renderer::Terrain terrain;
    if (!copyShared(inputs.pages.Get(), terrainPages, terrain.pagesFormat) || !copyShared(inputs.heights.Get(), terrainHeights, terrain.heightsFormat))
        return;

    terrain.pages = terrainPages.Get();
    terrain.heights = terrainHeights.Get();
    std::copy_n(inputs.scaleOffset.begin(), 4, terrain.scale.begin());
    std::copy_n(inputs.scaleOffset.begin() + 4, 4, terrain.offset.begin());
    std::copy_n(inputs.converter.begin(), 4, terrain.uvConverter.begin());
    std::copy_n(inputs.converter.begin() + 4, 4, terrain.texelCorrect.begin());
    frame.terrain = terrain;
}

// The game's terrain patch mesh (scene_contents::TerrainPatchMesh), read back from the buffers its patch draws bind,
// again only when they change; empty when its formats are not the ones it was measured in (16-bit indices, vertices of
// two halves, 2026-11-06).
scene_contents::TerrainPatchMesh patchMesh;
std::optional<gi_inputs::PatchMeshSource> lastReadSource;

// A buffer's bytes, through a staging copy: a stall, once a mesh. Empty on failure.
std::vector<std::uint8_t> readBack(ID3D11Buffer* buffer)
{
    D3D11_BUFFER_DESC desc{};
    buffer->GetDesc(&desc);
    desc = {.ByteWidth = desc.ByteWidth, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ComPtr<ID3D11Buffer> staging;
    if (FAILED(device->CreateBuffer(&desc, nullptr, staging.GetAddressOf()))) return {};

    immediate->CopyResource(staging.Get(), buffer);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return {};

    const auto* bytes = static_cast<const std::uint8_t*>(mapped.pData);
    std::vector<std::uint8_t> read(bytes, bytes + desc.ByteWidth);
    immediate->Unmap(staging.Get(), 0);

    return read;
}

// The patch mesh from `source`, once its buffers or formats change; read again the next frame when a read fails.
void readPatchMesh(const gi_inputs::PatchMeshSource& source)
{
    if (lastReadSource == source) return;

    const auto indexBytes = readBack(source.indices.Get()), vertexBytes = readBack(source.vertices.Get());
    if (indexBytes.empty() || vertexBytes.empty()) return;

    lastReadSource = source;
    patchMesh.indices.clear();
    patchMesh.vertices.clear();
    ++patchMesh.version;
    const bool isReadable = source.indexFormat == DXGI_FORMAT_R16_UINT && source.vertexFormat == DXGI_FORMAT_R16G16_FLOAT && source.vertexStride >= 4;
    for (std::size_t at = source.indexOffset; isReadable && at + 2 <= indexBytes.size(); at += 2)
    {
        std::uint16_t index{};
        std::memcpy(&index, indexBytes.data() + at, 2);
        patchMesh.indices.push_back(index);
    }

    for (std::size_t at = source.vertexOffset; isReadable && at + source.vertexStride <= vertexBytes.size(); at += source.vertexStride)
    {
        std::uint16_t halves[2]{};
        std::memcpy(halves, vertexBytes.data() + at, 4);
        patchMesh.vertices.push_back({DirectX::PackedVector::XMConvertHalfToFloat(halves[0]), DirectX::PackedVector::XMConvertHalfToFloat(halves[1])});
    }

    log(std::format("The game's terrain patch mesh: {} indices (format {}), {} vertices (format {}, stride {}){}.", patchMesh.indices.size(),
        static_cast<int>(source.indexFormat), patchMesh.vertices.size(), static_cast<int>(source.vertexFormat), source.vertexStride,
        isReadable ? "" : "; not in the formats measured, the scene keeps its rings"));
}

gi_renderer::Matrix matrixOf(const float (&rows)[4][4])
{
    gi_renderer::Matrix matrix{};
    static_assert(sizeof(matrix) == sizeof(rows));
    std::memcpy(matrix.data(), rows, sizeof(matrix));

    return matrix;
}

// Diagnostics: the light the scene gets, every ten seconds.
void logLights(const gi_renderer::Frame& frame, float cameraExposure)
{
    static std::uint64_t lastLightLog{};
    const std::uint64_t now = lastKick;
    if (!frame.traces.tracesLight || now - lastLightLog <= 10'000) return;

    lastLightLog = now;
    const auto text = [](const std::array<float, 3>& v) { return std::to_string(v[0]) + " " + std::to_string(v[1]) + " " + std::to_string(v[2]); };
    std::string line = "Global illumination's lights (x 1/1024, before exposure): sun " + text(frame.sunColor) + " towards "
        + text(frame.sunDirection) + "; exposure: main view " + std::to_string(cameraExposure) + ", sun pass "
        + std::to_string(sun ? sun->exposure : 0.0f) + ", probe pass " + std::to_string(sky ? sky->exposure : 0.0f);
    if (sky)
    {
        gi_lighting::SphericalHarmonics radiance{};
        for (int i = 0; i < 9; ++i) radiance[i] = frame.skyRadiance[i];
        // The game's own sky light on an upward surface: c = (0, 0, 1, 1) for n = (0, 1, 0).
        std::array<float, 3> gameUp{};
        for (int color = 0; color < 3; ++color)
        {
            const auto& m = sky->matrices[color];
            gameUp[color] = LightScale * (m[10] + m[11] + m[14] + m[15]);
        }

        line += "; sky radiance up " + text(gi_lighting::evaluate(radiance, {0, 1, 0})) + ", sideways " + text(gi_lighting::evaluate(radiance, {1, 0, 0}))
            + ", down " + text(gi_lighting::evaluate(radiance, {0, -1, 0})) + "; the game's sky light up " + text(gameUp)
            + (sky->fromProbe ? " (no sky from the game: its probe's light)" : "");
    }

    log(line + ".");
}

// Diagnostics: what the scene holds, and the CPU work a frame, every ten seconds while it runs.
void logStatus()
{
    static std::uint64_t lastStatus{};
    const auto now = GetTickCount64();
    if (now - lastStatus <= 10'000) return;

    lastStatus = now;
    log("Global illumination: " + engine_scene::poseTiming() + ".");
    log("Global illumination: " + status() + "; the denoisers had the game's velocity for moving meshes in "
        + std::to_string(kicksWithObjectVelocity.exchange(0)) + " frames, not in " + std::to_string(kicksWithoutObjectVelocity.exchange(0)) + "; "
        + std::to_string(kicksFromSmallerView.exchange(0)) + " kicks from a camera smaller than their depth; " + std::to_string(expiredNotes.exchange(0))
        + " contexts' or lists' notes and " + std::to_string(expiredCameras.exchange(0)) + " cameras expired");

    const auto work = gi_inputs::takeWork();
    const auto capture = constant_capture::takeWork();
    const double frames = static_cast<double>(std::max<std::uint64_t>(kicksSinceLog.exchange(0), 1));
    const auto milliseconds = [](std::atomic<std::int64_t>& ticks) { return clock::millisecondsOf(ticks.exchange(0)); };
    const auto perFrame = [&](double value) { return std::to_string(value / frames); };
    const double kick = milliseconds(kickTicks);
    std::string steps;
    for (const auto [step, name] : {std::pair{InputsStep, "inputs"}, {ModelsStep, "models"}, {TexturesStep, "textures"}, {TerrainStep, "terrain"},
             {SignalStep, "signal"}, {RenderStep, "renderer"}})
        steps += std::string(steps.empty() ? "" : ", ") + name + " " + perFrame(milliseconds(kickStepTicks[step]));
    steps += "; the terrain's converter changed " + std::to_string(converterChanges.exchange(0)) + " times (now";
    for (const auto& value : lastConverter) steps += " " + std::to_string(value.load());
    steps += "), its heightmap textures " + std::to_string(heightmapChanges.exchange(0)) + " times";

    // The hooks: the draws' and the constant capture's unmaps.
    log("Global illumination's CPU time a frame: hooks " + perFrame(work.hookMilliseconds + capture.unmapMilliseconds) + " ms (all threads) over "
        + perFrame(static_cast<double>(work.draws)) + " mesh draws; the kick " + perFrame(kick) + " ms (render thread: " + steps + "); "
        + std::to_string(capture.refusedReads) + " constant reads refused (a write of another size).");
}

// Remakes `texture` at this size unless it has it; whether it did.
bool resizeShared(SharedTexture& texture, ID3D11Device* creator, UINT width, UINT height, DXGI_FORMAT format, const char* what)
{
    if (texture.width == width && texture.height == height) return false;

    texture = makeShared(creator, width, height, format, what);
    return true;
}

// Milliseconds since the last frame lit; the most there is before the first.
std::uint64_t sinceKick()
{
    const auto last = lastKick.load(std::memory_order_relaxed);
    return last ? GetTickCount64() - last : UINT64_MAX;
}

// The last kick's direct lighting, while its results are fresh.
bool wasDirectLighting() noexcept
{
    return lastTraces.load(std::memory_order_relaxed).isDirectLighting && !failed && sinceKick() < 1000;
}

// The last kick's reflections, while their results are fresh.
bool wasReflecting() noexcept
{
    return lastTraces.load(std::memory_order_relaxed).isReflecting && !failed && sinceKick() < 1000;
}

// The last kick left its noisy traces for Ray Reconstruction, while they are fresh.
bool wasForReconstruction() noexcept
{
    return lastTraces.load(std::memory_order_relaxed).isForReconstruction && !failed && sinceKick() < 1000;
}

// The frame's kick, before the list with the probe upscale runs; call with executionMutex held.
void kick(ID3D11ShaderResourceView* depth, const Options& options)
{
    LARGE_INTEGER stepStarted{};
    QueryPerformanceCounter(&stepStarted);
    const auto endStep = [&](KickStep step) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        kickStepTicks[step] += now.QuadPart - stepStarted.QuadPart;
        stepStarted = now;
    };

    ensurePipeline();
    // Direct3D 12 is done with the shared inputs of the frame before.
    performance::Timed timed(immediate.Get(), performance::Pass::GiWait);
    if (lightSignalled) check(immediate->Wait(fence.Get(), lightSignalled), "Waiting for the global illumination");

    timed.next(performance::Pass::GiInputs);
    if (const auto taken = gi_inputs::takeCamera())
    {
        previousCamera = sceneCamera ? sceneCamera : taken;
        sceneCamera = taken;
    }

    if (!sceneCamera || !depth || !normals) return;

    if constexpr (DiagnosticLog)
    {
        const auto [width, height] = sizeOf(depth);
        if (sceneCamera->width < static_cast<float>(width) || sceneCamera->height < static_cast<float>(height)) ++kicksFromSmallerView;
    }

    pack(depth, *sceneCamera);
    const auto& asked = options.asked;
    // Ray Reconstruction's guides are also what the traced reflections and lamps shade with.
    const bool makeGuideTextures = asked.asksRayReconstruction || asked.runsReflections || asked.runsDirectLighting;
    if (makeGuideTextures) makeGuides(depth, *sceneCamera, sun ? sun->skyReflectionFloor : 0, reflections::isReflecting());
    const auto reconstructedFrames = reconstructions.load(std::memory_order_relaxed);
    const bool isDenoisedByReconstruction = reconstructedFrames != reconstructionsAtKick;

    // The point and spot lights recorded for this frame, a bit each in their shadow mask. Direct lighting lights
    // them itself, with their masks.
    std::vector<local_lights::TracedLight> tracedLights;
    if (kick_traces::takesLights(asked)) tracedLights = local_lights::takeForTrace(*sceneCamera);
    forward_surfaces::SurfaceTextures surfaces;
    if (kick_traces::isReflecting(asked)) surfaces = forward_surfaces::beginFrame(immediate.Get(), depthOut.width, depthOut.height);
    const auto traces = kick_traces::tracesOf(asked,
        {.isDenoisedByReconstruction = isDenoisedByReconstruction,
            .hasSun = sun.has_value(),
            .hasLights = !tracedLights.empty(),
            .hasMaterialTables = indirect_light_pass::materialTables().lobe != nullptr,
            .hasGlassTargets = surfaces.reflection != nullptr});

    ID3D11Texture2D* light{};
    ID3D11Texture2D* shadow{};
    ID3D11Texture2D* shadowDebug{};
    ID3D11Texture2D* lightDebug{};
    {
        std::lock_guard lock(lightMutex);
        resizeShared(output, device.Get(), depthOut.width, depthOut.height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the light");
        light = output.texture.Get();
        if (asked.runsGlobalIllumination && options.lightDebugView != gi_renderer::LightDebugView::None)
        {
            if (resizeShared(lightDebugOutput, device.Get(), depthOut.width, depthOut.height, DXGI_FORMAT_R8G8B8A8_UNORM, "Creating the light's debug view"))
                lightDebugWritten = false;

            lightDebug = lightDebugOutput.texture.Get();
        }
        if (traces.tracesSun)
        {
            if (resizeShared(shadowOutput, device.Get(), depthOut.width, depthOut.height, DXGI_FORMAT_R16_FLOAT, "Creating the shadow")) shadowWritten = false;
            shadow = shadowOutput.texture.Get();
            if (options.debugShadows)
            {
                if (resizeShared(shadowDebugOutput, device.Get(), depthOut.width, depthOut.height, DXGI_FORMAT_R8G8B8A8_UNORM, "Creating the shadow debug view"))
                    shadowDebugWritten = false;

                shadowDebug = shadowDebugOutput.texture.Get();
            }
        }
    }

    ID3D11Texture2D* reflection{};
    ID3D11Texture2D* reflectionDistance{};
    ID3D11Texture2D* reflectionMap{};
    if (traces.isReflecting)
    {
        std::lock_guard lock(lightMutex);
        resizeShared(reflectionOutput, device.Get(), depthOut.width, depthOut.height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the reflections");
        resizeShared(reflectionDistanceOutput, device.Get(), depthOut.width, depthOut.height, DXGI_FORMAT_R16_FLOAT, "Creating the reflections' hit distance");
        resizeShared(reflectionMapOutput, device.Get(), depthOut.width, depthOut.height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the reflection map");
        reflection = reflectionOutput.texture.Get();
        reflectionDistance = reflectionDistanceOutput.texture.Get();
        reflectionMap = reflectionMapOutput.texture.Get();
    }

    auto* lampMasks = traces.isDirectLighting ? direct_lighting::packMasks(immediate.Get(), tracedLights) : nullptr;
    std::vector<gi_renderer::LocalLight> localLightsToTrace;
    for (const auto& each : tracedLights) localLightsToTrace.push_back(each.light);

    ID3D11Texture2D* lampDiffuse{};
    ID3D11Texture2D* lampSpecular{};
    if (traces.tracesLampLight)
    {
        std::lock_guard lock(lightMutex);
        resizeShared(lampDiffuseOutput, device.Get(), depthOut.width, depthOut.height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the lamps' diffuse light");
        resizeShared(lampSpecularOutput, device.Get(), depthOut.width, depthOut.height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the lamps' specular light");
        lampDiffuse = lampDiffuseOutput.texture.Get();
        lampSpecular = lampSpecularOutput.texture.Get();
    }

    const trace::Kick traceKick{device.Get(), depthOut.width, depthOut.height, traces};
    for (auto* each : trace::inOrder()) each->gather(traceKick);

    // The game's models, the textures their meshes use and its terrain, copied before Direct3D 12 may
    // read them.
    endStep(InputsStep);
    gi_renderer::Frame frame;
    engine_scene::Snapshot engineScene;
    engine_scene::take(engineScene, gi_inputs::takeDrawnBones(*sceneCamera));
    if (engineScene.instancesUpdated)
    {
        std::vector<remaster::PrefabPlacement> placements;
        placements.reserve(engineScene.instances.size());
        for (const auto& instance : engineScene.instances)
            placements.push_back({.model = instance.hash, .transform = instance.transform, .boxLow = instance.boxLow, .boxHigh = instance.boxHigh, .hasBox = instance.hasBox});
        remaster::setPrefabPlacements(placements);
    }
    for (const auto& model : engineScene.newModels)
        for (const auto& part : model->parts)
        {
            const bool isGlass = part.role == scene_description::MeshRole::Glass;
            const auto [base, specular, normal, layer, layerMask] = scene_description::texturePathsOf(part);
            gi_textures::want(base, isGlass ? gi_textures::Use::Data : scene_description::isCutOut(part.role) ? gi_textures::Use::CutOut : gi_textures::Use::Colour);
            gi_textures::want(specular, gi_textures::Use::Data);
            gi_textures::want(normal, gi_textures::Use::Data);
            gi_textures::want(layer, gi_textures::Use::Colour);
            gi_textures::want(layerMask, gi_textures::Use::Data);
        }
    endStep(ModelsStep);
    gi_textures::update(device.Get(), immediate.Get(), frame.newTextures);
    endStep(TexturesStep);
#if PHANTOM_FX_DEV_TOOLS
    strand_hair::capture::observe(engineScene.newModels, device.Get(), immediate.Get());
    strand_hair::capture::tick(immediate.Get(), *sceneCamera, engineScene.characters);
#endif
    if (const auto terrain = engine_scene::takeTerrain()) copyTerrain(*terrain, frame);
    if (const auto source = gi_inputs::patchMeshSource()) readPatchMesh(*source);
    for (const auto& drawn : gi_inputs::takeDrawnPatches(*sceneCamera))
        frame.terrainPatches.push_back({.uvScaleOffset = drawn.uvScaleOffset,
            .worldScale = drawn.worldScale,
            .worldOffset = drawn.worldOffset,
            .firstIndex = drawn.firstIndex,
            .indexCount = drawn.indexCount,
            .baseVertex = static_cast<std::uint32_t>(drawn.baseVertex)});

    frame.terrainPatchMesh = patchMesh.vertices.empty() ? nullptr : &patchMesh;
    frame.seaLevel = sea::planeLevel();
    auto* skyCube = traces.isReflecting ? sky_capture::update(immediate.Get(), LightScale) : nullptr;

    // The game's velocity for its moving meshes, for the shadows' and the light's denoisers: only this
    // frame's, drawn before this list, at the render size.
    DXGI_FORMAT velocityFormat{};
    const bool wantsVelocity = traces.tracesSun || traces.tracesLight;
    const bool velocityCopied = wantsVelocity && objectVelocityDrawn && objectVelocity && sizeOf(objectVelocity.Get()) == sizeOf(depth)
        && copyShared(objectVelocity.Get(), objectVelocityCopy, velocityFormat);
    if (wantsVelocity) ++(velocityCopied ? kicksWithObjectVelocity : kicksWithoutObjectVelocity);

    endStep(TerrainStep);
    const auto inputsReady = ++fenceValue;
    check(immediate->Signal(fence.Get(), inputsReady), "Signalling the global illumination's inputs");
    immediate->Flush();
    endStep(SignalStep);

    frame.textures = {.depth = depthOut.texture.Get(),
        .normal = normalOut.texture.Get(),
        .albedo = albedoOut.texture.Get(),
        .output = light,
        .shadow = shadow,
        .shadowDebug = shadowDebug,
        .velocity = velocityCopied ? objectVelocityCopy.Get() : nullptr,
        .velocityFormat = velocityFormat,
        .lightDebug = lightDebug};
    if (makeGuideTextures && (traces.isDirectLighting || traces.isReflecting))
    {
        auto& textures = frame.textures;
        textures.guideNormals = guideNormals.texture.Get();
        textures.guideSpecular = guideSpecular.texture.Get();
        textures.guideMaterial = guideMaterial.texture.Get();
        textures.guideLobe = guideLobe.texture.Get();
        textures.specularTable = specularTable.texture.Get();
        textures.materialSpecular = materialSpecular.texture.Get();
    }
    if (traces.isDirectLighting)
    {
        auto& textures = frame.textures;
        textures.lampMasks = lampMasks;
        textures.lampDiffuse = lampDiffuse;
        textures.lampSpecular = lampSpecular;
    }
    if (traces.isReflecting)
    {
        auto& textures = frame.textures;
        textures.reflection = reflection;
        textures.reflectionDistance = reflectionDistance;
        textures.reflectionMap = reflectionMap;
        textures.skyCube = skyCube;
        textures.surfaceDepth = surfaces.depth;
        textures.surfaceNormal = surfaces.normal;
        textures.surfaceReflection = surfaces.reflection;
        textures.forwardShadow = surfaces.forwardShadow;
    }

    frame.textures.cloudShadow = clouds::shadowTexture();

    frame.width = depthOut.width;
    frame.height = depthOut.height;
    const auto view = camera::viewOf(*sceneCamera);
    frame.viewProjection = matrixOf(sceneCamera->projectionView);
    frame.previousViewProjection = matrixOf(previousCamera->projectionView);
    frame.view = matrixOf(sceneCamera->view);
    frame.projection = matrixOf(sceneCamera->projection);
    frame.previousView = matrixOf(previousCamera->view);
    frame.previousProjection = matrixOf(previousCamera->projection);
    frame.cameraCut = camera::cameraCut(camera::viewOf(*previousCamera), view);
    frame.jitter = {sceneCamera->cameraCenterOffset[0], sceneCamera->cameraCenterOffset[1], previousCamera->cameraCenterOffset[0],
        previousCamera->cameraCenterOffset[1]};
    frame.eye = view.eye;
    frame.nearPlane = view.nearPlane;
    frame.farPlane = view.farPlane;
    // P11 is 1 / tan(half the vertical field of view).
    frame.verticalFov = 2 * std::atan(1 / std::max(std::abs(view.focal), 1e-3f));
    if (sun)
    {
        frame.sunDirection = sun->direction;
        frame.sunColor = {sun->color[0] * LightScale, sun->color[1] * LightScale, sun->color[2] * LightScale};
    }

    if (sky)
    {
        const auto radiance = gi_lighting::skyRadiance(sky->matrices, LightScale);
        for (int i = 0; i < 9; ++i) frame.skyRadiance[i] = radiance[i];
    }

    // The main view's exposure, as this frame's lighting passes have it; the sun pass's before the main
    // view's has one.
    const float cameraExposure = sceneCamera->exposure;
    const float exposure = cameraExposure > 0 ? cameraExposure : sun ? sun->exposure : 0;
    frame.outputScale = exposure / LightScale;

#if PHANTOM_FX_DEV_TOOLS
    if (engineScene.instancesUpdated) sprite_record::setModels(engineScene.instances, engineScene.characters);
#endif
    frame.newModels = std::move(engineScene.newModels);
    frame.modelInstances = std::move(engineScene.instances);
    frame.characters = std::move(engineScene.characters);
    frame.modelInstancesUpdated = engineScene.instancesUpdated;
    frame.frameIndex = ++kicks;
    if (asked.asksRayReconstruction) guidesKick = kicks;
    frame.traces = traces;
    // Self-lit meshes glow wherever the rays see them; they light others, diffusely, only through Direct lighting.
    frame.emissionScale = traces.isDirectLighting || traces.isReflecting ? SelfLitShare * LightScale : 0;
    frame.selfLitLights = traces.isDirectLighting && options.selfLit;
    frame.tracesRoughHits = options.tracesRoughHits && options.pathTracedReflections;
    frame.pathTracedReflections = options.pathTracedReflections;
    frame.emissionCap = MostEmission * LightScale;
    frame.selfLight = remaster::tuneFileSelfLight;
    frame.selfLightVersion = remaster::rulesVersion();
    reconstructionsAtKick = reconstructedFrames;
    lastTraces = traces;
    frame.showScene = asked.showsScene;
    frame.logOften = options.logOften;
    // Without the shadow map's shadow the rays have no range to leave anything to (BeyondShadowMap).
    // Direct lighting's sun reads the rays' shadow alone (sun_light_pass.cpp): nothing is left to the shadow map.
    frame.shadowRange = options.withShadowMap && !traces.isDirectLighting ? shadowRange : std::array<float, 4>{};
    frame.sunTangent = std::tan(options.sunSize * 0.5f * 3.14159265f / 180);
    frame.debugShadows = shadowDebug != nullptr;
    frame.shadowStarts = options.shadowStarts;
    frame.twoSidedShadows = options.twoSidedShadows;
    frame.mainViewCastsSun = options.mainViewCastsSun;
    frame.standInLamps = options.standInLamps;
    frame.lightDebugView = options.lightDebugView;
    frame.lightRays = static_cast<std::uint32_t>(std::clamp(options.lightPixelRays, 1, 4));
    frame.sunRays = static_cast<std::uint32_t>(std::clamp(options.sunRays, 1, 4));
    frame.reflectionRays = static_cast<std::uint32_t>(std::clamp(options.reflectionRays, 1, 4));
    frame.lampRays = static_cast<std::uint32_t>(std::clamp(options.lampRays, 1, 4));
    frame.usesShortLightRays = options.usesShortLightRays;
    frame.lightCacheReach = options.lightCacheReach;
    frame.hashMaxSamples = options.hashMaxSamples;
    frame.lightAblation = options.lightAblation;
#if PHANTOM_FX_DEV_TOOLS
    // Prototype: first in the list, which only direct lighting does not index by place.
    if (traces.isDirectLighting)
    {
        const auto glows = sprite_record::takeGlowLights(immediate.Get());
        localLightsToTrace.insert(localLightsToTrace.begin(), glows.begin(), glows.end());
    }
#endif
    // The lights' colours in the sun's units for the hits (gi_light.hlsl, LocalLightAt).
    for (auto& localLight : localLightsToTrace)
        for (auto& value : localLight.color) value *= LightScale;
    frame.localLights = std::move(localLightsToTrace);
    frame.localLightRays = static_cast<std::uint32_t>(options.lightRays);
    frame.probeLights = options.debugShadows;
#if PHANTOM_FX_DEV_TOOLS
    if (const auto pixel = probePixel.load(std::memory_order_relaxed))
        frame.probePixel = std::array{static_cast<std::uint32_t>(pixel >> 32), static_cast<std::uint32_t>(pixel) - 1};
#endif
    frame.waitValue = inputsReady;
    frame.signalValue = ++fenceValue;
    const auto result = gi_renderer::render(frame);
    endStep(RenderStep);
    lightSignalled = frame.signalValue;
    {
        std::lock_guard lock(lightMutex);
        lightDebugWritten = lightDebug && traces.tracesLight && lightDebugOutput.texture.Get() == lightDebug;
    }
    if (traces.tracesSun)
    {
        std::lock_guard lock(lightMutex);
        shadowWritten = shadowOutput.texture.Get() == shadow;
        shadowDebugWritten = shadowDebug && shadowDebugOutput.texture.Get() == shadowDebug;
    }
    engine_scene::forget(result.releasedModels);
    gi_textures::release(result.releasedTextures);
    lastKick = GetTickCount64();
    if constexpr (DiagnosticLog) logLights(frame, cameraExposure);
}
}

void attach(ID3D11Device* gameDevice, ID3D11DeviceContext* gameImmediate) noexcept
{
    {
        std::lock_guard lock(executionMutex);
        nativeImmediate = gameImmediate;
        if (FAILED(gameDevice->QueryInterface(IID_PPV_ARGS(&device))) || FAILED(gameImmediate->QueryInterface(IID_PPV_ARGS(&immediate))))
        {
            device.Reset();
            immediate.Reset();
            failed = true;
            failure = "Direct3D 11.4 is missing.";
        }
    }

    std::lock_guard lock(lightMutex);
    lightDevice = gameDevice;
}

void detach() noexcept
{
    enabled = posing = false;
    reflectingFrame = false;
    gi_inputs::setActive(false);
    engine_scene::setActive(false);
    gi_inputs::detach();
    {
        std::lock_guard lock(executionMutex);
        gi_renderer::stop();
        for (auto* each : trace::inOrder()) each->detach();
        packShader.Reset();
        packParameters.Reset();
        guideShader.Reset();
        guideParameters.Reset();
        guideNormals = guideDiffuse = guideSpecular = guideMaterial = guideLobe = materialSpecular = specularTable = {};
        guidesKick = 0;
        terrainPages.Reset();
        terrainHeights.Reset();
        gi_textures::reset();
        depthOut = normalOut = albedoOut = {};
        normals.Reset();
        albedo.Reset();
        objectVelocity.Reset();
        objectVelocityCopy.Reset();
        objectVelocityDrawn = false;
        fence.Reset();
        if (fenceHandle) CloseHandle(fenceHandle);
        fenceHandle = nullptr;
        fenceValue = lightSignalled = lightWaited = 0;
        sceneCamera.reset();
        lastReadSource.reset();
        patchMesh = {};
        previousCamera.reset();
        sky.reset();
        sun.reset();
        shadowRange = {};
        immediate.Reset();
        nativeImmediate = nullptr;
        device.Reset();
        failed = false;
        failure.clear();
    }

    {
        std::lock_guard lock(lightMutex);
        output = shadowOutput = shadowDebugOutput = lightDebugOutput = reflectionOutput = reflectionDistanceOutput = reflectionMapOutput = lampDiffuseOutput =
            lampSpecularOutput = {};
        lastTraces.store({});
        publishedDepth.Reset();
        shadowWritten = shadowDebugWritten = lightDebugWritten = false;
        lightDevice.Reset();
    }

    notes.clear();
}

void configure(const Configuration& configuration) noexcept
{
    const auto& settings = configuration.settings;
    const auto& diagnostics = configuration.diagnostics;
    if constexpr (DevTools) wantsStrands = settings.strandHair.on && configuration.areEnhancementsOn && configuration.supportedBuild;
    const Options options{
        .asked = kick_traces::askedBy(configuration),
        .withShadowMap = settings.rayTracedShadows.withGameShadows,
        .usesMicromaps = settings.globalIllumination.usesOpacityMicromaps,
        .lightRays = settings.rayTracedLights.shadowRaysPerPixel,
        .sunRays = settings.rayTracedShadows.raysPerPixel,
        .sunSize = settings.sun.diameterDegrees,
        .lightPixelRays = settings.globalIllumination.raysPerLightPixel,
        .reflectionRays = settings.rayTracedReflections.raysPerPixel,
        .lampRays = settings.directLighting.lampRays,
        .usesShortLightRays = settings.globalIllumination.usesShortRays,
        .lightCacheReach = diagnostics.lightCacheReach,
        .hashMaxSamples = diagnostics.hashMaxSamples,
        .lightAblation = (diagnostics.lightBounces ? 0u : 1u) | (diagnostics.lightHitLight ? 0u : 2u),
        .debugShadows = diagnostics.debugView == DebugView::ShadowRays || diagnostics.debugView == DebugView::ShadowStarts,
        .shadowStarts = diagnostics.debugView == DebugView::ShadowStarts,
        .twoSidedShadows = diagnostics.twoSidedShadows,
        .mainViewCastsSun = diagnostics.mainViewCastsSun,
        .standInLamps = static_cast<std::uint32_t>(std::clamp(diagnostics.standInLamps, 0, 2)),
        .lightDebugView = diagnostics.debugView == DebugView::LightHistory      ? gi_renderer::LightDebugView::History
                          : diagnostics.debugView == DebugView::LightValidation ? gi_renderer::LightDebugView::Validation
                                                                                : gi_renderer::LightDebugView::None,
        .logOften = diagnostics.logGlobalIlluminationOften,
        .selfLit = settings.directLighting.selfLit,
        .tracesRoughHits = settings.rayTracedReflections.tracesRoughHits,
        .pathTracedReflections = settings.rayTracedReflections.mode == ReflectionMode::PathTraced,
    };

    latch.set(options);
}

Health health()
{
    if (!latch.latest().asked.needsScene()) return {};

    std::lock_guard lock(executionMutex);
    if (failed) return Health::unavailable("Ray tracing is unavailable: " + failure);
    if (sinceKick() > 1000) return Health::waiting("Ray tracing is waiting for the game's 3D view.");

    return {};
}

std::string status()
{
    std::string text = engine_scene::status() + "; " + gi_textures::status();
    const auto scene = gi_renderer::status();
    if (!scene.empty()) text += "\n" + scene;

    return text;
}

void vertexShaderBound(ID3D11DeviceContext* context, game_shaders::VertexShader kind) noexcept
{
    gi_inputs::vertexShaderBound(context, kind);
}

void note(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    const bool isOn = enabled.load(std::memory_order_relaxed);
    if (call.indexed)
    {
        if (isOn || posing.load(std::memory_order_relaxed)) gi_inputs::drawIndexed(context, call);
        return;
    }
    if (!isOn) return;

    if (call.count != 3 || call.instances != 1) return;

    try
    {
        const auto* row = shader.row();
        if (!row) return;

        if (row->pass == game_shaders::GamePass::CameraVelocity)
        {
            ComPtr<ID3D11ShaderResourceView> velocity;
            context->PSGetShaderResources(ObjectVelocitySlot, 1, velocity.GetAddressOf());
            notes.note(keyOf(context), [&](Notes& contextNotes) { contextNotes.velocity = std::move(velocity); });
            return;
        }

        if (row->pass != game_shaders::GamePass::SkyProbe) return;

        // PsWork (SH_SphereMap_ps): the probe's light and the sky's; the scene's exposure. The game's
        // ambient light is the probe's plus the sky's times the occlusion. Where the game gives no sky
        // (Mother Base: sky and occlusion zero, the probe's light all of it), the probe's light stands in
        // for the sky.
        const auto scene = constant_capture::pixelShaderReads<SceneConstants>(context);
        const auto probes = constant_capture::pixelShaderReads<game_constants::ProbeConstants>(context);
        if (!scene || !probes) return;

        Sky noted;
        const auto isZero = [](float value) { return value == 0.0f; };
        noted.fromProbe = std::ranges::all_of(probes->paramSHSky, [&](const float (&matrix)[16]) { return std::ranges::all_of(matrix, isZero); });
        const auto& light = noted.fromProbe ? probes->paramSH : probes->paramSHSky;
        for (int color = 0; color < 3; ++color) std::memcpy(noted.matrices[color].data(), light[color], sizeof(light[color]));
        noted.exposure = scene->exposure;
        notes.note(keyOf(context), [&](Notes& contextNotes) { contextNotes.sky = noted; });
    }
    catch (...)
    {
    }
}

void noteNormals(ID3D11DeviceContext* context, ID3D11ShaderResourceView* view) noexcept
{
    if (!enabled.load(std::memory_order_relaxed)) return;

    try
    {
        notes.note(keyOf(context), [&](Notes& contextNotes) { contextNotes.normals = view; });
    }
    catch (...)
    {
    }
}

void noteUpscale(ID3D11DeviceContext* context, ID3D11ShaderResourceView* depth) noexcept
{
    if (!enabled.load(std::memory_order_relaxed)) return;

    try
    {
        notes.note(keyOf(context), [&](Notes& contextNotes) {
            contextNotes.kick = true;
            contextNotes.depth = depth;
        });
    }
    catch (...)
    {
    }
}

void noteSun(ID3D11DeviceContext* context, bool shadowMapped) noexcept
{
    if (!enabled.load(std::memory_order_relaxed)) return;

    try
    {
        const auto scene = constant_capture::pixelShaderReads<SceneConstants>(context);
        const auto light = constant_capture::pixelShaderReads<game_constants::SunLightConstants>(context);
        if (!scene || !light) return;

        Sun noted;
        noted.direction = game_constants::toWorld(*scene, light->direction, 0);
        const auto& direction = noted.direction;
        const float length = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
        if (length > 0)
            for (auto& value : noted.direction) value /= length;

        noted.color = {light->color[0], light->color[1], light->color[2]};
        noted.exposure = scene->exposure;
        noted.skyReflectionFloor = light->skyReflectionFloor;
        notes.note(keyOf(context), [&](Notes& contextNotes) {
            contextNotes.sun = noted;
            // The range as SunShadow reads it (passes/shaders/sun_light.ps.hlsl).
            if (shadowMapped) contextNotes.shadowRange = std::array<float, 4>{light->shadowRangeCentre, light->shadowRangeStart, light->shadowRangeFade, 1};
            // The sun pass reads the shadows, and the point and spot lights are drawn before its list: it waits for them.
            if (shadowing.load(std::memory_order_relaxed) || localShadowing.load(std::memory_order_relaxed)) contextNotes.wait = true;
        });
    }
    catch (...)
    {
    }
}

void noteSkySpecular(ID3D11DeviceContext* context) noexcept
{
    if (!enabled.load(std::memory_order_relaxed) || !localShadowing.load(std::memory_order_relaxed)) return;

    try
    {
        notes.note(keyOf(context), [](Notes& contextNotes) { contextNotes.wait = true; });
    }
    catch (...)
    {
    }
}

void noteResolve(ID3D11DeviceContext* context, ID3D11ShaderResourceView* view) noexcept
{
    if (!enabled.load(std::memory_order_relaxed)) return;

    try
    {
        notes.note(keyOf(context), [&](Notes& contextNotes) {
            contextNotes.wait = true;
            contextNotes.albedo = view;
        });
    }
    catch (...)
    {
    }
}

ID3D11ShaderResourceView* light(UINT width, UINT height) noexcept
{
    if (!enabled.load(std::memory_order_relaxed)) return nullptr;

    try
    {
        std::lock_guard lock(lightMutex);
        if (!lightDevice) return nullptr;
        resizeShared(output, lightDevice.Get(), width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the light");

        return output.view.Get();
    }
    catch (const std::exception& error)
    {
        log(std::string("Global illumination: ") + error.what());
        return nullptr;
    }
}

ID3D11ShaderResourceView* shadowDebug(UINT width, UINT height) noexcept
{
    if (!shadowing.load(std::memory_order_relaxed) || failed || sinceKick() > 1000) return nullptr;

    std::lock_guard lock(lightMutex);
    const bool fits = shadowDebugWritten && shadowDebugOutput.width == width && shadowDebugOutput.height == height;
    return fits ? shadowDebugOutput.view.Get() : nullptr;
}

ID3D11ShaderResourceView* lightDebug(UINT width, UINT height) noexcept
{
    if (!lighting.load(std::memory_order_relaxed) || failed || sinceKick() > 1000) return nullptr;

    std::lock_guard lock(lightMutex);
    const bool fits = lightDebugWritten && lightDebugOutput.width == width && lightDebugOutput.height == height;
    return fits ? lightDebugOutput.view.Get() : nullptr;
}

#if PHANTOM_FX_DEV_TOOLS
void probeAt(std::uint32_t x, std::uint32_t y) noexcept
{
    probePixel = std::uint64_t{x} << 32 | (y + 1);
}

void clearProbe() noexcept
{
    probePixel = 0;
}

void saveTextures(ID3D11DeviceContext* context, const std::filesystem::path& folder) noexcept
{
    try
    {
        std::scoped_lock lock(executionMutex, lightMutex);
        // Its trace hands out only a view, and only of what it wrote.
        ComPtr<ID3D11Resource> lampShadow;
        if (auto* share = lamp_shadow_rays::share(depthOut.width, depthOut.height)) share->GetResource(lampShadow.GetAddressOf());

        const std::pair<const char*, ID3D11Resource*> textures[]{{"depth", depthOut.texture.Get()}, {"normal", normalOut.texture.Get()},
            {"albedo", albedoOut.texture.Get()}, {"light", output.texture.Get()}, {"sun-shadow", shadowOutput.texture.Get()},
            {"lamp-shadow", lampShadow.Get()}, {"reflection", reflectionOutput.texture.Get()}, {"lamp-diffuse", lampDiffuseOutput.texture.Get()},
            {"lamp-specular", lampSpecularOutput.texture.Get()}, {"reflection-map", reflectionMapOutput.texture.Get()},
            {"reflection-distance", reflectionDistanceOutput.texture.Get()}};
        for (const auto& [name, texture] : textures)
            if (texture) saveTexture(context, texture, DXGI_FORMAT_UNKNOWN, folder / (std::string(name) + ".dds"));
    }
    catch (const std::exception& error)
    {
        log(std::string("Saving the ray tracing's textures failed: ") + error.what());
    }
}
#endif

std::string shadowProbe()
{
    auto text = gi_renderer::shadowProbe();
    const auto lamps = lamp_shadow_rays::probe();
    if (!text.empty() && !lamps.empty()) text += "\n";

    return text + lamps;
}

ID3D11ShaderResourceView* sunShadow(UINT width, UINT height) noexcept
{
    if (!shadowing.load(std::memory_order_relaxed) || failed || sinceKick() > 1000) return nullptr;

    try
    {
        std::lock_guard lock(lightMutex);
        if (!lightDevice) return nullptr;
        if (resizeShared(shadowOutput, lightDevice.Get(), width, height, DXGI_FORMAT_R16_FLOAT, "Creating the shadow")) shadowWritten = false;

        return shadowWritten ? shadowOutput.view.Get() : nullptr;
    }
    catch (const std::exception& error)
    {
        log(std::string("Ray-traced shadows: ") + error.what());
        return nullptr;
    }
}

std::optional<ReconstructionGuides> reconstructionGuides(UINT width, UINT height) noexcept
{
    if (!enabled.load(std::memory_order_relaxed) || failed || sinceKick() > 1000) return std::nullopt;

    std::lock_guard lock(executionMutex);
    if (!guidesKick || guidesKick != kicks || guideNormals.width != width || guideNormals.height != height) return std::nullopt;

    return ReconstructionGuides{guideNormals.texture, guideDiffuse.texture, guideSpecular.texture, guideNormals.access};
}

void reconstructed() noexcept
{
    reconstructions.fetch_add(1, std::memory_order_relaxed);
}

bool isDirectLighting() noexcept
{
    return asksDirectLighting.load(std::memory_order_relaxed) && wasDirectLighting();
}

bool isReflecting() noexcept
{
    // Fixed at present so the G-buffer, the guides and the resolve agree while the reflection state cannot expire mid-frame.
    return reflectingFrame.load(std::memory_order_relaxed) && !failed;
}

bool isForReconstruction() noexcept
{
    return wasForReconstruction();
}

bool traceSurfaces() noexcept
{
    // Lists recorded before the scene stopped can still run.
    if (!enabled.load(std::memory_order_relaxed)) return false;

    std::lock_guard lock(executionMutex);
    if (!immediate || failed) return false;

    try
    {
        const performance::Timed timed(immediate.Get(), performance::Pass::GiWait);
        const auto inputsReady = fenceValue + 1;
        const auto traced = fenceValue + 2;
        check(immediate->Signal(fence.Get(), inputsReady), "Signalling the glass");
        immediate->Flush();
        fenceValue = inputsReady;
        if (!gi_renderer::traceSurfaces(inputsReady, traced)) return false;

        fenceValue = traced;
        check(immediate->Wait(fence.Get(), traced), "Waiting for the glass's reflections");
        lightSignalled = lightWaited = traced;

        return true;
    }
    catch (const std::exception& error)
    {
        fail(error.what());
        return false;
    }
}

ID3D11ShaderResourceView* reflection(UINT width, UINT height) noexcept
{
    if (!isReflecting()) return nullptr;

    std::lock_guard lock(lightMutex);
    return reflectionOutput.width == width && reflectionOutput.height == height ? reflectionOutput.view.Get() : nullptr;
}

ID3D11ShaderResourceView* reflectionMap(UINT width, UINT height) noexcept
{
    if (!isReflecting()) return nullptr;

    std::lock_guard lock(lightMutex);
    return reflectionMapOutput.width == width && reflectionMapOutput.height == height ? reflectionMapOutput.view.Get() : nullptr;
}

std::optional<LampLight> lampLight(UINT width, UINT height) noexcept
{
    if (!lastTraces.load(std::memory_order_relaxed).tracesLampLight || !wasDirectLighting()) return std::nullopt;

    std::lock_guard lock(lightMutex);
    if (lampDiffuseOutput.width != width || lampDiffuseOutput.height != height) return std::nullopt;

    return LampLight{lampDiffuseOutput.view.Get(), lampSpecularOutput.view.Get()};
}

Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> surfaceDepth(UINT width, UINT height) noexcept
{
    std::lock_guard lock(lightMutex);
    return sizeOf(publishedDepth.Get()) == std::pair{width, height} ? publishedDepth : nullptr;
}

ID3D11UnorderedAccessView* reflectionDistanceAccess(UINT width, UINT height) noexcept
{
    return reflectionDistance(width, height) ? reflectionDistanceOutput.access.Get() : nullptr;
}

ID3D11Texture2D* reflectionDistance(UINT width, UINT height) noexcept
{
    if (!isReflecting()) return nullptr;

    std::lock_guard lock(lightMutex);
    return reflectionDistanceOutput.width == width && reflectionDistanceOutput.height == height ? reflectionDistanceOutput.texture.Get() : nullptr;
}

bool active() noexcept
{
    return enabled.load(std::memory_order_relaxed);
}

bool lightRuns() noexcept
{
    return lighting.load(std::memory_order_relaxed) && !failed && sinceKick() < 1000;
}

void recorded(std::uint64_t into, std::uint64_t from) noexcept
{
    gi_inputs::recorded(into, from);
    notes.recorded(into, from);
}

void forget(std::uint64_t contextOrList) noexcept
{
    gi_inputs::forget(contextOrList);
    notes.forget(contextOrList);
}

#if PHANTOM_FX_DEV_TOOLS
namespace
{
// The strand hair without the ray-traced scene, before the frame's first list with the main camera's draws runs.
void poseStrands(std::uint64_t list) noexcept
{
    std::lock_guard lock(executionMutex);
    gi_inputs::executing(list);
    if (arePosed) return;

    try
    {
        const auto camera = gi_inputs::takeCamera();
        if (!camera) return;

        arePosed = true;
        engine_scene::Snapshot snake;
        engine_scene::take(snake, gi_inputs::takeDrawnBones(*camera));
        ComPtr<ID3D11Device> creator;
        nativeImmediate->GetDevice(creator.GetAddressOf());
        strand_hair::capture::observe(snake.newModels, creator.Get(), nativeImmediate);
        strand_hair::capture::tick(nativeImmediate, *camera, snake.characters);
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Strand hair: posing it without ray tracing failed: ") + error.what());
    }
}
}
#endif

void executing(ID3D11DeviceContext* context, std::uint64_t list) noexcept
{
#if PHANTOM_FX_DEV_TOOLS
    if (posing.load(std::memory_order_relaxed) && context == nativeImmediate) poseStrands(list);
#endif
    if (!enabled.load(std::memory_order_relaxed)) return;

    auto noted = notes.take(list).value_or(Notes{});

    std::lock_guard lock(executionMutex);
    if (!immediate || failed || context != nativeImmediate) return;

    gi_inputs::executing(list);
    if (noted.sky) sky = noted.sky;
    if (noted.sun)
    {
        sun = noted.sun;
        sunSincePresent = true;
    }

    if (noted.shadowRange) shadowRange = *noted.shadowRange;
    if (noted.normals) normals = noted.normals;
    if (noted.albedo) albedo = noted.albedo;

    const auto options = latch.frame();

    try
    {
        if (noted.kick)
        {
            LARGE_INTEGER started{}, finished{};
            QueryPerformanceCounter(&started);
            kick(noted.depth.Get(), options);
            QueryPerformanceCounter(&finished);
            kickTicks += finished.QuadPart - started.QuadPart;
            ++kicksSinceLog;
        }
        // The resolve reads the light this frame's kick asked for.
        if (noted.wait && lightSignalled > lightWaited)
        {
            const performance::Timed timed(immediate.Get(), performance::Pass::GiWait);
            check(immediate->Wait(fence.Get(), lightSignalled), "Waiting for the global illumination");
            lightWaited = lightSignalled;
        }
    }
    catch (const std::exception& error)
    {
        fail(error.what());
    }

    // Noted after the kick: a list's velocity is drawn when the list runs, after the kick before it.
    if (noted.velocity)
    {
        objectVelocity = std::move(noted.velocity);
        objectVelocityDrawn = true;
    }
}

void present() noexcept
{
    expiredNotes += notes.present();
    expiredCameras += gi_inputs::present();

    {
        std::lock_guard lock(executionMutex);
        objectVelocityDrawn = false;
        // The next frame's kick lights with this frame's sun, so none when this frame had no sun pass.
        if (!std::exchange(sunSincePresent, false)) sun.reset();
    }

    const auto asked = latch.present().asked;

    const bool on = asked.needsScene() && !failed;
    lighting = on && asked.runsGlobalIllumination;
    shadowing = on && asked.needsSunRays();
    localShadowing = on && asked.needsLampRays();
    asksDirectLighting = asked.runsDirectLighting;
    reflectingFrame = kick_traces::isReflecting(asked) && wasReflecting();
    if (enabled.exchange(on) && !on)
    {
        // Off gives the GPU memory back.
        std::lock_guard lock(executionMutex);
        gi_renderer::stop();
        gi_textures::reset();
        lightSignalled = lightWaited = 0;
    }

    // Without the scene the strand hair still needs Snake: his models, his bones as drawn and the camera.
    const bool isPosing = !on && wantsStrands.load(std::memory_order_relaxed);
    posing = isPosing;
    {
        std::lock_guard lock(executionMutex);
        arePosed = false;
    }
    gi_inputs::setActive(on || isPosing, isPosing);
#if PHANTOM_FX_DEV_TOOLS
    engine_scene::setActive(on || isPosing, isPosing ? strand_hair::capture::hairModels() : std::span<const std::uint64_t>{});
#else
    engine_scene::setActive(on);
#endif
    if constexpr (DiagnosticLog)
    {
        if (on) logStatus();
    }
}
}
