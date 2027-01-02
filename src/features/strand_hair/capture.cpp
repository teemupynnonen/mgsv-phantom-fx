// Dev-build capture of Snake's hair cards into a strand groom; capture.hpp describes it.
#include "features/strand_hair/capture.hpp"

#include "d3d11_helpers.hpp"
#include "features/strand_hair/body.hpp"
#include "features/strand_hair/comb.hpp"
#include "features/strand_hair/debug_mesh.hpp"
#include "features/strand_hair/groom.hpp"
#include "features/strand_hair/guides.hpp"
#include "features/strand_hair/painted.hpp"
#include "features/strand_hair/render.hpp"
#include "features/strand_hair/simulation.hpp"
#include "game_loop.hpp"
#include "log.hpp"
#include "passes/ray_tracing/engine_scene.hpp"
#include "passes/ray_tracing/half_float.hpp"
#include "passes/ray_tracing/scene_description.hpp"
#include "weather.hpp"

#include <Windows.h>
#include <wrl/client.h>
#include <DirectXPackedVector.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <execution>
#include <filesystem>
#include <format>
#include <future>
#include <limits>
#include <memory>
#include <iterator>
#include <mutex>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace phantom_fx::strand_hair::capture
{
namespace
{
using Microsoft::WRL::ComPtr;
using scene_description::Model;
using scene_description::ModelPart;

constexpr std::uint64_t SnakeHairModels[]{0x84a0c8705a4a98caull, 0x84a2a3e57e9cec2bull};
constexpr std::uint64_t SnakeHeadTexture = 0x15690f74ae4ad3adull;
constexpr Vec3 SnakeStrapShown{-0.057f, 0.515f, -0.056f}; // Where the game's hair leaves one of them to be seen: behind, on his right
constexpr std::uint64_t SnakeEyepatchTexture = 0x156ac73f4b571296ull; // And its straps'
constexpr float SnakeStrapLow = 0.455f;                               // Behind the ear hair hangs over them
// The beard's strips on the hair cards' texture.
constexpr UvBox SnakeBeard{{0.0f, 0.25f}, {0.5f, 0.5f}};
// His scalp: above the brows, or behind the ears, in the bind pose.
constexpr float SnakeScalpHeight = 0.50f, SnakeScalpDepth = -0.02f;
constexpr Vec3 SnakeOverEar{0.0f, 0.463f, 0.018f}; // And above and behind this
// Below this his hair hangs free of the head. And his ears on the head's texture, which hair lies over.
constexpr float SnakeFreeHeight = 0.44f;
constexpr UvBox SnakeEars{{0.75f, 0.0f}, {1.0f, 0.25f}};
constexpr Vec3 SnakeScar{0.05f, 0.522f, 0.083f}; // On his brow: dark as hair, further left, lower and further forward than this
// The horn's black socket on it and the wound below, which are no hair.
constexpr UvBox SnakeHorn[]{{{0.39f, 0.15f}, {0.405f, 0.165f}}, {{0.382f, 0.162f}, {0.425f, 0.18f}}, {{0.374f, 0.175f}, {0.43f, 0.245f}}, {{0.36f, 0.205f}, {0.48f, 0.34f}}};
constexpr Vec3 SnakeOverHorn{-0.046f, 0.562f, 0.088f}; // Where a little hair lies across it
constexpr Vec3 SnakeBehindHorn{-0.055f, 0.553f, 0.068f}; // And where hair grows right up to it, this far about
constexpr float SnakeHornReach = 0.02f;
// Above and in front of this is his forehead.
constexpr Vec3 SnakeForehead{0.0f, 0.48f, 0.05f};
// His left temple, which a few thin locks hang over from the hairline: their upper ends lie between these.
// Where thin locks end that hang before his ears, and that lie over the ears' front edge.
constexpr Vec3 SnakeBeforeEarLow{0.05f, 0.44f, 0.014f}, SnakeBeforeEarHigh{0.1f, 0.478f, 0.042f}, SnakeOnEarLow{0.05f, 0.44f, -0.002f}, SnakeOnEarHigh{0.1f, 0.476f, 0.014f};
constexpr Vec3 SnakeTempleLow{0.045f, 0.515f, 0.052f}, SnakeTempleHigh{0.09f, 0.545f, 0.09f};
constexpr Vec3 SnakeTie{0.0f, 0.449f, -0.103f};
// He parts his hair on his left; on his right it passes behind the horn.
constexpr Parting SnakeParting{.front = {0.033f, 0.55f, 0.105f}, .back = {0.022f, 0.59f, -0.005f}, .low = 0.50f, .round = {-0.046f, 0.548f, 0.092f}, .roundReach = 0.034f};
constexpr std::uint32_t SweptPoints = 24; // Of a strand over the top: it is long
// His hairband, which the game models as a ring.
constexpr Band SnakeBand{.middle = {0.0f, 0.452f, -0.0987f}, .axis = {0.0f, -0.284f, -0.959f}, .wide = 0.0086f, .high = 0.0070f};
constexpr std::uint32_t BodyHeadBone = 4; // In the player's bodies, which have FewestBodyBones at least
constexpr Vec3 SnakeSkull{0.0f, 0.49f, -0.01f}; // Its middle
constexpr float SnakeCollar = 0.352f; // Hair hangs no lower beside his neck
// His loose hair: the ponytail, what hangs over the nape, and the wisps over the forehead.
enum LooseGroup : std::uint32_t
{
    Tail,
    Nape,
    Fringe,
    LooseGroups
};
constexpr Sway SnakeSways[LooseGroups]{{.share = 1.0f, .most = 0.10f, .inward = 0.015f, .together = 0.75f}, {.share = 0.35f, .most = 0.015f, .inward = 0.003f, .guides = 50}, {.share = 0.5f, .most = 0.010f, .inward = 0.002f, .along = {1.0f, 0.1f, 0.1f}, .guides = 30}};
// The beard painted on his face, without the nostrils above it.
constexpr UvBox SnakePaintedBeard{{0.25f, 0.585f}, {0.75f, 0.93f}}, SnakePaintedWhiskers[]{{{0.25f, 0.46f}, {0.40f, 0.585f}}, {{0.60f, 0.46f}, {0.75f, 0.585f}}};
// His moustache grows above this and in front of it, and hangs over the lip as far down as the mouth.
constexpr Vec3 SnakeMoustache{0.0f, 0.396f, 0.10f};
constexpr float SnakeMouth = 0.3915f;
constexpr std::uint32_t RetryFrames = 15;
constexpr std::uint32_t FewestBodyBones = 60; // Fewer is a head, an arm or a weapon

// Where his ears stand out: their upper half, which hair must go round.
Ears earsOf(std::span<const PaintedMesh> meshes)
{
    std::vector<Vec3> points;
    for (const PaintedMesh& mesh : meshes)
        for (std::size_t v = 0; v < std::min(mesh.positions.size(), mesh.uvs.size()); ++v)
        {
            const Vec2& uv = mesh.uvs[v];
            if (uv[0] >= SnakeEars.from[0] && uv[0] < SnakeEars.to[0] && uv[1] >= SnakeEars.from[1] && uv[1] < SnakeEars.to[1]) points.push_back(mesh.positions[v]);
        }
    if (points.empty()) return {};

    Ears ears{.top = std::ranges::max(points, {}, [](const Vec3& p) { return p[1]; })[1], .front = -1};
    for (const Vec3& p : points)
        if (p[1] >= ears.top - 0.025f) ears.front = std::max(ears.front, p[2]);
    // The texture's box takes in the skin behind them too.
    ears.back = ears.front - 0.04f;
    return ears;
}

struct Pending
{
    std::shared_ptr<const Model> model;
    std::uint32_t frames{};
};

std::optional<Pending> pending;
std::unordered_map<std::uint64_t, std::vector<BodyPiece>> bodies; // By their model
bool finished{};
std::unordered_set<std::uint64_t> loggedHairModels;
std::shared_ptr<const Model> tracedModel; // Snake's with strands in place of its cards, for the ray-traced scene

// What a step came to, beside the points.
struct Stepped
{
    bool isSound{}; // Else the simulation blew up
    std::array<float, 2> swing{}; // Radians the ponytail as a whole hangs off its rest: up, and to the side
};

struct Live
{
    std::unique_ptr<Simulation> simulation;
    std::unique_ptr<Guides> guides;
    Vec3 middle{}; // The head's, in the bind pose
    std::uint32_t headBone{};
    std::uint64_t character{};
    double steppedTo{}; // In the game's time
    // World places are taken from here, where floats are finer than at the map's coordinates.
    std::optional<Vec3> origin;
    Vec3 headAt{};
    FeltHead feltHead;
    float heading{}, unfelt{}; // Radians: where the head faces, and how far it turned without the hair feeling it
    std::vector<Vec3> swayed; // The guides' points, eased
    std::array<float, 2> swing{}; // Stepped's, of the last step
    std::vector<Vec3> rest;
    std::vector<Strand> hanging; // The loose strands, from where they come loose: what the body can touch
    // The body the colliders are made from, and the bone each hangs from.
    std::uint64_t body{};
    std::vector<bool> bodyGroups;
    std::vector<std::uint32_t> bodyBones;
    HeadLink headLink;
    // The strands past the simulated ones, a beard's: carried by the face's bones, each by its root's.
    struct Carried
    {
        std::uint32_t firstPoint{}, pointCount{};
        std::array<SkinWeight, 4> weights{};
    };
    std::vector<Carried> carried;
    std::array<std::vector<std::uint32_t>, LooseGroups> tips; // The loose strands' last points
    std::array<std::vector<Vec3>, LooseGroups> lastTips;
    std::vector<Vec3> points; // The last step's
    // The step that runs beside the frame. The simulation is its alone until it is done; last, so it is waited for first.
    std::future<Stepped> step;
};
std::unique_ptr<Live> live;

// Of the body's way through the world, what the hair feels: all of it, damped against the world, is a gale at a run. And of
// the head's own way about the body, its nods and the bob of a step.
constexpr float BodyShare = 0.2f, HeadShare = 0.7f;
// The same of its turning left and right, which whips what hangs away from the axis; a turn in one frame is felt over several.
constexpr float TurnShare = 0.8f, MostTurnRate = 6.0f; // Radians a second
// Seconds over which hair takes up its sway: a step at a run's start or stop would show as a jerk.
constexpr float SwaySeconds = 0.02f;
// A head that moved further in a frame was put there (a cutscene, a checkpoint), not carried.
constexpr float TeleportMetres = 1.0f;
// And one this far from the origin takes a new one.
constexpr float OriginMetres = 200.0f;

struct Report
{
    std::uint32_t steps{}, teleports{}, late{}, still{};
    std::size_t mostPushed{}; // Points the body moved, in a step
    double milliseconds{}, mostMilliseconds{}, simulating{};
    float mostSway{}, meanSway{}, mostMeanSway{}, wideSway{}, headPath{};
    std::array<float, LooseGroups> tipSway{}, tipJump{}; // The most, averaged over the group; the jump is from step to step
};
std::mutex reportMutex;
Report report;
std::optional<SimulationSettings> tuned;
std::array<float, 3> shaken{}; // Degrees, metres, hertz

// `placement` x `bone`, both rigid, in three rows of four.
Matrix worldOf(const scene_description::Transform& placement, const float* bone, const Vec3& origin)
{
    Matrix world{};
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 3; ++k) world[r * 4 + c] += placement[r * 4 + k] * bone[k * 4 + c];
        world[r * 4 + 3] += placement[r * 4 + 3] - origin[r];
    }
    world[15] = 1;
    return world;
}

