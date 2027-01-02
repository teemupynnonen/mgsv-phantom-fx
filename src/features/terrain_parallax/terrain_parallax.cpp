#include "features/terrain_parallax/terrain_parallax.hpp"

#include "constant_capture.hpp"
#include "d3d11_helpers.hpp"
#include "features/terrain_parallax/height_atlas.hpp"
#include "features/terrain_parallax/player_feed.hpp"
#include "features/terrain_parallax/terrain_parallax_shaders.hpp"
#include "features/terrain_parallax/trail_stamp.hpp"
#include "frame_latch.hpp"
#include "game_shaders.hpp"
#include "hresult.hpp"
#include "log.hpp"
#include "passes/relief_target.hpp"
#include "passes/shader_copies.hpp"
#include "passes/sun_light_pass.hpp"
#include "performance.hpp"
#include "shader_bytecode.hpp"
#if PHANTOM_FX_DEV_TOOLS
#include "hot_shader.hpp"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <cmath>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace phantom_fx::terrain_parallax
{
using fxcore::FrameLatch;
using game_constants::ObjectConstants;
namespace
{
using Microsoft::WRL::ComPtr;

struct Latched
{
    TerrainParallax settings;
    bool isRunning{};
};

FrameLatch<Latched> latch;
std::atomic<bool> running{};

// Slots the game's terrain shaders leave free (their disassembly: t0-t2, t4, t6-t9, b2, b4, b5).
constexpr UINT ParallaxSlot = 8, HeightSlot = 3, TrailSlot = 5;
constexpr UINT PressedSlot = 6, SandDepthSlot = 13, SandMaskSlot = 14, SceneSlot = 2, LinearWrapSlot = 10; // The tessellated sand's (shaders/sand_surface.hlsli)

// The game's two terrain G-buffer shaders by their DXBC checksum: with the world texture, and the near one without.
constexpr std::string_view Checksums[2]{"d599e1f139f2d5e79467ed409cbb68c8", "faab3d907cce757022ded1d9742f576a"};
ShaderCopies gameShaders; // Every copy of the game's two shaders, by their Checksums index
// The game's footprints, hidden while the sand keeps real ones: TppSkidmarksDecal_ps in the G-buffer, Primitive_TppFootPrint_ps over the picture.
constexpr std::string_view FootprintChecksums[]{"9af092ac91cf7bcaca5239e7b0055f46", "40d25a35f26deb8aa640ac6085ac73fa"};
ShaderCopies footprintShaders;
// NewTerrain_Depth_ps: the terrain's depth, drawn before its colour.
constexpr std::string_view DepthChecksum = "45bc53d23272dbfcd9108a611174c65a";
ShaderCopies depthShaders;
// NewTerrain_PackedMaterial_vs: the terrain's place on the heightmap with its position, which the depth's own leaves out.
constexpr std::string_view VertexChecksum = "076e3600333e90a468ab962d021c3857";

struct Parallax
{
    float depth[MaterialCount]; // In metres
    float steps, view, worldMetres;
    // A float3 may not straddle a 16-byte register in the shader, so this fills one first and the sun starts at c5: 1 where the
    // shader writes the relief's depth, the main view's G-buffer.
    float writesDepth;
    float sun[3]; // Towards the sun, in the world; each draw turns it by its own view matrix
    float lodBias; // Added to the material LOD the fades go by: -log2 of the menu's distance, so 2x reaches twice as far
    float worldScaleXz[2]; // c6: xy the terrain's world scale (x, z)
    float worldOffsetXz[2]; // c6: zw its world offset (x, z)
    float trailCentre[2]; // c7: xy the trail buffer's centre in the world (x, z)
    float trailMetres; // c7: z its side in metres
    float trailPerMetre; // c7: w 1 / side
    float isTessellated; // c8
    std::uint32_t sandMaterials; // c8: y TerrainMap's
    float padding[2];
};

static_assert(sizeof(Parallax) == 144 && offsetof(Parallax, sun) == 80 && offsetof(Parallax, worldScaleXz) == 96
        && offsetof(Parallax, trailCentre) == 112,
    "The shader's SunWorld is at c5: a float3 cannot straddle a register; world xz and the trail are c6 and c7.");

// Towards the sun, in the world, from the game's sun pass. Empty until one has run: no shadows rather than wrong ones.
std::mutex sunMutex;
std::array<float, 3> sunWorld{};
float dot(const std::array<float, 3>& a, const std::array<float, 3>& b) noexcept { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// The march's most steps, at a grazing view; a third of them looking straight down.
constexpr float Steps = 24.0f;

std::filesystem::path folder;

// ---- Direct3D, guarded by resourceMutex, never held through a Direct3D call on a recording thread ----
std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
std::array<ComPtr<ID3D11PixelShader>, 2> replacements; // [the gameShaders index]
struct Heights
{
    ComPtr<ID3D11ShaderResourceView> view;
    std::array<float, MaterialCount> reliefMetres{};
};
struct MapResources
{
    const TerrainMap* map{};
    Heights heights;
    std::array<float, MaterialCount> depthMetres{}; // Each material's relief, times the menu's depth
    // Remade when the menu or the sun changes: [1] for the main view's G-buffer, which takes the relief's depth; [0] for the others,
    // as the shadow cascades, whose projection the march's depth does not follow.
    std::array<ComPtr<ID3D11Buffer>, 2> parallax;
    std::filesystem::file_time_type written{};
};
std::vector<MapResources> maps;
// The sand's trail heightfield (trail_stamp.hpp): one wrapped world square, centred where Snake first stood.
ComPtr<ID3D11Texture2D> trailTexture;
ComPtr<ID3D11ShaderResourceView> trailView;
std::vector<float> trailDepths;
// The tessellated sand's; its shaders are null when it could not be made.
ComPtr<ID3D11VertexShader> gameVertex;
ComPtr<ID3D11HullShader> sandHull;
ComPtr<ID3D11DomainShader> sandDomain;
ComPtr<ID3D11Texture2D> pressedTexture;
ComPtr<ID3D11ShaderResourceView> pressedView;
std::vector<std::uint8_t> pressedCells;
// Where the ground is the sand that deforms (shaders/sand_mask.cs.hlsl).
constexpr UINT SandMaskSize = 512;
ComputeTexture sandMask;
ComPtr<ID3D11ComputeShader> sandMaskShader;
std::atomic<bool> mapHasSand{};
std::atomic<std::uint64_t> sandMarkedAt{}; // The frame it was last made in, counted from 1; 0 never
TrailBounds trailDirty;
bool hasTrailDirty{}, trailCentred{};
BodyTrail bodyTrail;
HorseTrail horseTrail;
std::array<float, 3> lastBodyPlace{};
std::array<float, 2> trailCentre{};
std::uint64_t sampledPresent{};
bool hasSampledPresent{}, hasPoseTime{};
std::chrono::steady_clock::time_point lastPoseTime{};
std::atomic<std::uint64_t> presents{};
struct Made
{
    float depth;
    float distance;
    TerrainView view;
    std::array<float, 3> sun;
    std::array<float, 2> trailCentre;
    bool isTessellated; // Both the depth's and the colour's draws go by this one
    bool operator==(const Made&) const = default;
};
std::optional<Made> made;
std::atomic<bool> hasPipelineFailed{}, hasNoHeights{};
#if PHANTOM_FX_DEV_TOOLS
// A dev build reloads the shaders as they are saved, and an atlas as tools/terrain_height writes it.
std::array<std::unique_ptr<HotShader>, 2> hot; // [the gameShaders index]
std::unique_ptr<HotShader> hotHull, hotDomain;
std::vector<std::pair<const TerrainMap*, std::filesystem::file_time_type>> tried; // Atlases that failed to load, as last written
std::chrono::steady_clock::time_point lastLook;
#endif

Heights loadHeights(ID3D11Device* on, const std::filesystem::path& file)
{
    std::ifstream stream(file, std::ios::binary);
    if (!stream) return {};

    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    const auto layout = layoutOf(bytes);
    if (!layout) throw std::runtime_error(file.filename().string() + " is not a terrain height atlas");

    std::vector<D3D11_SUBRESOURCE_DATA> data(layout->mips);
    for (std::uint32_t mip = 0; mip < layout->mips; ++mip) data[mip] = {bytes.data() + layout->offsets[mip], AtlasSize >> mip, 0};

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = layout->width;
    desc.Height = layout->height;
    desc.MipLevels = layout->mips;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    ComPtr<ID3D11Texture2D> texture;
    Heights heights{.reliefMetres = layout->reliefMetres};
    check(on->CreateTexture2D(&desc, data.data(), texture.GetAddressOf()), "Creating the terrain's heights");
    check(on->CreateShaderResourceView(texture.Get(), nullptr, heights.view.GetAddressOf()), "Creating the terrain's heights' view");

    return heights;
}

// Made whole, with the sun in it: a buffer written while the frame is recorded would carry whichever write came last by the time it
// is drawn.
ComPtr<ID3D11Buffer> makeParallax(const MapResources& resources, const Made& settings, const std::array<float, 3>& sun, bool writesDepth)
{
    Parallax values{.steps = Steps, .worldMetres = resources.map->worldScale[0], .writesDepth = writesDepth ? 1.0f : 0.0f, .sun = {sun[0], sun[1], sun[2]}};
    values.view = static_cast<float>(settings.view);
    values.lodBias = -std::log2(settings.distance);
    values.worldScaleXz[0] = resources.map->worldScale[0];
    values.worldScaleXz[1] = resources.map->worldScale[2];
    values.worldOffsetXz[0] = resources.map->worldOffset[0];
    values.worldOffsetXz[1] = resources.map->worldOffset[2];
    values.trailCentre[0] = settings.trailCentre[0];
    values.trailCentre[1] = settings.trailCentre[1];
    values.trailMetres = TrailMetres;
    values.trailPerMetre = 1.0f / TrailMetres;
    values.isTessellated = settings.isTessellated ? 1.0f : 0.0f;
    values.sandMaterials = resources.map->sandMaterials;
    mapHasSand.store(values.sandMaterials != 0, std::memory_order_relaxed);
    for (std::size_t i = 0; i < MaterialCount; ++i) values.depth[i] = resources.heights.reliefMetres[i] * settings.depth;

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(Parallax);
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const D3D11_SUBRESOURCE_DATA data{&values, 0, 0};

    ComPtr<ID3D11Buffer> buffer;
    check(device->CreateBuffer(&desc, &data, buffer.GetAddressOf()), "Creating the terrain's parallax constants");

    return buffer;
}

// The sun, towards it in the world, from the game's sun pass: the direction its light uses, turned out of that pass's view as the
// ray tracing turns it. Sets `sunWorld`; logged when it moves by more than a degree, to check against the clock.
void readSun()
{
    const auto sun = sun_light_pass::sunDirectionWorld();
    const auto length = sun ? std::sqrt(dot(*sun, *sun)) : 0.0f;
    if (!(length > 1e-6f))
    {
        logOnce("Ground relief: no sun pass has carried the sun yet; its stones cast no shadows.");
        return;
    }

    const std::array<float, 3> world{(*sun)[0] / length, (*sun)[1] / length, (*sun)[2] / length};
    bool moved = true;
    {
        std::lock_guard lock(sunMutex);
        moved = dot(sunWorld, world) < 0.9998f;
        if (moved) sunWorld = world;
    }
    if (moved) log(std::format("Ground relief: the sun at {} {} {} in the world.", world[0], world[1], world[2]));
}

// The game's depth states, each with its equal test turned to nearer-or-equal (reversed depth: greater), so the relief's depth,
// nearer than the depth the game drew first, passes. Keyed by the game's state, held so its address is not reused for another.
std::mutex depthStatesMutex;
std::unordered_map<ID3D11DepthStencilState*, std::pair<ComPtr<ID3D11DepthStencilState>, ComPtr<ID3D11DepthStencilState>>> depthStates;

// Null when the game's state tests anything but equal: the depth is written as the game's test lets it.
ComPtr<ID3D11DepthStencilState> nearerOrEqual(ID3D11DepthStencilState* game)
{
    if (!game) return {};
    {
        std::lock_guard lock(depthStatesMutex);
        if (const auto found = depthStates.find(game); found != depthStates.end()) return found->second.second;
    }

    D3D11_DEPTH_STENCIL_DESC desc{};
    game->GetDesc(&desc);
    ComPtr<ID3D11DepthStencilState> nearer;
    if (desc.DepthEnable && desc.DepthFunc == D3D11_COMPARISON_EQUAL)
    {
        desc.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
        ComPtr<ID3D11Device> on;
        game->GetDevice(on.GetAddressOf());
        check(on->CreateDepthStencilState(&desc, nearer.GetAddressOf()), "Creating the terrain's relief depth test");
        logOnce("Ground relief: the ground's depth is the relief's, tested nearer or equal where the game tested equal.");
    }

    std::lock_guard lock(depthStatesMutex);
    depthStates.try_emplace(game, game, nearer);

    return nearer;
}

std::filesystem::file_time_type writtenAt(const std::filesystem::path& file) noexcept
{
    std::error_code error;
    return std::filesystem::last_write_time(file, error);
}

// Without it the parallax march draws the tracks; call with resourceMutex held.
void makeTessellation()
{
    try
    {
        pressedCells.assign(static_cast<std::size_t>(PressedSize) * PressedSize, 0);
        const D3D11_SUBRESOURCE_DATA initial{pressedCells.data(), PressedSize, 0};
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = PressedSize;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        check(device->CreateTexture2D(&desc, &initial, pressedTexture.ReleaseAndGetAddressOf()), "Creating the sand's pressed cells");
        check(device->CreateShaderResourceView(pressedTexture.Get(), nullptr, pressedView.ReleaseAndGetAddressOf()), "Creating the sand's pressed cells' view");

        const auto hull = bytecodeOf(shaders::SandHull), domain = bytecodeOf(shaders::SandDomain);
        check(device->CreateDomainShader(domain.bytes, domain.size, nullptr, sandDomain.ReleaseAndGetAddressOf()), "Creating the sand's domain shader");
        check(device->CreateHullShader(hull.bytes, hull.size, nullptr, sandHull.ReleaseAndGetAddressOf()), "Creating the sand's hull shader");
    }
    catch (const std::exception& error)
    {
        sandHull.Reset();
        log(std::string("Ground relief: the sand cannot be tessellated: ") + error.what());
    }
}

// Makes the shaders and loads every map's heights once; call with resourceMutex held.
void ensurePipeline()
{
    if (replacements[0] || !device || hasPipelineFailed) return;

    try
    {
        for (const auto& map : knownMaps())
        {
            // A broken atlas costs its map alone: the game draws that map's ground, the others keep their relief.
            try
            {
                auto heights = loadHeights(device.Get(), folder / map.file);
                if (heights.view) maps.push_back({.map = &map, .heights = std::move(heights), .written = writtenAt(folder / map.file)});
            }
            catch (const std::exception& error)
            {
                log(std::string("Ground relief: the game draws the ground where ") + map.file + " was meant for: " + error.what());
            }
        }

        if (maps.empty())
        {
            hasNoHeights = true;
            log("Ground relief: no terrain heights in " + folder.string() + "; the game draws the ground.");
        }
        else log("Ground relief: the heights of " + std::to_string(maps.size()) + " maps.");

        if (!trailView)
        {
            const std::vector<float> flat(static_cast<std::size_t>(TrailSize) * TrailSize, 0.0f);
            const D3D11_SUBRESOURCE_DATA initial{flat.data(), TrailSize * sizeof(float), 0};
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = TrailSize;
            desc.Height = TrailSize;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R32_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            check(device->CreateTexture2D(&desc, &initial, trailTexture.GetAddressOf()), "Creating the sand's trail");
            check(device->CreateShaderResourceView(trailTexture.Get(), nullptr, trailView.GetAddressOf()), "Creating the sand's trail view");
            trailDepths.assign(static_cast<std::size_t>(TrailSize) * TrailSize, 0.0f);
            trailDirty = {};
            hasTrailDirty = false;
            trailCentred = false;
            bodyTrail = {};
            horseTrail = {};
            trailCentre = {};
            sampledPresent = 0;
            hasSampledPresent = false;
            hasPoseTime = false;
            makeTessellation();
        }

        if (!sandMask.texture)
        {
            sandMaskShader = computeShader(device.Get(), shaders::SandMask, "terrain-sand-mask");
            sandMask = makeComputeTexture(device.Get(), SandMaskSize, SandMaskSize, DXGI_FORMAT_R32_FLOAT, "Creating the sand's mask");
        }

#if PHANTOM_FX_DEV_TOOLS
        if (!hot[0]) hot[0] = std::make_unique<HotShader>(PHANTOM_FX_TERRAIN_HLSL, "ps_5_0");
        if (!hot[1]) hot[1] = std::make_unique<HotShader>(PHANTOM_FX_TERRAIN_NEAR_HLSL, "ps_5_0");
        if (!hotHull) hotHull = std::make_unique<HotShader>(PHANTOM_FX_SAND_HULL_HLSL, "hs_5_0");
        if (!hotDomain) hotDomain = std::make_unique<HotShader>(PHANTOM_FX_SAND_DOMAIN_HLSL, "ds_5_0");
#endif
        // Last, so they mark a complete pipeline.
        replacements[1] = pixelShader(device.Get(), shaders::Near, "terrain-parallax-near");
        replacements[0] = pixelShader(device.Get(), shaders::Terrain, "terrain-parallax");
    }
    catch (const std::exception& error)
    {
        hasPipelineFailed = true;
        maps.clear();
        log(std::string("Ground relief is unavailable: ") + error.what());
    }
}

// The constants follow the menu and the sun; call with resourceMutex held.
void ensureParallax(const TerrainParallax& settings)
{
    std::array<float, 3> sun;
    {
        std::lock_guard lock(sunMutex);
        sun = sunWorld;
    }
    const Made wanted{settings.depth, settings.distance, settings.view, sun, trailCentre,
        settings.isTessellated && sandHull && gameVertex};
    if (!replacements[0] || made == wanted) return;

    try
    {
        for (auto& resources : maps)
        {
            for (std::size_t i = 0; i < MaterialCount; ++i) resources.depthMetres[i] = resources.heights.reliefMetres[i] * wanted.depth;
            resources.parallax = {makeParallax(resources, wanted, sun, false), makeParallax(resources, wanted, sun, true)};
        }
        made = wanted;
        hasPipelineFailed = false; // A failed rebuild is retried; once one succeeds, the relief is drawn again
    }
    catch (const std::exception& error)
    {
        hasPipelineFailed = true;
        log(std::string("Ground relief is unavailable: ") + error.what());
    }
}

// Follows Snake once a frame: presses the sand where his body or his horse's hooves touch it, and sends the changed texels to the trail buffer.
// Called on a recording thread: the texture upload happens outside the lock.
void updatePlayerTrail(ID3D11DeviceContext* context, const TerrainParallax& settings)
{
    const auto frame = presents.load(std::memory_order_relaxed);
    const auto now = std::chrono::steady_clock::now();

    ComPtr<ID3D11Texture2D> texture, cellTexture;
    std::vector<float> upload;
    std::vector<std::uint8_t> cells;
    D3D11_BOX box{};
    UINT rowPitch{};

    {
        std::lock_guard lock(resourceMutex);
        if (!trailView || trailDepths.size() != static_cast<std::size_t>(TrailSize) * TrailSize) return;
        if (hasSampledPresent && frame == sampledPresent) return;
        sampledPresent = frame;
        hasSampledPresent = true;

        const auto pose = readPlayerBody();
        if (!pose)
        {
            bodyTrail = {};
            horseTrail = {};
            hasPoseTime = false;
            return;
        }

        float seconds = 0.0f;
        if (hasPoseTime)
        {
            seconds = std::chrono::duration<float>(now - lastPoseTime).count();
            seconds = std::clamp(seconds, 0.001f, 0.5f);
        }
        lastPoseTime = now;
        hasPoseTime = true;

        if (!trailCentred)
        {
            trailCentre = {pose->root[0], pose->root[2]};
            lastBodyPlace = pose->root;
            trailCentred = true;
            ensureParallax(settings);
        }

        // A warp, a new map or a mission start clears the sand instead of stretching a step across it.
        if (std::hypot(pose->root[0] - lastBodyPlace[0], pose->root[2] - lastBodyPlace[2]) > 8.0f)
        {
            std::fill(trailDepths.begin(), trailDepths.end(), 0.0f);
            bodyTrail = {};
            horseTrail = {};
            trailDirty = {};
            trailDirty.full = true;
            hasTrailDirty = true;
            std::fill(pressedCells.begin(), pressedCells.end(), std::uint8_t{});
        }
        lastBodyPlace = pose->root;

        const auto press = [&](const std::vector<TrailContact>& contacts)
        {
            for (const auto& contact : contacts)
                if (pressTrail(trailDepths, trailCentre[0], trailCentre[1], contact, trailDirty)) hasTrailDirty = true;
        };
        const auto horse = readHorse();
        if (horse) press(horseTrail.update(*horse, seconds));
        else horseTrail = {};

        if (horse && isRiding(*pose, *horse)) bodyTrail = {}; // His legs hang over the sand
        else press(bodyTrail.update(*pose, seconds));

        if (hasTrailDirty)
        {
            texture = trailTexture;
            markPressed(trailDepths, trailDirty, pressedCells);
            cellTexture = pressedTexture;
            cells = pressedCells;
            if (trailDirty.full)
            {
                upload = trailDepths;
                rowPitch = TrailSize * sizeof(float);
            }
            else
            {
                const int width = trailDirty.right - trailDirty.left, height = trailDirty.bottom - trailDirty.top;
                if (width > 0 && height > 0)
                {
                    upload.resize(static_cast<std::size_t>(width) * height);
                    for (int row = 0; row < height; ++row)
                        std::copy_n(trailDepths.begin() + static_cast<std::ptrdiff_t>(trailDirty.top + row) * TrailSize + trailDirty.left, width,
                            upload.begin() + static_cast<std::ptrdiff_t>(row) * width);
                    box = {static_cast<UINT>(trailDirty.left), static_cast<UINT>(trailDirty.top), 0, static_cast<UINT>(trailDirty.right),
                        static_cast<UINT>(trailDirty.bottom), 1};
                    rowPitch = static_cast<UINT>(width) * sizeof(float);
                }
            }
            trailDirty = {};
            hasTrailDirty = false;
        }
    }

    if (texture && !upload.empty()) context->UpdateSubresource(texture.Get(), 0, box.right > box.left ? &box : nullptr, upload.data(), rowPitch, 0);
    if (cellTexture && !cells.empty()) context->UpdateSubresource(cellTexture.Get(), 0, nullptr, cells.data(), PressedSize, 0);
}

// Marks the sand around the eye, once a frame, from what the game bound for a main view's terrain draw.
void markSand(ID3D11DeviceContext* context, ID3D11Buffer* parallax)
{
    const auto frame = presents.load(std::memory_order_relaxed) + 1;
    if (sandMarkedAt.exchange(frame, std::memory_order_relaxed) == frame) return;

    ComPtr<ID3D11ComputeShader> ours;
    ComPtr<ID3D11UnorderedAccessView> access;
    {
        std::lock_guard lock(resourceMutex);
        ours = sandMaskShader;
        access = sandMask.access;
    }
    if (!ours || !access) return;

    constexpr UINT FirstMap = 4, MapCount = 4, MaterialSlot = 4, PointWrapSlot = 8;
    std::array<ComPtr<ID3D11ShaderResourceView>, MapCount> materialMaps;
    for (UINT i = 0; i < MapCount; ++i) context->PSGetShaderResources(FirstMap + i, 1, materialMaps[i].GetAddressOf());

    const SavedComputeState saved(context, {.buffers = ParallaxSlot + 1, .views = FirstMap + MapCount, .accesses = 1, .samplers = LinearWrapSlot + 1});
    for (const UINT slot : {SceneSlot, MaterialSlot, static_cast<UINT>(ObjectConstants::Slot)})
    {
        ComPtr<ID3D11Buffer> buffer;
        context->PSGetConstantBuffers(slot, 1, buffer.GetAddressOf());
        context->CSSetConstantBuffers(slot, 1, buffer.GetAddressOf());
    }
    for (const UINT slot : {PointWrapSlot, LinearWrapSlot})
    {
        ComPtr<ID3D11SamplerState> sampler;
        context->PSGetSamplers(slot, 1, sampler.GetAddressOf());
        context->CSSetSamplers(slot, 1, sampler.GetAddressOf());
    }
    context->CSSetConstantBuffers(ParallaxSlot, 1, &parallax);
    for (UINT i = 0; i < MapCount; ++i) context->CSSetShaderResources(FirstMap + i, 1, materialMaps[i].GetAddressOf());
    context->CSSetUnorderedAccessViews(0, 1, access.GetAddressOf(), nullptr);
    context->CSSetShader(ours.Get(), nullptr, 0);
    context->Dispatch(groups(SandMaskSize), groups(SandMaskSize), 1);
}

// Whether the terrain's draws are tessellated now.
bool isTessellating()
{
    std::lock_guard lock(resourceMutex);
    return made && made->isTessellated;
}

// Whether the patch `object` places comes within the trail's reach of the eye: one that does not has nothing to move.
bool reachesSand(ID3D11DeviceContext* context, const ObjectConstants& object)
{
    constexpr float Reach = 26.1f; // sand_fade.hlsli's SandReach, and a little over
    const auto scene = constant_capture::pixelShaderReads<game_constants::SceneConstants>(context);
    if (!scene) return true;

    const auto& uv = object.localParam[0];
    const auto away = [&](int axis, int world) {
        const float scale = object.localParam[1][world], offset = object.localParam[2][world];
        const float a = uv[2 + axis] * scale + offset, b = (uv[2 + axis] + uv[axis]) * scale + offset;
        return std::max({std::min(a, b) - scene->eye[world], scene->eye[world] - std::max(a, b), 0.0f});
    };

    return std::hypot(away(0, 0), away(1, 2)) < Reach;
}

// The tessellated sand's own depth, at the render size, and what it holds so far.
struct SandDepth
{
    ComPtr<ID3D11DepthStencilView> target;
    ComPtr<ID3D11ShaderResourceView> view;
    UINT width{}, height{};
    float projectionView[4][4]{};
    std::vector<std::array<float, 2>> patches; // By their corner on the heightmap
};
std::mutex sandDepthMutex;
SandDepth sandDepth;

void ensureSandDepth(ID3D11Device* on, UINT width, UINT height)
{
    if (sandDepth.target && sandDepth.width == width && sandDepth.height == height) return;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    const CD3D11_DEPTH_STENCIL_VIEW_DESC targetDesc(D3D11_DSV_DIMENSION_TEXTURE2D, DXGI_FORMAT_D32_FLOAT);
    const CD3D11_SHADER_RESOURCE_VIEW_DESC viewDesc(D3D11_SRV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32_FLOAT);

    SandDepth fresh{.width = width, .height = height};
    ComPtr<ID3D11Texture2D> texture;
    check(on->CreateTexture2D(&desc, nullptr, texture.GetAddressOf()), "Creating the sand's depth");
    check(on->CreateDepthStencilView(texture.Get(), &targetDesc, fresh.target.GetAddressOf()), "Creating the sand's depth target");
    check(on->CreateShaderResourceView(texture.Get(), &viewDesc, fresh.view.GetAddressOf()), "Creating the sand's depth view");
    sandDepth = std::move(fresh);
}

// The sand's depth for a patch of the main view, cleared at the first patch of a frame: one drawn by another camera (the upscaler's
// jitter moves it every frame), or one it holds already.
ComPtr<ID3D11DepthStencilView> sandTarget(ID3D11DeviceContext* context, const ObjectConstants& object, UINT width, UINT height)
{
    const auto scene = constant_capture::pixelShaderReads<game_constants::SceneConstants>(context);
    if (!scene || !width) return {};
    ComPtr<ID3D11Device> on;
    context->GetDevice(on.GetAddressOf());

    std::lock_guard lock(sandDepthMutex);
    ensureSandDepth(on.Get(), width, height);
    const std::array<float, 2> patch{object.localParam[0][2], object.localParam[0][3]};
    const bool isHeld = std::find(sandDepth.patches.begin(), sandDepth.patches.end(), patch) != sandDepth.patches.end();
    if (sandDepth.patches.empty() || isHeld || std::memcmp(sandDepth.projectionView, scene->projectionView, sizeof(scene->projectionView)) != 0)
    {
        context->ClearDepthStencilView(sandDepth.target.Get(), D3D11_CLEAR_DEPTH, 0.0f, 0); // Reversed: 0 is the farthest
        std::memcpy(sandDepth.projectionView, scene->projectionView, sizeof(scene->projectionView));
        sandDepth.patches.clear();
    }
    sandDepth.patches.push_back(patch);

    return sandDepth.target;
}

void drawCall(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call)
{
    if (call.indexed) context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
    else context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);
}

#if PHANTOM_FX_DEV_TOOLS
// A saved shader and a rewritten atlas, taken in; a broken one is logged and the one in use stays.
void reloadChanged()
{
    ComPtr<ID3D11Device> on;
    std::vector<std::pair<const TerrainMap*, std::filesystem::file_time_type>> changed;
    {
        std::lock_guard lock(resourceMutex);
        if (!replacements[0]) return;
        on = device;
        // Every known map, so an atlas written after start-up is taken in too.
        for (const auto& map : knownMaps())
        {
            const auto written = writtenAt(folder / map.file);
            if (written == std::filesystem::file_time_type::min()) continue; // No atlas
            auto seen = std::filesystem::file_time_type::min();
            for (const auto& resources : maps)
                if (resources.map == &map) seen = resources.written;
            for (const auto& [triedMap, triedWritten] : tried)
                if (triedMap == &map) seen = std::max(seen, triedWritten);
            if (written != seen) changed.emplace_back(&map, written);
        }
    }

    std::array<ComPtr<ID3D11PixelShader>, 2> fresh;
    for (std::size_t i = 0; i < hot.size(); ++i)
        if (hot[i]) fresh[i] = hot[i]->takePixelShader(on.Get());

    ComPtr<ID3D11HullShader> freshHull;
    ComPtr<ID3D11DomainShader> freshDomain;
    if (const auto code = hotHull ? hotHull->takeCode() : nullptr)
        check(on->CreateHullShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, freshHull.GetAddressOf()), "Reloading the sand's hull shader");
    if (const auto code = hotDomain ? hotDomain->takeCode() : nullptr)
        check(on->CreateDomainShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, freshDomain.GetAddressOf()), "Reloading the sand's domain shader");

    std::vector<MapResources> loaded;
    std::vector<std::pair<const TerrainMap*, std::filesystem::file_time_type>> broken;
    for (const auto& [map, written] : changed)
    {
        try
        {
            if (auto heights = loadHeights(on.Get(), folder / map->file); heights.view)
                loaded.push_back({.map = map, .heights = std::move(heights), .written = written});
        }
        catch (const std::exception& error)
        {
            log(std::string("Ground relief: kept the heights in use for ") + map->file + ": " + error.what());
            broken.emplace_back(map, written);
        }
    }

    std::lock_guard lock(resourceMutex);
    for (std::size_t i = 0; i < fresh.size(); ++i)
        if (fresh[i]) replacements[i] = std::move(fresh[i]);
    if (freshHull) sandHull = std::move(freshHull);
    if (freshDomain) sandDomain = std::move(freshDomain);
    // A broken atlas is not read again until it is written again.
    for (const auto& [map, written] : broken)
    {
        std::erase_if(tried, [map](const auto& entry) { return entry.first == map; });
        tried.emplace_back(map, written);
    }
    for (auto& fresher : loaded)
    {
        // The heights and their constants together, or neither: a buffer that fails leaves the ones in use, and the atlas is
        // tried again at the next look.
        if (made)
        {
            try
            {
                fresher.parallax = {makeParallax(fresher, *made, made->sun, false), makeParallax(fresher, *made, made->sun, true)};
            }
            catch (const std::exception& error)
            {
                log(std::string("Ground relief: kept the heights in use for ") + fresher.map->file + ": " + error.what());
                continue;
            }
        }

        const auto* map = fresher.map;
        const auto in = std::find_if(maps.begin(), maps.end(), [map](const MapResources& resources) { return resources.map == map; });
        if (in != maps.end()) *in = std::move(fresher);
        else maps.push_back(std::move(fresher));
        std::erase_if(tried, [map](const auto& entry) { return entry.first == map; });
        hasNoHeights = false;
        log(std::string("Ground relief: loaded ") + map->file + ".");
    }
    ensureParallax(latch.latest().settings);
}
#endif
}

