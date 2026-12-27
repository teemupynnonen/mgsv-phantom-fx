#include "features/terrain_parallax/terrain_parallax.hpp"

#include "constant_capture.hpp"
#include "d3d11_helpers.hpp"
#include "features/terrain_parallax/height_atlas.hpp"
#include "features/terrain_parallax/terrain_parallax_shaders.hpp"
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
constexpr UINT ParallaxSlot = 8, HeightSlot = 3;

// The game's two terrain G-buffer shaders by their DXBC checksum: with the world texture, and the near one without.
constexpr std::string_view Checksums[2]{"d599e1f139f2d5e79467ed409cbb68c8", "faab3d907cce757022ded1d9742f576a"};
ShaderCopies gameShaders; // Every copy of the game's two shaders, by their Checksums index

struct Parallax
{
    float depth[MaterialCount]; // In metres
    float steps, view, worldMetres;
    // A float3 may not straddle a 16-byte register in the shader, so this fills one first and the sun starts at c5: 1 where the
    // shader writes the relief's depth, the main view's G-buffer.
    float writesDepth;
    float sun[3]; // Towards the sun, in the world; each draw turns it by its own view matrix
    float lodBias; // Added to the material LOD the fades go by: -log2 of the menu's distance, so 2x reaches twice as far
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
    // Remade when the menu or the sun changes: [1] for the main view's G-buffer, which takes the relief's depth; [0] for the others,
    // as the shadow cascades, whose projection the march's depth does not follow.
    std::array<ComPtr<ID3D11Buffer>, 2> parallax;
    std::filesystem::file_time_type written{};
};
std::vector<MapResources> maps;
struct Made
{
    float depth;
    float distance;
    TerrainView view;
    std::array<float, 3> sun;
    bool operator==(const Made&) const = default;
};
std::optional<Made> made;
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
ComPtr<ID3D11Buffer> makeParallax(const MapResources& resources, const Made& settings, const std::array<float, 3>& sun, bool writesDepth)
{
    Parallax values{.steps = Steps, .worldMetres = resources.map->worldScale[0], .writesDepth = writesDepth ? 1.0f : 0.0f, .sun = {sun[0], sun[1], sun[2]}};
    values.view = static_cast<float>(settings.view);
    values.lodBias = -std::log2(settings.distance);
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
    const Made wanted{settings.depth, settings.distance, settings.view, sun};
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
    std::lock_guard lock(resourceMutex);
    for (auto& shader : replacements) shader.Reset();
    maps.clear();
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
        for (std::size_t i = 0; i < std::size(Checksums); ++i)
            if (hex == Checksums[i]) gameShaders.created(shader, i);
    }
    catch (...)
    {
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
            ours = replacements[variant];
        }
        if (!heights)
        {
            logOnce(std::format("Ground relief: no {} in {}; the game draws that map's ground.", map->file, folder.string()));
            return false;
        }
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
        ComPtr<ID3D11ShaderResourceView> gameView;
        context->PSGetShader(gameShader.GetAddressOf(), nullptr, nullptr);
        context->PSGetConstantBuffers(ParallaxSlot, 1, gameConstants.GetAddressOf());
        context->PSGetShaderResources(HeightSlot, 1, gameView.GetAddressOf());

        const auto drawGround = [&] {
            if (call.indexed) context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
            else context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);
        };

        context->PSSetShader(ours.Get(), nullptr, 0);
        context->PSSetShaderResources(HeightSlot, 1, heights.GetAddressOf());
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