// `place` turned by `angle` about the vertical through `about`.
void turnAbout(Matrix& place, const Vec3& about, float angle)
{
    const float cosine = std::cos(angle), sine = std::sin(angle);
    place[3] -= about[0];
    place[11] -= about[2];
    for (int c = 0; c < 4; ++c)
    {
        const float x = place[c], z = place[8 + c];
        place[c] = cosine * x + sine * z;
        place[8 + c] = cosine * z - sine * x;
    }
    place[3] += about[0];
    place[11] += about[2];
}

float distanceOf(const Vec3& a, const Vec3& b)
{
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

void logModelParts(const Model& model)
{
    log(std::format("Strand hair: model {:x} parts ({} bones):", model.hash, model.bones));
    for (const auto& part : model.parts)
        log(std::format("Strand hair:   mesh {} group {} role {} alpha {:#04x} shadow {:#04x} technique {:x} base {:x} spec {:x} normal {:x} verts {} tris {}",
            part.mesh, part.group, static_cast<int>(part.role), part.alphaBits, part.shadowBits, part.technique, part.baseTexture, part.specularTexture,
            part.normalTexture, part.vertices.size(), part.indices.size() / 3));
    for (const auto& mesh : model.dropped)
        log(std::format("Strand hair:   dropped mesh {} alpha {:#04x} shadow {:#04x} technique {:x}", mesh.mesh, mesh.alphaBits, mesh.shadowBits, mesh.technique));
}

void logHairModels(std::span<const std::shared_ptr<const Model>> newModels)
{
    for (const auto& model : newModels)
    {
        if (!model || loggedHairModels.contains(model->hash)) continue;
        std::string meshes;
        for (const auto& part : model->parts)
        {
            if (part.role != scene_description::MeshRole::Hair) continue;
            if (!meshes.empty()) meshes += ", ";
            meshes += std::format("{}", part.mesh);
        }
        if (meshes.empty()) continue;

        loggedHairModels.insert(model->hash);
        log(std::format("Strand hair: model {:x} has hair meshes {}.", model->hash, meshes));
    }
}

struct Decoded
{
    std::uint32_t width{}, height{};
    std::vector<std::uint8_t> rgba;
};

enum class Result
{
    Waiting,
    Done,
    Failed
};

DXGI_FORMAT srvFormatOf(DXGI_FORMAT format) noexcept
{
    switch (format)
    {
    case DXGI_FORMAT_BC1_TYPELESS: return DXGI_FORMAT_BC1_UNORM_SRGB;
    case DXGI_FORMAT_BC2_TYPELESS: return DXGI_FORMAT_BC2_UNORM_SRGB;
    case DXGI_FORMAT_BC3_TYPELESS: return DXGI_FORMAT_BC3_UNORM_SRGB;
    case DXGI_FORMAT_BC4_TYPELESS: return DXGI_FORMAT_BC4_UNORM;
    case DXGI_FORMAT_BC5_TYPELESS: return DXGI_FORMAT_BC5_UNORM;
    case DXGI_FORMAT_BC7_TYPELESS: return DXGI_FORMAT_BC7_UNORM_SRGB;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    default: return format;
    }
}

bool decodeTexture(ID3D11Texture2D* texture, ID3D11Device* device, ID3D11DeviceContext* context, Decoded& out)
{
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (!desc.Width || !desc.Height || desc.ArraySize != 1 || desc.SampleDesc.Count != 1) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
    viewDesc.Format = srvFormatOf(desc.Format);
    viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    viewDesc.Texture2D.MostDetailedMip = 0;
    viewDesc.Texture2D.MipLevels = 1;
    ComPtr<ID3D11ShaderResourceView> source;
    check(device->CreateShaderResourceView(texture, &viewDesc, source.GetAddressOf()), "Viewing the hair card texture");

    static constexpr char Decode[] = "Texture2D<float4> source : register(t0); RWTexture2D<float4> decoded : register(u0);\n"
                                     "[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { decoded[id.xy] = source.Load(int3(id.xy, 0)); }\n";
    const auto shader = computeShader(device, Decode, "strand-hair-decode");
    const auto decoded = makeComputeTexture(device, desc.Width, desc.Height, DXGI_FORMAT_R8G8B8A8_UNORM, "Decoding the hair card texture");
    {
        const SavedComputeState saved(context, {.views = 1, .accesses = 1});
        context->CSSetShader(shader.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 1, source.GetAddressOf());
        context->CSSetUnorderedAccessViews(0, 1, decoded.access.GetAddressOf(), nullptr);
        context->Dispatch(groups(desc.Width), groups(desc.Height), 1);
    }

    D3D11_TEXTURE2D_DESC stagingDesc{};
    decoded.texture->GetDesc(&stagingDesc);
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    check(device->CreateTexture2D(&stagingDesc, nullptr, staging.GetAddressOf()), "Creating the hair card texture readback");
    context->CopyResource(staging.Get(), decoded.texture.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Mapping the hair card texture readback");
    out.width = desc.Width;
    out.height = desc.Height;
    out.rgba.resize(static_cast<std::size_t>(out.width) * out.height * 4);
    for (std::uint32_t y = 0; y < out.height; ++y)
        std::memcpy(out.rgba.data() + static_cast<std::size_t>(y) * out.width * 4,
            static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch, static_cast<std::size_t>(out.width) * 4);
    context->Unmap(staging.Get(), 0);
    return true;
}

std::filesystem::path addonDirectory()
{
    HMODULE addon{};
    wchar_t path[MAX_PATH]{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&addonDirectory), &addon)
        || !GetModuleFileNameW(addon, path, MAX_PATH))
        return {};
    return std::filesystem::path(path).parent_path();
}

