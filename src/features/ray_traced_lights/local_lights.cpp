#include "features/ray_traced_lights/local_lights.hpp"

#include "camera.hpp"
#include "command_list_notes.hpp"
#include "constant_capture.hpp"
#include "d3d11_helpers.hpp"
#include "dev/perf_record.hpp"
#include "dev_tools.hpp"
#include "features/direct_lighting/direct_lighting.hpp"
#include "features/ray_traced_lights/lamp_shadow_rays.hpp"
#include "features/ray_traced_lights/local_lights_shaders.hpp"
#include "features/ray_traced_lights/strand_lamp_rays.hpp"
#include "dev/dev.hpp"
#include "features/strand_hair/render.hpp"
#include "game_lights.hpp"
#include "game_shaders.hpp"
#include "log.hpp"
#include "passes/ray_tracing/ray_tracing.hpp"
#include "passes/ray_tracing/shaders/gi_shared.h"
#include "performance.hpp"
#include "remaster/remaster.hpp"
#include "resource_dump.hpp"

#include <Windows.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <fstream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace phantom_fx::local_lights
{
namespace
{
using Microsoft::WRL::ComPtr;
using namespace game_lights;
using game_shaders::GamePass, game_shaders::GameShader, game_shaders::GameShaders;
using game_constants::LampLightConstants, game_constants::LampMaterialConstants, game_constants::SceneConstants;
using light_choice::Bounds, light_choice::DrawnLight, light_choice::LocalLight;

// Diagnostics: which lights are drawn over all their reach, shadowed by the rays alone, rather than
// within the volume the game bounds each by: none, those the game gives a shadow map, or every one.
enum class BeyondVolumes : std::uint8_t { None, ShadowMapped, All };

// What the light shaders read: t0 to t10 (the G-buffer, its depth at t2, the mask at t4, the specular
// tables at t8 and t9, the material table at t10), s8 to s11, and the scene, light and material constants
// at b2 to b4.
constexpr UINT ResourceSlots = 11, DepthSlot = 2, MaskSlot = 4, FirstSampler = 8, SamplerCount = 4;
constexpr UINT StrandSlot = 11; // t11 to t14 of light_strands.ps.hlsl
// A light's volume as copied from its draw: its indices, then from VolumeVertexStart its vertices. The
// game's had at most 138 indices and 46 vertices of 16 bytes (2026-10-24).
constexpr UINT VolumeBytes = 4096, VolumeVertexStart = 1024;

// The game's lights with specular have a scale of 1; it is 0 for those without, as its flashlights.
constexpr float AddedSpecular = 1.0f;
// An opened spot stands a hand from its wall, where the highlight of a point is a glare the lamp's wide pane would not give.
constexpr float WideSpecular = 0.05f;
// 1 / the penumbra (penumbraScale) from which a shadow-mapped spot is a beam the game shines in from
// outside through an opening (isBeam). The cells' moonlight has 100000; every other light in 13
// captures had at most 66 (2026-10-24).
constexpr float BeamEdge = 1000.0f;

// light_volume.vs.hlsl reads all four registers: a read past a constant buffer's end is 0 on Windows, but under
// DXVK it reads whatever follows, so a missing one moved the lamps' volumes every frame there.
struct PassConstants
{
    float viewToUv[4];
    std::uint32_t shadow[4]; // As light_strands.ps.hlsl has it
    std::uint32_t volume[4];
    float jitter[4]; // xy: the upscaler's jitter in NDC, which the game's volumes lack (game_light_volumes.hpp)
};

static_assert(sizeof(PassConstants) == 4 * 16, "light_volume.vs.hlsl's LightPass is four registers");

struct BoundsConstants
{
    float clipToWorld[4][4];
    std::uint32_t volume[4];
    std::uint32_t slot[4];
};

// A light's volume's bounds in the world are worked out as it is drawn and read back this many frames
// later, by light (keyOf): the global illumination's bounce and the rays' picks keep it within them, as
// the game does. The game's lights hold still, so the last frame's bounds are this frame's.
constexpr std::uint32_t BoundsReadbacks = 3;
// Frames a light goes undrawn before its bounds go: a map change's loading screen outlasts it, so a new map never meets the old one's.
constexpr std::uint32_t ForgetBoundsAfter = 60;

// A light's volume as its draws had it bound (a box, for a spot its cone within one), copied: the game
// lights only within it (docs/DEVELOPMENT.md, "Ray-traced lights", "Within the game's volume").
struct Volume
{
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view; // Raw
    UINT count{};                          // Indices
    UINT stride{};
    bool wideIndices{};                    // 32-bit
};

// A light's lighting draw as recorded, with what drawing it again on the immediate context needs.
struct Light
{
    DrawnLight drawn;
    std::array<ComPtr<ID3D11ShaderResourceView>, ResourceSlots> resources;
    std::array<ComPtr<ID3D11SamplerState>, SamplerCount> samplers;
    std::array<ComPtr<ID3D11RenderTargetView>, 2> targets;
    Volume volume; // None when it could not be copied: drawn over all its reach
    bool traced{}; // Given to the rays at the frame's kick: the share holds its shadow
    std::uint32_t place{}; // Among the lights the rays were given
    bool isMoved{}; // Or opened, by a remastering rule
};

// A world direction in the light pass's view space, the inverse of game_constants::toWorld's rotation.
std::array<float, 3> worldToView(const SceneConstants& scene, const std::array<float, 3>& world)
{
    std::array<float, 3> view{};
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column) view[column] += scene.view[row][column] * world[row];

    return view;
}

// What a deferred context, then its command list, recorded: its lights, and whether it has a draw point
// (noteDrawPoint).
struct Notes
{
    std::vector<Light> lights;
    bool drawPoint{};

    void merge(Notes later)
    {
        lights.insert(lights.end(), std::make_move_iterator(later.lights.begin()), std::make_move_iterator(later.lights.end()));
        drawPoint = drawPoint || later.drawPoint;
    }
};

// What the effect plan asked for (configure): the ray-traced lights, or traced light alone, which takes the
// game's lights only while it runs (ray_tracing::isDirectLighting).
std::atomic<bool> wantedRunning{}, isForDirectLightingOnly{};
// On with the pipeline and a twin of the game's: the draw points and the lists are followed. Active once a
// frame also had a draw point, whose list draws them again: the game's lights are taken over. Menus and
// loading screens, without one, keep the game's.
std::atomic<bool> enabled{}, active{};
// Multiplies the game's flashlights' light; their reach grows with its square root, as a brighter light
// falls to the same dimness further away.
std::atomic<float> flashlightBrightness{1};
std::atomic<BeyondVolumes> beyondVolumes{};

// The game's shaders that draw the lights of each kind again: their twins (game_lights::isTwin).
constexpr auto TwinRows = [] {
    std::array<const GameShader*, static_cast<std::size_t>(Twin::Count)> rows{};
    for (const auto& row : GameShaders)
        if (row.light && isTwin(*row.light)) rows[static_cast<std::size_t>(row.light->twin)] = &row;

    return rows;
}();

CommandListNotes<Notes> notes;

// The volumes' buffers of lights drawn again, for lights recorded after.
std::mutex volumeMutex;
std::vector<Volume> spareVolumes;

// ---- The immediate context's side, guarded by resourceMutex ----
std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
ID3D11DeviceContext* immediate{};
ComPtr<ID3D11VertexShader> fullScreenShader, volumeShader;
ComPtr<ID3D11PixelShader> shadowShader, beforeVolumeShader, strandShader;
ComPtr<ID3D11BlendState> alphaOnly, shadowed, shadowedOnce;
ComPtr<ID3D11RasterizerState> scissored, farFaces, nearFaces;
ComPtr<ID3D11DepthStencilState> noDepth;
ComPtr<ID3D11Buffer> passBuffer, sceneBuffer, lightBuffer, materialBuffer;
bool pipelineFailed{};
// The frame's lights from the lists run so far, and whether a list with a draw point has run.
std::vector<Light> frameLights;
bool drawPointRan{};
// The volumes' bounds: the shader and its output, its copies on their way back, the lights each holds by
// slot, and this frame's so far.
ComPtr<ID3D11ComputeShader> boundsShader;
ComPtr<ID3D11Buffer> boundsConstants, boundsBuffer;
ComPtr<ID3D11UnorderedAccessView> boundsAccess;
std::array<ComPtr<ID3D11Buffer>, BoundsReadbacks> boundsReadbacks;
std::array<std::vector<std::uint64_t>, BoundsReadbacks> readbackLights;
std::vector<std::uint64_t> frameBoundsLights;
std::uint32_t boundsFrame{};

// The bounds read back, by light, with the frame it was last drawn in; taken at the kick.
struct KeptBounds
{
    Bounds bounds;
    std::uint32_t lastDrawn{};
};

std::mutex boundsMutex;
std::unordered_map<std::uint64_t, KeptBounds> volumeBounds;

// Diagnostics, logged every ten seconds: lights drawn with their shadow and without it (recorded after
// the kick, or the shadow not traced), those of them drawn without their volume, left to the next frame's
// camera or over the mask's bits at the kick, and lost (a frame ended without a draw point after them).
std::atomic<std::uint64_t> drawnShadowed{}, drawnUnshadowed{}, drawnWithoutVolume{}, otherFrame{}, overCap{}, lost{};
// And those direct lighting lit (drawTracedLights).
std::atomic<std::uint64_t> drawnDirectLighting{};
// Diagnostics: contexts' or lists' notes never handed over (CommandListNotes::present).
std::atomic<std::uint64_t> expiredNotes{};

// The shaders, states and buffers, once; call with resourceMutex held. False when unavailable.
bool ensurePipeline()
{
    if (fullScreenShader) return true;
    if (!device || pipelineFailed) return false;

    try
    {
        shadowShader = pixelShader(device.Get(), shaders::Shadow, "light-shadow");
        beforeVolumeShader = pixelShader(device.Get(), shaders::BeforeVolume, "light-before-volume");
        strandShader = pixelShader(device.Get(), shaders::Strands, "light-strands");
        volumeShader = vertexShader(device.Get(), shaders::Volume, "light-volume");

        D3D11_BLEND_DESC blend{};
        blend.RenderTarget[0].SrcBlend = blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blend.RenderTarget[0].DestBlend = blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        blend.RenderTarget[0].BlendOp = blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
        check(device->CreateBlendState(&blend, alphaOnly.ReleaseAndGetAddressOf()), "Creating the lights' shadow blend");

        // The game's (one, one) for its lights, scaled by the shadow in the targets' alpha.
        blend.RenderTarget[0].BlendEnable = TRUE;
        blend.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_ALPHA;
        blend.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
        blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        check(device->CreateBlendState(&blend, shadowed.ReleaseAndGetAddressOf()), "Creating the lights' blend");

        // The same, and no light is left for the pixel after it.
        blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        check(device->CreateBlendState(&blend, shadowedOnce.ReleaseAndGetAddressOf()), "Creating the strands' light blend");

        D3D11_RASTERIZER_DESC rasterizer{};
        rasterizer.FillMode = D3D11_FILL_SOLID;
        rasterizer.CullMode = D3D11_CULL_NONE;
        rasterizer.DepthClipEnable = TRUE;
        rasterizer.ScissorEnable = TRUE;
        check(device->CreateRasterizerState(&rasterizer, scissored.ReleaseAndGetAddressOf()), "Creating the lights' rasterizer state");

        // The game's volumes face out clockwise, as Direct3D's front faces do (all 241 faces in front of
        // the eye in a capture, 2026-10-24): their far faces are the back faces.
        rasterizer.CullMode = D3D11_CULL_FRONT;
        check(device->CreateRasterizerState(&rasterizer, farFaces.ReleaseAndGetAddressOf()), "Creating the lights' far faces state");
        rasterizer.CullMode = D3D11_CULL_BACK;
        check(device->CreateRasterizerState(&rasterizer, nearFaces.ReleaseAndGetAddressOf()), "Creating the lights' near faces state");

        D3D11_DEPTH_STENCIL_DESC depth{};
        depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        depth.DepthFunc = D3D11_COMPARISON_ALWAYS;
        check(device->CreateDepthStencilState(&depth, noDepth.ReleaseAndGetAddressOf()), "Creating the lights' depth state");

        passBuffer = makeConstantBuffer(device.Get(), sizeof(PassConstants), "Creating the lights' pass constants");
        sceneBuffer = makeConstantBuffer(device.Get(), sizeof(SceneConstants), "Creating the lights' scene constants");
        lightBuffer = makeConstantBuffer(device.Get(), sizeof(LampLightConstants), "Creating the lights' light constants");
        materialBuffer = makeConstantBuffer(device.Get(), sizeof(LampMaterialConstants), "Creating the lights' material constants");

        boundsShader = computeShader(device.Get(), shaders::Bounds, "light-volume-bounds");
        boundsConstants = makeConstantBuffer(device.Get(), sizeof(BoundsConstants), "Creating the lights' bounds constants");
        D3D11_BUFFER_DESC bounds{};
        bounds.ByteWidth = GI_MAX_LOCAL_LIGHTS * 2 * 16;
        bounds.Usage = D3D11_USAGE_DEFAULT;
        bounds.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bounds.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bounds.StructureByteStride = 16;
        check(device->CreateBuffer(&bounds, nullptr, boundsBuffer.ReleaseAndGetAddressOf()), "Creating the lights' bounds");
        check(device->CreateUnorderedAccessView(boundsBuffer.Get(), nullptr, boundsAccess.ReleaseAndGetAddressOf()), "Viewing the lights' bounds");
        bounds.Usage = D3D11_USAGE_STAGING;
        bounds.BindFlags = 0;
        bounds.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (auto& readback : boundsReadbacks)
            check(device->CreateBuffer(&bounds, nullptr, readback.ReleaseAndGetAddressOf()), "Creating the lights' bounds readback");

        // Last, so it marks a complete pipeline.
        fullScreenShader = vertexShader(device.Get(), shaders::FullScreen, "light-full-screen");
        log("Ray-traced lights ready.");

        return true;
    }
    catch (const std::exception& error)
    {
        pipelineFailed = true;
        log(std::string("Ray-traced lights unavailable: ") + error.what());

        return false;
    }
}

// The twin that draws the lights of `kind` again, once the game has made it.
ID3D11PixelShader* twinOf(Twin kind)
{
    return game_shaders::firstCreated(*TwinRows[static_cast<std::size_t>(kind)]);
}

bool hasAnyTwin()
{
    return std::ranges::any_of(TwinRows, [](const GameShader* row) { return game_shaders::firstCreated(*row) != nullptr; });
}

// The game's light a shader draws, when its twin is there to draw it again.
const GameLight* gameLightOf(const GameShader* shader)
{
    if (!shader || shader->pass != GamePass::LocalLight || !twinOf(shader->light->twin)) return nullptr;

    return &*shader->light;
}

// What the light's lighting draw binds, or nothing when its constants are unknown.
std::optional<Light> noteOf(ID3D11DeviceContext* context, const GameLight* game)
{
    std::array<ID3D11Buffer*, 3> constants{}; // b2 to b4
    context->PSGetConstantBuffers(SceneConstants::Slot, static_cast<UINT>(constants.size()), constants.data());
    const auto scene = constant_capture::written<SceneConstants>(constants[0]);
    const auto light = constant_capture::written<LampLightConstants>(constants[1]);
    const auto material = constant_capture::written<LampMaterialConstants>(constants[2]);
    for (auto* buffer : constants)
        if (buffer) buffer->Release();
    if (!scene || !light || !material) return std::nullopt;

    Light noted{.drawn = {.game = game, .scene = *scene, .light = *light, .material = *material}};
    std::array<ID3D11ShaderResourceView*, ResourceSlots> resources{};
    context->PSGetShaderResources(0, ResourceSlots, resources.data());
    for (UINT i = 0; i < ResourceSlots; ++i) noted.resources[i].Attach(resources[i]);

    std::array<ID3D11SamplerState*, SamplerCount> samplers{};
    context->PSGetSamplers(FirstSampler, SamplerCount, samplers.data());
    for (UINT i = 0; i < SamplerCount; ++i) noted.samplers[i].Attach(samplers[i]);

    std::array<ID3D11RenderTargetView*, 2> targets{};
    context->OMGetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), nullptr);
    for (std::size_t i = 0; i < targets.size(); ++i) noted.targets[i].Attach(targets[i]);

    UINT viewports = 1;
    context->RSGetViewports(&viewports, &noted.drawn.viewport);
    if (!viewports || !noted.targets[0] || !noted.targets[1]) return std::nullopt;

    // A brighter flashlight: its colour times the brightness, and its falloff's d^16 factor over the
    // brightness^8, which puts the end of its reach (factor^(-1/16)) the brightness's square root further.
    if (game->flashlight)
    {
        const float brightness = flashlightBrightness.load(std::memory_order_relaxed);
        for (auto& channel : noted.drawn.light.color) channel *= brightness;
        noted.drawn.light.falloff[2] /= std::pow(brightness, 8.0f);
    }
    else
    {
        // A lamp the remastering rules tune (remaster/README.md, "Lamps" and "Prefabs": its brightness and its prefab's
        // move).
        auto& lamp = noted.drawn.light;
        const auto at = game_constants::toWorld(noted.drawn.scene, lamp.position, 1);
        const bool isSpot = game->shape == game_lights::Shape::Spot;
        const auto change = remaster::lampChange(at, {lamp.color[0], lamp.color[1], lamp.color[2]},
            isSpot ? std::optional(game_constants::toWorld(noted.drawn.scene, lamp.axis, 0)) : std::nullopt);
        for (auto& channel : lamp.color) channel *= change.brightness;
        const auto delta = worldToView(noted.drawn.scene, change.offset);
        for (int i = 0; i < 3; ++i) lamp.position[i] += delta[i];
        if (isSpot && change.isWide)
        {
            // Past any cosine, so the cone's term is 1 every way.
            lamp.cutOffCosine = -2;
            lamp.penumbraScale = 1;
            lamp.coneExponent = 1;
        }
        if (isSpot && change.isWide) noted.drawn.highlight = WideSpecular;
        noted.isMoved = (isSpot && change.isWide) || change.offset != std::array<float, 3>{};
    }

    return noted;
}