void initialize(const std::filesystem::path& addonDirectory) noexcept
{
    folder = addonDirectory / "PhantomFX" / "assets" / "height-maps" / "terrains";
}

void attach(ID3D11Device* gameDevice) noexcept
{
    std::lock_guard lock(resourceMutex);
    device = gameDevice;
    if (!latch.latest().isRunning) return;

    ensurePipeline();
    ensureParallax(latch.latest().settings);
}

void configure(const Configuration& configuration) noexcept
{
    auto parallax = configuration.settings.relief.ground;
    parallax.depth = configuration.settings.relief.depth;
    parallax.distance = configuration.settings.relief.distance;
    parallax.view = configuration.diagnostics.groundReliefView;
    parallax.isTessellated = configuration.diagnostics.groundTessellation;
    latch.set({parallax, configuration.effects.runs(Effect::TerrainParallax)});
    // The terrain draws' world scale and offset (cPSObject), to tell one map's terrain from another's.
    constant_capture::keepObjects(latch.latest().isRunning);
    if (!latch.latest().isRunning) return;

    std::lock_guard lock(resourceMutex);
    ensurePipeline();
    ensureParallax(latch.latest().settings);
}

void present() noexcept
{
    presents.fetch_add(1, std::memory_order_relaxed);
    running = latch.present().isRunning;
#if PHANTOM_FX_DEV_TOOLS
    // A second between looks: a file's time is cheap, but not every frame.
    const auto now = std::chrono::steady_clock::now();
    if (!latch.latest().isRunning || now - lastLook < std::chrono::seconds{1}) return;
    lastLook = now;
    try
    {
        reloadChanged();
    }
    catch (const std::exception& error)
    {
        log(std::string("Ground relief: reloading failed: ") + error.what());
    }
#endif
}

