#include "features/terrain_parallax/terrain_parallax.hpp"

#include "constant_capture.hpp"
#include "d3d11_helpers.hpp"
#include "features/terrain_parallax/height_atlas.hpp"
#include "features/terrain_parallax/terrain_parallax_shaders.hpp"
#include "frame_latch.hpp"
#include "game_shaders.hpp"
#include "hresult.hpp"
#include "log.hpp"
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
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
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

// Slots the game's terrain shaders leave free (their disassembly: t0-t2, t4, t6-t9, b2, b4, b5).
constexpr UINT ParallaxSlot = 8, HeightSlot = 3;

// The game's two terrain G-buffer shaders by their DXBC checksum: with the world texture, and the near one without.
constexpr std::string_view Checksums[2]{"d599e1f139f2d5e79467ed409cbb68c8", "faab3d907cce757022ded1d9742f576a"};
std::array<std::atomic<IUnknown*>, 2> gameShaders{};

struct Parallax
{
    float depth[MaterialCount]; // In metres
    float steps, view, worldMetres;
    // 1 when the relief stands out of the ground rather than sinking into it, to meet the tessellated patch, which rises out of it.
    // It also fills c4, as a float3 may not straddle a 16-byte register in the shader and the sun starts at c5.
    float standOut;
    float sun[3]; // Towards the sun, in the world; each draw turns it by its own view matrix
    float padding1;
};

static_assert(sizeof(Parallax) == 96 && offsetof(Parallax, sun) == 80, "The shader's SunWorld is at c5: a float3 cannot straddle a register.");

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
    ComPtr<ID3D11Buffer> parallax; // Remade when the menu or the sun changes
    std::filesystem::file_time_type written{};
};
std::vector<MapResources> maps;
struct Made
{
    float depth;
    TerrainView view;
    TerrainMethod method;
    std::array<float, 3> sun;
    bool operator==(const Made&) const = default;
};
std::optional<Made> made;
// The stones' shadow on the sun, drawn beside the G-buffer for the sun pass (sunShadow): x how much of the sun they take, y the
// depth the terrain drew it at, so a pixel something else drew over later is left alone. Not in the albedo: there it took the
// sky's light too, and shadowed stones in the game's own shadows.
DrawTarget shadowTarget;
std::atomic<std::uint64_t> presents{}, shadowDrawnAt{~0ull};