// A beam the game shines in through an opening, as moonlight through a cell's vent: a spot with a shadow
// map and a hard-edged cone. Its light stands metres outside, past geometry its shadow map leaves out
// and the rays do not, so they found it blocked even through the vent; and, 20 to 40 times as bright as
// the room's lamps, it took their share of the rays where it fell. The game keeps it, with its shadow
// map's pattern (docs/DEVELOPMENT.md, "Ray-traced lights", "Beams").
bool isBeam(ID3D11DeviceContext* context, const GameLight& game)
{
    if (!game.shadowMap || game.shape != Shape::Spot) return false;

    const auto light = constant_capture::pixelShaderReads<LampLightConstants>(context);

    return light && light->penumbraScale >= BeamEdge;
}

// A buffer for a light's volume: a drawn light's, or a new one.
Volume spareVolume(ID3D11Device* creator)
{
    {
        std::lock_guard lock(volumeMutex);
        if (!spareVolumes.empty())
        {
            auto volume = std::move(spareVolumes.back());
            spareVolumes.pop_back();
            return volume;
        }
    }

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = VolumeBytes;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    Volume volume;
    check(creator->CreateBuffer(&desc, nullptr, volume.buffer.GetAddressOf()), "Creating a light's volume");

    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_R32_TYPELESS;
    view.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    view.BufferEx.NumElements = VolumeBytes / 4;
    view.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    check(creator->CreateShaderResourceView(volume.buffer.Get(), &view, volume.view.GetAddressOf()), "Viewing a light's volume");

    return volume;
}