void detach() noexcept
{
    running = false;
    {
        std::lock_guard lock(depthStatesMutex);
        depthStates.clear();
    }
    gameShaders.clear();
    footprintShaders.clear();
    depthShaders.clear();
    {
        std::lock_guard lock(sandDepthMutex);
        sandDepth = {};
    }
    std::lock_guard lock(resourceMutex);
    for (auto& shader : replacements) shader.Reset();
    maps.clear();
    trailTexture.Reset();
    trailView.Reset();
    trailDepths.clear();
    gameVertex.Reset();
    sandHull.Reset();
    sandDomain.Reset();
    pressedTexture.Reset();
    pressedView.Reset();
    sandMask = {};
    sandMaskShader.Reset();
    mapHasSand = false;
    sandMarkedAt = 0;
    pressedCells.clear();
    trailDirty = {};
    hasTrailDirty = false;
    trailCentred = false;
    bodyTrail = {};
    horseTrail = {};
    trailCentre = {};
    hasSampledPresent = false;
    hasPoseTime = false;
    presents = 0;
    device.Reset();
    made.reset();
    {
        // A new device's terrain waits for a sun pass of its own.
        std::lock_guard sunLock(sunMutex);
        sunWorld = {};
    }
#if PHANTOM_FX_DEV_TOOLS
    for (auto& shader : hot) shader.reset();
    hotHull.reset();
    hotDomain.reset();
    tried.clear();
#endif
    hasPipelineFailed = false;
    hasNoHeights = false;
}
Health health()
{
    if (!latch.latest().isRunning) return {};
    if (hasPipelineFailed) return Health::unavailable("Ground relief is unavailable (see PhantomFX.log).");
    if (hasNoHeights) return Health::unavailable("Ground relief has no terrain heights (see PhantomFX.log).");

    return {};
}