// The solid piece inside the ponytail, which its cards hid; the strands swing off it.
bool isTailCore(const ModelPart& part)
{
    const auto behind = std::ranges::count_if(part.vertices, [](const Vec3& p) { return p[2] < SnakeTie[2]; });
    return part.role == scene_description::MeshRole::Solid && part.baseTexture == SnakeHeadTexture && static_cast<std::size_t>(behind) * 2 > part.vertices.size();
}

// How many of the core's first indices are the hairband's, which stays.
std::uint32_t bandIndicesOf(const ModelPart& core)
{
    std::uint32_t count = 0;
    while (count + 2 < core.indices.size() && std::ranges::all_of(std::span(core.indices).subspan(count, 3), [&](auto index) { return distanceOf(core.vertices[index], SnakeBand.middle) < 0.016f; }))
        count += 3;
    return count;
}

// `model` with ribbons of `hair` in its hair cards' place, on the head's bone; the ponytail on one more, past the model's own,
// which placeSwing sets. The rest sways too little to show in a shadow.
std::shared_ptr<const Model> tracedModelOf(const Model& model, const Groom& hair, std::uint32_t headBone)
{
    const auto room = static_cast<std::size_t>(std::ranges::count(model.parts, scene_description::MeshRole::Hair, &ModelPart::role));
    std::uint32_t every = 3;
    auto ribbons = ribbonsOf(hair, every);
    while (ribbons.size() > room && room) ribbons = ribbonsOf(hair, ++every);
    auto traced = std::make_shared<Model>(model);
    traced->isReplacing = true;
    traced->bones = model.bones + 1;
    std::size_t next = 0;
    for (auto& part : traced->parts)
        if (isTailCore(part)) part.indices.resize(bandIndicesOf(part));
    std::erase_if(traced->parts, [](const ModelPart& part) { return isTailCore(part) && part.indices.empty(); });
    for (auto& part : traced->parts)
    {
        if (part.role != scene_description::MeshRole::Hair) continue;

        // More cards than ribbon meshes: one point, which nothing meets.
        const Ribbons mesh = next < ribbons.size() ? ribbons[next] : Ribbons{{hair.points.front()}, {{0, 0}}, {0, 0, 0}};
        ++next;
        part.vertices.assign(mesh.positions.begin(), mesh.positions.end());
        part.indices = mesh.indices;
        part.normals.clear();
        part.uvs.clear();
        for (const Vec2& uv : mesh.uvs)
            part.uvs.push_back(DirectX::PackedVector::XMConvertFloatToHalf(uv[0]) | static_cast<std::uint32_t>(DirectX::PackedVector::XMConvertFloatToHalf(uv[1])) << 16);
        part.bones.assign(mesh.positions.size(), headBone | std::uint64_t{model.bones} << 16);
        part.weights.clear();
        for (const Vec3& p : mesh.positions)
        {
            const auto hanging = static_cast<std::uint32_t>(std::lround((p[1] < SnakeTie[1] + 0.02f ? std::clamp((SnakeTie[2] - p[2]) / 0.02f, 0.0f, 1.0f) : 0.0f) * 255));
            part.weights.push_back((255 - hanging) | hanging << 8);
        }
    }
    if (next < ribbons.size()) throw std::runtime_error("the strands do not fit the hair cards' meshes");
    return traced;
}