// The volume a light's draw has bound, copied on its list before the list's later draws write over it.
// None when it does not fit.
Volume volumeOf(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call) noexcept
{
    try
    {
        ComPtr<ID3D11Buffer> indexBuffer, vertexBuffer;
        DXGI_FORMAT indexFormat{};
        UINT indexOffset{}, stride{}, vertexOffset{};
        context->IAGetIndexBuffer(indexBuffer.GetAddressOf(), &indexFormat, &indexOffset);
        context->IAGetVertexBuffers(0, 1, vertexBuffer.GetAddressOf(), &stride, &vertexOffset);
        if (!indexBuffer || !vertexBuffer || stride < 16 || stride % 4) return {};

        D3D11_BUFFER_DESC indexDesc{}, vertexDesc{};
        indexBuffer->GetDesc(&indexDesc);
        vertexBuffer->GetDesc(&vertexDesc);
        const bool wide = indexFormat == DXGI_FORMAT_R32_UINT;
        const UINT indexSize = wide ? 4 : 2;
        const UINT indexStart = indexOffset + call.first * indexSize, indexBytes = call.count * indexSize;
        const std::int64_t vertexStart = std::int64_t{vertexOffset} + std::int64_t{call.vertexOffset} * stride;
        if (indexBytes > VolumeVertexStart || indexStart + indexBytes > indexDesc.ByteWidth || vertexStart < 0 || vertexStart >= vertexDesc.ByteWidth)
            return {};

        ComPtr<ID3D11Device> creator;
        context->GetDevice(creator.GetAddressOf());
        auto volume = spareVolume(creator.Get());
        const D3D11_BOX indices{indexStart, 0, 0, indexStart + indexBytes, 1, 1};
        context->CopySubresourceRegion(volume.buffer.Get(), 0, 0, 0, 0, indexBuffer.Get(), 0, &indices);

        const auto first = static_cast<UINT>(vertexStart);
        const D3D11_BOX vertices{first, 0, 0, first + std::min(VolumeBytes - VolumeVertexStart, vertexDesc.ByteWidth - first), 1, 1};
        context->CopySubresourceRegion(volume.buffer.Get(), 0, VolumeVertexStart, 0, 0, vertexBuffer.Get(), 0, &vertices);
        volume.count = call.count;
        volume.stride = stride;
        volume.wideIndices = wide;

        return volume;
    }
    catch (...)
    {
        return {};
    }
}

