#include "features/model_parallax/model_parallax.hpp"

#include "d3d11_helpers.hpp"
#include "features/model_parallax/height_map.hpp"
#include "features/model_parallax/model_parallax_shaders.hpp"
#include "frame_latch.hpp"
#include "game_shaders.hpp"
#include "hresult.hpp"
#include "log.hpp"
#include "passes/ray_tracing/engine_scene.hpp"
#include "passes/relief_target.hpp"
#include "passes/shader_copies.hpp"
#include "passes/sun_light_pass.hpp"
#include "performance.hpp"
#include "shader_bytecode.hpp"
#if PHANTOM_FX_DEV_TOOLS
#include "hot_shader.hpp"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace phantom_fx::model_parallax
{
using fxcore::FrameLatch;
namespace
{
using Microsoft::WRL::ComPtr;

struct Latched
{
    ModelParallax settings;
    bool isRunning{};
};

FrameLatch<Latched> latch;
std::atomic<bool> running{};

// Slots the game shaders leave free (their disassembly: fox3ddf_blin_ps t0-t2, t15, b0, b4; fox3ddf_blin_layer_bl_mu_ps t0-t4, t15,
// b0, b4, so its heights go elsewhere, HeightSlots; NewTerrain_Decal_ps t0-t2, t15, b3,
// b4); b2 is the scene's constants, which neither reads but the game binds for every draw of a view, and t1 their normal map.
constexpr UINT ParallaxSlot = 8, SceneSlot = 2, NormalSlot = 1;

// The game's shaders by their DXBC checksum: the walls' fox3ddf_blin_ps, the ground decals' NewTerrain_Decal_ps, and the layered
// models' fox3ddf_blin_layer_bl_mu_ps (roads), which is the walls' with a colour laid over by a mask; drawn as the walls are; and
// the model decals' fox3ddf_blin_decal_ps (patches modelled over the ground), the walls' blended by its alpha; drawn as the ground
// decals are; and the orthogonal ground decals' NewTerrain_DecalOrthogonal_ps (mud pools laid straight down), the ground decals'
// with the coordinate its vertices carry.
enum Variant : std::size_t { Walls, Decals, Layered, ModelDecals, OrthogonalDecals, VariantCount };
constexpr std::string_view Checksums[VariantCount]{"3942f4da227e6ac7c19daf284d4d7024", "65a18ddb4d196f316358a23c87c3b41d",
    "6e420cff524a7a32de44c16086c96f74", "bc3d6c1b435069f9ec731febaa69eac7", "41a7dee0502e8d59b8c3ab2f1e2ca649"};
// Where each takes the heights: t3, but for the layered shader, whose layer is there (t0-t4, t15).
constexpr UINT HeightSlots[VariantCount]{3, 3, 5, 3, 3};

// The decals blend over what is below: the relief target written whole where they show, depth not written.
constexpr bool isDecal(std::size_t variant) { return variant == Decals || variant == ModelDecals || variant == OrthogonalDecals; }
ShaderCopies gameShaders; // Every copy of the game's shaders, by variant

struct Parallax
{
    float relief; // In repeats, times the menu's depth
    float steps, view, heightSize;
    std::array<float, 3> sun; // Towards it, in the world
    float reach;              // The menu's distance: the relief's shift on screen is counted this many times
    float proud;              // How much of the relief stands out of the surface, the height file's
    std::array<float, 3> unused;
};

static_assert(sizeof(Parallax) == 48, "The shader's Parallax is three registers.");

// What the constants were made from: the menu, and the sun, remade when it moves by more than a degree.
struct Made
{
    ModelParallax settings;
    std::array<float, 3> sun{};

    bool operator==(const Made&) const = default;
};

// The march's most steps, at a grazing view; a third of them looking straight at the surface.
constexpr float Steps = 24.0f;

std::filesystem::path folder;

// ---- Direct3D, guarded by resourceMutex, never held through a Direct3D call on a recording thread ----
std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
std::array<ComPtr<ID3D11PixelShader>, VariantCount> replacements;
struct Material
{
    ComPtr<ID3D11ShaderResourceView> heights;
    float reliefRepeats{};
    float proud = 0.5f;
    UINT size{};
    ComPtr<ID3D11Buffer> parallax; // Remade when the menu changes
    std::filesystem::file_time_type written{};
};
std::unordered_map<std::uint64_t, Material> materials; // By their normal map's path hash
// A ground decal's with no heights: no relief, so drawn through the decal shader it is the game's own, and writes over the
// relief target what lies under it has no stones (draw).
ComPtr<ID3D11Buffer> flatParallax;
std::optional<Made> made;
std::array<float, 3> sunWorld{}; // Towards the sun, in the world; zero before a sun pass has carried it
std::atomic<bool> hasPipelineFailed{}, hasNoHeights{};
#if PHANTOM_FX_DEV_TOOLS
// A dev build reloads the shaders as they are saved, and a height file as tools/model_height writes it.
std::array<std::unique_ptr<HotShader>, VariantCount> hot;
std::chrono::steady_clock::time_point lastLook;
#endif

// ---- The normal maps the draws bind, by their Direct3D texture, named by path; guarded by namesMutex ----
// Named at present: a name costs a walk of the texture manager's few thousand records, too much for a draw. One with heights is
// held, so its pointer cannot come to name another texture the game makes in its place; one without is forgotten now and then
// (NamesKept), so a reused pointer is named again.
std::mutex namesMutex;
struct Named
{
    ComPtr<ID3D11Resource> held;
    std::uint64_t path{};
};
std::unordered_map<std::uintptr_t, Named> named;
struct Met
{
    ComPtr<ID3D11Resource> texture;
    Variant variant{};
};
std::unordered_map<std::uintptr_t, Met> waiting; // Met by a draw, named at the next present
std::unordered_set<std::uint64_t> logged, loggedBare; // Paths the log has named, with heights and without
constexpr std::size_t MostWaiting = 4096;
constexpr std::uint64_t NamesKept = 600; // Presents, about ten seconds
std::uint64_t presents{};

// The game's decal blend states, each with a fourth target the decal writes whole where it shows, by an alpha of 0 or 1
// (passes/relief_target.hpp; shaders/decal.ps.hlsl). Keyed by the game's state, held so its address is not reused for another.
std::mutex blendsMutex;
std::unordered_map<ID3D11BlendState*, std::pair<ComPtr<ID3D11BlendState>, ComPtr<ID3D11BlendState>>> shadowBlends;

ComPtr<ID3D11BlendState> withShadow(ID3D11DeviceContext* context, ID3D11BlendState* game)
{
    if (!game) return {};
    {
        std::lock_guard lock(blendsMutex);
        if (const auto found = shadowBlends.find(game); found != shadowBlends.end()) return found->second.second;
    }

    D3D11_BLEND_DESC desc{};
    game->GetDesc(&desc);
    if (!desc.IndependentBlendEnable)
        for (std::size_t i = 1; i < 3; ++i) desc.RenderTarget[i] = desc.RenderTarget[0];
    desc.IndependentBlendEnable = TRUE;
    desc.RenderTarget[3] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_SRC_ALPHA,
        D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    ComPtr<ID3D11Device> on;
    context->GetDevice(on.GetAddressOf());
    ComPtr<ID3D11BlendState> ours;
    check(on->CreateBlendState(&desc, ours.GetAddressOf()), "Creating a ground decal's shadow blend");

    std::lock_guard lock(blendsMutex);
    shadowBlends.try_emplace(game, game, ours);

    return ours;
}

// The game's decal depth states, tested as they are but not written: a decal's relief stands nearer than its mesh, and written,
// it would cut the decals laid over it, which lie at the same mesh depth. The test alone hides a foot among its stones, as the
// characters are drawn before the decals. Guarded by blendsMutex, held as the blend states are.
std::unordered_map<ID3D11DepthStencilState*, std::pair<ComPtr<ID3D11DepthStencilState>, ComPtr<ID3D11DepthStencilState>>> testOnly;

// D3D11's default depth state, stood in for a decal drawn with none bound: tested against the surface, compared less, written.
D3D11_DEPTH_STENCIL_DESC defaultDepthStencil()
{
    D3D11_DEPTH_STENCIL_DESC desc{};
    desc.DepthEnable = TRUE;
    desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    desc.DepthFunc = D3D11_COMPARISON_LESS;
    desc.StencilReadMask = D3D11_DEFAULT_STENCIL_READ_MASK;
    desc.StencilWriteMask = D3D11_DEFAULT_STENCIL_WRITE_MASK;
    desc.FrontFace.StencilFailOp = desc.FrontFace.StencilDepthFailOp = desc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
    desc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    desc.BackFace = desc.FrontFace;
    return desc;
}

ComPtr<ID3D11DepthStencilState> withoutDepthWrite(ID3D11DeviceContext* context, ID3D11DepthStencilState* game)
{
    {
        std::lock_guard lock(blendsMutex);
        if (const auto found = testOnly.find(game); found != testOnly.end()) return found->second.second;
    }

    // None bound is the default state, which writes depth too.
    D3D11_DEPTH_STENCIL_DESC desc = defaultDepthStencil();
    if (game) game->GetDesc(&desc);
    if (desc.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ZERO) return {};
    desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ComPtr<ID3D11Device> on;
    context->GetDevice(on.GetAddressOf());
    ComPtr<ID3D11DepthStencilState> ours;
    check(on->CreateDepthStencilState(&desc, ours.GetAddressOf()), "Creating a ground decal's depth state");

    std::lock_guard lock(blendsMutex);
    testOnly.try_emplace(game, game, ours);

    return ours;
}

std::filesystem::file_time_type writtenAt(const std::filesystem::path& file) noexcept
{
    std::error_code error;
    return std::filesystem::last_write_time(file, error);
}

// Every height file in the folder, by its normal map's path hash.
std::vector<std::pair<std::uint64_t, std::filesystem::path>> heightFiles()
{
    std::vector<std::pair<std::uint64_t, std::filesystem::path>> files;
    std::error_code error;
    for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
        if (const auto path = pathOfFile(entry->path().filename().string())) files.emplace_back(*path, entry->path());

    return files;
}

Material loadMaterial(ID3D11Device* on, const std::filesystem::path& file)
{
    std::ifstream stream(file, std::ios::binary);
    if (!stream) throw std::runtime_error(file.filename().string() + " could not be read");

    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    const auto layout = layoutOf(bytes);
    if (!layout) throw std::runtime_error(file.filename().string() + " is not a model height map");

    std::vector<D3D11_SUBRESOURCE_DATA> data(layout->mips);
    for (std::uint32_t mip = 0; mip < layout->mips; ++mip) data[mip] = {bytes.data() + layout->offsets[mip], layout->size >> mip, 0};

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = layout->size;
    desc.Height = layout->size;
    desc.MipLevels = layout->mips;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    ComPtr<ID3D11Texture2D> texture;
    Material material{.reliefRepeats = layout->reliefRepeats, .proud = layout->proud, .size = layout->size, .written = writtenAt(file)};
    check(on->CreateTexture2D(&desc, data.data(), texture.GetAddressOf()), "Creating a wall's heights");
    check(on->CreateShaderResourceView(texture.Get(), nullptr, material.heights.GetAddressOf()), "Creating a wall's heights' view");

    return material;
}

ComPtr<ID3D11Buffer> makeParallax(ID3D11Device* on, const Material& material, const Made& wanted)
{
    Parallax values{.relief = material.reliefRepeats * wanted.settings.depth, .steps = Steps, .view = 0.0f,
        .heightSize = static_cast<float>(material.size), .sun = wanted.sun,
        .reach = wanted.settings.distance, .proud = material.proud, .unused = {}};
#if PHANTOM_FX_DEV_TOOLS
    values.view = static_cast<float>(wanted.settings.view);
#endif

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(Parallax);
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const D3D11_SUBRESOURCE_DATA data{&values, 0, 0};

    ComPtr<ID3D11Buffer> buffer;
    check(on->CreateBuffer(&desc, &data, buffer.GetAddressOf()), "Creating a wall's parallax constants");

    return buffer;
}

// Makes the shaders and loads every height file once; call with resourceMutex held.
void ensurePipeline()
{
    if (replacements[Walls] || !device || hasPipelineFailed) return;

    try
    {
        // A broken file costs its walls alone: the game draws them, the others keep their relief.
        for (const auto& [path, file] : heightFiles())
        {
            try
            {
                materials[path] = loadMaterial(device.Get(), file);
            }
            catch (const std::exception& error)
            {
                log("Building relief: the game draws the walls " + file.filename().string() + " was meant for: " + error.what());
            }
        }

        hasNoHeights = materials.empty();
        log(std::format("Building relief: the heights of {} materials in {}.", materials.size(), folder.string()));

#if PHANTOM_FX_DEV_TOOLS
        if (!hot[Walls]) hot[Walls] = std::make_unique<HotShader>(PHANTOM_FX_MODEL_BLIN_HLSL, "ps_5_0");
        if (!hot[Decals]) hot[Decals] = std::make_unique<HotShader>(PHANTOM_FX_MODEL_DECAL_HLSL, "ps_5_0");
        if (!hot[Layered]) hot[Layered] = std::make_unique<HotShader>(PHANTOM_FX_MODEL_LAYER_HLSL, "ps_5_0");
        if (!hot[ModelDecals]) hot[ModelDecals] = std::make_unique<HotShader>(PHANTOM_FX_MODEL_MODEL_DECAL_HLSL, "ps_5_0");
        if (!hot[OrthogonalDecals]) hot[OrthogonalDecals] = std::make_unique<HotShader>(PHANTOM_FX_MODEL_DECAL_ORTHOGONAL_HLSL, "ps_5_0");
#endif
        // The walls' last, so it marks a complete pipeline.
        replacements[Decals] = pixelShader(device.Get(), shaders::Decal, "model-parallax-decal");
        replacements[Layered] = pixelShader(device.Get(), shaders::Layer, "model-parallax-layer");
        replacements[ModelDecals] = pixelShader(device.Get(), shaders::ModelDecal, "model-parallax-model-decal");
        replacements[OrthogonalDecals] = pixelShader(device.Get(), shaders::DecalOrthogonal, "model-parallax-decal-orthogonal");
        replacements[Walls] = pixelShader(device.Get(), shaders::Blin, "model-parallax-blin");
    }
    catch (const std::exception& error)
    {
        hasPipelineFailed = true;
        materials.clear();
        for (auto& shader : replacements) shader.Reset();
        log(std::string("Building relief is unavailable: ") + error.what());
    }
}

// The constants follow the menu and the sun; call with resourceMutex held.
void ensureParallax(const ModelParallax& settings)
{
    const Made wanted{settings, sunWorld};
    if (!replacements[Walls] || made == wanted) return;

    try
    {
        // Every material's made before any is used, so a failure part way keeps the last whole set rather than two depths at once.
        std::vector<ComPtr<ID3D11Buffer>> fresh;
        fresh.reserve(materials.size());
        for (const auto& [path, material] : materials) fresh.push_back(makeParallax(device.Get(), material, wanted));
        auto flat = makeParallax(device.Get(), Material{.size = 1}, wanted);
        auto next = fresh.begin();
        for (auto& [path, material] : materials) material.parallax = std::move(*next++);
        flatParallax = std::move(flat);
        made = wanted;
        // The shaders are made (replacements[Walls]): only the constants had failed, and they are whole again.
        hasPipelineFailed = false;
    }
    catch (const std::exception& error)
    {
        hasPipelineFailed = true;
        logOnce(std::string("Building relief is unavailable: ") + error.what());
    }
}

// The normal maps the draws met since the last present, named; and now and then the names that may have gone stale, forgotten.
void nameWaiting()
{
    std::unordered_map<std::uintptr_t, Met> taken;
    {
        std::lock_guard lock(namesMutex);
        taken.swap(waiting);
        if (++presents % NamesKept == 0)
            std::erase_if(named, [](const auto& entry) {
                // Held by the add-on alone: the game has let it go, so it will not be drawn again.
                if (!entry.second.held) return true;
                entry.second.held.Get()->AddRef();
                return entry.second.held.Get()->Release() == 1;
            });
    }
    if (taken.empty()) return;

    std::vector<std::uintptr_t> objects;
    objects.reserve(taken.size());
    for (const auto& [object, texture] : taken) objects.push_back(object);
    const auto paths = engine_scene::texturePaths(objects);

    std::vector<bool> hasHeights(objects.size());
    {
        std::lock_guard lock(resourceMutex);
        for (std::size_t i = 0; i < objects.size(); ++i) hasHeights[i] = paths[i] && materials.contains(paths[i]);
    }

    std::vector<std::pair<std::uint64_t, Variant>> met;
    std::vector<std::pair<std::uint64_t, Variant>> bare;
    {
        std::lock_guard lock(namesMutex);
        for (std::size_t i = 0; i < objects.size(); ++i)
        {
            const auto& [texture, variant] = taken[objects[i]];
            auto& name = named[objects[i]];
            name = {.held = nullptr, .path = paths[i]};
            if (hasHeights[i]) name.held = texture;
            if (hasHeights[i] && logged.insert(paths[i]).second) met.emplace_back(paths[i], variant);
#if PHANTOM_FX_DEV_TOOLS
            // The few ground decals' normal maps, to make heights for (save_texture, then tools/model_height); the walls are too many.
            if (!hasHeights[i] && paths[i] && isDecal(variant) && loggedBare.insert(paths[i]).second) bare.emplace_back(paths[i], variant);
#endif
        }
    }
    const auto kind = [](Variant variant) {
        return variant == Decals || variant == OrthogonalDecals ? "ground decal" : variant == ModelDecals ? "model decal" : "wall";
    };
    for (const auto& [path, variant] : met)
        log(std::format("Building relief: drawing the {}s of normal map {:016x} with their relief.", kind(variant), path));
    for (const auto& [path, variant] : bare) log(std::format("Building relief: a {}'s normal map {:016x} has no heights.", kind(variant), path));
}

#if PHANTOM_FX_DEV_TOOLS
// A saved shader and a rewritten height file, taken in; a broken one is logged and the one in use stays.
void reloadChanged()
{
    ComPtr<ID3D11Device> on;
    std::vector<std::pair<std::uint64_t, std::filesystem::path>> changed;
    {
        std::lock_guard lock(resourceMutex);
        if (!replacements[Walls]) return;
        on = device;
        for (const auto& [path, file] : heightFiles())
        {
            const auto in = materials.find(path);
            if (in == materials.end() || in->second.written != writtenAt(file)) changed.emplace_back(path, file);
        }
    }

    std::array<ComPtr<ID3D11PixelShader>, VariantCount> fresh;
    for (std::size_t i = 0; i < hot.size(); ++i)
        if (hot[i]) fresh[i] = hot[i]->takePixelShader(on.Get());
    std::vector<std::pair<std::uint64_t, Material>> loaded;
    for (const auto& [path, file] : changed)
    {
        try
        {
            auto material = loadMaterial(on.Get(), file);
            if (made) material.parallax = makeParallax(on.Get(), material, *made);
            loaded.emplace_back(path, std::move(material));
        }
        catch (const std::exception& error)
        {
            log("Building relief: kept the heights in use for " + file.filename().string() + ": " + error.what());
        }
    }

    std::lock_guard lock(resourceMutex);
    for (std::size_t i = 0; i < fresh.size(); ++i)
        if (fresh[i]) replacements[i] = std::move(fresh[i]);
    for (auto& [path, material] : loaded)
    {
        materials[path] = std::move(material);
        log(std::format("Building relief: loaded the heights of {:016x}.", path));
    }
    if (!materials.empty()) hasNoHeights = false;
}
#endif
}

void initialize(const std::filesystem::path& addonDirectory) noexcept
{
    folder = addonDirectory / "PhantomFX" / "assets" / "height-maps" / "decals";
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
    auto parallax = configuration.settings.relief.buildings;
    parallax.depth = configuration.settings.relief.depth;
    parallax.distance = configuration.settings.relief.distance;
    latch.set({parallax, configuration.effects.runs(Effect::ModelParallax)});
    if (!latch.latest().isRunning) return;

    std::lock_guard lock(resourceMutex);
    ensurePipeline();
    ensureParallax(latch.latest().settings);
}

void present() noexcept
{
    running = latch.present().isRunning;
    if (!running) return;

    // The sun, from the game's sun pass, as the ground's relief takes it: the constants remade when it moves by more than a degree.
    if (const auto sun = sun_light_pass::sunDirectionWorld())
    {
        const auto length = std::sqrt((*sun)[0] * (*sun)[0] + (*sun)[1] * (*sun)[1] + (*sun)[2] * (*sun)[2]);
        if (length > 1e-6f)
        {
            const std::array<float, 3> world{(*sun)[0] / length, (*sun)[1] / length, (*sun)[2] / length};
            std::lock_guard lock(resourceMutex);
            if (sunWorld[0] * world[0] + sunWorld[1] * world[1] + sunWorld[2] * world[2] < 0.9998f)
            {
                sunWorld = world;
                ensureParallax(latch.latest().settings);
            }
        }
    }

    try
    {
        nameWaiting();
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Building relief: naming the walls' textures failed: ") + error.what());
    }
#if PHANTOM_FX_DEV_TOOLS
    // A second between looks: a file's time is cheap, but not every frame.
    const auto now = std::chrono::steady_clock::now();
    if (now - lastLook < std::chrono::seconds{1}) return;
    lastLook = now;
    try
    {
        reloadChanged();
    }
    catch (const std::exception& error)
    {
        log(std::string("Building relief: reloading failed: ") + error.what());
    }
#endif
}

void detach() noexcept
{
    running = false;
    {
        std::lock_guard lock(namesMutex);
        named.clear();
        waiting.clear();
    }
    std::lock_guard lock(resourceMutex);
    for (auto& shader : replacements) shader.Reset();
    materials.clear();
    flatParallax.Reset();
    gameShaders.clear();
    device.Reset();
    made.reset();
    sunWorld = {};
    {
        // The game's blend states belong to the device that made them; a new device may reuse an address.
        std::lock_guard blends(blendsMutex);
        shadowBlends.clear();
        testOnly.clear();
    }
#if PHANTOM_FX_DEV_TOOLS
    for (auto& shader : hot) shader.reset();
#endif
    hasPipelineFailed = false;
    hasNoHeights = false;
}

Health health()
{
    if (!latch.latest().isRunning) return {};
    if (hasPipelineFailed) return Health::unavailable("Building relief is unavailable (see PhantomFX.log).");
    if (hasNoHeights) return Health::unavailable("Building relief has no wall heights (see PhantomFX.log).");

    return {};
}

void pixelShaderCreated(const void* code, std::size_t size, IUnknown* shader) noexcept
{
    try
    {
        const auto hash = dxbcHashOf(code, size);
        if (!hash) return;

        const auto hex = toHex(*hash);
        for (std::size_t i = 0; i < VariantCount; ++i)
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

        const std::size_t variant = gameShaders.variantOf(bound).value_or(VariantCount);
        if (variant == VariantCount) return false;

        const auto [settings, isRunning] = latch.frame();
        if (!isRunning) return false;

        ComPtr<ID3D11ShaderResourceView> normalView;
        context->PSGetShaderResources(NormalSlot, 1, normalView.GetAddressOf());
        if (!normalView) return false;
        ComPtr<ID3D11Resource> normalMap;
        normalView->GetResource(normalMap.GetAddressOf());
        const auto object = reinterpret_cast<std::uintptr_t>(normalMap.Get());

        std::uint64_t path{};
        {
            std::lock_guard lock(namesMutex);
            const auto found = named.find(object);
            if (found == named.end())
            {
                // Named at the next present; the game draws it meanwhile.
                if (waiting.size() < MostWaiting) waiting.try_emplace(object, Met{normalMap, static_cast<Variant>(variant)});
                return false;
            }
            path = found->second.path;
        }
        if (!path) return false;

        ComPtr<ID3D11PixelShader> ours;
        ComPtr<ID3D11ShaderResourceView> heights;
        ComPtr<ID3D11Buffer> parallax;
        bool isFlat{}; // A ground decal without heights (flatParallax)
        {
            std::lock_guard lock(resourceMutex);
            if (!replacements[variant]) return false;
            const auto material = materials.find(path);
            if (material != materials.end() && material->second.parallax)
            {
                heights = material->second.heights;
                parallax = material->second.parallax;
            }
            else if (isDecal(variant) && flatParallax)
            {
                isFlat = true;
                parallax = flatParallax;
            }
            else return false;

            ours = replacements[variant];
        }

        // The march finds the surface from the pixel's depth through the scene's projection.
        ComPtr<ID3D11Buffer> scene;
        context->PSGetConstantBuffers(SceneSlot, 1, scene.GetAddressOf());
        if (!scene)
        {
            logOnce("Building relief: a wall is drawn without the scene's constants; the game draws it.");
            return false;
        }

        // In the main view's G-buffer the walls write their stones' occlusion beside it, for the light that cannot see the relief
        // (passes/relief_target.hpp). The ground decals blend: they write theirs whole where they show, the ground's elsewhere.
        std::array<ID3D11RenderTargetView*, 4> targets{};
        ID3D11DepthStencilView* depth{};
        context->OMGetRenderTargets(3, targets.data(), &depth);
        std::array<ComPtr<ID3D11RenderTargetView>, 3> heldTargets;
        for (std::size_t i = 0; i < heldTargets.size(); ++i) heldTargets[i].Attach(targets[i]);
        ComPtr<ID3D11DepthStencilView> heldDepth;
        heldDepth.Attach(depth);
        ComPtr<ID3D11RenderTargetView> relief;
        ComPtr<ID3D11BlendState> gameBlend, shadowBlend;
        float blendFactor[4]{};
        UINT sampleMask{};
        if (viewportFillsTarget(context) && isGBuffer(3, targets.data(), depth))
        {
            const auto [width, height] = sizeOf(targets[0]);
            if (!isDecal(variant) && relief_target::writesWhole(context)) relief = relief_target::forDraw(context, width, height, false);
            else if (isDecal(variant) && (!isFlat || relief_target::drawn(width, height)))
            {
                context->OMGetBlendState(gameBlend.GetAddressOf(), blendFactor, &sampleMask);
                shadowBlend = withShadow(context, gameBlend.Get());
                if (shadowBlend) relief = relief_target::forDraw(context, width, height, false);
            }
        }
        // A flat decal is drawn by us only to say, over the relief drawn before it, that it has no stones: elsewhere the game draws it.
        if (isFlat && !relief) return false;

        // A flat decal keeps the game's depth state: with no relief, it writes the depth the game's would.
        ComPtr<ID3D11DepthStencilState> gameDepth, testDepth;
        UINT stencilRef{};
        if (isDecal(variant) && !isFlat)
        {
            context->OMGetDepthStencilState(gameDepth.GetAddressOf(), &stencilRef);
            testDepth = withoutDepthWrite(context, gameDepth.Get());
        }

        const performance::Timed timed(context, performance::Pass::ModelParallax);

        if (testDepth) context->OMSetDepthStencilState(testDepth.Get(), stencilRef);
        if (relief)
        {
            targets[3] = relief.Get();
            context->OMSetRenderTargets(4, targets.data(), depth);
            if (shadowBlend) context->OMSetBlendState(shadowBlend.Get(), blendFactor, sampleMask);
        }

        ComPtr<ID3D11PixelShader> gameShaderBound;
        ComPtr<ID3D11Buffer> gameConstants;
        ComPtr<ID3D11ShaderResourceView> gameView;
        context->PSGetShader(gameShaderBound.GetAddressOf(), nullptr, nullptr);
        context->PSGetConstantBuffers(ParallaxSlot, 1, gameConstants.GetAddressOf());
        const UINT heightSlot = HeightSlots[variant];
        context->PSGetShaderResources(heightSlot, 1, gameView.GetAddressOf());

        context->PSSetShader(ours.Get(), nullptr, 0);
        context->PSSetConstantBuffers(ParallaxSlot, 1, parallax.GetAddressOf());
        context->PSSetShaderResources(heightSlot, 1, heights.GetAddressOf());
        if (call.indexed) context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
        else context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);

        context->PSSetShaderResources(heightSlot, 1, gameView.GetAddressOf());
        context->PSSetConstantBuffers(ParallaxSlot, 1, gameConstants.GetAddressOf());
        context->PSSetShader(gameShaderBound.Get(), nullptr, 0);
        if (relief) context->OMSetRenderTargets(3, targets.data(), depth);
        if (shadowBlend) context->OMSetBlendState(gameBlend.Get(), blendFactor, sampleMask);
        if (testDepth) context->OMSetDepthStencilState(gameDepth.Get(), stencilRef);

        return true;
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Building relief: the game draws the walls this frame: ") + error.what());
        return false;
    }
}
}