Result capture(const Model& model, ID3D11Device* device, ID3D11DeviceContext* context)
{
    std::vector<const ModelPart*> parts;
    std::vector<const ModelPart*> paintedParts;
    std::vector<std::uint64_t> texturePaths;
    for (const auto& part : model.parts)
    {
        if (part.role == scene_description::MeshRole::Hair && !part.vertices.empty() && !part.uvs.empty() && !part.indices.empty())
        {
            parts.push_back(&part);
            if (part.baseTexture && std::ranges::find(texturePaths, part.baseTexture) == texturePaths.end()) texturePaths.push_back(part.baseTexture);
        }
        else if (part.role == scene_description::MeshRole::Solid && part.baseTexture == SnakeHeadTexture && !part.vertices.empty() && !part.uvs.empty()
            && !part.indices.empty())
            paintedParts.push_back(&part);
    }
    if (!paintedParts.empty() && std::ranges::find(texturePaths, SnakeHeadTexture) == texturePaths.end()) texturePaths.push_back(SnakeHeadTexture);
    if (parts.empty())
    {
        log(std::format("Strand hair: model {:x} has no usable hair meshes.", model.hash));
        return Result::Failed;
    }
    if (texturePaths.empty())
    {
        log(std::format("Strand hair: model {:x}'s hair meshes name no base texture.", model.hash));
        return Result::Failed;
    }

    const auto loaded = engine_scene::loadedTextures(texturePaths);
    if (loaded.size() < texturePaths.size()) return Result::Waiting;

    std::unordered_map<std::uint64_t, Decoded> textures;
    for (const auto& entry : loaded)
    {
        if (!entry.texture) return Result::Waiting;
        try
        {
            Decoded decoded;
            if (!decodeTexture(entry.texture.Get(), device, context, decoded))
            {
                log(std::format("Strand hair: texture {:x} is not a 2D texture that can be read back.", entry.path));
                return Result::Failed;
            }
            textures.emplace(entry.path, std::move(decoded));
        }
        catch (const std::exception& error)
        {
            log(std::format("Strand hair: decoding texture {:x} failed: {}", entry.path, error.what()));
            return Result::Failed;
        }
    }

    // The head under the cards, which their strands are rooted towards.
    std::vector<Vec3> headPoints;
    for (const ModelPart* part : paintedParts) headPoints.insert(headPoints.end(), part->vertices.begin(), part->vertices.end());

    Groom groom, beard, locks, sides, temples, earLocks, topLocks; // `locks`: what hangs over his forehead, traced apart; `topLocks`: what lies loose over the top; `sides`: beside his neck; `temples`: down his left temple and over the horn
    std::size_t fringeFirst = std::numeric_limits<std::size_t>::max();
    Vec3 middle{};
    // `grown` is where on the head hair grows.
    const auto readCards = [&](std::span<const Vec3> grown) {
        for (const std::uint64_t path : texturePaths)
        {
            if (path == SnakeHeadTexture) continue;
            struct Source
            {
                std::vector<Vec2> uvs;
                std::vector<std::uint32_t> indices;
            };
            std::vector<Source> sources;
            std::vector<CardMesh> cards;
            sources.reserve(parts.size());
            for (const ModelPart* part : parts)
            {
                if (part->baseTexture != path) continue;
                auto& source = sources.emplace_back();
                for (const std::uint32_t packed : part->uvs)
                    source.uvs.push_back({halfToFloat(static_cast<std::uint16_t>(packed & 0xFFFFu)), halfToFloat(static_cast<std::uint16_t>(packed >> 16))});
                source.indices.assign(part->indices.begin(), part->indices.end());
                cards.push_back({.mesh = static_cast<std::uint16_t>(part->mesh), .positions = part->vertices, .uvs = source.uvs, .indices = source.indices});
            }
            const Decoded& texture = textures.at(path);
            const AlphaImage image{.width = texture.width, .height = texture.height, .rgba = texture.rgba};
            append(groom, extract(cards, image, grown, {.leftOut = SnakeBeard, .hangsBelow = SnakeFreeHeight + 0.03f}));
            // Few of those lie over the forehead, and its locks are what the eye goes to: many more there, out to the faint tips.
            append(locks, extract(cards, image, grown, {.strands = 3500, .pointsPerStrand = 18, .leftOut = SnakeBeard, .alphaThreshold = 0.15f, .flowCell = 2, .spread = 0.0002f, .pull = 0.7f, .beyond = SnakeForehead, .seed = 0x3F84D5B5B5470917ull}));
            append(sides, extract(cards, image, grown, {.strands = 11000, .pointsPerStrand = 18, .leftOut = SnakeBeard, .alphaThreshold = 0.15f, .flowCell = 2, .hangsBelow = SnakeFreeHeight + 0.03f, .spread = 0.0002f, .pull = 0.7f, .seed = 0x6A09E667F3BCC909ull}));
            append(temples, extract(cards, image, grown, {.strands = 9000, .pointsPerStrand = 18, .leftOut = SnakeBeard, .alphaThreshold = 0.15f, .flowCell = 2, .hangsBelow = SnakeTempleHigh[1], .spread = 0.0002f, .pull = 0.7f, .beyond = {-1e9f, 0.485f, 0.035f}, .seed = 0xA54FF53A5F1D36F1ull}));
            const Groom aboutEars = extract(cards, image, grown, {.strands = 9000, .pointsPerStrand = 18, .leftOut = SnakeBeard, .alphaThreshold = 0.15f, .flowCell = 2, .hangsBelow = 0.56f, .spread = 0.0002f, .pull = 0.7f, .beyond = {-1e9f, 0.44f, -0.005f}, .seed = 0x1F83D9ABFB41BD6Bull});
            append(topLocks, extract(cards, image, grown, {.strands = 16000, .pointsPerStrand = 20, .leftOut = SnakeBeard, .alphaThreshold = 0.15f, .flowCell = 2, .spread = 0.0004f, .pull = 0.7f, .beyond = {-1e9f, 0.47f, -1e9f}, .seed = 0x510E527FADE682D1ull}));
            append(earLocks, takeEnding(aboutEars, SnakeBeforeEarLow, SnakeBeforeEarHigh, 90));
            append(earLocks, takeEnding(aboutEars, SnakeOnEarLow, SnakeOnEarHigh, 70));
            append(beard, extractBeard(cards, image, SnakeBeard, headPoints, {.strands = 1800, .pointsPerStrand = 7, .radius = 0.00014f, .shortest = 0.006f, .longest = 0.021f, .lift = 0.004f}));
            // Those few leave the upper lip bare: more there alone, bent, some of them over the lip.
            auto moustache = extractBeard(cards, image, SnakeBeard, headPoints, {.strands = 1900, .pointsPerStrand = 9, .radius = 0.00015f, .shortest = 0.007f, .longest = 0.022f, .tilt = 0.45f, .curl = 0.9f, .lift = 0.003f, .seed = 0xC0AC29B7C97C50DDull});
            std::erase_if(moustache.strands, [&](const Strand& strand) {
                const Vec3& root = moustache.points[strand.firstPoint];
                return root[1] < SnakeMoustache[1] || root[2] < SnakeMoustache[2] || std::abs(root[0]) > 0.045f;
            });
            log(std::format("Strand hair: {} more strands of moustache.", moustache.strands.size()));
            // Over each other rather than singly over skin, they look paler than the rest.
            for (Look& look : moustache.looks) look.color = {look.color[0] * 0.78f, look.color[1] * 0.78f, look.color[2] * 0.78f};
            append(beard, hangOver(moustache, {.share = 0.4f, .lowest = SnakeMouth}));
        }
    };

    Groom scalpSites;
    if (!paintedParts.empty())
    {
        struct PaintedSource
        {
            std::vector<Vec3> positions;
            std::vector<Vec2> uvs;
            std::vector<std::uint32_t> indices;
        };
        std::vector<PaintedSource> sources;
        sources.reserve(paintedParts.size());
        for (const ModelPart* part : paintedParts)
        {
            PaintedSource source;
            source.positions.assign(part->vertices.begin(), part->vertices.end());
            source.uvs.reserve(part->uvs.size());
            for (const std::uint32_t packed : part->uvs)
                source.uvs.push_back({halfToFloat(static_cast<std::uint16_t>(packed & 0xFFFFu)), halfToFloat(static_cast<std::uint16_t>(packed >> 16))});
            source.indices.assign(part->indices.begin(), part->indices.end());
            sources.push_back(std::move(source));
        }
        std::vector<PaintedMesh> paintedMeshes;
        paintedMeshes.reserve(sources.size());
        for (std::size_t i = 0; i < sources.size(); ++i)
            paintedMeshes.push_back({static_cast<std::uint16_t>(paintedParts[i]->mesh), sources[i].positions, sources[i].uvs, sources[i].indices});

        const auto head = textures.find(SnakeHeadTexture);
        if (head == textures.end()) return Result::Waiting;
        const Decoded& headTexture = head->second;
        const AlphaImage headImage{.width = headTexture.width, .height = headTexture.height, .rgba = std::span<const std::uint8_t>{headTexture.rgba}};
        auto painted = extractPainted(paintedMeshes, headImage, {.hairLuma = 0.42f, .roots = 16000});
        // The face's painted hair has the beard's cards over it: only the scalp's is missing.
        std::erase_if(painted.strands, [&](const Strand& strand) {
            const Vec3& root = painted.points[strand.firstPoint];
            const bool isHorn = std::ranges::any_of(SnakeHorn, [&](const UvBox& box) {
                return strand.rootUv[0] >= box.from[0] && strand.rootUv[0] < box.to[0] && strand.rootUv[1] >= box.from[1] && strand.rootUv[1] < box.to[1];
            });
            // Ragged: a straight edge would show as the edge of a wig.
            const float ragged = 0.012f * static_cast<float>((strand.firstPoint * 2654435761u) >> 16 & 0xFF) / 255;
            const bool isOverEar = root[1] > SnakeOverEar[1] + ragged && root[2] < SnakeOverEar[2] - ragged; // Bare there between what goes over the ear and what hangs behind it
            const bool isScar = root[0] > SnakeScar[0] && root[1] < SnakeScar[1] && root[2] > SnakeScar[2];
            return isHorn || isScar || (root[1] < SnakeScalpHeight - ragged && root[2] > SnakeScalpDepth && !isOverEar);
        });
        std::vector<Vec3> grown;
        for (const Strand& strand : painted.strands) grown.push_back(painted.points[strand.firstPoint]);
        // The ponytail's core wears the head's texture, but is no scalp: taken for some, the nape bulges out towards it.
        std::erase_if(painted.strands, [&](const Strand& strand) { return std::ranges::any_of(paintedParts, [&](const ModelPart* part) { return part->mesh == strand.mesh && isTailCore(*part); }); });
        scalpSites = painted;
        readCards(grown);
        // The locks over his forehead keep the cards' own paths: nothing fills, combs or copies them.
        takeFringe(groom, painted, headPoints, SnakeForehead);
        auto fringe = takeFringe(locks, painted, headPoints, SnakeForehead);
        for (Strand& strand : fringe.strands)
        {
            strand.drawnHairs = 2;
            strand.isClose = true;
        }
        const auto fringeCount = fringe.strands.size();
        takeTemple(groom, SnakeTempleLow, SnakeTempleHigh);
        auto temple = takeTemple(temples, SnakeTempleLow, SnakeTempleHigh);
        auto overHorn = takeAcross(temples, painted, SnakeSkull, {.over = SnakeOverHorn});
        const auto overHornCount = overHorn.strands.size();
        append(temple, std::move(overHorn));
        for (Strand& strand : temple.strands)
        {
            strand.drawnHairs = 2;
            strand.isClose = true;
        }
        append(groom, combInto(painted, groom, headPoints));
        for (const Vec3& p : headPoints)
            for (int axis = 0; axis < 3; ++axis) middle[axis] += p[axis] / static_cast<float>(headPoints.size());
        groom = regrow(groom, middle);
        plant(groom, painted, SnakeTie[2]);
        plant(fringe, painted, SnakeTie[2]);
        plant(temple, painted, SnakeTie[2]);
        liftOff(groom, paintedMeshes, SnakeEars, SnakeFreeHeight);
        const Ears ears = earsOf(paintedMeshes);
        log(std::format("Strand hair: his ears reach up to {:.4f}, from {:.4f} back to {:.4f}.", ears.top, ears.front, ears.back));
        const CombSettings comb{.middle = SnakeSkull, .tie = SnakeTie, .free = SnakeFreeHeight, .hangLowest = SnakeCollar, .sideHeight = 0.0045f, .flatFrom = 0.108f, .flatWithin = 0.03f, .sideReach = 0.08f, .ears = ears, .parting = SnakeParting};
        trim(groom, {.tie = SnakeTie, .length = 0.93f, .taper = 0.95f, .ragged = 0.5f});
        // The cards of the top are patches that each start somewhere else. Instead each of its hairs grows from a place of its own.
        const Groom like = groom;
        const auto isOnTop = [&](const Vec3& root) { return root[1] > SnakeParting.low; };
        std::uint64_t seed = 0x1F83D9ABFB41BD6Bull;
        const auto grow = [&](Groom places) {
            std::erase_if(places.strands, [&](const Strand& strand) { return !isOnTop(places.points[strand.firstPoint]); });
            return growAt(places, like, SweptPoints, ++seed);
        };
        std::erase_if(groom.strands, [&](const Strand& strand) { return isOnTop(groom.points[strand.firstPoint]); });
        for (int hair = 0; hair < 2; ++hair) append(groom, grow(painted));
        combBack(groom, painted, comb);
        leaveOutAstray(groom, comb);
        const auto fill = [&](Groom bare) {
            auto filled = grow(bare);
            std::erase_if(bare.strands, [&](const Strand& strand) { return isOnTop(bare.points[strand.firstPoint]); });
            append(filled, combInto(bare, groom, headPoints, 0.08f, 0.025f));
            liftOff(filled, paintedMeshes, SnakeEars, SnakeFreeHeight);
            combBack(filled, painted, comb);
            leaveOutAstray(filled, comb);
            append(groom, std::move(filled));
        };
        // Where the scalp still shows, more, until it does not; then the small gaps left between locks.
        constexpr int WidePasses = 4, ClosePasses = 4;
        for (int pass = 0; pass < WidePasses + ClosePasses; ++pass)
        {
            const auto bare = pass < WidePasses ? bareOf(painted, groom) : bareOf(painted, groom, 9, 0.004f);
            log(std::format("Strand hair: the scalp shows at {} of {} places.", bare.strands.size(), painted.strands.size()));
            if (bare.strands.empty()) break;
            fill(bare);
        }
        // Right up to the horn: the hair further back would pass for its cover.
        Groom besideHorn = painted;
        std::erase_if(besideHorn.strands, [&](const Strand& strand) { return distanceOf(painted.points[strand.firstPoint], SnakeBehindHorn) > SnakeHornReach; });
        for (int pass = 0; pass < 3; ++pass) fill(besideHorn);

        // The combed hair alone is too tidy: over it lie the game's own locks, which end where they like and stand off in points.
        takeFringe(topLocks, painted, headPoints, SnakeForehead);
        takeTemple(topLocks, SnakeTempleLow, SnakeTempleHigh);
        Groom overlay = takeOverlay(topLocks, painted, SnakeSkull, {.tie = SnakeTie, .low = SnakeParting.low});
        scruff(groom, painted, comb, {.low = SnakeParting.low});
        leaveOutCrossing(groom, SnakeTie, SnakeFreeHeight - 0.01f);
        addSideLocks(groom, painted, comb);
        tieUp(groom, SnakeTie, SnakeBand);
        softenHairline(groom, painted, SnakeSkull, SnakeBehindHorn, SnakeHornReach);
        addNapeLocks(groom, painted, comb);
        rootDown(groom, painted, SnakeSkull, SnakeFreeHeight);

        const auto strays = takeFringe(groom, painted, headPoints, SnakeForehead);
        log(std::format("Strand hair: {} strands over the forehead, {} strays left out.", fringeCount, strays.strands.size()));
        auto hanging = hangingBeside(sides, SnakeTie, SnakeFreeHeight);
        log(std::format("Strand hair: {} strands beside his neck keep their own way.", hanging.strands.size()));
        append(groom, std::move(hanging));
        log(std::format("Strand hair: {} strands hang over his temple, {} lie over the horn.", temple.strands.size() - overHornCount, overHornCount));
        append(groom, std::move(temple));
        for (Strand& strand : overlay.strands)
        {
            strand.drawnHairs = 2;
            strand.isClose = true;
        }
        log(std::format("Strand hair: {} strands lie loose over the top.", overlay.strands.size()));
        append(groom, std::move(overlay));
        leaveOutAstray(groom, comb); // The side locks too
        for (Strand& strand : earLocks.strands)
        {
            strand.drawnHairs = 2;
            strand.isClose = true;
        }
        log(std::format("Strand hair: {} strands hang before and over his ears.", earLocks.strands.size()));
        append(groom, std::move(earLocks));
        fringeFirst = groom.strands.size();
        append(groom, std::move(fringe));

        // The skin shows most of the beard: small hairs grow out of what it shows.
        std::vector<CardMesh> skin;
        for (std::size_t i = 0; i < sources.size(); ++i)
            skin.push_back({.mesh = static_cast<std::uint16_t>(paintedParts[i]->mesh), .positions = sources[i].positions, .uvs = sources[i].uvs, .indices = sources[i].indices});
        BeardSettings stubble{.strands = 5000, .pointsPerStrand = 7, .radius = 0.00011f, .skinLuma = 0.42f, .shortest = 0.004f, .longest = 0.017f, .tilt = 0.35f, .lift = 0.003f};
        Groom grownOut = extractBeard(skin, headImage, SnakePaintedBeard, headPoints, stubble);
        stubble.strands = 600;
        for (const UvBox& whiskers : SnakePaintedWhiskers) append(grownOut, extractBeard(skin, headImage, whiskers, headPoints, stubble));
        colourLike(grownOut, beard);
        append(beard, std::move(grownOut));
    }
    else readCards(headPoints);

    if (groom.strands.empty())
    {
        log(std::format("Strand hair: model {:x} produced no strands.", model.hash));
        return Result::Failed;
    }

    addWisps(groom, SnakeTie);
    const auto loosen = [&] {
        std::vector<Loose> loose(groom.strands.size());
        for (std::size_t s = 0; s < groom.strands.size(); ++s)
        {
            const Strand& strand = groom.strands[s];
            const Vec3* points = groom.points.data() + strand.firstPoint;
            // Where along it a strand passes `from`, going down along that axis.
            const auto passes = [&](int axis, float from) {
                if (points[0][axis] < from) return 0.0f;
                for (std::uint32_t i = 1; i < strand.pointCount; ++i)
                    if (points[i][axis] < from) return static_cast<float>(i - 1) + (points[i - 1][axis] - from) / (points[i - 1][axis] - points[i][axis]);
                return Loose::Never;
            };
            if (s >= fringeFirst) loose[s] = {.group = Fringe, .from = 0};
            else if (isInPonytail(groom, strand, SnakeTie))
            {
                // From where it passes the tie: the back of the head reaches as far back.
                const auto nearest = std::ranges::min_element(points, points + strand.pointCount, {}, [](const Vec3& p) { return distanceOf(p, SnakeBand.middle); }) - points;
                const auto tied = std::min<std::ptrdiff_t>(nearest, strand.pointCount - 2);
                loose[s] = {.group = Tail, .from = static_cast<float>(tied), .skipped = tied > 0 ? 0 : distanceOf(points[0], SnakeTie)};
            }
            // What runs from the nape up to the tie is held at both ends.
            else if (const float freed = passes(1, SnakeFreeHeight + 0.01f); freed != Loose::Never && points[strand.pointCount - 1][1] < SnakeFreeHeight) loose[s] = {.group = Nape, .from = freed};
        }
        return loose;
    };
    auto loose = loosen();
    gather(groom, loose, 0.008f, 0.65f);
    roundOff(groom, {.middle = SnakeSkull, .band = SnakeBand});
    Strap strap{.low = SnakeStrapLow, .shown = SnakeStrapShown, .shownWithin = 0.036f, .high = 0.0035f};
    for (const ModelPart& part : model.parts)
        if (part.baseTexture == SnakeEyepatchTexture) std::ranges::move(strapLinesOf(part.vertices, part.indices), std::back_inserter(strap.lines));
    // It hangs on the head as the beard does, and sways no more than that.
    Groom threads = layStrap(groom, scalpSites, SnakeSkull, strap);
    log(std::format("Strand hair: {} straps of the eyepatch, {} threads.", strap.lines.size(), threads.strands.size()));
    append(threads, std::move(beard));
    beard = std::move(threads);
    loose = loosen(); // Some strands have more points now
    const Groom simulated = groom;
    log(std::format("Strand hair: {} strands of hair, {} of beard.", simulated.strands.size(), beard.strands.size()));
    append(groom, std::move(beard));

    const auto folder = addonDirectory() / "PhantomFX" / "strand-hair";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error)
    {
        log(std::format("Strand hair: could not create {}: {}", folder.string(), error.message()));
        return Result::Failed;
    }
    const auto file = folder / "snake-hair.obj";
    if (!writeObj(groom, file))
    {
        log(std::format("Strand hair: could not write {}.", file.string()));
        return Result::Failed;
    }
    log(std::format("Strand hair: wrote {} strands ({} points) from model {:x} to {}.", groom.strands.size(), groom.points.size(), model.hash,
        file.string()));

    std::vector<Vec3> scalpPositions;
    std::vector<std::array<SkinWeight, 4>> scalpWeights;
    const auto appendPart = [&](const ModelPart* part) {
        scalpPositions.insert(scalpPositions.end(), part->vertices.begin(), part->vertices.end());
        for (std::size_t v = 0; v < part->vertices.size(); ++v)
        {
            std::array<SkinWeight, 4> weights{};
            float total = 0;
            if (v < part->bones.size() && v < part->weights.size())
            {
                for (std::uint32_t k = 0; k < 4; ++k)
                {
                    const std::uint32_t joint = static_cast<std::uint32_t>((part->bones[v] >> (16 * k)) & 0xFFFFu);
                    const float weight = static_cast<float>((part->weights[v] >> (8 * k)) & 0xFFu) / 255.0f;
                    weights[k] = {joint, weight};
                    total += weight;
                }
            }
            if (total <= 0)
            {
                weights[0] = {0, 1.0f};
            }
            else
            {
                for (auto& weight : weights) weight.weight /= total;
            }
            scalpWeights.push_back(weights);
        }
    };
    for (const ModelPart* part : parts) appendPart(part);
    for (const ModelPart* part : paintedParts) appendPart(part);

    // The bone most of the scalp hangs from is the head's.
    std::vector<float> shares(std::max(1u, model.bones));
    for (const auto& vertex : scalpWeights)
        for (const auto& weight : vertex)
            if (weight.joint < shares.size()) shares[weight.joint] += weight.weight;
    const auto headBone = static_cast<std::uint32_t>(std::ranges::max_element(shares) - shares.begin());

    std::vector<render::Card> cards;
    for (const ModelPart* part : parts)
    {
        const auto slot = std::ranges::find(part->boneGroup, headBone);
        cards.push_back({part->firstIndex, part->indexCount, slot == part->boneGroup.end() ? -1 : static_cast<int>(slot - part->boneGroup.begin())});
    }

    for (const ModelPart* part : paintedParts)
        if (isTailCore(*part))
        {
            cards.push_back({part->firstIndex, part->indexCount, -1, true, bandIndicesOf(*part)});
            log(std::format("Strand hair: mesh {} is the ponytail's core, left out but for the {} triangles of the hairband.", part->mesh, cards.back().keptIndices / 3));
        }

    SimulationSettings simulationSettings;
    simulationSettings.simulationStrandsFraction = 1.0f;
    auto next = std::make_unique<Live>();
    for (std::size_t s = 0; s < simulated.strands.size(); ++s)
    {
        if (loose[s].from == Loose::Never) continue;
        Strand strand = simulated.strands[s];
        next->tips[loose[s].group].push_back(strand.firstPoint + strand.pointCount - 1);
        const auto held = std::min(static_cast<std::uint32_t>(loose[s].from), strand.pointCount - 1);
        strand.firstPoint += held;
        strand.pointCount -= held;
        next->hanging.push_back(strand);
    }
    log(std::format("Strand hair: loose are {} strands of the ponytail, {} over the nape, {} over the forehead.", next->tips[Tail].size(), next->tips[Nape].size(), next->tips[Fringe].size()));
    next->guides = std::make_unique<Guides>(simulated, std::move(loose), std::vector<Sway>(std::begin(SnakeSways), std::end(SnakeSways)), middle);
    // The hair hangs from the head alone: the cards' own bones swing as the game animates them, and would swing it twice. Each
    // guide has a triangle of its own at its root, which sets which way it stands: the game's meshes have slivers that set none.
    ScalpMesh scalp{.joints = std::max(1u, model.bones)};
    std::vector<Vec3> rootCorners;
    std::vector<std::uint32_t> rootIndices;
    for (const Strand& strand : next->guides->groom().strands)
    {
        const Vec3& root = next->guides->groom().points[strand.firstPoint];
        for (const Vec2& corner : {Vec2{0.0f, 0.001f}, Vec2{-0.00087f, -0.0005f}, Vec2{0.00087f, -0.0005f}})
        {
            rootIndices.push_back(static_cast<std::uint32_t>(rootCorners.size()));
            rootCorners.push_back({root[0] + corner[0], root[1], root[2] + corner[1]});
        }
    }
    const std::vector<std::array<SkinWeight, 4>> headWeights(rootCorners.size(), {SkinWeight{headBone, 1.0f}});
    scalp.positions = rootCorners;
    scalp.indices = rootIndices;
    scalp.weights = headWeights;
    next->simulation = std::make_unique<Simulation>(next->guides->groom(), scalp, simulationSettings);
    next->middle = middle;
    next->headBone = headBone;
    next->rest = next->points = groom.points;
    for (std::size_t i = simulated.strands.size(); i < groom.strands.size(); ++i)
    {
        const Strand& strand = groom.strands[i];
        const Vec3& root = groom.points[strand.firstPoint];
        const auto nearest = std::ranges::min_element(scalpPositions, {}, [&](const Vec3& p) { return distanceOf(p, root); });
        next->carried.push_back({strand.firstPoint, strand.pointCount, scalpWeights[static_cast<std::size_t>(nearest - scalpPositions.begin())]});
    }
    next->steppedTo = game_loop::seconds();
    render::setHair(device, groom, shadingOf(simulated, middle, SnakeTie), std::move(cards));
    live = std::move(next);
    tracedModel = tracedModelOf(model, simulated, headBone);
    log(std::format("Strand hair: {} strands in place of {} card meshes, on bone {}.", groom.strands.size(), parts.size(), headBone));
    return Result::Done;
}
}