// Whether the light's bounds are known, keeping them for another while if they are.
bool renewVolumeBounds(const DrawnLight& light)
{
    std::lock_guard lock(boundsMutex);
    const auto found = volumeBounds.find(light_choice::keyOf(light));
    if (found == volumeBounds.end()) return false;

    found->second.lastDrawn = boundsFrame;

    return true;
}

// The bounds of the light's volume as read back, if they have come back yet. A flashlight's moves with it.
std::optional<Bounds> volumeBoundsOf(const DrawnLight& light)
{
    if (light.game->flashlight) return std::nullopt;

    std::lock_guard lock(boundsMutex);
    const auto found = volumeBounds.find(light_choice::keyOf(light));
    if (found == volumeBounds.end()) return std::nullopt;

    return found->second.bounds;
}

// The light once more, within the game's volume for it: on the volume's far faces its shadow into the
// targets' alpha, none of it where a surface lies short of the near faces, then on the far faces the
// game's light of its kind with specular scaled by it. Without its volume, a full-screen triangle over
// its reach. `isOnlyStrands`: on the strand hair alone, as direct lighting
// lit the rest. Call with resourceMutex held, the pipeline made.
void drawAgain(const Light& light, bool isOnlyStrands)
{
    const auto& drawn = light.drawn;
    const auto reach = light_choice::reachOf(drawn);
    if (!reach) return;

    const auto [width, height] = sizeOf(light.targets[0].Get());
    if (!width || !height) return;

    const auto strands = strand_hair::render::drawn(width, height);
    if (isOnlyStrands && !strands) return;

    ID3D11ShaderResourceView* share = light.traced ? lamp_shadow_rays::share(width, height) : nullptr;
    ID3D11ShaderResourceView* reaching = light.traced ? strand_lamp_rays::reaching(width, height) : nullptr;
    if (!isOnlyStrands) ++(share ? drawnShadowed : drawnUnshadowed);

    const auto& volume = light.volume;
    if (!volume.view) ++drawnWithoutVolume;

    const auto beyond = beyondVolumes.load(std::memory_order_relaxed);
    const bool withinVolume = volume.view && beyond != BeyondVolumes::All && !(beyond == BeyondVolumes::ShadowMapped && drawn.game->shadowMap);
    const auto& viewport = drawn.viewport;
    const bool isMasked = drawn.game->twin == Twin::MaskedSpotNA || drawn.game->twin == Twin::MaskedSpot2;
    const PassConstants pass{{viewport.Width / static_cast<float>(width), viewport.Height / static_cast<float>(height),
                                 viewport.TopLeftX / static_cast<float>(width), viewport.TopLeftY / static_cast<float>(height)},
        {isMasked, share ? 1u : 0u, drawn.game->shape == Shape::Spot, drawn.game->falloff == Falloff::Sixteenth}, {volume.wideIndices ? 1u : 0u, volume.stride, VolumeVertexStart, reaching ? light.place + 1 : 0},
        {drawn.scene.cameraCenterOffset[0], drawn.scene.cameraCenterOffset[1], 0, 0}};
    auto constants = drawn.light;
    if (!drawn.game->specular) constants.specularScale = AddedSpecular;
    constants.specularScale *= drawn.highlight;
    check(write(immediate, passBuffer.Get(), pass), "Writing the lights' constants");
    check(write(immediate, sceneBuffer.Get(), drawn.scene), "Writing the lights' constants");
    check(write(immediate, lightBuffer.Get(), constants), "Writing the lights' constants");
    check(write(immediate, materialBuffer.Get(), drawn.material), "Writing the lights' constants");

    ID3D11RenderTargetView* targets[]{light.targets[0].Get(), light.targets[1].Get()};
    immediate->OMSetRenderTargets(2, targets, nullptr);
    immediate->RSSetViewports(1, &viewport);
    immediate->RSSetScissorRects(1, &*reach);

    ID3D11ShaderResourceView* shadowResources[]{share, light.resources[DepthSlot].Get()};
    immediate->PSSetShader(shadowShader.Get(), nullptr, 0);
    immediate->PSSetConstantBuffers(0, 1, passBuffer.GetAddressOf());
    immediate->PSSetShaderResources(0, 2, shadowResources);
    immediate->OMSetBlendState(alphaOnly.Get(), nullptr, 0xFFFFFFFF);
    if (withinVolume)
    {
        immediate->VSSetShader(volumeShader.Get(), nullptr, 0);
        immediate->VSSetShaderResources(0, 1, volume.view.GetAddressOf());
        immediate->RSSetState(farFaces.Get());
        immediate->Draw(volume.count, 0);

        immediate->PSSetShader(beforeVolumeShader.Get(), nullptr, 0);
        immediate->RSSetState(nearFaces.Get());
        immediate->Draw(volume.count, 0);
        immediate->RSSetState(farFaces.Get());
    }
    else
    {
        immediate->VSSetShader(fullScreenShader.Get(), nullptr, 0);
        immediate->RSSetState(scissored.Get());
        immediate->Draw(3, 0);
    }

    std::array<ID3D11ShaderResourceView*, ResourceSlots> resources{};
    for (UINT i = 0; i < ResourceSlots; ++i) resources[i] = light.resources[i].Get();
    std::array<ID3D11SamplerState*, SamplerCount> samplers{};
    for (UINT i = 0; i < SamplerCount; ++i) samplers[i] = light.samplers[i].Get();
    ID3D11Buffer* lightConstants[]{sceneBuffer.Get(), lightBuffer.Get(), materialBuffer.Get()}; // b2 to b4
    immediate->PSSetShaderResources(0, ResourceSlots, resources.data());
    immediate->PSSetSamplers(FirstSampler, SamplerCount, samplers.data());
    immediate->PSSetConstantBuffers(SceneConstants::Slot, 3, lightConstants);
    if (strands)
    {
        ID3D11ShaderResourceView* views[]{strands.record.Get(), strands.density.Get(), strands.fromView.Get(), reaching};
        ID3D11ShaderResourceView* none[std::size(views)]{};
        immediate->PSSetShaderResources(StrandSlot, static_cast<UINT>(std::size(views)), views);
        immediate->PSSetShader(strandShader.Get(), nullptr, 0);
        immediate->OMSetBlendState(shadowedOnce.Get(), nullptr, 0xFFFFFFFF);
        immediate->Draw(withinVolume ? volume.count : 3, 0);
        immediate->PSSetShaderResources(StrandSlot, static_cast<UINT>(std::size(none)), none);
        logOnce("Strand hair: the lamps light the strands as hair.");
    }
    if (isOnlyStrands) return;

    immediate->PSSetShader(twinOf(drawn.game->twin), nullptr, 0);
    immediate->OMSetBlendState(shadowed.Get(), nullptr, 0xFFFFFFFF);
    immediate->Draw(withinVolume ? volume.count : 3, 0);
}

