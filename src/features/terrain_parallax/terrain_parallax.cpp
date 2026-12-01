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
    // A float3 may not straddle a 16-byte register in the shader, so this fills one first and the sun starts at c5.
    float padding0;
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
    std::array<float, 3> sun;
    bool operator==(const Made&) const = default;
};
std::optional<Made> made;
// The stones' shadow on the sun, drawn beside the G-buffer for the sun pass (sunShadow): x how much of the sun they take, y the
// depth the eye meets the relief at, z the mesh's, so a pixel something else drew over later is left alone. Not in the albedo:
// there it took the sky's light too, and shadowed stones in the game's own shadows.
DrawTarget shadowTarget;
std::atomic<std::uint64_t> presents{}, shadowDrawnAt{~0ull};

// ---- The relief's depth, written after the G-buffer (liftDepth, shaders/relief_depth.ps.hlsl) ----
// The G-buffer's depth the terrain drew into, a copy the pass reads while it writes it, and a view that writes it: the game's own
// at the velocity draw is read only.
struct ReliefDepth
{
    ComPtr<ID3D11Resource> depth;
    ComPtr<ID3D11Texture2D> copy;
    ComPtr<ID3D11ShaderResourceView> copyView;
    ComPtr<ID3D11DepthStencilView> writable;
};
ReliefDepth reliefDepth;
ComPtr<ID3D11PixelShader> reliefDepthShader;
ComPtr<ID3D11VertexShader> wholeTarget;
ComPtr<ID3D11DepthStencilState> writeDepth;
ComPtr<ID3D11RasterizerState> noCulling;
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
        reliefDepthShader = pixelShader(device.Get(), shaders::ReliefDepth, "terrain-parallax-relief-depth");
        wholeTarget = vertexShader(device.Get(), shaders::WholeTarget, "terrain-parallax-whole-target");
        // The relief's depth goes in wherever the pass draws; the stencil is the game's and stays.
        D3D11_DEPTH_STENCIL_DESC depthDesc{};
        depthDesc.DepthEnable = TRUE;
        depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
        check(device->CreateDepthStencilState(&depthDesc, writeDepth.ReleaseAndGetAddressOf()), "Creating the ground relief's depth state");
        D3D11_RASTERIZER_DESC rasterDesc{};
        rasterDesc.FillMode = D3D11_FILL_SOLID;
        rasterDesc.CullMode = D3D11_CULL_NONE;
        rasterDesc.DepthClipEnable = TRUE;
        check(device->CreateRasterizerState(&rasterDesc, noCulling.ReleaseAndGetAddressOf()), "Creating the ground relief's raster state");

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
    const Made wanted{settings.depth, settings.view, sun};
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
    reliefDepth = {};
    reliefDepthShader.Reset();
    wholeTarget.Reset();
    writeDepth.Reset();
    noCulling.Reset();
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
    }
    catch (...)
    {
    }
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
        if (variant == gameShaders.size()) return false;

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
                    ensureDrawTarget(device.Get(), shadowTarget, width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, "Creating the terrain's sun shadow");
                    shadow = shadowTarget.target;
                    // The depth the relief's goes into after the G-buffer.
                    ComPtr<ID3D11Resource> depthResource;
                    depth->GetResource(depthResource.GetAddressOf());
                    if (reliefDepth.depth != depthResource) reliefDepth = {.depth = std::move(depthResource)};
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
        if (call.indexed) context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
        else context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);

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