namespace
{
// The beard's points in the head's space, by the bones' places in the world.
void carry(Live& hair, const Matrix& head, std::span<Matrix> joints)
{
    // The head's axes are square to each other but may be scaled.
    const float scale = 1 / (head[0] * head[0] + head[4] * head[4] + head[8] * head[8]);
    for (Matrix& joint : joints)
    {
        Matrix inHead{};
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 4; ++c)
                for (int k = 0; k < 3; ++k) inHead[r * 4 + c] += scale * head[k * 4 + r] * (joint[k * 4 + c] - (c == 3 ? head[k * 4 + 3] : 0));
        joint = inHead;
    }
    std::for_each(std::execution::par, hair.carried.begin(), hair.carried.end(), [&](const Live::Carried& strand) {
        Matrix place{};
        for (const auto& weight : strand.weights)
            if (weight.weight > 0 && weight.joint < joints.size())
                for (int i = 0; i < 12; ++i) place[i] += weight.weight * joints[weight.joint][i];
        for (std::uint32_t i = strand.firstPoint; i < strand.firstPoint + strand.pointCount; ++i)
        {
            const Vec3& p = hair.rest[i];
            for (int r = 0; r < 3; ++r) hair.points[i][r] = place[r * 4] * p[0] + place[r * 4 + 1] * p[1] + place[r * 4 + 2] * p[2] + place[r * 4 + 3];
        }
    });
}