// The world-space bounds of the frame's lights' volumes into boundsBuffer, a slot each, for present to read
// back into volumeBounds. Call with resourceMutex held, the pipeline made.
void measureVolumes()
{
    bool bound{};
    for (const auto& light : frameLights)
    {
        const auto& volume = light.volume;
        if (!volume.view || light.drawn.game->flashlight || renewVolumeBounds(light.drawn)
            || frameBoundsLights.size() >= GI_MAX_LOCAL_LIGHTS)
            continue;

        // The volume's vertices are the game's, without the jitter its m_projectionView has.
        auto scene = light.drawn.scene;
        camera::applyJitter(scene, {-scene.cameraCenterOffset[0], -scene.cameraCenterOffset[1]});
        camera::Matrix projectionView{};
        for (std::size_t i = 0; i < projectionView.size(); ++i) projectionView[i] = scene.projectionView[i / 4][i % 4];
        const auto clipToWorld = camera::inverse(projectionView);
        BoundsConstants constants{{}, {volume.wideIndices ? 1u : 0u, volume.stride, VolumeVertexStart, volume.count},
            {static_cast<std::uint32_t>(frameBoundsLights.size()), 0, 0, 0}};
        for (std::size_t i = 0; i < clipToWorld.size(); ++i) constants.clipToWorld[i / 4][i % 4] = static_cast<float>(clipToWorld[i]);
        check(write(immediate, boundsConstants.Get(), constants), "Writing the lights' bounds constants");
        if (!bound)
        {
            immediate->CSSetShader(boundsShader.Get(), nullptr, 0);
            immediate->CSSetConstantBuffers(0, 1, boundsConstants.GetAddressOf());
            immediate->CSSetUnorderedAccessViews(0, 1, boundsAccess.GetAddressOf(), nullptr);
            bound = true;
        }

        immediate->CSSetShaderResources(0, 1, volume.view.GetAddressOf());
        immediate->Dispatch(1, 1, 1);
        frameBoundsLights.push_back(light_choice::keyOf(light.drawn));
    }

    if (!bound) return;

    ID3D11ShaderResourceView* noView{};
    ID3D11UnorderedAccessView* noAccess{};
    ID3D11Buffer* noConstants{};
    immediate->CSSetShaderResources(0, 1, &noView);
    immediate->CSSetUnorderedAccessViews(0, 1, &noAccess, nullptr);
    immediate->CSSetConstantBuffers(0, 1, &noConstants);
    immediate->CSSetShader(nullptr, nullptr, 0);
}