void pixelShaderCreated(const void* code, std::size_t size, IUnknown* shader) noexcept
{
    try
    {
        const auto hash = dxbcHashOf(code, size);
        if (!hash) return;

        const auto hex = toHex(*hash);
        for (std::size_t i = 0; i < std::size(Checksums); ++i)
            if (hex == Checksums[i]) gameShaders.created(shader, i);
        for (const auto checksum : FootprintChecksums)
            if (hex == checksum) footprintShaders.created(shader, 0);
        if (hex == DepthChecksum) depthShaders.created(shader, 0);
    }
    catch (...)
    {
    }
}

void vertexShaderCreated(const void* code, std::size_t size, IUnknown* shader) noexcept
{
    try
    {
        const auto hash = dxbcHashOf(code, size);
        if (!hash || toHex(*hash) != VertexChecksum) return;

        ComPtr<ID3D11VertexShader> vertex;
        if (FAILED(shader->QueryInterface(IID_PPV_ARGS(&vertex)))) return;

        std::lock_guard lock(resourceMutex);
        gameVertex = std::move(vertex);
    }
    catch (...)
    {
    }
}

bool drawDepth(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (!running.load(std::memory_order_relaxed)) return false;

    try
    {
        auto* bound = shader.object();
        if (!bound || !depthShaders.variantOf(bound) || !isTessellating()) return false;

        const auto object = constant_capture::pixelShaderReads<ObjectConstants>(context);
        const auto* map = object ? mapOf(object->localParam[1], object->localParam[2]) : nullptr;
        if (!map) return false;

        // Here, not at the colour: this list runs first, and both must read the same trail.
        updatePlayerTrail(context, latch.frame().settings);
        if (!reachesSand(context, *object) || !viewportFillsTarget(context)) return false;

        ComPtr<ID3D11Buffer> parallax;
        ComPtr<ID3D11VertexShader> vertex;
        ComPtr<ID3D11HullShader> hull;
        ComPtr<ID3D11DomainShader> domain;
        ComPtr<ID3D11ShaderResourceView> trail, pressed, mask;
        {
            std::lock_guard lock(resourceMutex);
            for (const auto& resources : maps)
                if (resources.map == map) parallax = resources.parallax[0];
            vertex = gameVertex;
            hull = sandHull;
            domain = sandDomain;
            trail = trailView;
            pressed = pressedView;
            mask = sandMask.view;
        }
        if (!parallax || !vertex || !hull || !domain) return false;

        constexpr UINT TargetCount = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
        std::array<ID3D11RenderTargetView*, TargetCount> targets{};
        ComPtr<ID3D11DepthStencilView> depth;
        context->OMGetRenderTargets(TargetCount, targets.data(), depth.GetAddressOf());
        std::array<ComPtr<ID3D11RenderTargetView>, TargetCount> heldTargets;
        for (std::size_t i = 0; i < targets.size(); ++i) heldTargets[i].Attach(targets[i]);
        const auto [width, height] = sizeOf(targets[0]);

        const performance::Timed timed(context, performance::Pass::TerrainParallax);
        const auto sand = sandTarget(context, *object, width, height);
        if (!sand) return false;

        ComPtr<ID3D11VertexShader> gameVertexShader;
        ComPtr<ID3D11PixelShader> gamePixelShader;
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        context->VSGetShader(gameVertexShader.GetAddressOf(), nullptr, nullptr);
        context->PSGetShader(gamePixelShader.GetAddressOf(), nullptr, nullptr);
        context->IAGetPrimitiveTopology(&topology);

        // The hull and domain shaders read what the game bound for its vertex shader.
        ComPtr<ID3D11Buffer> sceneBuffer, objectBuffer;
        ComPtr<ID3D11SamplerState> linearWrap;
        context->VSGetConstantBuffers(SceneSlot, 1, sceneBuffer.GetAddressOf());
        context->VSGetConstantBuffers(ObjectConstants::Slot, 1, objectBuffer.GetAddressOf());
        context->VSGetSamplers(LinearWrapSlot, 1, linearWrap.GetAddressOf());
        context->HSSetConstantBuffers(SceneSlot, 1, sceneBuffer.GetAddressOf());
        context->HSSetConstantBuffers(ObjectConstants::Slot, 1, objectBuffer.GetAddressOf());
        context->HSSetConstantBuffers(ParallaxSlot, 1, parallax.GetAddressOf());
        context->HSSetShaderResources(PressedSlot, 1, pressed.GetAddressOf());
        context->HSSetShaderResources(SandMaskSlot, 1, mask.GetAddressOf());
        context->DSSetConstantBuffers(SceneSlot, 1, sceneBuffer.GetAddressOf());
        context->DSSetConstantBuffers(ObjectConstants::Slot, 1, objectBuffer.GetAddressOf());
        context->DSSetConstantBuffers(ParallaxSlot, 1, parallax.GetAddressOf());
        context->DSSetShaderResources(TrailSlot, 1, trail.GetAddressOf());
        context->DSSetShaderResources(SandMaskSlot, 1, mask.GetAddressOf());
        context->DSSetSamplers(LinearWrapSlot, 1, linearWrap.GetAddressOf());

        context->OMSetRenderTargets(0, nullptr, sand.Get());
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->HSSetShader(hull.Get(), nullptr, 0);
        context->DSSetShader(domain.Get(), nullptr, 0);
        context->PSSetShader(nullptr, nullptr, 0);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
        drawCall(context, call);

        // The game tessellates nothing itself.
        context->IASetPrimitiveTopology(topology);
        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        context->VSSetShader(gameVertexShader.Get(), nullptr, 0);
        context->PSSetShader(gamePixelShader.Get(), nullptr, 0);
        context->OMSetRenderTargets(TargetCount, targets.data(), depth.Get());
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Ground relief: the sand is not tessellated this frame: ") + error.what());
    }

    return false; // The game's own depth is drawn as ever
}