// The ponytail's bone for the traced model: the head's, turned about the tie as the ponytail hangs. Every character of the
// model gets one, as the scene poses none with fewer bones than its model has.
void placeSwing(std::span<scene_description::CharacterInstance> characters)
{
    for (auto& character : characters)
    {
        if (!tracedModel || character.hash != tracedModel->hash || character.palette.size() != (tracedModel->bones - std::size_t{1}) * 12) continue;

        const std::uint32_t headBone = live ? live->headBone : 0;
        Matrix turned{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        if (live && character.id == live->character)
        {
            // Up about the sideways axis, then aside about the vertical; the ponytail points backwards.
            const float cu = std::cos(live->swing[0]), su = std::sin(live->swing[0]), ca = std::cos(live->swing[1]), sa = std::sin(live->swing[1]);
            turned = {ca, -sa * su, -sa * cu, 0, 0, cu, -su, 0, sa, ca * su, ca * cu, 0, 0, 0, 0, 1};
            for (int r = 0; r < 3; ++r)
                turned[r * 4 + 3] = SnakeTie[r] - turned[r * 4] * SnakeTie[0] - turned[r * 4 + 1] * SnakeTie[1] - turned[r * 4 + 2] * SnakeTie[2];
        }
        std::array<float, 12> bone{};
        const float* head = character.palette.data() + std::size_t{headBone} * 12;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 4; ++c)
                for (int k = 0; k < 4; ++k) bone[r * 4 + c] += head[r * 4 + k] * turned[k * 4 + c];
        character.palette.insert(character.palette.end(), bone.begin(), bone.end());
    }
}