// The bounds measured this frame on their way back, and those of a frame BoundsReadbacks - 1 ago into
// volumeBounds once the GPU is past them. Call with resourceMutex held.
void readVolumeBounds()
{
    if (!boundsBuffer) return;

    const auto slot = boundsFrame++ % BoundsReadbacks;
    {
        std::lock_guard lock(boundsMutex);
        std::erase_if(volumeBounds, [](const auto& kept) { return boundsFrame - kept.second.lastDrawn > ForgetBoundsAfter; });
    }

    if (!frameBoundsLights.empty())
    {
        immediate->CopyResource(boundsReadbacks[slot].Get(), boundsBuffer.Get());
        readbackLights[slot] = std::move(frameBoundsLights);
    }
    else readbackLights[slot].clear();
    frameBoundsLights.clear();

    const auto oldest = (slot + 1) % BoundsReadbacks;
    auto& lights = readbackLights[oldest];
    if (lights.empty()) return;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(immediate->Map(boundsReadbacks[oldest].Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) return;

    const auto* corners = static_cast<const float*>(mapped.pData);
    {
        std::lock_guard lock(boundsMutex);
        for (std::size_t i = 0; i < lights.size(); ++i)
            volumeBounds[lights[i]] = {{corners[i * 8], corners[i * 8 + 1], corners[i * 8 + 2], corners[i * 8 + 4], corners[i * 8 + 5], corners[i * 8 + 6]},
                boundsFrame};
    }

    immediate->Unmap(boundsReadbacks[oldest].Get(), 0);
    lights.clear();
}

// The checksum of the game's shader for `game`, which names the light in the frame record.
const char* checksumOf(const GameLight* game)
{
    const auto row = std::ranges::find_if(GameShaders, [&](const GameShader& shader) { return shader.light && &*shader.light == game; });

    return row != std::end(GameShaders) ? row->checksum : "unknown";
}

// Developer: while F10 records a frame, what the lights are drawn from and into, in the frame's dump
// folder: the light targets ("when" before or after), and before, the rays' share, the depth and each
// light in world space.
void saveForRecord(const std::filesystem::path& folder, int batch, const char* when)
{
    const auto& first = frameLights.front();
    const auto prefix = "lights-" + std::to_string(batch) + "-";
    const auto save = [&](ID3D11View* view, DXGI_FORMAT format, const std::string& name) {
        if (!view) return;

        ComPtr<ID3D11Resource> resource;
        view->GetResource(resource.GetAddressOf());
        saveTexture(immediate, resource.Get(), format, folder / (prefix + name + ".dds"));
    };

    save(first.targets[0].Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, std::string(when) + "-diffuse");
    save(first.targets[1].Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, std::string(when) + "-specular");
    if (std::string(when) != "before") return;

    const auto [width, height] = sizeOf(first.targets[0].Get());
    save(lamp_shadow_rays::share(width, height), DXGI_FORMAT_R16_FLOAT, "share");
    save(first.resources[DepthSlot].Get(), DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, "depth");

    std::ofstream list(folder / (prefix + "lights.txt"), std::ios::trunc);
    for (const auto& light : frameLights)
    {
        const auto& drawn = light.drawn;
        const auto bounds = volumeBoundsOf(drawn);
        const auto rays = light_choice::forRays(drawn, bounds);
        const auto at = game_constants::toWorld(drawn.scene, drawn.light.position, 1);
        const auto way = game_constants::toWorld(drawn.scene, drawn.light.axis, 0);
        list << checksumOf(drawn.game) << (light.traced ? " traced" : " untraced") << (light.volume.view ? " volume " : " no volume ")
             << light.volume.count << " at " << at[0] << ' ' << at[1] << ' ' << at[2] << " way " << way[0] << ' ' << way[1] << ' ' << way[2]
             << " colour " << drawn.light.color[0] << ' ' << drawn.light.color[1] << ' ' << drawn.light.color[2] << " range " << rays.range
             << " shadow map from " << rays.shadowStart;
        if (bounds)
            list << " volume from " << (*bounds)[0] << ' ' << (*bounds)[1] << ' ' << (*bounds)[2] << " to " << (*bounds)[3] << ' ' << (*bounds)[4] << ' '
                 << (*bounds)[5];
        list << " eye " << drawn.scene.eye[0] << ' ' << drawn.scene.eye[1] << ' ' << drawn.scene.eye[2] << '\n';
    }
}

// Direct lighting (direct_lighting::addLampLight) once for every light the frame's kick traced (`traced`);
// false while it does not light them.
bool addDirectLighting()
{
    const auto traced = std::ranges::find_if(frameLights, &Light::traced);
    if (traced == frameLights.end() || !direct_lighting::addLampLight(immediate, traced->targets[0].Get(), traced->targets[1].Get())) return false;

    drawnDirectLighting += std::ranges::count_if(frameLights, &Light::traced);

    return true;
}

// The frame's lights so far, on the immediate context; call with resourceMutex held. The command lists
// the immediate context runs next set their own state, so this only unbinds what it bound.
void drawFrameLights()
{
    if (frameLights.empty()) return;

    try
    {
        if (!ensurePipeline() || !immediate)
        {
            lost += frameLights.size();
            frameLights.clear();
            return;
        }

        // Direct lighting lit the lights the kick traced, timed as its own; the others are drawn again, unshadowed,
        // and on the strand hair every one.
        const bool isDirectLighting = addDirectLighting();
        const performance::Timed timed(immediate, performance::Pass::LocalLights);
        immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        immediate->IASetInputLayout(nullptr);
        immediate->VSSetConstantBuffers(0, 1, passBuffer.GetAddressOf());
        immediate->GSSetShader(nullptr, nullptr, 0);
        immediate->OMSetDepthStencilState(noDepth.Get(), 0);
        static int recordBatch{};
        const auto record = DiagnosticLog ? dev::recordingDirectory() : std::filesystem::path{};
        if (record.empty()) recordBatch = 0;
        else saveForRecord(record, recordBatch, "before");

        for (const auto& light : frameLights)
            drawAgain(light, isDirectLighting && light.traced);

        measureVolumes();
        if (!record.empty()) saveForRecord(record, recordBatch++, "after");

        // The draws reading the volumes are queued: a list that copies into one again runs after them.
        std::lock_guard lock(volumeMutex);
        for (auto& light : frameLights)
            if (light.volume.buffer) spareVolumes.push_back(std::move(light.volume));
    }
    catch (const std::exception& error)
    {
        log(std::string("Ray-traced lights: ") + error.what());
    }

    frameLights.clear();
    std::array<ID3D11ShaderResourceView*, ResourceSlots> noResources{};
    std::array<ID3D11Buffer*, 5> noConstants{};
    immediate->PSSetShaderResources(0, ResourceSlots, noResources.data());
    immediate->VSSetShaderResources(0, 1, noResources.data());
    immediate->PSSetConstantBuffers(0, static_cast<UINT>(noConstants.size()), noConstants.data());
    immediate->VSSetConstantBuffers(0, 1, noConstants.data());
    immediate->OMSetRenderTargets(0, nullptr, nullptr);
    immediate->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    immediate->OMSetDepthStencilState(nullptr, 0);
    immediate->RSSetState(nullptr);
    immediate->VSSetShader(nullptr, nullptr, 0);
    immediate->PSSetShader(nullptr, nullptr, 0);
}

// Diagnostics: what became of the lights, every ten seconds while any came.
void logLights()
{
    static std::uint64_t lastLog{};
    const auto now = GetTickCount64();
    if (now - lastLog < 10'000) return;

    lastLog = now;
    const auto shadowedCount = drawnShadowed.exchange(0), unshadowedCount = drawnUnshadowed.exchange(0);
    const auto withoutVolumeCount = drawnWithoutVolume.exchange(0);
    const auto otherCount = otherFrame.exchange(0), overCount = overCap.exchange(0), lostCount = lost.exchange(0);
    const auto expiredCount = expiredNotes.exchange(0);
    const auto directLightingCount = drawnDirectLighting.exchange(0);
    if (shadowedCount + unshadowedCount + otherCount + overCount + lostCount + expiredCount + directLightingCount == 0) return;

    std::size_t boundsCount{};
    {
        std::lock_guard lock(boundsMutex);
        boundsCount = volumeBounds.size();
    }

    log("Lights in ten seconds: " + std::to_string(directLightingCount) + " lit by direct lighting, " + std::to_string(shadowedCount) + " drawn with their ray-traced shadow, "
        + std::to_string(unshadowedCount)
        + " without (recorded after the kick, or not traced), " + std::to_string(withoutVolumeCount)
        + " of all drawn without the game's volume; at the kicks " + std::to_string(otherCount) + " left for another frame's camera, "
        + std::to_string(overCount) + " over the " + std::to_string(GI_MAX_LOCAL_LIGHTS) + " the rays take; " + std::to_string(lostCount)
        + " lost (no draw point after them); " + std::to_string(expiredCount) + " contexts' or lists' notes expired; "
        + std::to_string(boundsCount) + " lights' volume bounds kept.");
}
}

void attach(ID3D11Device* gameDevice, ID3D11DeviceContext* gameImmediate) noexcept
{
    const bool enable = wantedRunning;
    std::lock_guard lock(resourceMutex);
    device = gameDevice;
    immediate = gameImmediate;
    if (enable) ensurePipeline();
}

void detach() noexcept
{
    enabled = active = false;
    {
        std::lock_guard lock(resourceMutex);
        fullScreenShader.Reset();
        volumeShader.Reset();
        shadowShader.Reset();
        beforeVolumeShader.Reset();
        alphaOnly.Reset();
        shadowed.Reset();
        scissored.Reset();
        farFaces.Reset();
        nearFaces.Reset();
        noDepth.Reset();
        passBuffer.Reset();
        sceneBuffer.Reset();
        lightBuffer.Reset();
        materialBuffer.Reset();
        boundsShader.Reset();
        boundsConstants.Reset();
        boundsBuffer.Reset();
        boundsAccess.Reset();
        for (auto& readback : boundsReadbacks) readback.Reset();
        for (auto& lights : readbackLights) lights.clear();
        frameBoundsLights.clear();
        frameLights.clear();
        drawPointRan = false;
        device.Reset();
        immediate = nullptr;
        pipelineFailed = false;
    }

    notes.clear();

    {
        std::lock_guard lock(volumeMutex);
        spareVolumes.clear();
    }

    {
        std::lock_guard lock(boundsMutex);
        volumeBounds.clear();
    }
}

void configure(const Configuration& configuration) noexcept
{
    // Direct lighting lights them from their records (direct_lighting::addLampLight), with or without the ray-traced lights.
    const bool rayTraced = configuration.effects.runs(Effect::RayTracedLights);
    const bool running = rayTraced || configuration.effects.runs(Effect::DirectLighting);
    wantedRunning = running;
    isForDirectLightingOnly = !rayTraced;
    flashlightBrightness = configuration.settings.rayTracedLights.flashlightBrightness;
    beyondVolumes = static_cast<BeyondVolumes>(std::clamp(configuration.diagnostics.lightVolumes, 0, 2));

    if (!running) return;

    std::lock_guard lock(resourceMutex);
    ensurePipeline();
}

Health health()
{
    if (!wantedRunning) return {};

    {
        std::lock_guard lock(resourceMutex);
        if (pipelineFailed) return Health::unavailable("Ray-traced lights are unavailable (see PhantomFX.log).");
    }

    if (!hasAnyTwin()) return Health::waiting("The game has not loaded its light shaders yet.");

    return ray_tracing::health();
}

bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (!active.load(std::memory_order_relaxed) || !call.indexed || call.instances != 1) return false;

    try
    {
        const auto* game = gameLightOf(shader.row());
        if (!game || isBeam(context, *game)) return false;

        // For direct lighting alone, the game draws its lights while the rays do not light them.
        if (isForDirectLightingOnly.load(std::memory_order_relaxed) && !ray_tracing::isDirectLighting()) return false;

        // A smaller camera's light, as the intro mirror's: the rays trace the main view only.
        if (!viewportFillsTarget(context)) return false;

        // The stencil-marking draw writes no colour: drawn as the game does, but here, so that lamp
        // contact shadows (lamp_contact_shadows.hpp) do not trace a light the rays shadow.
        ComPtr<ID3D11BlendState> blend;
        float blendFactor[4]{};
        UINT sampleMask{};
        context->OMGetBlendState(blend.GetAddressOf(), blendFactor, &sampleMask);
        D3D11_BLEND_DESC desc{};
        if (blend) blend->GetDesc(&desc);
        if (blend && desc.RenderTarget[0].RenderTargetWriteMask == 0)
        {
            context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
            return true;
        }

        auto noted = noteOf(context, game);
        if (!noted) return false;

        // The game's volume fits the light where the game has it, and cuts a moved one off along its faces.
        if (!noted->isMoved) noted->volume = volumeOf(context, call);

        // The lighting draw keeps its stencil work, without its light: no pixel shader.
        context->PSSetShader(nullptr, nullptr, 0);
        context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
        context->PSSetShader(shader.object(), nullptr, 0);

        notes.note(reinterpret_cast<std::uint64_t>(context), [&](Notes& contextNotes) { contextNotes.lights.push_back(std::move(*noted)); });
        return true;
    }
    catch (...)
    {
        return false;
    }
}