bool skipFootprint(ID3D11DeviceContext*, const ui_redirect::DrawCall&, game_shaders::DrawnShader& shader) noexcept
{
    try
    {
        auto* bound = shader.object();
        return bound && footprintShaders.variantOf(bound) && latch.frame().isRunning && mapHasSand.load(std::memory_order_relaxed);
    }
    catch (...)
    {
        return false;
    }
}

bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (!running.load(std::memory_order_relaxed)) return false;

    try
    {
        auto* bound = shader.object();
        if (!bound) return false;

        const auto found = gameShaders.variantOf(bound);
        if (!found) return false;
        const std::size_t variant = *found;

        const auto [settings, isRunning] = latch.frame();
        if (!isRunning) return false;

        const bool tessellates = isTessellating();
        if (!tessellates) updatePlayerTrail(context, settings); // Else drawDepth has

        const auto object = constant_capture::pixelShaderReads<ObjectConstants>(context);
        if (!object) return false;

        const float* worldScale = object->localParam[1];
        const float* worldOffset = object->localParam[2];
        const auto* map = mapOf(worldScale, worldOffset);
        if (!map)
        {
            logOnce(std::format("Ground relief: no heights for this terrain (world scale {} {} {}, offset {} {} {}); the game draws it.", worldScale[0],
                worldScale[1], worldScale[2], worldOffset[0], worldOffset[1], worldOffset[2]));
            return false;
        }

        ComPtr<ID3D11PixelShader> ours;
        ComPtr<ID3D11ShaderResourceView> heights, trail, mask;
        std::array<ComPtr<ID3D11Buffer>, 2> parallax;
        {
            std::lock_guard lock(resourceMutex);
            if (!replacements[variant]) return false;

            for (const auto& resources : maps)
                if (resources.map == map)
                {
                    heights = resources.heights.view;
                    parallax = resources.parallax;
                }
            trail = trailView;
            mask = sandMask.view;
            ours = replacements[variant];
        }
        if (!heights)
        {
            logOnce(std::format("Ground relief: no {} in {}; the game draws that map's ground.", map->file, folder.string()));
            return false;
        }
        if (!trail || !mask) return false;
        if (!parallax[0] || !parallax[1]) return false; // Its constants are not made yet, or failed (logged): the game draws it meanwhile

        // The sun, and with it the constants when it has moved: a buffer made whole, never one written mid frame.
        {
            static std::atomic<long long> readAt{};
            const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
            if (now - readAt.load(std::memory_order_relaxed) > 100'000'000) // A tenth of a second: the sun moves with the clock
            {
                readAt.store(now, std::memory_order_relaxed);
                readSun();
                std::lock_guard lock(resourceMutex);
                ensureParallax(settings);
                for (const auto& resources : maps)
                    if (resources.map == map) parallax = resources.parallax;
            }
        }

        // The main view's G-buffer takes the stones' shadow on the sun as a fourth target; another view's draws without it.
        std::array<ID3D11RenderTargetView*, 4> targets{};
        ID3D11DepthStencilView* depth{};
        context->OMGetRenderTargets(3, targets.data(), &depth);
        std::array<ComPtr<ID3D11RenderTargetView>, 3> heldTargets;
        for (std::size_t i = 0; i < heldTargets.size(); ++i) heldTargets[i].Attach(targets[i]);
        ComPtr<ID3D11DepthStencilView> heldDepth;
        heldDepth.Attach(depth);
        ComPtr<ID3D11RenderTargetView> shadow;
        const bool isMainView = viewportFillsTarget(context);
        const bool isMainGBuffer = isMainView && isGBuffer(3, targets.data(), depth);
        if (isMainView && !isMainGBuffer)
        {
            const auto first = textureDesc(targets[0]);
            logOnce(std::format("Ground relief: the terrain draws into {}x{} (format {}, depth {}), not the G-buffer; its stones cast no shadows.",
                first.Width, first.Height, static_cast<int>(first.Format), depth ? "bound" : "none"));
        }
        // The main view's G-buffer takes the relief's depth too. The game drew the terrain's depth first and draws its colour where
        // the depth is equal: the relief, nearer than the mesh, is let through where nothing nearer was drawn.
        ComPtr<ID3D11DepthStencilState> gameDepthState, reliefDepthState;
        UINT stencilRef{};
        // Raised to the stones' tops under the characters alone, so the stones hide their feet but not the leaves lying among them
        // (passes/relief_target.hpp, "Feet, not leaves"); at the mesh's depth elsewhere. Each pixel is shaded by one of the two.
        // Made before anything is bound: a state that cannot be made leaves the game's draw as it was bound.
        ComPtr<ID3D11DepthStencilState> elsewhere, underCharacters;
        if (isMainGBuffer)
        {
            context->OMGetDepthStencilState(gameDepthState.GetAddressOf(), &stencilRef);
            reliefDepthState = nearerOrEqual(gameDepthState.Get());
            if (reliefDepthState && relief_target::marksCharacters())
            {
                elsewhere = relief_target::onCharacters(reliefDepthState.Get(), false);
                underCharacters = relief_target::onCharacters(reliefDepthState.Get(), true);
            }
        }

        // Raised only where its depth is put back after it: raised and left so, the stones would cut every decal and plant drawn later.
        bool isPutBack{};
        if (isMainGBuffer)
        {
            if (!relief_target::writesWhole(context)) logOnce("Ground relief: the terrain draws with a blend that would lose its stones' shadows; they cast none.");
            else
            {
                const auto [width, height] = sizeOf(targets[0]);
                shadow = relief_target::forDraw(context, width, height, true, &isPutBack);
            }
        }
        const bool raises = shadow && isPutBack;

        const performance::Timed timed(context, performance::Pass::TerrainParallax);

        if (shadow)
        {
            targets[3] = shadow.Get();
            context->OMSetRenderTargets(4, targets.data(), depth);
        }
        if (reliefDepthState) context->OMSetDepthStencilState(reliefDepthState.Get(), stencilRef);

        ComPtr<ID3D11PixelShader> gameShader;
        ComPtr<ID3D11Buffer> gameConstants;
        ComPtr<ID3D11ShaderResourceView> gameView, gameTrail, gameSandDepth, gameSandMask, sand;
        context->PSGetShader(gameShader.GetAddressOf(), nullptr, nullptr);
        context->PSGetConstantBuffers(ParallaxSlot, 1, gameConstants.GetAddressOf());
        context->PSGetShaderResources(HeightSlot, 1, gameView.GetAddressOf());
        context->PSGetShaderResources(TrailSlot, 1, gameTrail.GetAddressOf());
        context->PSGetShaderResources(SandDepthSlot, 1, gameSandDepth.GetAddressOf());
        context->PSGetShaderResources(SandMaskSlot, 1, gameSandMask.GetAddressOf());
        if (isMainGBuffer) markSand(context, parallax[0].Get());
        if (tessellates && isMainView)
        {
            std::lock_guard lock(sandDepthMutex);
            if (sizeOf(targets[0]) == std::pair{sandDepth.width, sandDepth.height}) sand = sandDepth.view;
        }

        const auto drawGround = [&] { drawCall(context, call); };

        context->PSSetShader(ours.Get(), nullptr, 0);
        context->PSSetShaderResources(HeightSlot, 1, heights.GetAddressOf());
        context->PSSetShaderResources(TrailSlot, 1, trail.GetAddressOf());
        context->PSSetShaderResources(SandDepthSlot, 1, sand.GetAddressOf());
        context->PSSetShaderResources(SandMaskSlot, 1, mask.GetAddressOf());
        if (raises && elsewhere && underCharacters)
        {
            context->OMSetDepthStencilState(elsewhere.Get(), relief_target::CharacterStencil);
            context->PSSetConstantBuffers(ParallaxSlot, 1, parallax[0].GetAddressOf());
            drawGround();
            context->OMSetDepthStencilState(underCharacters.Get(), relief_target::CharacterStencil);
            context->PSSetConstantBuffers(ParallaxSlot, 1, parallax[1].GetAddressOf());
            drawGround();
        }
        else
        {
            context->PSSetConstantBuffers(ParallaxSlot, 1, parallax[raises ? 1 : 0].GetAddressOf());
            drawGround();
        }

        context->PSSetShaderResources(HeightSlot, 1, gameView.GetAddressOf());
        context->PSSetShaderResources(TrailSlot, 1, gameTrail.GetAddressOf());
        context->PSSetShaderResources(SandDepthSlot, 1, gameSandDepth.GetAddressOf());
        context->PSSetShaderResources(SandMaskSlot, 1, gameSandMask.GetAddressOf());
        context->PSSetConstantBuffers(ParallaxSlot, 1, gameConstants.GetAddressOf());
        context->PSSetShader(gameShader.Get(), nullptr, 0);
        if (reliefDepthState) context->OMSetDepthStencilState(gameDepthState.Get(), stencilRef);
        if (shadow) context->OMSetRenderTargets(3, targets.data(), depth);

        return true;
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Ground relief: the game draws the ground this frame: ") + error.what());
        return false;
    }
}
}
