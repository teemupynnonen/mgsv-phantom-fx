#include "passes/ray_tracing/engine_scene.hpp"

#include "dev_tools.hpp"
#include "device_check.hpp"
#include "game_code.hpp"
#include "game_memory.hpp"
#include "game_loop.hpp"
#include "passes/ray_tracing/engine_brush.hpp"
#include "passes/ray_tracing/scene_description.hpp"

#include <Windows.h>
#include <MinHook.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace phantom_fx::engine_scene
{
namespace
{
using game_memory::read;
using game_memory::readRaw;
using scene_description::MaxBones;
using scene_description::ModelFile;
using scene_description::Rejection;
using scene_description::Source;

// The model visibility tests, called from the job threads with the visibility manager in rcx, once a
// view (main camera, shadow cascades) a frame; docs/DEVELOPMENT.md, "Scene objects".
constexpr std::uintptr_t VisibilityTestRvas[]{0x22C6F0, 0x22C8B0};
// mov [rsp+18h], rbx; push rbp, rsi, rdi, r12, r13, r14, r15; sub rsp, 0C40h
constexpr unsigned char VisibilityTestStart[]{0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41,
    0x57, 0x48, 0x81, 0xEC, 0x40, 0x0C, 0x00, 0x00};
constexpr std::uintptr_t ManagerVtable = 0x21065C8, GroupVtable = 0x2106720, ModelVtable = 0x20F4D90, ResourceVtable = 0x21027C0;
// The texture manager (a global, its vtable) keeps an array of 0x78-byte texture records, as many as
// its capacity (+0x28); a record's handle (+0x40, its vtable) has the texture's path hash at +0x20, its
// record's index at +0x34 and its resource at +0x10, whose first word points to an entry holding the
// ID3D11Texture2D at +0x10. The array's start is found from its streaming list (+0x10 to +0x18,
// 24-byte nodes whose first word points 0x10 into a record): a listed record less its index's records.
// The list leaves a few loaded textures out, so the array is walked, not the list.
constexpr std::uintptr_t TextureManagerGlobal = 0x2B79B18, TextureManagerVtable = 0x21046E8, TextureVtable = 0x2104710;
constexpr std::size_t TextureNodes = 0x10, TextureNodeSize = 24, NodeToRecord = 0x10, TextureCapacity = 0x28, TextureRecordSize = 0x78, RecordTexture = 0x40,
                      TexturePath = 0x20, TextureIndex = 0x34, TextureResource = 0x10, EntryTexture = 0x10;
constexpr std::uint32_t MaxTextureRecords = 1 << 16;

// The manager's record chunks: 24-byte entries (chunk, handle tag, element size); the tag's low 32 bits
// hold 3 in the top nibble and the chunk's number in bits 16 to 23, its high 32 bits other data, set
// from chunk 11 of the largest manager on (read as 64 bits, the walk stopped there and left 60% of
// Africa's placements out). A record in use holds the manager plus RecordInUse, and its owner.
constexpr std::size_t ChunkTable = 0x88, RecordInUse = 0x100;
constexpr std::size_t RecordSize = 0x30, RecordsPerChunk = 256, RecordUse = 0x20, RecordOwner = 0x28;
// An instance group: its model, and the holder of its world matrices (begin, end).
constexpr std::size_t GroupModel = 0x40, GroupMatrices = 0x60, MatricesBegin = 0x20, MatricesEnd = 0x28;
// The holder's instances (+0x10), 0x60 bytes each in the matrices' order: each points to its matrix (+0x28), and its byte at
// +0x1E has bit 0x02 while the group does not draw it. Read 2026-11-02 on a hut's window panes (model 84a2aa9c6ae74858):
// set on the panes a single model of the prop stood on, and on the one the player broke, which the game drew from the
// group no longer (the `drawn` automation line); clear on the 14 others, each drawn once a frame. Nothing else in the
// group, its records or its model changed when a pane or a barrel broke.
constexpr std::uintptr_t InstanceVtable = 0x210D998;
constexpr std::size_t HolderInstances = 0x10, InstanceSize = 0x60, InstanceMatrix = 0x28, InstanceState = 0x1E;
constexpr std::uint8_t InstanceNotDrawn = 0x02;
// A model: its world matrix (when an instance itself) and resource, which has the file's path hash,
// the file in memory and its size.
constexpr std::size_t ModelMatrix = 0x40, ModelResource = 0x118, ResourceHash = 0x30, ResourceFile = 0x60, ResourceFileSize = 0x68;
// A model's passes it is hidden from, a bit a pass: the draw lists leave it out of a pass whose bit is
// set (0x25BE00). The game's model handles show and hide it (0x2165F0: 0 shown, all set hidden).
// Levels keep hidden copies of rocks and cliffs, in the visibility manager too.
constexpr std::size_t ModelHiddenPasses = 0x1A4;
constexpr std::size_t ModelBox = 0x80; // local box: minimum (x y z), maximum (x y z), as two float4
// The model's local box (min, max), when its bytes are there and finite.
std::optional<std::array<float, 8>> modelBox(uintptr_t model)
{
    std::array<float, 8> box{};
    if (!readRaw(box.data(), model + ModelBox, sizeof(box))) return std::nullopt;
    for (const int i : {0, 1, 2, 4, 5, 6})
        if (!std::isfinite(box[i])) return std::nullopt;

    return box;
}
constexpr std::uint32_t HiddenFromEveryPass = 0xFFFFFFFF;
// A model's fade, 0 (gone) to 1 (as drawn); the constructor (0x1C77B0) sets 1. Watched 2026-10-27 in
// Mother Base: models faded in from near 0 to 1 in about two seconds, and some near the camera dipped to
// 0.83 and back. Held at 0 there: of 257 shown rigid models only a building's outer shell (model
// 84a2063b554c5d57, mesh 0, main view only), which no draw of a frame held, and one whose meshes the
// scene leaves out anyway; and 23 hidden ones. Taken, the shell lay 13 cm off a wall the game drew, and
// the wall's global illumination rays met its inside: the wall went black up close, where they no
// longer skip it as a copy of the wall.
constexpr std::size_t ModelFade = 0x1B8;
// A model's layer flags, which a few draw-list builders test against a pass's (0x25BE00). Bit 0x20 marks
// the silhouette of a soldier the player marked (a copy of its skeleton with glass-flagged meshes, its
// root bone's matrix not a pose): the game draws it in the main view only, through walls (measured
// draw by draw, 2026-10-23: the only two such models, never in a shadow pass). Posed as a character,
// its root-weighted vertices streaked from the soldier to the player.
constexpr std::size_t ModelLayer = 0x1AC;
constexpr std::uint32_t MarkerSilhouetteLayer = 0x20;
// Every model, characters too, is on an object registry's model list (docs/DEVELOPMENT.md, "Every
// model"): the global holding the first registry, each registry's link to the next and its table of pointers to
// list headers by type number less one (a header: the first object, then the last), the global holding the models'
// type number, and the link from one object to the one before it.
constexpr std::uintptr_t FirstRegistryGlobal = 0x2B73298, ModelTypeGlobal = 0x29E51B4;
constexpr std::size_t RegistryNext = 0, RegistryLists = 0x30, ListLast = 8, ObjectNext = 0x10;
constexpr std::uint32_t MaxTypes = 256, MaxRegistries = 16, MaxListedModels = 1 << 16;
// A skinned model (docs/DEVELOPMENT.md, "Characters"): its bone count (16 bits: a flag above it is set
// on animals' and some characters' models, the dog's 0x1004E for 78 bones), the object whose +0x78 holds
// its skinning palette, and its mesh groups' count and state, a byte each: drawn while none of
// HiddenGroupBits is set (measured against a soldier's draws: 13 groups drawn, 33 not). Read for a rigid
// model too (hiddenGroupsOf): the game never drew 17 of the 29 meshes the scene took of the hospital
// entrance, rubble slabs that floated over its porch in the rays and cast blots on it (the lamp probe,
// 2026-10-26).
constexpr std::size_t ModelBoneCount = 0xF8, ModelSkin = 0x188, SkinPalette = 0x78, ModelGroupCount = 0x1E8, ModelGroupStates = 0x178;
constexpr std::uint8_t HiddenGroupBits = 0x33;
constexpr std::uint32_t MaxChunks = 64, MaxManagers = 8;
constexpr std::uint64_t MaxGroupInstances = 4096, MaxFileBytes = 64ull << 20;
// A model file that does not read as one (still streaming in, or not an FMDL) is looked at again for
// this many snapshots before it is given up.
constexpr std::uint32_t UnreadableRetries = 600;
// New model files read a take at most; the rest wait for the next takes.
constexpr std::uint64_t ParseBytesPerTake = 8ull << 20;
// The game's per-clump wind phase: its placement record's scale byte, over 255, in radians.
constexpr float ClumpPhasePerByte = 6.2831853f / 255.0f;

using VisibilityTest = void (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t,
    std::uintptr_t, std::uintptr_t, std::uintptr_t);
std::array<VisibilityTest, 2> originals{};
std::uintptr_t base{};
std::atomic<bool> active{};
// A mesh as a vegetation draw drew it: its base texture (as drawn, or by path once named) and its index range.
struct DrawnMesh
{
    std::uint64_t texture{};
    std::uint32_t firstIndex{}, indexCount{};

    bool operator==(const DrawnMesh&) const = default;
};
struct DrawnMeshHash
{
    std::size_t operator()(const DrawnMesh& mesh) const noexcept
    {
        return std::hash<std::uint64_t>{}(mesh.texture ^ (std::uint64_t{mesh.firstIndex} << 32 | mesh.indexCount) * 0x9E3779B97F4A7C15ull);
    }
};
// Each material's wave as its draws last showed it (noteVegetationWind), by the mesh drawn: every material has its
// own phase, so one wind for all left most clumps out of step with the grass on screen and swapped many times a
// frame (61% of 15,303 draws changed it, 2026-11-29), which flickered their shadows.
std::mutex windMutex;
struct NotedWind
{
    scene_description::MaterialWind wind;
    std::uint64_t sequence{}; // Later notes are larger: a texture the game swapped for a fuller copy leaves an older key
};
std::unordered_map<DrawnMesh, NotedWind, DrawnMeshHash> drawnWinds;
std::uint64_t windSequence{};
// The wind's limit on meshes held: a draw's mesh past it is left still.
constexpr std::size_t MaxDrawnWinds = 4096;

// A brush placement the wind sways: its instance in the snapshot and its clump's own phase.
struct Sway
{
    std::uint32_t instance{};
    float phase{};
};

// Render thread: the object brush's models, for their sway: their meshes as a draw names them (base texture path,
// index range) and their top, in their own space.
struct VegetationModel
{
    std::vector<DrawnMesh> meshes;
    float top{};
};
std::unordered_map<std::uint64_t, VegetationModel> vegetationModels;
// Render thread: the path of each texture a vegetation draw drew with (0: not the manager's), named once, and forgotten
// every NamedTexturesKept takes.
std::unordered_map<std::uintptr_t, std::uint64_t> texturePaths;
constexpr std::uint64_t NamedTexturesKept = 600;
std::uint64_t swayTakes{};
// Diagnostics: the last take's placements swayed, those whose model had no wind yet, and the meshes with a wind.
std::atomic<std::uint32_t> lastSwayed{}, lastStill{}, lastWinds{};
// Render thread: sways the brush's placements in `instances` with their models' winds (defined by the texture manager).
void swayVegetation(std::vector<scene_description::ModelInstance>& instances, const std::vector<Sway>& sways);

// Taking a snapshot: one job thread a frame.
std::mutex snapshotMutex;
std::vector<std::uint64_t> onlyAround; // setActive's `around`, with snapshotMutex
std::atomic<std::uint64_t> lastSnapshotFrame{};
// The visibility managers the tests ran with (noteManager), a slot each.
std::array<std::atomic<std::uintptr_t>, MaxManagers> seenManagers{};
// Models by path hash: rigid or skinned (its file queued or read), or unreadable (given up), with the
// source that asked for it first, whose roles its meshes take; and the snapshots each unreadable file
// has been tried in.
struct KnownModel
{
    ModelFile file{};
    Source source{};
    bool isShared{}; // Diagnostics: counted in sharedFiles
};
std::unordered_map<std::uint64_t, KnownModel> knownModels;
std::unordered_map<std::uint64_t, std::uint32_t> unreadableTries;
std::vector<std::uint8_t> recordBuffer(RecordSize * RecordsPerChunk);
std::vector<float> matrixBuffer;

struct PendingFile
{
    std::uint64_t hash{};
    std::vector<std::uint8_t> bytes;
    Source source{};
};

// What the snapshots publish for the render thread.
std::mutex publishMutex;
std::vector<scene_description::ModelInstance> latestInstances;
std::vector<scene_description::CharacterInstance> latestCharacters;
std::vector<Sway> latestSways;
bool latestFresh{};

// What the snapshots and the takes reveal (setReveal): nothing outside dev builds.
#if PHANTOM_FX_DEV_TOOLS
std::mutex revealMutex;
Reveal revealed;

Reveal currentReveal()
{
    std::lock_guard lock(revealMutex);
    return revealed;
}
#else
Reveal currentReveal()
{
    return {};
}
#endif

// What the next snapshot finds of one model's placements (watchOwners): dev builds only.
#if PHANTOM_FX_DEV_TOOLS
std::mutex watchMutex;
std::uint64_t watchedHash{};
std::optional<std::string> watchedText;

std::uint64_t watchedNow()
{
    std::lock_guard lock(watchMutex);
    return watchedText ? 0 : watchedHash;
}

bool isA(std::uintptr_t object, std::uintptr_t vtableRva) noexcept;

std::uint64_t hashOfModel(std::uintptr_t model)
{
    const auto resource = read<std::uintptr_t>(model + ModelResource);
    if (!resource || !isA(*resource, ResourceVtable)) return 0;

    return read<std::uint64_t>(*resource + ResourceHash).value_or(0);
}

std::string hexDump(std::uintptr_t address, std::size_t from, std::size_t to)
{
    std::string text;
    std::array<std::uint8_t, 16> row{};
    for (auto at = from; at < to; at += 16)
    {
        text += std::format("  +{:#05x}", at);
        if (!readRaw(row.data(), address + at, row.size())) text += " unreadable";
        else
            for (const auto byte : row) text += std::format(" {:02x}", byte);
        text += '\n';
    }

    return text;
}

// A model object's fields the scene reads, and the bytes around them, to diff before and after the game changes it.
std::string describeModelObject(std::uintptr_t model)
{
    float m[16]{};
    const bool hasMatrix = readRaw(m, model + ModelMatrix, sizeof(m));
    std::string text = std::format("  model {:#x}: hidden passes {:#010x}, layer {:#010x}, fade {}, groups {}", model,
        read<std::uint32_t>(model + ModelHiddenPasses).value_or(0), read<std::uint32_t>(model + ModelLayer).value_or(0),
        read<float>(model + ModelFade).value_or(-1.0f), read<std::uint16_t>(model + ModelGroupCount).value_or(0));
    if (hasMatrix) text += std::format(", at ({:.2f} {:.2f} {:.2f})", m[12], m[13], m[14]);
    text += '\n';

    const auto groups = read<std::uint16_t>(model + ModelGroupCount);
    const auto states = read<std::uintptr_t>(model + ModelGroupStates);
    if (groups && *groups && states && *states) text += "  group states:\n" + hexDump(*states, 0, (std::min<std::size_t>(*groups, 64) + 15) & ~std::size_t{15});
    text += "  model bytes:\n" + hexDump(model, 0x00, 0x220);

    return text;
}
#endif

// The skinned models parsed, for their meshes' index ranges and bone groups (take); render thread.
std::unordered_map<std::uint64_t, std::shared_ptr<const scene_description::Model>> skinnedModels;

// Diagnostics: where the bones came from.
std::atomic<std::uint64_t> posesCompared{}, posesChanged{}, drawsNoted{}, drawsPlaced{}, meshesPosed{};
std::vector<PendingFile> pendingFiles;
// The terrain inputs last noted, and the game frame they were noted in.
std::mutex terrainMutex;
std::optional<TerrainInputs> terrainInputs;
std::atomic<std::uint64_t> terrainFrame{};

// Diagnostics.
std::atomic<std::uint64_t> snapshots{}, filesRead{}, skinnedFiles{}, unreadableFiles{}, modelsParsed{}, parseFailures{}, shadowlessMeshes{};
// Files the object brush and another source both asked for: read once, their meshes have the roles of the
// source that asked first.
std::atomic<std::uint64_t> sharedFiles{};
std::atomic<std::uint32_t> lastInstances{}, lastOwners{}, lastOtherOwners{}, lastLeftOut{}, lastHidden{}, lastFadedOut{}, lastHidingGroups{}, lastListedOnly{},
    lastCharacters{}, lastListedModels{}, lastNotDrawn{}, lastUnreadGroups{};
// The model list was found in the last snapshot: the characters come from it.
std::atomic<bool> modelListFound{};

// Takes a reference to a COM object the game holds; false when it is gone.
bool hold(IUnknown* object) noexcept
{
    __try
    {
        object->AddRef();
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool isA(std::uintptr_t object, std::uintptr_t vtableRva) noexcept
{
    return game_memory::isA(object, base + vtableRva);
}

// A stored world matrix (4x4, column-major, translation in the last column) as the scene's rows. The
// bottom row is (0 0 0 1) give or take rounding: a weapon held in a hand, its matrix made from the
// hand's bone, had 0.99999988 for the 1.
std::optional<scene_description::Transform> transformOf(const float* m) noexcept
{
    constexpr float Rounding = 1e-3f;
    if (std::abs(m[3]) > Rounding || std::abs(m[7]) > Rounding || std::abs(m[11]) > Rounding || std::abs(m[15] - 1) > Rounding) return std::nullopt;

    scene_description::Transform rows{};
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 4; ++column)
        {
            const float value = m[column * 4 + row];
            if (!std::isfinite(value) || std::abs(value) > 1e6f) return std::nullopt;

            rows[row * 4 + column] = value;
        }

    return rows;
}

// A model resource's path hash when its model file is of the kind `wanted`; its file is queued the first
// time it is seen, from `source` (scene_description::describeModel). On the job thread taking the snapshot.
std::optional<std::uint64_t> modelResource(std::uintptr_t resource, ModelFile wanted, Source source)
{
    if (!isA(resource, ResourceVtable)) return std::nullopt;

    const auto hash = read<std::uint64_t>(resource + ResourceHash);
    if (!hash) return std::nullopt;

    if (const auto found = knownModels.find(*hash); found != knownModels.end())
    {
        auto& known = found->second;
        if (!known.isShared && (known.source == Source::ObjectBrush) != (source == Source::ObjectBrush))
        {
            known.isShared = true;
            ++sharedFiles;
        }

        return known.file == wanted ? hash : std::nullopt;
    }

    // A file not loaded yet is looked at again next frame.
    const auto fileAt = read<std::uintptr_t>(resource + ResourceFile);
    const auto size = read<std::uint32_t>(resource + ResourceFileSize);
    if (!fileAt || !*fileAt || !size || *size < 0x40) return std::nullopt;

    PendingFile file{*hash, {}, source};
    if (*size <= MaxFileBytes)
    {
        file.bytes.resize(*size);
        if (!readRaw(file.bytes.data(), *fileAt, file.bytes.size())) return std::nullopt;
    }

    const auto kind = scene_description::fileKindOf(file.bytes);
    if (kind == ModelFile::Unreadable)
    {
        // Possibly still streaming in: given up only after many snapshots.
        if (++unreadableTries[*hash] < UnreadableRetries) return std::nullopt;

        unreadableTries.erase(*hash);
        knownModels[*hash] = {kind, source};
        ++unreadableFiles;
        return std::nullopt;
    }

    unreadableTries.erase(*hash);
    knownModels[*hash] = {kind, source};
    ++(kind == ModelFile::Skinned ? skinnedFiles : filesRead);
    {
        std::lock_guard lock(publishMutex);
        pendingFiles.push_back(std::move(file));
    }

    return kind == wanted ? hash : std::nullopt;
}

// A rigid model's mesh groups the game hides, as a character's (ModelGroupStates), a bit each for the
// first 64; 0 when it shows them all or they cannot be read.
std::uint64_t hiddenGroupsOf(std::uintptr_t model)
{
    const auto groups = read<std::uint16_t>(model + ModelGroupCount);
    const auto states = read<std::uintptr_t>(model + ModelGroupStates);
    if (!groups || !*groups || !states || !*states) return 0;

    std::array<std::uint8_t, 64> bytes{};
    const auto count = std::min<std::size_t>(*groups, bytes.size());
    if (!readRaw(bytes.data(), *states, count)) return 0;

    std::uint64_t hidden{};
    for (std::size_t g = 0; g < count; ++g)
        if (bytes[g] & HiddenGroupBits) hidden |= 1ull << g;

    return hidden;
}

// Whether `hidden` (hiddenGroupsOf) is every one of the model's mesh groups, the first 64.
bool hidesEveryGroup(std::uintptr_t model, std::uint64_t hidden)
{
    const auto groups = read<std::uint16_t>(model + ModelGroupCount);
    if (!hidden || !groups || !*groups) return false;

    const auto count = std::min<std::size_t>(*groups, 64);
    return hidden == (count == 64 ? ~0ull : (1ull << count) - 1);
}

bool fadedOut(std::uintptr_t model)
{
    return read<float>(model + ModelFade) == 0.0f;
}

std::optional<std::uint64_t> rigidModel(std::uintptr_t model)
{
    if (!isA(model, ModelVtable)) return std::nullopt;

    const auto resource = read<std::uintptr_t>(model + ModelResource);
    return resource ? modelResource(*resource, ModelFile::Rigid, Source::VisibilityManager) : std::nullopt;
}

// Every model on the object registries' model lists; nothing without a registry. The first registry's
// table used to be read at +0x1E8 of the object at RVA 0x2BA04A8, a 0x1E0-byte object the table happened
// to follow in memory: with another mod installed something else followed it, and the scene lost
// every character, the helicopter and the swaying trees (2026-11-04, debug cases).
std::optional<std::vector<std::uintptr_t>> listedModels()
{
    const auto type = read<std::uint32_t>(base + ModelTypeGlobal);
    auto registry = read<std::uintptr_t>(base + FirstRegistryGlobal);
    if (!type || !*type || *type > MaxTypes || !registry || !*registry) return std::nullopt;

    std::vector<std::uintptr_t> models;
    for (std::uint32_t r = 0; registry && *registry && r < MaxRegistries; ++r)
    {
        const auto lists = read<std::uintptr_t>(*registry + RegistryLists);
        const auto list = lists && *lists ? read<std::uintptr_t>(*lists + 8ull * (*type - 1)) : std::nullopt;
        auto node = list && *list ? read<std::uintptr_t>(*list + ListLast) : std::nullopt;
        while (node && *node && isA(*node, ModelVtable) && models.size() < MaxListedModels)
        {
            models.push_back(*node);
            node = read<std::uintptr_t>(*node + ObjectNext);
        }

        registry = read<std::uintptr_t>(*registry + RegistryNext);
    }

    return models;
}

// Of `models`, the skinned ones setActive's `around` names, and those that stand exactly where one of them does.
std::vector<std::uintptr_t> modelsAround(const std::vector<std::uintptr_t>& models)
{
    struct Skinned
    {
        std::uintptr_t model{};
        std::array<float, 16> matrix{};
    };
    std::vector<Skinned> skinned;
    std::vector<std::array<float, 16>> places;
    for (const auto model : models)
    {
        Skinned one{model};
        if (!read<std::uint16_t>(model + ModelBoneCount).value_or(0) || !readRaw(one.matrix.data(), model + ModelMatrix, sizeof(one.matrix))) continue;

        const auto resource = read<std::uintptr_t>(model + ModelResource);
        const auto hash = resource && isA(*resource, ResourceVtable) ? read<std::uint64_t>(*resource + ResourceHash) : std::nullopt;
        if (hash && std::ranges::find(onlyAround, *hash) != onlyAround.end()) places.push_back(one.matrix);
        skinned.push_back(one);
    }

    constexpr float SamePlace = 1e-3f;
    std::vector<std::uintptr_t> result;
    for (const auto& one : skinned)
        if (std::ranges::any_of(places, [&](const auto& place) {
                return std::ranges::equal(place, one.matrix, [](float a, float b) { return std::abs(a - b) <= SamePlace; });
            }))
            result.push_back(one.model);
    return result;
}

// The game's characters: every skinned model on the object registries' model lists the game shows,
// in its pose this frame (docs/DEVELOPMENT.md, "Every model", "Characters"), each rigid model on the lists
// handed to `listedRigid`; false without a list. A revealed scene also takes the hidden ones.
bool collectCharacters(std::vector<scene_description::CharacterInstance>& characters, std::uint32_t& listed, const Reveal& reveal,
    const std::function<void(std::uintptr_t model, bool isHidden)>& listedRigid)
{
    auto models = listedModels();
    if (!models) return false;

    listed = static_cast<std::uint32_t>(models->size());
    if (!onlyAround.empty()) models = modelsAround(*models);
    for (const auto model : *models)
    {
        const bool isHidden = read<std::uint32_t>(model + ModelHiddenPasses) == HiddenFromEveryPass;
        if (isHidden && !reveal.isAny()) continue;
        if (read<std::uint32_t>(model + ModelLayer).value_or(0) & MarkerSilhouetteLayer) continue;

        // The file is queued last: a model that is no character (most of the list's are rigid) has its
        // file read for nothing, again each time the renderer lets go of what it never placed.
        const auto bones = read<std::uint16_t>(model + ModelBoneCount);
        const auto skin = read<std::uintptr_t>(model + ModelSkin);
        const auto palette = skin && *skin ? read<std::uintptr_t>(*skin + SkinPalette) : std::nullopt;
        const auto groups = read<std::uint16_t>(model + ModelGroupCount);
        const auto states = read<std::uintptr_t>(model + ModelGroupStates);
        float matrix[16]{};
        if (!bones || !*bones || *bones > MaxBones || !palette || !*palette || !groups || !states || !readRaw(matrix, model + ModelMatrix, sizeof(matrix)))
        {
            listedRigid(model, isHidden);
            continue;
        }

        const auto transform = transformOf(matrix);
        const auto resource = transform ? read<std::uintptr_t>(model + ModelResource) : std::nullopt;
        const auto hash = resource ? modelResource(*resource, ModelFile::Skinned, Source::ModelList) : std::nullopt;
        if (!hash || (isHidden && !reveal.has(*hash))) continue;

        scene_description::CharacterInstance character{model, *hash, *transform, std::vector<float>(std::size_t{*bones} * 12), {}};
        character.rejection = isHidden ? Rejection::HiddenFromEveryPass : Rejection::None;
        std::vector<std::uint8_t> groupStates(*groups);
        if (!readRaw(character.palette.data(), *palette, character.palette.size() * sizeof(float))
            || (*groups && (!*states || !readRaw(groupStates.data(), *states, groupStates.size()))))
            continue;

        character.shownGroups.resize(*groups);
        for (std::size_t g = 0; g < groupStates.size(); ++g) character.shownGroups[g] = (groupStates[g] & HiddenGroupBits) == 0 || reveal.has(*hash);
        character.groupStates = std::move(groupStates);
        characters.push_back(std::move(character));
    }

    return true;
}

// Each of a group's instances the game does not draw (InstanceNotDrawn), in the matrices' order; empty when its instances
// cannot be read, and the group is placed whole. The game keeps a destructible prop (a barrel, a window pane; 2026-11-02)
// as an instance group, moves a few single models of it onto the placements near the player and stops drawing the group's
// copy there, and stops drawing a broken one's: placed from the group, a broken prop stayed in the rays and a prop a single
// model stood on was there twice.
std::vector<bool> undrawnInstances(std::uintptr_t holder, std::uintptr_t matricesBegin, std::size_t count)
{
    const auto first = read<std::uintptr_t>(holder + HolderInstances);
    if (!first || !*first) return {};

    std::vector<std::uint8_t> bytes(count * InstanceSize);
    if (!readRaw(bytes.data(), *first, bytes.size())) return {};

    std::vector<bool> undrawn(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto* instance = bytes.data() + i * InstanceSize;
        std::uintptr_t vtable{}, matrix{};
        std::memcpy(&vtable, instance, sizeof(vtable));
        std::memcpy(&matrix, instance + InstanceMatrix, sizeof(matrix));
        if (vtable != base + InstanceVtable || matrix != matricesBegin + 64 * i) return {};

        undrawn[i] = (instance[InstanceState] & InstanceNotDrawn) != 0;
    }

    return undrawn;
}

// Every record in use of the managers seen, their owners' instances, published; with snapshotMutex.
void snapshot()
{
    if (!onlyAround.empty())
    {
        std::vector<scene_description::CharacterInstance> characters;
        std::uint32_t listed{};
        modelListFound = collectCharacters(characters, listed, {}, [](std::uintptr_t, bool) {});
        ++snapshots;
        std::lock_guard lock(publishMutex);
        latestCharacters = std::move(characters);
        latestFresh = true;
        return;
    }

    const auto reveal = currentReveal();
    std::vector<std::uintptr_t> owners;
#if PHANTOM_FX_DEV_TOOLS
    const auto watched = watchedNow();
    std::vector<std::pair<std::uintptr_t, std::array<std::uint8_t, RecordSize>>> watchedRecords;
#endif
    for (auto& slot : seenManagers)
    {
        const auto manager = slot.load(std::memory_order_relaxed);
        if (!manager) continue;

        // A manager gone frees its slot for the one that replaces it.
        if (!isA(manager, ManagerVtable))
        {
            auto expected = manager;
            slot.compare_exchange_strong(expected, 0);
            continue;
        }

        const auto table = read<std::uintptr_t>(manager + ChunkTable);
        if (!table) continue;

        for (std::uint32_t chunk = 0; chunk < MaxChunks; ++chunk)
        {
            const auto records = read<std::uintptr_t>(*table + 24 * chunk);
            const auto tag = read<std::uint32_t>(*table + 24 * chunk + 8);
            const auto size = read<std::uint16_t>(*table + 24 * chunk + 16);
            if (!records || !*records || !tag || (*tag >> 28) != 3 || ((*tag >> 16) & 0xFF) != chunk || !size || *size != RecordSize) break;
            if (!readRaw(recordBuffer.data(), *records, recordBuffer.size())) continue;

            for (std::size_t i = 0; i < RecordsPerChunk; ++i)
            {
                std::uintptr_t use{}, owner{};
                std::memcpy(&use, recordBuffer.data() + i * RecordSize + RecordUse, sizeof(use));
                std::memcpy(&owner, recordBuffer.data() + i * RecordSize + RecordOwner, sizeof(owner));
                if (use == manager + RecordInUse && owner) owners.push_back(owner);
#if PHANTOM_FX_DEV_TOOLS
                if (use == manager + RecordInUse && owner && watched)
                {
                    std::array<std::uint8_t, RecordSize> record{};
                    std::memcpy(record.data(), recordBuffer.data() + i * RecordSize, RecordSize);
                    watchedRecords.emplace_back(owner, record);
                }
#endif
            }
        }
    }

    std::sort(owners.begin(), owners.end());
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());

    std::vector<scene_description::ModelInstance> instances;
    std::uint32_t others{}, leftOut{}, hidden{}, fadedOutModels{}, hidingGroups{}, listedOnly{}, notDrawn{}, unreadGroups{};
    const auto place = [&](std::uint64_t hash, const float* matrix, std::uint64_t hiddenGroups, Rejection rejection,
                           const std::optional<std::array<float, 8>>& box = std::nullopt) {
        const auto transform = transformOf(matrix);
        if (!transform)
        {
            ++leftOut;
            return;
        }

        if (hiddenGroups) ++hidingGroups;
        if (hiddenGroups && reveal.has(hash))
        {
            hiddenGroups = 0;
            if (rejection == Rejection::None) rejection = Rejection::MeshGroupsHidden;
        }

        scene_description::ModelInstance instance{hash, *transform, hiddenGroups, rejection};
        if (box)
        {
            instance.boxLow = {(*box)[0], (*box)[1], (*box)[2]};
            instance.boxHigh = {(*box)[4], (*box)[5], (*box)[6]};
            instance.hasBox = true;
        }
        instances.push_back(instance);
    };

#if PHANTOM_FX_DEV_TOOLS
    std::string watchedFound;
#endif

    for (const auto owner : owners)
    {
        const auto vtable = read<std::uintptr_t>(owner);
        if (!vtable) continue;

#if PHANTOM_FX_DEV_TOOLS
        if (watched)
        {
            if (*vtable == base + GroupVtable)
            {
                const auto model = read<std::uintptr_t>(owner + GroupModel);
                if (model && *model && hashOfModel(*model) == watched)
                {
                    const auto holder = read<std::uintptr_t>(owner + GroupMatrices);
                    const auto begin = holder ? read<std::uintptr_t>(*holder + MatricesBegin) : std::nullopt;
                    const auto end = holder ? read<std::uintptr_t>(*holder + MatricesEnd) : std::nullopt;
                    const std::size_t count = begin && end && *end >= *begin ? (*end - *begin) / 64 : 0;
                    const std::size_t dumpBytes = std::max<std::size_t>(0x10, (std::min<std::size_t>(count, MaxGroupInstances) * 8 + 15) & ~std::size_t{15});
                    watchedFound += std::format("instance group {:#x}, {} placements:\n", owner, count);
                    for (std::size_t i = 0; i < std::min<std::size_t>(count, 64); ++i)
                    {
                        float m[16]{};
                        if (readRaw(m, *begin + 64 * i, sizeof(m)))
                            watchedFound += std::format("  [{}] at ({:.2f} {:.2f} {:.2f}), row 3 ({} {} {} {})\n", i, m[12], m[13], m[14], m[3], m[7], m[11], m[15]);
                    }
                    watchedFound += "  group bytes:\n" + hexDump(owner, 0x00, 0x100);
                    if (const auto records = read<std::uintptr_t>(owner + 0x50); records && *records)
                        watchedFound += "  +0x50 records:\n" + hexDump(*records, 0x00, dumpBytes);
                    if (const auto ids = read<std::uintptr_t>(owner + 0x58); ids && *ids)
                        watchedFound += "  +0x58 ids:\n" + hexDump(*ids, 0x00, dumpBytes);
                    for (const auto& [recordOwner, record] : watchedRecords)
                        if (recordOwner == owner)
                        {
                            // The box's corners, x y z in half metres at +0x10 and +0x18.
                            std::int16_t low[3]{}, high[3]{};
                            std::memcpy(low, record.data() + 0x10, sizeof(low));
                            std::memcpy(high, record.data() + 0x18, sizeof(high));
                            watchedFound += std::format("  record in use, box centre ({:.1f} {:.1f} {:.1f}):", (low[0] + high[0]) / 4.0f, (low[1] + high[1]) / 4.0f,
                                (low[2] + high[2]) / 4.0f);
                            for (const auto byte : record) watchedFound += std::format(" {:02x}", byte);
                            watchedFound += '\n';
                        }
                    if (holder && *holder) watchedFound += "  matrix holder bytes:\n" + hexDump(*holder, 0x00, 0x80);
                    watchedFound += describeModelObject(*model);
                }
            }
            else if (*vtable == base + ModelVtable && hashOfModel(owner) == watched)
                watchedFound += "single model:\n" + describeModelObject(owner);
        }
#endif

        if (*vtable == base + GroupVtable)
        {
            const auto model = read<std::uintptr_t>(owner + GroupModel);
            const auto hash = model ? rigidModel(*model) : std::nullopt;
            const auto holder = read<std::uintptr_t>(owner + GroupMatrices);
            const auto begin = holder ? read<std::uintptr_t>(*holder + MatricesBegin) : std::nullopt;
            const auto end = holder ? read<std::uintptr_t>(*holder + MatricesEnd) : std::nullopt;
            if (!hash || !begin || !end || *end < *begin || (*end - *begin) % 64 || (*end - *begin) / 64 > MaxGroupInstances)
            {
                ++leftOut;
                continue;
            }

            matrixBuffer.resize((*end - *begin) / 4);
            if (!readRaw(matrixBuffer.data(), *begin, *end - *begin)) continue;

            const auto undrawn = undrawnInstances(*holder, *begin, matrixBuffer.size() / 16);
            if (undrawn.empty()) ++unreadGroups;
            // A group's model hiding all its groups (state 0x22) does not stop the group's own draws: a tree by an Africa stream,
            // 84a1febcf8c77996, drawn at its placements, was left out of the scene and the water reflected the sky through
            // it (2026-11-02, a debug case and `drawn`). Where the instances' states were read, they say what is not drawn.
            auto hiddenGroups = hiddenGroupsOf(*model);
            if (!undrawn.empty() && hidesEveryGroup(*model, hiddenGroups)) hiddenGroups = 0;
            for (std::size_t i = 0; i < matrixBuffer.size(); i += 16)
            {
                if (!undrawn.empty() && undrawn[i / 16])
                {
                    ++notDrawn;
                    continue;
                }

                place(*hash, matrixBuffer.data() + i, hiddenGroups, Rejection::None, modelBox(*model));
            }
        }
        else if (*vtable == base + ModelVtable)
        {
            auto rejection = Rejection::None;
            if (read<std::uint32_t>(owner + ModelHiddenPasses) == HiddenFromEveryPass)
            {
                ++hidden;
                rejection = Rejection::HiddenFromEveryPass;
            }
            else if (fadedOut(owner))
            {
                ++fadedOutModels;
                rejection = Rejection::FadedOut;
            }

            if (rejection != Rejection::None)
            {
                const auto rejected = reveal.isAny() ? rigidModel(owner) : std::nullopt;
                if (!rejected || !reveal.has(*rejected)) continue;
            }

            float matrix[16]{};
            const auto hash = rigidModel(owner);
            if (hash && readRaw(matrix, owner + ModelMatrix, sizeof(matrix))) place(*hash, matrix, hiddenGroupsOf(owner), rejection, modelBox(owner));
            else ++leftOut;
        }
        else
            ++others;
    }

    // The object brush's vegetation, a plugin's placements in a block at a time. The bush's and the fluttering
    // grass's sway, noted here with each clump's own phase (the placement's scale byte as radians, as the game's
    // instance stream has it), is given at the take with their model's own wind (swayVegetation). The clone's
    // props stand.
    std::vector<Sway> sways;
    engine_brush::collect([&](std::uintptr_t resource, std::span<const scene_description::Transform> transforms, std::span<const std::uint8_t> scales,
                              std::uint8_t plugin) {
        if (const auto hash = modelResource(resource, ModelFile::Rigid, Source::ObjectBrush))
            for (std::size_t i = 0; i < transforms.size(); ++i)
            {
                if (plugin) sways.push_back({static_cast<std::uint32_t>(instances.size()), static_cast<float>(scales[i]) * ClumpPhasePerByte});
                instances.push_back({*hash, transforms[i], 0});
            }
    });

    // A rigid model no visibility manager holds, those it holds being placed above: the helicopter's cabin, 71%
    // of the frame there, which left the rays no walls (2026-10-30, a debug case's revealed scene).
    const auto listedRigid = [&](std::uintptr_t model, bool isHidden) {
        if (std::binary_search(owners.begin(), owners.end(), model)) return;
#if PHANTOM_FX_DEV_TOOLS
        if (watched && hashOfModel(model) == watched) watchedFound += "on the model list alone:\n" + describeModelObject(model);
#endif

        float matrix[16]{};
        const auto hash = rigidModel(model);
        if (!hash || (isHidden && !reveal.has(*hash)) || !readRaw(matrix, model + ModelMatrix, sizeof(matrix))) return;

        ++listedOnly;
        place(*hash, matrix, hiddenGroupsOf(model), isHidden ? Rejection::HiddenFromEveryPass : Rejection::None, modelBox(model));
    };

    std::vector<scene_description::CharacterInstance> characters;
    std::uint32_t listed{};
    modelListFound = collectCharacters(characters, listed, reveal, listedRigid);
#if PHANTOM_FX_DEV_TOOLS
    if (watched)
    {
        std::lock_guard lock(watchMutex);
        if (watchedHash == watched) watchedText = watchedFound.empty() ? std::string("no placement of it\n") : watchedFound;
    }
#endif

    ++snapshots;
    lastInstances = static_cast<std::uint32_t>(instances.size());
    lastOwners = static_cast<std::uint32_t>(owners.size());
    lastOtherOwners = others;
    lastLeftOut = leftOut;
    lastHidden = hidden;
    lastFadedOut = fadedOutModels;
    lastHidingGroups = hidingGroups;
    lastListedOnly = listedOnly;
    lastNotDrawn = notDrawn;
    lastUnreadGroups = unreadGroups;
    lastCharacters = static_cast<std::uint32_t>(characters.size());
    lastListedModels = listed;
    std::lock_guard lock(publishMutex);
    latestInstances = std::move(instances);
    latestCharacters = std::move(characters);
    latestSways = std::move(sways);
    latestFresh = true;
}

// Registers a manager in the first free slot unless it has one; any thread.
void noteManager(std::uintptr_t manager) noexcept
{
    for (auto& slot : seenManagers)
    {
        auto current = slot.load(std::memory_order_relaxed);
        if (current == manager) return;
        if (!current && (slot.compare_exchange_strong(current, manager) || current == manager)) return;
    }
}

// Before the game's visibility test: every manager it runs with is noted, and the first test a game
// frame takes the snapshot.
void beforeVisibilityTest(std::uintptr_t manager) noexcept
{
    if (!active.load(std::memory_order_relaxed)) return;

    // Noted on every test: a manager whose tests never come first in a frame was missed before.
    if (isA(manager, ManagerVtable)) noteManager(manager);

    // Without the game loop's count, about once a 60 Hz frame.
    const std::uint64_t frame = game_loop::currentFrame() ? game_loop::currentFrame() : GetTickCount64() / 16;
    if (lastSnapshotFrame.load(std::memory_order_relaxed) == frame) return;

    std::unique_lock lock(snapshotMutex, std::try_to_lock);
    if (!lock.owns_lock() || lastSnapshotFrame.load(std::memory_order_relaxed) == frame) return;

    try
    {
        lastSnapshotFrame = frame;
        snapshot();
    }
    catch (...)
    {
    }
}

template<std::size_t Index>
void visibilityTest(std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4, std::uintptr_t a5, std::uintptr_t a6, std::uintptr_t a7,
    std::uintptr_t a8, std::uintptr_t a9, std::uintptr_t a10)
{
    beforeVisibilityTest(a1);
    originals[Index](a1, a2, a3, a4, a5, a6, a7, a8, a9, a10);
}

constexpr VisibilityTest Detours[]{&visibilityTest<0>, &visibilityTest<1>};
}

bool Reveal::has(std::uint64_t hash) const
{
    return everything || std::ranges::find(hashes, hash) != hashes.end();
}

#if PHANTOM_FX_DEV_TOOLS
void setReveal(Reveal reveal)
{
    std::lock_guard lock(revealMutex);
    revealed = std::move(reveal);
}

std::size_t waitingFiles()
{
    std::lock_guard lock(publishMutex);
    return pendingFiles.size();
}

void watchOwners(std::uint64_t hash)
{
    std::lock_guard lock(watchMutex);
    watchedHash = hash;
    watchedText.reset();
}

std::optional<std::string> watchedOwners()
{
    std::lock_guard lock(watchMutex);
    return watchedText;
}
#endif

std::string hook() noexcept
{
    if (!isSupportedGameBuild()) return "Unknown game build: the ray-traced scene has none of the game's models.";

    base = reinterpret_cast<std::uintptr_t>(game_code::image());
    for (const auto rva : VisibilityTestRvas)
        if (std::memcmp(reinterpret_cast<const void*>(base + rva), VisibilityTestStart, sizeof(VisibilityTestStart)))
            return "The visibility tests have unexpected code: the ray-traced scene has none of the game's models.";

    for (std::size_t i = 0; i < std::size(VisibilityTestRvas); ++i)
    {
        if (const auto status = game_code::hookAt(reinterpret_cast<void*>(base + VisibilityTestRvas[i]), Detours[i], originals[i]); status != MH_OK)
        {
            for (std::size_t j = 0; j < i; ++j) MH_RemoveHook(reinterpret_cast<void*>(base + VisibilityTestRvas[j]));
            return std::string("Hooking the visibility tests failed (") + MH_StatusToString(status) + "): the ray-traced scene has none of the game's models.";
        }
    }

    return "The visibility tests are hooked: the ray-traced scene takes the game's loaded models from its visibility manager." + engine_brush::hook(base);
}

void noteVegetationWind(const game_constants::VegetationMaterialConstants& material, std::uintptr_t baseTexture, std::uint32_t firstIndex,
    std::uint32_t indexCount) noexcept
{
    // A wave shader with a phase of 0 has a still material.
    if (!baseTexture || material.wave[0] == 0 || material.wave[1] <= 0) return;

    const scene_description::MaterialWind wind{{material.direction[0], material.direction[1], material.direction[2]}, material.direction[3], material.wave[0],
        material.wave[1], {material.rise[0], material.rise[1], material.rise[2]}};
    try
    {
        std::lock_guard lock(windMutex);
        const DrawnMesh mesh{baseTexture, firstIndex, indexCount};
        if (drawnWinds.size() < MaxDrawnWinds || drawnWinds.contains(mesh)) drawnWinds[mesh] = {wind, ++windSequence};
    }
    catch (...)
    {
    }
}

void setActive(bool on, std::span<const std::uint64_t> around) noexcept
{
    if (!on) active = false;
    else
    {
        std::lock_guard lock(snapshotMutex);
        if (std::ranges::equal(onlyAround, around))
        {
            active = true;
            return;
        }
    }

    // Off, or on for other models: the model files are read again.
    modelListFound = false;

    try
    {
        std::scoped_lock lock(snapshotMutex, publishMutex);
        knownModels.clear();
        unreadableTries.clear();
        pendingFiles.clear();
        latestInstances.clear();
        latestCharacters.clear();
        latestSways.clear();
        latestFresh = false;
        lastSnapshotFrame = 0;
        if (on) onlyAround.assign(around.begin(), around.end());
        active = on;
    }
    catch (...)
    {
    }

    try
    {
        std::lock_guard lock(windMutex);
        drawnWinds.clear();
    }
    catch (...)
    {
    }
}

void take(Snapshot& snapshot, const std::vector<gi_inputs::DrawnBones>& drawn)
{
    std::vector<PendingFile> files;
    std::vector<Sway> sways;
    {
        std::lock_guard lock(publishMutex);
        snapshot.instancesUpdated = latestFresh;
        if (latestFresh)
        {
            snapshot.instances = std::move(latestInstances);
            snapshot.characters = std::move(latestCharacters);
            sways = std::move(latestSways);
        }

        latestFresh = false;

        std::uint64_t bytes{};
        std::size_t taken{};
        while (taken < pendingFiles.size() && bytes < ParseBytesPerTake) bytes += pendingFiles[taken++].bytes.size();
        files.assign(std::make_move_iterator(pendingFiles.begin()), std::make_move_iterator(pendingFiles.begin() + taken));
        pendingFiles.erase(pendingFiles.begin(), pendingFiles.begin() + taken);
    }

    // The snapshot reads the bones at the frame's first visibility test, before the game animates them
    // for the frame it draws (measured 2026-10-24: in the helicopter, a lamp's shadow of Snake trailed his
    // moving arms and face). The bones the frame's draws had replace them: each draw's mesh found by its
    // model's place and its index range, its g_vsBone slots written through its bone group. The bones no
    // draw had are read again now, at the kick, which races the game's next frame.
    if (!snapshot.characters.empty())
    {
        std::vector<float> now;
        for (auto& character : snapshot.characters)
        {
            const auto skin = read<std::uintptr_t>(character.id + ModelSkin);
            const auto palette = skin && *skin ? read<std::uintptr_t>(*skin + SkinPalette) : std::nullopt;
            now.resize(character.palette.size());
            if (!palette || !*palette || !readRaw(now.data(), *palette, now.size() * sizeof(float))) continue;

            ++posesCompared;
            if (std::memcmp(now.data(), character.palette.data(), now.size() * sizeof(float)) == 0) continue;

            ++posesChanged;
            character.palette = now;
        }

        // Within 2 cm: the place is a product of the game's float matrices.
        constexpr float SamePlace = 0.02f;
        drawsNoted += drawn.size();
        for (const auto& mesh : drawn)
            for (auto& character : snapshot.characters)
            {
                const auto& t = character.transform;
                if (std::abs(t[3] - mesh.position[0]) > SamePlace || std::abs(t[7] - mesh.position[1]) > SamePlace
                    || std::abs(t[11] - mesh.position[2]) > SamePlace)
                    continue;

                const auto model = skinnedModels.find(character.hash);
                if (model == skinnedModels.end()) continue;

                const auto& parts = model->second->parts;
                const auto part = std::find_if(parts.begin(), parts.end(),
                    [&](const auto& candidate) { return candidate.firstIndex == mesh.firstIndex && candidate.indexCount == mesh.indexCount; });
                if (part == parts.end()) continue;

                ++drawsPlaced;
                character.drawnParts.resize(parts.size());
                character.drawnParts[static_cast<std::size_t>(part - parts.begin())] = true;
                for (std::size_t slot = 0; slot < part->boneGroup.size(); ++slot)
                {
                    const std::size_t bone = part->boneGroup[slot];
                    if ((bone + 1) * 12 > character.palette.size()) continue;

                    std::copy_n(mesh.bones.begin() + slot * 12, 12, character.palette.begin() + bone * 12);
                }

                ++meshesPosed;
                break;
            }
    }

    const auto reveal = currentReveal();
    for (const auto& file : files)
    {
        auto parsed = scene_description::describeModel(file.hash, file.bytes, file.source, reveal.has(file.hash));
        if (!parsed)
        {
            ++parseFailures;
            continue;
        }

        ++modelsParsed;
        shadowlessMeshes += parsed->dropped.size();
        if (parsed->bones) skinnedModels[parsed->hash] = parsed;
        if (file.source == Source::ObjectBrush && !parsed->bones)
        {
            VegetationModel vegetation;
            for (const auto& part : parsed->parts)
            {
                if (part.baseTexture) vegetation.meshes.push_back({part.baseTexture, part.firstIndex, part.indexCount});
                for (const auto& vertex : part.vertices) vegetation.top = std::max(vegetation.top, vertex[1]);
            }
            vegetationModels[parsed->hash] = std::move(vegetation);
        }
        snapshot.newModels.push_back(std::move(parsed));
    }

    // After the new models: a placement of a model read this take sways at once.
    if (!sways.empty()) swayVegetation(snapshot.instances, sways);
}

void forget(const std::vector<std::uint64_t>& hashes)
{
    if (hashes.empty()) return;

    std::lock_guard lock(snapshotMutex);
    for (const auto hash : hashes)
    {
        knownModels.erase(hash);
        skinnedModels.erase(hash);
    }
}

void noteTerrain(ID3D11DeviceContext* context, const game_constants::ObjectConstants& object, const game_constants::TerrainMaterialConstants& material) noexcept
{
    const std::uint64_t frame = game_loop::currentFrame() ? game_loop::currentFrame() : GetTickCount64() / 16;
    if (terrainFrame.exchange(frame, std::memory_order_relaxed) == frame) return;

    try
    {
        TerrainInputs inputs;
        ID3D11ShaderResourceView* views[2]{};
        context->VSGetShaderResources(0, 2, views);
        inputs.pages.Attach(views[0]);
        inputs.heights.Attach(views[1]);
        static_assert(sizeof(inputs.converter) == sizeof(material.pageTableConverter));
        std::memcpy(inputs.converter.data(), material.pageTableConverter, sizeof(inputs.converter));
        std::memcpy(inputs.scaleOffset.data(), &object.localParam[1], sizeof(inputs.scaleOffset));
        if (!inputs.pages || !inputs.heights) return;

        std::lock_guard lock(terrainMutex);
        terrainInputs = std::move(inputs);
    }
    catch (...)
    {
    }
}

std::optional<TerrainInputs> takeTerrain()
{
    std::lock_guard lock(terrainMutex);
    return std::exchange(terrainInputs, std::nullopt);
}

namespace
{
// The texture manager's texture handles (docs/DEVELOPMENT.md, "Scene objects", the texture manager); none when it
// cannot be read.
std::vector<std::uintptr_t> textureHandles()
{
    std::vector<std::uintptr_t> handles;
    if (!base) return handles;

    const auto manager = read<std::uintptr_t>(base + TextureManagerGlobal);
    if (!manager || !isA(*manager, TextureManagerVtable)) return handles;

    const auto capacity = read<std::uint32_t>(*manager + TextureCapacity);
    const auto begin = read<std::uintptr_t>(*manager + TextureNodes), end = read<std::uintptr_t>(*manager + TextureNodes + 8);
    if (!capacity || *capacity > MaxTextureRecords || !begin || !end || *end < *begin || (*end - *begin) / TextureNodeSize > *capacity) return handles;

    // The record array's start, from the first listed record whose handle gives its index.
    std::optional<std::uintptr_t> records;
    for (auto node = *begin; node < *end && !records; node += TextureNodeSize)
    {
        const auto record = read<std::uintptr_t>(node);
        if (!record || !*record || (*record >= *begin && *record < *begin + std::uintptr_t{*capacity} * TextureNodeSize)) continue;

        const auto handle = read<std::uintptr_t>(*record - NodeToRecord + RecordTexture);
        const auto index = handle && isA(*handle, TextureVtable) ? read<std::uint32_t>(*handle + TextureIndex) : std::nullopt;
        if (index && *index < *capacity) records = *record - NodeToRecord - std::uintptr_t{*index} * TextureRecordSize;
    }

    std::vector<std::uint8_t> array(std::size_t{*capacity} * TextureRecordSize);
    if (!records || !readRaw(array.data(), *records, array.size())) return handles;

    for (std::size_t at = 0; at + TextureRecordSize <= array.size(); at += TextureRecordSize)
    {
        std::uintptr_t handle{};
        std::memcpy(&handle, array.data() + at + RecordTexture, sizeof(handle));
        if (handle && isA(handle, TextureVtable)) handles.push_back(handle);
    }

    return handles;
}

// A texture handle's Direct3D texture, as the game binds it.
std::optional<std::uintptr_t> textureObject(std::uintptr_t handle)
{
    const auto resource = read<std::uintptr_t>(handle + TextureResource);
    const auto entry = resource ? read<std::uintptr_t>(*resource) : std::nullopt;
    return entry ? read<std::uintptr_t>(*entry + EntryTexture) : std::nullopt;
}

// The path hashes of the game's textures among `objects` (Direct3D textures as drawn), into `paths`; an object the
// manager does not list gets 0, so it is not looked for again.
void namePaths(const std::vector<std::uintptr_t>& objects, std::unordered_map<std::uintptr_t, std::uint64_t>& paths)
{
    if (objects.empty()) return;

    for (const auto object : objects) paths[object] = 0;
    for (const auto handle : textureHandles())
    {
        const auto object = textureObject(handle);
        if (!object) continue;

        const auto named = paths.find(*object);
        if (named == paths.end() || named->second) continue;

        named->second = read<std::uint64_t>(handle + TexturePath).value_or(0);
    }
}

void swayVegetation(std::vector<scene_description::ModelInstance>& instances, const std::vector<Sway>& sways)
{
    // Pointers the game may have freed and reused name their texture again now and then.
    if (++swayTakes % NamedTexturesKept == 0) texturePaths.clear();

    std::unordered_map<DrawnMesh, NotedWind, DrawnMeshHash> drawn;
    {
        std::lock_guard lock(windMutex);
        drawn = drawnWinds;
    }

    std::vector<std::uintptr_t> unnamed;
    for (const auto& [mesh, wind] : drawn)
        if (!texturePaths.contains(mesh.texture)) unnamed.push_back(mesh.texture);
    namePaths(unnamed, texturePaths);

    // The winds by the mesh each draw drew: its base texture's path and its index range.
    std::unordered_map<DrawnMesh, NotedWind, DrawnMeshHash> byPath;
    for (const auto& [mesh, noted] : drawn)
        if (const auto path = texturePaths.find(mesh.texture); path != texturePaths.end() && path->second)
        {
            auto& latest = byPath[{path->second, mesh.firstIndex, mesh.indexCount}];
            if (noted.sequence > latest.sequence) latest = noted;
        }

    // A model sways with the wind of its first mesh the game drew; one not drawn lately keeps still.
    std::unordered_map<std::uint64_t, std::optional<scene_description::MaterialWind>> windOfModel;
    std::uint32_t swayed{}, still{};
    for (const auto& sway : sways)
    {
        if (sway.instance >= instances.size()) continue;

        auto& instance = instances[sway.instance];
        const auto model = vegetationModels.find(instance.hash);
        if (model == vegetationModels.end()) continue;

        auto [found, isNew] = windOfModel.try_emplace(instance.hash);
        if (isNew)
            for (const auto& mesh : model->second.meshes)
                if (const auto wind = byPath.find(mesh); wind != byPath.end())
                {
                    found->second = wind->second.wind;
                    break;
                }
        if (!found->second)
        {
            ++still;
            continue;
        }

        instance.transform = scene_description::swayedByWind(instance.transform, scene_description::windOffset(*found->second, sway.phase), model->second.top);
        ++swayed;
    }

    lastSwayed = swayed;
    lastStill = still;
    lastWinds = static_cast<std::uint32_t>(byPath.size());
}
}

std::vector<std::uint64_t> texturePaths(const std::vector<std::uintptr_t>& objects)
{
    std::vector<std::uint64_t> paths(objects.size());
    if (!base || objects.empty()) return paths;

    try
    {
        std::unordered_map<std::uintptr_t, std::uint64_t> named;
        namePaths(objects, named);
        for (std::size_t i = 0; i < objects.size(); ++i) paths[i] = named[objects[i]];
    }
    catch (...)
    {
    }

    return paths;
}

std::vector<LoadedTexture> loadedTextures(const std::vector<std::uint64_t>& paths)
{
    std::vector<LoadedTexture> found;
    if (!base || paths.empty()) return found;

    try
    {
        const std::unordered_set<std::uint64_t> wanted(paths.begin(), paths.end());
        for (const auto handle : textureHandles())
        {
            const auto path = read<std::uint64_t>(handle + TexturePath);
            if (!path || !wanted.contains(*path)) continue;

            // Held, then looked up again: the game swaps a texture for a fuller one as its mips stream in,
            // and one swapped while it was taken is left for the next call.
            const auto texture = [&] { return textureObject(handle); };
            const auto object = texture();
            if (!object || !*object || !hold(reinterpret_cast<IUnknown*>(*object))) continue;

            Microsoft::WRL::ComPtr<IUnknown> held;
            held.Attach(reinterpret_cast<IUnknown*>(*object));
            LoadedTexture loaded{*path};
            if (texture() == object && SUCCEEDED(held.As(&loaded.texture))) found.push_back(std::move(loaded));
        }
    }
    catch (...)
    {
    }

    return found;
}

std::string poseTiming()
{
    const auto compared = posesCompared.exchange(0), changed = posesChanged.exchange(0);
    const auto noted = drawsNoted.exchange(0), placed = drawsPlaced.exchange(0), posed = meshesPosed.exchange(0);
    return "characters' bones: " + std::to_string(changed) + " of " + std::to_string(compared) + " palettes moved on since the snapshot; "
        + std::to_string(noted) + " skinned draws, " + std::to_string(placed) + " found their character and mesh, " + std::to_string(posed)
        + " meshes posed as drawn";
}

std::string status()
{
    if (!snapshots.load()) return "the game's scene: no snapshot yet";

    const auto windText = std::format("{} meshes with their material's wind; {} clumps swayed, {} still (their model not drawn yet)", lastWinds.load(),
        lastSwayed.load(), lastStill.load());

    return "the game's scene: " + std::to_string(lastInstances.load()) + " instances from " + std::to_string(lastOwners.load()) + " owners ("
        + std::to_string(lastOtherOwners.load()) + " of other kinds, " + std::to_string(lastLeftOut.load()) + " left out, "
        + std::to_string(lastHidden.load()) + " models the game hides, " + std::to_string(lastFadedOut.load()) + " faded out, "
        + std::to_string(lastHidingGroups.load())
        + " placed with mesh groups hidden, " + std::to_string(lastNotDrawn.load()) + " group instances the game does not draw, " + std::to_string(lastUnreadGroups.load()) + " groups whose instances could not be read), "
        + std::to_string(lastListedOnly.load()) + " rigid models from the model list alone, " + std::to_string(lastCharacters.load())
        + " characters of "
        + std::to_string(lastListedModels.load()) + " models listed" + (modelListFound.load() ? "" : " (no model list)") + ", "
        + std::to_string(snapshots.load()) + " snapshots; model files: " + std::to_string(filesRead.load()) + " rigid, "
        + std::to_string(skinnedFiles.load()) + " skinned, " + std::to_string(unreadableFiles.load()) + " unreadable, "
        + std::to_string(modelsParsed.load()) + " parsed, "
        + std::to_string(parseFailures.load()) + " failed, " + std::to_string(sharedFiles.load())
        + " asked for by the object brush and another source (roles from the first); " + std::to_string(shadowlessMeshes.load())
        + " meshes left out (no shadow or see-through, or a character's shadow stand-in); " + engine_brush::status() + "; vegetation wind: " + windText;
}
}