// ---- The relief as geometry (TerrainMethod::Tessellation, shaders/tessellate.*.hlsl) ----
ComPtr<ID3D11HullShader> tessHull;
ComPtr<ID3D11DomainShader> tessDomain;
std::array<ComPtr<ID3D11PixelShader>, 2> tessPixels; // [the gameShaders index]
// The game's depth and raster states as the tessellated ground draws with them, made for the last ones it had.
struct TessStates
{
    ComPtr<ID3D11DepthStencilState> gameDepth, depth;
    ComPtr<ID3D11RasterizerState> gameRaster, raster;
};
TessStates tessStates;
// The depth as it stood before the tessellated ground, the flat ground and the objects, for the decals the game lays on the ground
// next (drawDecal): tested against the lifted ground, the stones bury them.
// Read by the tessellated ground too (IsUnderObject), beside the flat ground's own depth.
struct DepthCopy
{
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11DepthStencilView> view;
    ComPtr<ID3D11ShaderResourceView> read;
};
DepthCopy flatDepth;
// The flat ground's depth alone, the depth prepass drawn again into it (drawGroundOnly), to tell where the game drew objects on
// the ground before it.
DepthCopy groundOnlyDepth;
std::atomic<std::uint64_t> groundOnlyClearedAt{~0ull};
// NewTerrain_Depth's pixel shader, the ground's depth prepass.
constexpr std::string_view PrepassChecksum{"45bc53d23272dbfcd9108a611174c65a"};
std::atomic<IUnknown*> prepassShader{};
ComPtr<ID3D11BlendState> noColourBlend; // Writes no colour: the litter's depth alone (drawDecal)
constexpr UINT SceneDepthSlot = 13; // And the flat ground's own depth at 14
std::atomic<ID3D11DepthStencilView*> groundDepthView{}; // The G-buffer's depth view the ground draws into, compared by identity alone
std::atomic<std::uint64_t> flatDepthCopiedAt{~0ull};
std::atomic<bool> hasPipelineFailed{}, hasNoHeights{};
#if PHANTOM_FX_DEV_TOOLS
// A dev build reloads the shaders as they are saved, and an atlas as tools/terrain_height writes it.
std::array<std::unique_ptr<HotShader>, 2> hot; // [the gameShaders index]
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
ComPtr<ID3D11Buffer> makeParallax(const MapResources& resources, const Made& settings, const std::array<float, 3>& sun)
{
    Parallax values{.steps = Steps, .worldMetres = resources.map->worldScale[0], .sun = {sun[0], sun[1], sun[2]}};
#if PHANTOM_FX_DEV_TOOLS
    values.view = static_cast<float>(settings.view);
#endif
    for (std::size_t i = 0; i < MaterialCount; ++i) values.depth[i] = resources.heights.reliefMetres[i] * settings.depth;
    values.standOut = settings.method == TerrainMethod::Tessellation ? 1.0f : 0.0f;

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

// Whether the bound blend writes a fourth target whole: the game's terrain draws without blending, but a state that blends
// or masks it would lose the shadow.
bool writesFourthTarget(ID3D11DeviceContext* context)
{
    ComPtr<ID3D11BlendState> blend;
    context->OMGetBlendState(blend.GetAddressOf(), nullptr, nullptr);
    if (!blend) return true;

    D3D11_BLEND_DESC desc{};
    blend->GetDesc(&desc);
    const auto& target = desc.RenderTarget[desc.IndependentBlendEnable ? 3 : 0];

    return !target.BlendEnable && target.RenderTargetWriteMask == D3D11_COLOR_WRITE_ENABLE_ALL;
}

std::filesystem::file_time_type writtenAt(const std::filesystem::path& file) noexcept
{
    std::error_code error;
    return std::filesystem::last_write_time(file, error);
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

#if PHANTOM_FX_DEV_TOOLS
        if (!hot[0]) hot[0] = std::make_unique<HotShader>(PHANTOM_FX_TERRAIN_HLSL, "ps_5_0");
        if (!hot[1]) hot[1] = std::make_unique<HotShader>(PHANTOM_FX_TERRAIN_NEAR_HLSL, "ps_5_0");
#endif
        // The relief as geometry, made beside the march's shaders.
        {
            const auto code = bytecodeOf(shaders::TessellateHull);
            check(device->CreateHullShader(code.bytes, code.size, nullptr, tessHull.ReleaseAndGetAddressOf()),
                "Creating the ground relief's hull shader");
        }
        {
            const auto code = bytecodeOf(shaders::TessellateDomain);
            check(device->CreateDomainShader(code.bytes, code.size, nullptr, tessDomain.ReleaseAndGetAddressOf()),
                "Creating the ground relief's domain shader");
        }
        tessPixels[0] = pixelShader(device.Get(), shaders::TessellatePixel, "terrain-parallax-tessellate-ps");
        tessPixels[1] = pixelShader(device.Get(), shaders::TessellateNearPixel, "terrain-parallax-tessellate-near-ps");
        D3D11_BLEND_DESC noColour{};
        check(device->CreateBlendState(&noColour, noColourBlend.ReleaseAndGetAddressOf()), "Creating the ground relief's depth-only blend");

        // Last, so they mark a complete pipeline.
        replacements[1] = pixelShader(device.Get(), shaders::Near, "terrain-parallax-near");        replacements[0] = pixelShader(device.Get(), shaders::Terrain, "terrain-parallax");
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
    const Made wanted{settings.depth, settings.view, settings.method, sun};
    if (!replacements[0] || made == wanted) return;

    try
    {
        for (auto& resources : maps)
        {
            for (std::size_t i = 0; i < MaterialCount; ++i) resources.depthMetres[i] = resources.heights.reliefMetres[i] * wanted.depth;
            resources.parallax = makeParallax(resources, wanted, sun);
        }
        made = wanted;
    }
    catch (const std::exception& error)
    {
        hasPipelineFailed = true;
        log(std::string("Ground relief is unavailable: ") + error.what());
    }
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
                fresher.parallax = makeParallax(fresher, *made, made->sun);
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

Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> sunShadow(UINT width, UINT height) noexcept
{
    // This frame's or the last: the game records the sun pass and the terrain on threads of their own, so the sun pass may be
    // recorded before this frame's terrain is, though it is drawn after it.
    if (!latch.latest().isRunning || presents.load(std::memory_order_relaxed) - shadowDrawnAt.load(std::memory_order_relaxed) > 1) return {};

    std::lock_guard lock(resourceMutex);
    if (shadowTarget.width != width || shadowTarget.height != height)
    {
        logOnce(std::format("Ground relief: its stones' shadow is {}x{}, the sun pass's depth {}x{}; they cast none.", shadowTarget.width,
            shadowTarget.height, width, height));
        return {};
    }

    return shadowTarget.view;
}

void initialize(const std::filesystem::path& addonDirectory) noexcept
{
    folder = addonDirectory / "PhantomFX" / "Terrain";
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
    latch.set({configuration.settings.terrainParallax, configuration.effects.runs(Effect::TerrainParallax)});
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
    latch.present();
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
    std::lock_guard lock(resourceMutex);
    for (auto& shader : replacements) shader.Reset();
    maps.clear();
    shadowTarget = {};
    tessHull.Reset();
    tessDomain.Reset();
    for (auto& shader : tessPixels) shader.Reset();
    tessStates = {};
    flatDepth = {};
    groundOnlyDepth = {};
    noColourBlend.Reset();
    groundDepthView = nullptr;
    device.Reset();
    made.reset();
    {
        // A new device's terrain waits for a sun pass of its own.
        std::lock_guard sunLock(sunMutex);
        sunWorld = {};
    }
#if PHANTOM_FX_DEV_TOOLS
    for (auto& shader : hot) shader.reset();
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
        for (std::size_t i = 0; i < gameShaders.size(); ++i)
            if (hex == Checksums[i]) gameShaders[i].store(shader, std::memory_order_relaxed);
        if (hex == PrepassChecksum) prepassShader.store(shader, std::memory_order_relaxed);
    }
    catch (...)
    {
    }
}

// The state the tessellated ground draws with, made from the game's own: its depth test lets the lifted ground past the flat depth
// the prepass wrote (`equal` would keep only what did not move), with a few units of bias so a point that did not move still
// passes; both sides of a triangle, as a stone's flank may face away. Null when one cannot be made (logged).
template <class State, class Desc>
ComPtr<State> tessellatedState(ComPtr<State>& gameCached, ComPtr<State>& oursCached, State* game, Desc fallback,
    HRESULT (__stdcall ID3D11Device::*create)(const Desc*, State**), void (*adjust)(Desc&))
{
    ComPtr<ID3D11Device> on;
    {
        std::lock_guard lock(resourceMutex);
        if (gameCached.Get() == game && oursCached) return oursCached;
        on = device;
    }
    if (!on) return {};

    Desc desc = fallback;
    if (game) game->GetDesc(&desc);
    adjust(desc);
    ComPtr<State> state;
    if (FAILED((on.Get()->*create)(&desc, state.GetAddressOf())))
    {
        logOnce("Ground relief: could not make the tessellated ground's state; the game draws it flat.");
        return {};
    }

    std::lock_guard lock(resourceMutex);
    gameCached = game;
    oursCached = state;
    return state;
}

// The game's ground draw, tessellated (TerrainMethod::Tessellation): its own vertex shader places the triangle's corners, the hull
// shader cuts each triangle by its size on screen, and the domain shader lifts every point by the relief there, so the stones are
// geometry wherever they are near enough to show it, with no edge where that stops. False when it cannot, and the ground is drawn
// as ever. The pixel shader is put back by the caller.
bool drawTessellated(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, std::size_t variant)
{
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    context->IAGetPrimitiveTopology(&topology);
    if (topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)
    {
        logOnce(std::format("Ground relief: the ground is drawn as topology {}, not triangles; it is not tessellated.", static_cast<int>(topology)));
        return false;
    }

    ComPtr<ID3D11HullShader> hull;
    ComPtr<ID3D11DomainShader> domain;
    ComPtr<ID3D11PixelShader> pixel;
    {
        std::lock_guard lock(resourceMutex);
        hull = tessHull;
        domain = tessDomain;
        pixel = tessPixels[variant];
    }
    if (!hull || !domain || !pixel) return false;

    ComPtr<ID3D11DepthStencilState> gameDepth;
    UINT stencilReference{};
    context->OMGetDepthStencilState(gameDepth.GetAddressOf(), &stencilReference);
    ComPtr<ID3D11RasterizerState> gameRaster;
    context->RSGetState(gameRaster.GetAddressOf());

    D3D11_DEPTH_STENCIL_DESC depthFallback{};
    depthFallback.DepthEnable = TRUE;
    depthFallback.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    const auto depthState = tessellatedState<ID3D11DepthStencilState, D3D11_DEPTH_STENCIL_DESC>(tessStates.gameDepth, tessStates.depth,
        gameDepth.Get(), depthFallback, &ID3D11Device::CreateDepthStencilState,
        [](D3D11_DEPTH_STENCIL_DESC& desc) { desc.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL; });
    D3D11_RASTERIZER_DESC rasterFallback{};
    rasterFallback.FillMode = D3D11_FILL_SOLID;
    rasterFallback.DepthClipEnable = TRUE;
    const auto rasterState = tessellatedState<ID3D11RasterizerState, D3D11_RASTERIZER_DESC>(tessStates.gameRaster, tessStates.raster,
        gameRaster.Get(), rasterFallback, &ID3D11Device::CreateRasterizerState,
        [](D3D11_RASTERIZER_DESC& desc)
        {
            desc.CullMode = D3D11_CULL_NONE;
            desc.DepthBias = 8; // Reversed-Z: towards the eye
        });
    if (!depthState || !rasterState) return false;

    // The domain shader asks what the pixel shader asks, of the same views, samplers and constants, and the vertex shader's object
    // constants for the way up; the hull shader reads the scene, the materials and the relief's constants.
    constexpr UINT Views = 16, Buffers = ParallaxSlot + 1;
    std::array<ID3D11ShaderResourceView*, Views> views{};
    context->PSGetShaderResources(0, Views, views.data());
    std::array<ComPtr<ID3D11ShaderResourceView>, Views> heldViews;
    for (std::size_t i = 0; i < views.size(); ++i) heldViews[i].Attach(views[i]);
    std::array<ID3D11SamplerState*, Views> samplers{};
    context->PSGetSamplers(0, Views, samplers.data());
    std::array<ComPtr<ID3D11SamplerState>, Views> heldSamplers;
    for (std::size_t i = 0; i < samplers.size(); ++i) heldSamplers[i].Attach(samplers[i]);
    std::array<ID3D11Buffer*, Buffers> buffers{};
    context->PSGetConstantBuffers(0, Buffers, buffers.data());
    std::array<ComPtr<ID3D11Buffer>, Buffers> heldBuffers;
    for (std::size_t i = 0; i < buffers.size(); ++i) heldBuffers[i].Attach(buffers[i]);
    ComPtr<ID3D11Buffer> object;
    context->VSGetConstantBuffers(5, 1, object.GetAddressOf());
    buffers[5] = object.Get();

    ComPtr<ID3D11HullShader> gameHull;
    ComPtr<ID3D11DomainShader> gameDomain;
    context->HSGetShader(gameHull.GetAddressOf(), nullptr, nullptr);
    context->DSGetShader(gameDomain.GetAddressOf(), nullptr, nullptr);

    // The flat depths that tell where the game drew objects on the ground (IsUnderObject), when both are this frame's.
    std::array<ID3D11ShaderResourceView*, 2> depths{};
    if (presents.load(std::memory_order_relaxed) - groundOnlyClearedAt.load(std::memory_order_relaxed) <= 1)
    {
        std::lock_guard lock(resourceMutex);
        depths = {flatDepth.read.Get(), groundOnlyDepth.read.Get()};
    }
    if (!depths[0] || !depths[1]) depths = {};
    context->PSSetShaderResources(SceneDepthSlot, 2, depths.data());

    context->DSSetShaderResources(0, Views, views.data());
    context->DSSetSamplers(0, Views, samplers.data());
    context->DSSetConstantBuffers(0, Buffers, buffers.data());
    context->HSSetConstantBuffers(0, Buffers, buffers.data());
    context->HSSetShader(hull.Get(), nullptr, 0);
    context->DSSetShader(domain.Get(), nullptr, 0);
    context->PSSetShader(pixel.Get(), nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
    context->OMSetDepthStencilState(depthState.Get(), stencilReference);
    context->RSSetState(rasterState.Get());

    if (call.indexed) context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
    else context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);

    const std::array<ID3D11ShaderResourceView*, Views> noViews{};
    context->DSSetShaderResources(0, Views, noViews.data());
    const std::array<ID3D11SamplerState*, Views> noSamplers{};
    context->DSSetSamplers(0, Views, noSamplers.data());
    const std::array<ID3D11Buffer*, Buffers> noBuffers{};
    context->DSSetConstantBuffers(0, Buffers, noBuffers.data());
    context->HSSetConstantBuffers(0, Buffers, noBuffers.data());
    context->PSSetShaderResources(SceneDepthSlot, 2, views.data() + SceneDepthSlot);
    context->HSSetShader(gameHull.Get(), nullptr, 0);
    context->DSSetShader(gameDomain.Get(), nullptr, 0);
    context->IASetPrimitiveTopology(topology);
    context->OMSetDepthStencilState(gameDepth.Get(), stencilReference);
    context->RSSetState(gameRaster.Get());

    logOnce("Ground relief: the ground drawn as tessellated geometry.");
    return true;
}

// The format a depth texture is read in, by its typeless format; unknown when it cannot be read.
DXGI_FORMAT readFormatOf(DXGI_FORMAT format) noexcept
{
    switch (format)
    {
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

// `kept`, made again when it is not a depth of `desc`'s size and format, written and read as the game's depth view `like` is.
// Null when it cannot be (logged).
ComPtr<ID3D11Texture2D> ensureDepthCopy(DepthCopy& kept, const D3D11_TEXTURE2D_DESC& desc, ID3D11DepthStencilView* like, const char* what)
{
    ComPtr<ID3D11Device> on;
    {
        std::lock_guard lock(resourceMutex);
        on = device;
        if (kept.texture)
        {
            D3D11_TEXTURE2D_DESC was{};
            kept.texture->GetDesc(&was);
            if (was.Width == desc.Width && was.Height == desc.Height && was.Format == desc.Format && was.MipLevels == desc.MipLevels
                && was.ArraySize == desc.ArraySize && was.SampleDesc.Count == desc.SampleDesc.Count)
                return kept.texture;
        }
    }

    const auto readFormat = readFormatOf(desc.Format);
    if (!on || readFormat == DXGI_FORMAT_UNKNOWN || desc.SampleDesc.Count != 1 || desc.ArraySize != 1)
    {
        logOnce(std::format("Ground relief: cannot keep {} (depth format {}); the stones may cover what lies on the ground.", what,
            static_cast<int>(desc.Format)));
        return {};
    }
    D3D11_TEXTURE2D_DESC copyDesc = desc;
    copyDesc.Usage = D3D11_USAGE_DEFAULT;
    copyDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    copyDesc.CPUAccessFlags = 0;
    copyDesc.MiscFlags = 0;
    D3D11_DEPTH_STENCIL_VIEW_DESC viewDesc{};
    like->GetDesc(&viewDesc);
    viewDesc.Flags = 0;
    D3D11_SHADER_RESOURCE_VIEW_DESC readDesc{};
    readDesc.Format = readFormat;
    readDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    readDesc.Texture2D.MipLevels = 1;
    readDesc.Texture2D.MostDetailedMip = viewDesc.Texture2D.MipSlice;

    DepthCopy fresh{};
    if (FAILED(on->CreateTexture2D(&copyDesc, nullptr, fresh.texture.GetAddressOf()))
        || FAILED(on->CreateDepthStencilView(fresh.texture.Get(), &viewDesc, fresh.view.GetAddressOf()))
        || FAILED(on->CreateShaderResourceView(fresh.texture.Get(), &readDesc, fresh.read.GetAddressOf())))
    {
        logOnce(std::string("Ground relief: could not make ") + what + "; the stones may cover what lies on the ground.");
        return {};
    }
    std::lock_guard lock(resourceMutex);
    kept = fresh;
    return fresh.texture;
}

D3D11_TEXTURE2D_DESC depthTextureDesc(ID3D11DepthStencilView* view, ComPtr<ID3D11Texture2D>& texture)
{
    ComPtr<ID3D11Resource> resource;
    view->GetResource(resource.GetAddressOf());
    D3D11_TEXTURE2D_DESC desc{};
    if (SUCCEEDED(resource.As(&texture))) texture->GetDesc(&desc);
    return desc;
}

// The depth as it stands before the frame's first tessellated ground draw: the flat ground and the objects on it, for the decals
// (drawDecal) and to tell the objects (IsUnderObject). False when it cannot be (logged).
bool keepFlatDepth(ID3D11DeviceContext* context, ID3D11DepthStencilView* depthView)
{
    ComPtr<ID3D11Texture2D> depthTexture;
    const auto desc = depthTextureDesc(depthView, depthTexture);
    if (!depthTexture) return false;
    const auto copy = ensureDepthCopy(flatDepth, desc, depthView, "the flat ground's depth");
    if (!copy) return false;

    context->CopyResource(copy.Get(), depthTexture.Get());
    return true;
}

// The ground's depth prepass drawn again into a depth of its own, the flat ground's alone (IsUnderObject); the game's draw follows
// as ever. Only into the G-buffer's depth, which the tessellated ground draws with.
void drawGroundOnly(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call)
{
    auto* ground = groundDepthView.load(std::memory_order_relaxed);
    if (!ground) return;

    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets{};
    ID3D11DepthStencilView* depth{};
    context->OMGetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), &depth);
    std::array<ComPtr<ID3D11RenderTargetView>, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> heldTargets;
    for (std::size_t i = 0; i < targets.size(); ++i) heldTargets[i].Attach(targets[i]);
    ComPtr<ID3D11DepthStencilView> heldDepth;
    heldDepth.Attach(depth);
    if (depth != ground) return;

    ComPtr<ID3D11Texture2D> depthTexture;
    const auto desc = depthTextureDesc(depth, depthTexture);
    if (!depthTexture || !ensureDepthCopy(groundOnlyDepth, desc, depth, "the flat ground's own depth")) return;
    ComPtr<ID3D11DepthStencilView> ours;
    {
        std::lock_guard lock(resourceMutex);
        ours = groundOnlyDepth.view;
    }
    if (!ours) return;

    // Cleared at the frame's first: the prepass is one list of its own, recorded in the order it is drawn.
    if (groundOnlyClearedAt.exchange(presents.load(std::memory_order_relaxed), std::memory_order_relaxed)
        != presents.load(std::memory_order_relaxed))
        context->ClearDepthStencilView(ours.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);

    context->OMSetRenderTargets(0, nullptr, ours.Get());
    if (call.indexed) context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
    else context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);
    context->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), depth);
}