// Looks over the points a step came to, on its thread; `lastTips` are the last step's.
Stepped reviewed(const Live& hair, std::array<std::vector<Vec3>, LooseGroups>& lastTips)
{
    // The guides', which all the others follow.
    const auto& guides = hair.guides->groom().points;
    for (std::size_t i = 0; i < guides.size(); ++i)
        if (!(distanceOf(hair.swayed[i], guides[i]) <= 1.0f)) return {}; // Nor a NaN

    const auto& points = hair.points;
    // The head hair only: the beard goes with the jaw. One point in some tells the report as much as all of them.
    constexpr std::size_t Sampled = 31;
    std::vector<float> sways;
    for (std::size_t i = 0; i < (hair.carried.empty() ? points.size() : hair.carried.front().firstPoint); i += Sampled) sways.push_back(distanceOf(points[i], hair.rest[i]));
    const float sum = std::accumulate(sways.begin(), sways.end(), 0.0f), most = std::ranges::max(sways);

    const auto wide = sways.begin() + static_cast<std::ptrdiff_t>(sways.size() * 95 / 100);
    std::ranges::nth_element(sways, wide);
    std::lock_guard lock(reportMutex);
    ++report.steps;
    report.meanSway = sum / static_cast<float>(sways.size());
    report.mostMeanSway = std::max(report.mostMeanSway, report.meanSway);
    report.wideSway = *wide;
    report.mostSway = std::max(report.mostSway, most);
    for (std::size_t group = 0; group < LooseGroups; ++group)
    {
        float sway = 0, jump = 0;
        auto& last = lastTips[group];
        const bool hasLast = !last.empty();
        last.resize(hair.tips[group].size());
        for (std::size_t n = 0; n < last.size(); ++n)
        {
            const std::uint32_t i = hair.tips[group][n];
            sway += distanceOf(points[i], hair.rest[i]);
            if (hasLast) jump += distanceOf(points[i], last[n]);
            last[n] = points[i];
        }
        const float count = static_cast<float>(std::max<std::size_t>(1, hair.tips[group].size()));
        report.tipSway[group] = std::max(report.tipSway[group], sway / count);
        report.tipJump[group] = std::max(report.tipJump[group], jump / count);
    }
    Stepped stepped{.isSound = true};
    if (!hair.tips[Tail].empty())
    {
        Vec3 now{}, then{};
        for (const std::uint32_t i : hair.tips[Tail])
            for (int axis = 0; axis < 3; ++axis)
            {
                now[axis] += (points[i][axis] - SnakeTie[axis]) / static_cast<float>(hair.tips[Tail].size());
                then[axis] += (hair.rest[i][axis] - SnakeTie[axis]) / static_cast<float>(hair.tips[Tail].size());
            }
        const auto up = [](const Vec3& p) { return std::atan2(p[1], std::hypot(p[0], p[2])); };
        const auto aside = [](const Vec3& p) { return std::atan2(p[0], -p[2]); };
        stepped.swing[0] = up(now) - up(then);
        stepped.swing[1] = aside(now) - aside(then);
    }
    return stepped;
}

// The body that wears the head: at the same place. Its colliders are made anew when it changes clothes.
const scene_description::CharacterInstance* bodyOf(const scene_description::CharacterInstance& head, std::span<const scene_description::CharacterInstance> characters)
{
    const auto body = std::ranges::find_if(characters, [&](const auto& character) {
        const auto pieces = bodies.find(character.hash);
        return pieces != bodies.end() && !pieces->second.empty()
            && std::ranges::equal(character.transform, head.transform, [](float a, float b) { return std::abs(a - b) < 0.001f; });
    });
    if (body == characters.end())
    {
        if (live->body) live->simulation->clearColliders();
        live->body = 0;
        live->bodyBones.clear();
        return nullptr;
    }
    if (live->body == body->hash && live->bodyGroups == body->shownGroups) return &*body;

    if (live->body != body->hash) live->headLink.reset();
    live->body = body->hash;
    live->bodyGroups = body->shownGroups;
    live->simulation->clearColliders();
    live->bodyBones.clear();
    for (const BodyShape& shape : bodyShapesOf(bodies[body->hash], body->shownGroups))
        if (std::size_t{shape.bone + 1} * 12 <= body->palette.size() && live->simulation->addCollider({.points = shape.points})) live->bodyBones.push_back(shape.bone);
    log(std::format("Strand hair: the hair touches {} parts of the body {:x}.", live->bodyBones.size(), body->hash));
    return &*body;
}

// The points the last step came to, handed to the renderer.
void finishStep(ID3D11DeviceContext* immediate)
{
    const Stepped stepped = live->step.get();
    // A simulation that blew up starts again from the groom.
    if (!stepped.isSound)
    {
        live->simulation->teleport();
        live->swayed.clear();
        return;
    }
    live->swing = stepped.swing;
    render::setPoints(immediate, live->points);
}
}

std::span<const std::uint64_t> hairModels() noexcept
{
    return SnakeHairModels;
}

void observe(std::vector<std::shared_ptr<const scene_description::Model>>& newModels, ID3D11Device* device, ID3D11DeviceContext* context) noexcept
{
    logHairModels(newModels);
    for (const auto& model : newModels)
        if (model && model->bones >= FewestBodyBones && !bodies.contains(model->hash) && std::ranges::find(SnakeHairModels, model->hash) == std::ranges::end(SnakeHairModels))
            bodies.emplace(model->hash, bodyPiecesOf(*model));
    // Read again after the scene let it go: with its cards.
    for (auto& model : newModels)
        if (tracedModel && model && model->hash == tracedModel->hash) model = tracedModel;
    if (finished || !device || !context) return;
    if (!pending)
    {
        for (const auto& model : newModels)
            if (model && std::ranges::find(SnakeHairModels, model->hash) != std::ranges::end(SnakeHairModels))
            {
                pending = Pending{model};
                log(std::format("Strand hair: found Snake's hair model {:x}, waiting for its card textures.", model->hash));
                logModelParts(*model);
                break;
            }
    }
    if (!pending) return;
    if (pending->frames++ % RetryFrames != 0) return;

    try
    {
        const auto result = capture(*pending->model, device, context);
        if (result != Result::Waiting)
        {
            if (tracedModel) newModels.push_back(tracedModel);
            finished = true;
            pending.reset();
        }
    }
    catch (const std::exception& error)
    {
        log(std::format("Strand hair: capture failed: {}", error.what()));
        finished = true;
        pending.reset();
    }
}

namespace
{
// In the game's time, as the rain falls.
void soak(ID3D11DeviceContext* immediate) noexcept
{
    static double last = game_loop::seconds();
    static float wetness{};
    const double now = game_loop::seconds();
    const auto sky = weather::state();
    wetness = wetnessAfter(wetness, static_cast<float>(std::max(now - std::exchange(last, now), 0.0)), sky.available && sky.requested == weather::Type::Rainy);
    render::setWetness(immediate, wetness);
}
}