void noteDrawPoint(ID3D11DeviceContext* context) noexcept
{
    if (!enabled.load(std::memory_order_relaxed)) return;

    try
    {
        notes.note(reinterpret_cast<std::uint64_t>(context), [](Notes& contextNotes) { contextNotes.drawPoint = true; });
    }
    catch (...)
    {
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

std::vector<TracedLight> takeForTrace(const SceneConstants& camera) noexcept
{
    std::vector<TracedLight> lights;
    if (!active.load(std::memory_order_relaxed)) return lights;

    try
    {
        notes.withWaiting([&](auto&& waiting) {
            std::vector<Light*> untraced;
            std::vector<const DrawnLight*> drawn;
            for (auto& noted : waiting)
                for (auto& light : noted.lights)
                    if (!light.traced)
                    {
                        untraced.push_back(&light);
                        drawn.push_back(&light.drawn);
                    }

            const auto choice = light_choice::choose(drawn, camera);
            otherFrame += choice.otherFrame;
            overCap += choice.overCap;
            if constexpr (DevTools) perf_record::onLights(choice.taken.size(), choice.overCap);
            for (const auto index : choice.taken)
            {
                auto& light = *untraced[index];
                light.traced = true;
                light.place = static_cast<std::uint32_t>(lights.size());
                auto rays = light_choice::forRays(light.drawn, volumeBoundsOf(light.drawn));
                lights.push_back({rays, rays.isMasked ? light.resources[MaskSlot] : nullptr});
            }
        });
    }
    catch (...)
    {
        lights.clear();
    }

    return lights;
}

void executing(ID3D11DeviceContext* context, std::uint64_t list) noexcept
{
    if (!enabled.load(std::memory_order_relaxed)) return;

    auto noted = notes.take(list);
    if (!noted) return;

    std::lock_guard lock(resourceMutex);
    if (context != immediate) return;

    try
    {
        for (auto& light : noted->lights) frameLights.push_back(std::move(light));
    }
    catch (...)
    {
    }

    // A list with a draw point comes after the game's lights, and waits for the rays: the lights so far are
    // drawn before it. Never at once in a later list: that list has not run yet, so neither have the copies
    // of its lights' volumes, nor has the immediate context waited for the rays a later kick traced. A
    // second camera, as the intro's mirror, draws its lights after the first camera's draw point.
    if (!noted->drawPoint) return;

    drawPointRan = true;
    drawFrameLights();
}

void present() noexcept
{
    bool sawDrawPoint{};
    {
        std::lock_guard lock(resourceMutex);
        lost += frameLights.size();
        frameLights.clear();
        sawDrawPoint = drawPointRan;
        drawPointRan = false;
        if (immediate) readVolumeBounds();
    }

    // Notes of lists that never ran go, as do a context's left unfinished.
    expiredNotes += notes.present();

    bool on = wantedRunning;
    {
        std::lock_guard lock(resourceMutex);
        on = on && fullScreenShader && !pipelineFailed;
    }

    on = on && hasAnyTwin();
    enabled = on;
    active = on && sawDrawPoint;
    if constexpr (DiagnosticLog) logLights();
}
}