// A decal or litter the game lays on the ground after it, drawn against the depth from before the ground was lifted, so it lies
// where it always did, over the stones rather than buried under them: a blended draw testing depth, into the depth the ground was
// drawn into. False for any other draw.
bool drawDecal(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call)
{
    auto* ground = groundDepthView.load(std::memory_order_relaxed);
    if (!ground || presents.load(std::memory_order_relaxed) - flatDepthCopiedAt.load(std::memory_order_relaxed) > 1) return false;

    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets{};
    ID3D11DepthStencilView* depth{};
    context->OMGetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), &depth);
    std::array<ComPtr<ID3D11RenderTargetView>, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> heldTargets;
    for (std::size_t i = 0; i < targets.size(); ++i) heldTargets[i].Attach(targets[i]);
    ComPtr<ID3D11DepthStencilView> heldDepth;
    heldDepth.Attach(depth);
    if (depth != ground) return false;

    ComPtr<ID3D11DepthStencilState> depthState;
    UINT stencilReference{};
    context->OMGetDepthStencilState(depthState.GetAddressOf(), &stencilReference);
    if (!depthState) return false;
    D3D11_DEPTH_STENCIL_DESC depthDesc{};
    depthState->GetDesc(&depthDesc);
    if (!depthDesc.DepthEnable) return false;

    ComPtr<ID3D11BlendState> blend;
    context->OMGetBlendState(blend.GetAddressOf(), nullptr, nullptr);
    if (!blend) return false;
    D3D11_BLEND_DESC blendDesc{};
    blend->GetDesc(&blendDesc);
    if (!blendDesc.RenderTarget[0].BlendEnable) return false;

    ComPtr<ID3D11DepthStencilView> flat;
    ComPtr<ID3D11BlendState> depthOnly;
    {
        std::lock_guard lock(resourceMutex);
        flat = flatDepth.view;
        depthOnly = noColourBlend;
    }
    const bool writesDepth = depthDesc.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ZERO;
    if (!flat || (writesDepth && !depthOnly)) return false;

    const auto drawIt = [&] {
        if (call.indexed) context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
        else context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);
    };
    context->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), flat.Get());
    drawIt();
    context->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), depth);
    // One that writes depth (the twigs and litter strewn on the ground) writes it into the real depth too, colourless, where it
    // stands clear of the stones, so the passes after see it there.
    if (writesDepth)
    {
        float blendFactor[4]{};
        UINT sampleMask{};
        ComPtr<ID3D11BlendState> gameBlend;
        context->OMGetBlendState(gameBlend.GetAddressOf(), blendFactor, &sampleMask);
        context->OMSetBlendState(depthOnly.Get(), blendFactor, sampleMask);
        drawIt();
        context->OMSetBlendState(gameBlend.Get(), blendFactor, sampleMask);
    }

    logOnce("Ground relief: the decals on the ground drawn against its flat depth.");
    return true;
}

bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    try
    {
        const auto [settings, isRunning] = latch.frame();
        if (!isRunning) return false;

        auto* bound = shader.object();
        if (!bound) return false;

        std::size_t variant = gameShaders.size();
        for (std::size_t i = 0; i < gameShaders.size(); ++i)
            if (gameShaders[i].load(std::memory_order_relaxed) == bound) variant = i;
        if (variant == gameShaders.size())
        {
            if (settings.method != TerrainMethod::Tessellation) return false;
            if (bound == prepassShader.load(std::memory_order_relaxed))
            {
                drawGroundOnly(context, call);
                return false; // The game draws its own
            }
            return drawDecal(context, call);
        }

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
        ComPtr<ID3D11ShaderResourceView> heights;
        ComPtr<ID3D11Buffer> parallax;
        {
            std::lock_guard lock(resourceMutex);
            if (!replacements[variant]) return false;

            for (const auto& resources : maps)
                if (resources.map == map)
                {
                    heights = resources.heights.view;
                    parallax = resources.parallax;
                }
            ours = replacements[variant];
        }
        if (!heights)
        {
            logOnce(std::format("Ground relief: no {} in {}; the game draws that map's ground.", map->file, folder.string()));
            return false;
        }
        if (!parallax) return false; // Its constants are not made yet, or failed (logged): the game draws it meanwhile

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
        if (isMainView && !isGBuffer(3, targets.data(), depth))
        {
            const auto first = textureDesc(targets[0]);
            logOnce(std::format("Ground relief: the terrain draws into {}x{} (format {}, depth {}), not the G-buffer; its stones cast no shadows.",
                first.Width, first.Height, static_cast<int>(first.Format), depth ? "bound" : "none"));
        }
        if (isMainView && isGBuffer(3, targets.data(), depth))
        {
            if (!writesFourthTarget(context)) logOnce("Ground relief: the terrain draws with a blend that would lose its stones' shadows; they cast none.");
            else
            {
                const auto [width, height] = sizeOf(targets[0]);
                std::lock_guard lock(resourceMutex);
                if (device)
                {
                    ensureDrawTarget(device.Get(), shadowTarget, width, height, DXGI_FORMAT_R32G32_FLOAT, "Creating the terrain's sun shadow");
                    shadow = shadowTarget.target;
                }
                logOnce(std::format("Ground relief: its stones' shadow on the sun drawn at {}x{}.", width, height));
            }
        }

        const performance::Timed timed(context, performance::Pass::TerrainParallax);

        if (shadow)
        {
            targets[3] = shadow.Get();
            context->OMSetRenderTargets(4, targets.data(), depth);
        }

        ComPtr<ID3D11PixelShader> gameShader;
        ComPtr<ID3D11Buffer> gameConstants;
        ComPtr<ID3D11ShaderResourceView> gameView;
        context->PSGetShader(gameShader.GetAddressOf(), nullptr, nullptr);
        context->PSGetConstantBuffers(ParallaxSlot, 1, gameConstants.GetAddressOf());
        context->PSGetShaderResources(HeightSlot, 1, gameView.GetAddressOf());

        context->PSSetShader(ours.Get(), nullptr, 0);
        context->PSSetConstantBuffers(ParallaxSlot, 1, parallax.GetAddressOf());
        context->PSSetShaderResources(HeightSlot, 1, heights.GetAddressOf());

        // The main view's ground as geometry, once the relief's constants and heights are bound, which its hull, domain and pixel
        // shaders read; any other view's, or when it cannot be, flat and marched.
        if (shadow && settings.method == TerrainMethod::Tessellation
            && flatDepthCopiedAt.load(std::memory_order_relaxed) != presents.load(std::memory_order_relaxed) && keepFlatDepth(context, depth))
        {
            flatDepthCopiedAt.store(presents.load(std::memory_order_relaxed), std::memory_order_relaxed);
            groundDepthView.store(depth, std::memory_order_relaxed);
        }
        const bool isTessellated = shadow && settings.method == TerrainMethod::Tessellation && drawTessellated(context, call, variant);
        if (!isTessellated)
        {
            if (call.indexed) context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
            else context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);
        }

        context->PSSetShaderResources(HeightSlot, 1, gameView.GetAddressOf());
        context->PSSetConstantBuffers(ParallaxSlot, 1, gameConstants.GetAddressOf());
        context->PSSetShader(gameShader.Get(), nullptr, 0);
        if (shadow)
        {
            context->OMSetRenderTargets(3, targets.data(), depth);
            shadowDrawnAt.store(presents.load(std::memory_order_relaxed), std::memory_order_relaxed);
        }

        return true;
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Ground relief: the game draws the ground this frame: ") + error.what());
        return false;
    }
}
}