bool liftDepth(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    try
    {
        if (call.indexed || !latch.frame().isRunning) return false;
        const auto* row = shader.row();
        if (!row || row->pass != game_shaders::GamePass::CameraVelocity || !viewportFillsTarget(context)) return false;
        // Only after this frame's ground: the fourth target holds what the terrain drew since the last present.
        if (shadowDrawnAt.load(std::memory_order_relaxed) != presents.load(std::memory_order_relaxed)) return false;

        ComPtr<ID3D11Resource> depthResource;
        ComPtr<ID3D11Texture2D> copy;
        ComPtr<ID3D11ShaderResourceView> copyView, relief;
        ComPtr<ID3D11DepthStencilView> writable;
        ComPtr<ID3D11PixelShader> pixel;
        ComPtr<ID3D11VertexShader> vertex;
        ComPtr<ID3D11DepthStencilState> depthState;
        ComPtr<ID3D11RasterizerState> rasterState;
        UINT width{}, height{};
        {
            std::lock_guard lock(resourceMutex);
            if (!device || !reliefDepth.depth || !reliefDepthShader || !shadowTarget.view) return false;

            const auto desc = textureDesc(reliefDepth.depth.Get());
            if (desc.Format != DXGI_FORMAT_R32G8X24_TYPELESS || desc.SampleDesc.Count != 1 || desc.Width != shadowTarget.width
                || desc.Height != shadowTarget.height)
            {
                logOnce("Ground relief: the G-buffer's depth is not the game's; the relief's depth is not written.");
                return false;
            }
            if (!reliefDepth.copy)
            {
                auto copyDesc = desc;
                copyDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                copyDesc.Usage = D3D11_USAGE_DEFAULT;
                copyDesc.CPUAccessFlags = 0;
                copyDesc.MiscFlags = 0;
                check(device->CreateTexture2D(&copyDesc, nullptr, reliefDepth.copy.ReleaseAndGetAddressOf()), "Creating the ground relief's depth copy");
                D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
                viewDesc.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
                viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                viewDesc.Texture2D.MipLevels = 1;
                check(device->CreateShaderResourceView(reliefDepth.copy.Get(), &viewDesc, reliefDepth.copyView.ReleaseAndGetAddressOf()),
                    "Creating the ground relief's depth copy");
                D3D11_DEPTH_STENCIL_VIEW_DESC targetDesc{};
                targetDesc.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
                targetDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
                check(device->CreateDepthStencilView(reliefDepth.depth.Get(), &targetDesc, reliefDepth.writable.ReleaseAndGetAddressOf()),
                    "Creating the ground relief's depth view");
                log(std::format("Ground relief: its depth written into the G-buffer's at {}x{}.", desc.Width, desc.Height));
            }

            depthResource = reliefDepth.depth;
            copy = reliefDepth.copy;
            copyView = reliefDepth.copyView;
            writable = reliefDepth.writable;
            relief = shadowTarget.view;
            pixel = reliefDepthShader;
            vertex = wholeTarget;
            depthState = writeDepth;
            rasterState = noCulling;
            width = desc.Width;
            height = desc.Height;
        }

        const performance::Timed timed(context, performance::Pass::TerrainParallax);
        context->CopyResource(copy.Get(), depthResource.Get());

        // The game's state for its velocity draw, put back after. Its depth is bound both read only and as a view its shader
        // reads, which binding it for writing unbinds, so the views go back after the targets.
        constexpr UINT Views = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
        ComPtr<ID3D11VertexShader> gameVertex;
        ComPtr<ID3D11PixelShader> gamePixel;
        ComPtr<ID3D11InputLayout> gameLayout;
        D3D11_PRIMITIVE_TOPOLOGY gameTopology{};
        std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> gameTargets{};
        ID3D11DepthStencilView* gameDepth{};
        ComPtr<ID3D11DepthStencilState> gameDepthState;
        UINT stencilReference{};
        ComPtr<ID3D11RasterizerState> gameRaster;
        std::array<ID3D11ShaderResourceView*, Views> gameViews{};
        context->VSGetShader(gameVertex.GetAddressOf(), nullptr, nullptr);
        context->PSGetShader(gamePixel.GetAddressOf(), nullptr, nullptr);
        context->IAGetInputLayout(gameLayout.GetAddressOf());
        context->IAGetPrimitiveTopology(&gameTopology);
        context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, gameTargets.data(), &gameDepth);
        context->OMGetDepthStencilState(gameDepthState.GetAddressOf(), &stencilReference);
        context->RSGetState(gameRaster.GetAddressOf());
        context->PSGetShaderResources(0, Views, gameViews.data());
        std::array<ComPtr<ID3D11RenderTargetView>, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> heldTargets;
        for (std::size_t i = 0; i < gameTargets.size(); ++i) heldTargets[i].Attach(gameTargets[i]);
        ComPtr<ID3D11DepthStencilView> heldDepth;
        heldDepth.Attach(gameDepth);
        std::array<ComPtr<ID3D11ShaderResourceView>, Views> heldViews;
        for (std::size_t i = 0; i < gameViews.size(); ++i) heldViews[i].Attach(gameViews[i]);

        {
            const WholeTargetViewport viewport(context, width, height);
            std::array<ID3D11ShaderResourceView*, 2> none{};
            context->PSSetShaderResources(0, static_cast<UINT>(none.size()), none.data());
            context->OMSetRenderTargets(0, nullptr, writable.Get());
            context->OMSetDepthStencilState(depthState.Get(), 0);
            context->RSSetState(rasterState.Get());
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(vertex.Get(), nullptr, 0);
            context->PSSetShader(pixel.Get(), nullptr, 0);
            std::array<ID3D11ShaderResourceView*, 2> views{copyView.Get(), relief.Get()};
            context->PSSetShaderResources(0, static_cast<UINT>(views.size()), views.data());
            context->Draw(3, 0);
            context->PSSetShaderResources(0, static_cast<UINT>(none.size()), none.data());
        }

        context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, gameTargets.data(), gameDepth);
        context->OMSetDepthStencilState(gameDepthState.Get(), stencilReference);
        context->RSSetState(gameRaster.Get());
        context->IASetInputLayout(gameLayout.Get());
        context->IASetPrimitiveTopology(gameTopology);
        context->VSSetShader(gameVertex.Get(), nullptr, 0);
        context->PSSetShader(gamePixel.Get(), nullptr, 0);
        context->PSSetShaderResources(0, Views, gameViews.data());

        // The game's velocity, from the relief's depth, so the upscaler moves the stones with the ground.
        context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);

        // Then the mesh's depth back. The light passes rebuild each pixel's point from the depth and test it against the sun's
        // shadow map and the rays' scene, which hold the mesh: a point under it shadows itself, differently each jittered frame.
        // The stones' own shadow on the sun comes from the relief already (the fourth target).
        std::array<ID3D11ShaderResourceView*, Views> none{};
        context->PSSetShaderResources(0, Views, none.data());
        context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, gameTargets.data(), nullptr);
        context->CopyResource(depthResource.Get(), copy.Get());
        context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, gameTargets.data(), gameDepth);
        context->PSSetShaderResources(0, Views, gameViews.data());

        return true; // The velocity is drawn
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Ground relief: its depth is not written this frame: ") + error.what());
        return false;
    }
}
}