void tick(ID3D11DeviceContext* immediate, const game_constants::SceneConstants& camera,
    std::span<scene_description::CharacterInstance> characters) noexcept
{
    placeSwing(characters);
    soak(immediate);
    if (!live || !live->simulation) return;

    try
    {
        const scene_description::CharacterInstance* chosen = nullptr;
        float nearest = std::numeric_limits<float>::max();
        for (const auto& character : characters)
        {
            if (std::ranges::find(SnakeHairModels, character.hash) == std::ranges::end(SnakeHairModels)
                || character.palette.size() < (live->headBone + std::size_t{1}) * 12)
                continue;
            const auto& t = character.transform;
            const float distance = distanceOf({t[3], t[7], t[11]}, {camera.eye[0], camera.eye[1], camera.eye[2]});
            if (distance < nearest)
            {
                nearest = distance;
                chosen = &character;
            }
        }
        if (!chosen) return;

        if (live->step.valid())
        {
            if (live->step.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            {
                render::keepPoints(immediate);
                std::lock_guard lock(reportMutex);
                ++report.late;
                return;
            }
            finishStep(immediate);
        }
        else render::keepPoints(immediate);

        // Photo mode's camera moves while the game's time stands still.
        {
            const float metres = distanceOf({chosen->transform[3], chosen->transform[7] + 1.6f, chosen->transform[11]}, {camera.eye[0], camera.eye[1], camera.eye[2]});
            render::setPixelWidth(metres * 2 * std::abs(camera.projectionParam[1]) / std::max(camera.height, 1.0f));
        }

        // The hair moves in the game's time: it stands still through a pause, and slows down with the rest.
        const double now = game_loop::seconds();
        const float deltaTime = takeTime(live->steppedTo, now);
        if (deltaTime <= 0)
        {
            std::lock_guard lock(reportMutex);
            ++report.still;
            return;
        }

        const float* headBone = chosen->palette.data() + std::size_t{live->headBone} * 12;
        if (!live->origin) live->origin = Vec3{chosen->transform[3], chosen->transform[7], chosen->transform[11]};
        Matrix head = worldOf(chosen->transform, headBone, *live->origin);
        // Where the hair is, not the bone's own zero, which lies at the feet.
        const auto hairAt = [&] {
            const Vec3& p = live->middle;
            return Vec3{head[0] * p[0] + head[1] * p[1] + head[2] * p[2] + head[3], head[4] * p[0] + head[5] * p[1] + head[6] * p[2] + head[7],
                head[8] * p[0] + head[9] * p[1] + head[10] * p[2] + head[11]};
        };
        Vec3 at = hairAt();
        const float moved = distanceOf(at, live->headAt);
        const bool isTeleported = live->character != chosen->id || moved > TeleportMetres || distanceOf(at, {}) > OriginMetres;
        if (isTeleported)
        {
            live->origin = Vec3{chosen->transform[3], chosen->transform[7], chosen->transform[11]};
            head = worldOf(chosen->transform, headBone, *live->origin);
            at = hairAt();
            live->character = chosen->id;
            live->simulation->teleport();
        }
        live->headAt = at;

        std::vector<Matrix> bodyParts;
        if (const auto* body = bodyOf(*chosen, characters))
        {
            const auto placeOf = [&](std::uint32_t bone) { return worldOf(chosen->transform, body->palette.data() + std::size_t{bone} * 12, *live->origin); };
            const Matrix back = live->headLink.step(head, placeOf(BodyHeadBone));
            for (const std::uint32_t bone : live->bodyBones) bodyParts.push_back(product(back, placeOf(bone)));
        }

        std::vector<Matrix> joints(chosen->palette.size() / 12);
        for (std::size_t i = 0; i < joints.size(); ++i) joints[i] = worldOf(chosen->transform, chosen->palette.data() + i * 12, *live->origin);
        std::array<float, 3> shaking{};
        {
            std::lock_guard lock(reportMutex);
            shaking = shaken;
        }
        if (shaking[2] > 0)
        {
            const float phase = std::sin(6.2831853f * shaking[2] * static_cast<float>(std::fmod(now, 3600.0)));
            const float angle = shaking[0] * phase * 0.017453293f;
            turnAbout(head, at, angle);
            for (Matrix& joint : joints) turnAbout(joint, at, angle);
            at[0] += shaking[1] * phase;
            head[3] += shaking[1] * phase;
            for (Matrix& joint : joints) joint[3] += shaking[1] * phase;
        }

        // Turning the whole world back about the vertical leaves gravity as it is.
        const float heading = std::atan2(head[2], head[10]), turn = std::remainder(heading - live->heading, 6.2831853f);
        live->heading = heading;
        if (!isTeleported) live->unfelt += turn - std::clamp(turn * TurnShare, -MostTurnRate * deltaTime, MostTurnRate * deltaTime);
        live->unfelt = std::remainder(live->unfelt, 6.2831853f);

        Vec3 felt{};
        for (int axis = 0; axis < 3; ++axis)
        {
            const float body = chosen->transform[axis * 4 + 3] - (*live->origin)[axis];
            felt[axis] = body * BodyShare + (at[axis] - body) * HeadShare;
            head[axis * 4 + 3] += felt[axis] - at[axis];
            for (Matrix& joint : joints) joint[axis * 4 + 3] += felt[axis] - at[axis];
            for (Matrix& part : bodyParts) part[axis * 4 + 3] += felt[axis] - at[axis];
        }
        // About the head's place: about the origin, a turn would carry it off.
        turnAbout(head, felt, -live->unfelt);
        for (Matrix& joint : joints) turnAbout(joint, felt, -live->unfelt);
        for (Matrix& part : bodyParts) turnAbout(part, felt, -live->unfelt);
        if (isTeleported) live->feltHead.reset(head, live->middle);
        const Matrix moves = live->feltHead.step(head, live->middle, deltaTime);
        const auto move = [&](Matrix& place) { place = product(moves, place); };
        move(head);
        std::ranges::for_each(joints, move);
        std::ranges::for_each(bodyParts, move);
        live->simulation->moveColliders(bodyParts);
        live->simulation->setWorldTransform(head);
        {
            std::lock_guard lock(reportMutex);
            if (const auto settings = std::exchange(tuned, std::nullopt)) live->simulation->setMaterial(*settings);
            report.teleports += isTeleported;
            if (!isTeleported) report.headPath += moved;
        }
        live->step = std::async(std::launch::async, [step = live.get(), deltaTime, head, joints = std::move(joints)]() mutable {
            const auto start = std::chrono::steady_clock::now();
            step->simulation->update(deltaTime, joints);
            const auto afterSimulating = std::chrono::steady_clock::now();
            const auto simulated = step->simulation->localPoints();
            if (step->swayed.size() != simulated.size()) step->swayed = step->guides->groom().points;
            const float taken = 1 - std::exp(-deltaTime / SwaySeconds);
            for (std::size_t i = 0; i < simulated.size(); ++i)
                for (int axis = 0; axis < 3; ++axis) step->swayed[i][axis] += (simulated[i][axis] - step->swayed[i][axis]) * taken;
            step->guides->follow(step->swayed, step->points);
            const std::size_t pushed = step->simulation->pushOut(step->points, step->hanging);
            carry(*step, head, joints);
            const Stepped stepped = reviewed(*step, step->lastTips);
            const auto milliseconds = [&](auto until) { return std::chrono::duration<double, std::milli>(until - start).count(); };
            const double whole = milliseconds(std::chrono::steady_clock::now());
            std::lock_guard lock(reportMutex);
            report.milliseconds += whole;
            report.mostPushed = std::max(report.mostPushed, pushed);
            report.mostMilliseconds = std::max(report.mostMilliseconds, whole);
            report.simulating += milliseconds(afterSimulating);
            return stepped;
        });
    }
    catch (const std::exception& error)
    {
        log(std::format("Strand hair: the simulation stopped, the game draws its cards: {}", error.what()));
        live.reset();
    }
}

std::string takeReport()
{
    std::lock_guard lock(reportMutex);
    const Report taken = std::exchange(report, {});
    return std::format("{} steps beside the frame, {:.2f} ms each ({:.2f} at most, {:.2f} of them simulating), {} frames without a new one, {} while the game's time stood still, {} teleports; the body pushed {} points at the most; the head moved {:.3f} m; "
                       "off the groom now {:.1f} mm on average (95% within {:.1f}), {:.1f} at the most moved, one point {:.1f}; "
                       "tips at the most, and from one step to the next: the ponytail's {:.2f} {:.2f}, the nape's {:.2f} {:.2f}, the forehead's {:.2f} {:.2f}",
        taken.steps, taken.steps ? taken.milliseconds / taken.steps : 0, taken.mostMilliseconds, taken.steps ? taken.simulating / taken.steps : 0, taken.late, taken.still, taken.teleports, taken.mostPushed, taken.headPath,
        taken.meanSway * 1000, taken.wideSway * 1000, taken.mostMeanSway * 1000, taken.mostSway * 1000,
        taken.tipSway[0] * 1000, taken.tipJump[0] * 1000, taken.tipSway[1] * 1000, taken.tipJump[1] * 1000, taken.tipSway[2] * 1000,
        taken.tipJump[2] * 1000);
}

void shake(float degrees, float metres, float hertz)
{
    std::lock_guard lock(reportMutex);
    shaken = {degrees, metres, hertz};
}

void tune(const SimulationSettings& settings)
{
    std::lock_guard lock(reportMutex);
    tuned = settings;
}

void detach() noexcept
{
    live.reset();
}
}
