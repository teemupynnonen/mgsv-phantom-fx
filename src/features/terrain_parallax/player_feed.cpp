#include "features/terrain_parallax/player_feed.hpp"

#include "game_code.hpp"
#include "game_memory.hpp"

#include <algorithm>
#include <cmath>

namespace phantom_fx::terrain_parallax
{
namespace
{
using game_memory::read;
using game_memory::readRaw;

// The script variables' block, and where in it vars.playerPosX to Z are (docs/DEVELOPMENT.md, "Where the player is").
constexpr std::uintptr_t VarsRva = 0x2C16920;
constexpr std::size_t VarPlayerPosition = 0xEC;
// Its registration's "mov r8, [VarsRva]; add r8, offset".
constexpr unsigned char PositionCode[]{0x4C, 0x8B, 0x05, 0x0D, 0xE4, 0x27, 0x02, 0x49, 0x81, 0xC0, 0xEC, 0x00, 0x00, 0x00};
const game_code::Expected Checked[]{{0x99850C, PositionCode}};

// The game's model lists and a skinned model's fields, as engine_scene.cpp reads them (docs/DEVELOPMENT.md, "Characters").
constexpr std::uintptr_t FirstRegistryGlobal = 0x2B73298, ModelTypeGlobal = 0x29E51B4, ModelVtable = 0x20F4D90;
constexpr std::size_t RegistryNext = 0, RegistryLists = 0x30, ListLast = 8, ObjectNext = 0x10;
constexpr std::uint32_t MaxTypes = 256, MaxRegistries = 16, MaxListedModels = 1 << 16;
constexpr std::size_t ModelMatrix = 0x40, ModelBoneCount = 0xF8, ModelResource = 0x118, ModelSkin = 0x188, ModelHiddenPasses = 0x1A4, SkinPalette = 0x78,
    ResourceFile = 0x60;
constexpr std::uint32_t HiddenFromEveryPass = 0xFFFFFFFF, FmdlMagic = 0x4C444D46;
constexpr std::uint16_t MaxBones = 1024, BonesBlock = 0, NamesBlock = 22;
constexpr float SamePlace = 0.3f; // His body stands on the variables' position, give or take a frame's movement
constexpr int SearchEvery = 30; // Frames between searches of the lists while he is not found

// Each Joint's bone by its name's StrCode64: the same in Snake's and the soldiers' bodies.
constexpr std::array<std::uint64_t, JointCount> BoneNames{0xED0636C5B26B, 0xA8F432A17E1C, 0x539B31E2DE16, 0x9CF53E2D77E5, 0xBF0B369E5A87, 0xB49C38B1433C,
    0x5DA9105E9374, 0x87EF930EA456, 0x05B7526543BC, 0xE22B77E95E39, 0x905517CCA10B, 0x6A618FA9C6D2, 0x196BE8FC65E7, 0xE6AE47E80DB1, 0xA81EAC42FF22,
    0x5A22BFD2403F, 0xF0F4A5C49657};

// The horse's hooves, front then hind.
constexpr std::array<std::uint64_t, 4> HoofNames{0xA730AD012AC7, 0xBDC7399963B3, 0x58A6DC95CBBA, 0xD3F2AF2E3B90};
constexpr float HorseReach = 30.0f; // Half the trail buffer's side, less his own length

// A model the trail follows, and the joints of it that reach the ground.
template<std::size_t N> struct Followed
{
    std::uintptr_t model{}, resource{};
    std::array<std::uint16_t, N> bones{};
    std::array<std::array<float, 3>, N> bind{}; // Where each joint is in the model's file
    int untilSearch{};
    std::array<std::array<float, 3>, N> posed{}; // The joints in the model's space, last seen
    std::uint32_t animation{};
};
Followed<JointCount> snake;
Followed<4> horse;

std::uintptr_t pointerAt(std::uintptr_t from) noexcept
{
    return read<std::uintptr_t>(from).value_or(0);
}

// The joints' bones in the model's file; false when it lacks one, as a prop or a head of its own does.
template<std::size_t N> bool findJoints(Followed<N>& found, const std::array<std::uint64_t, N>& wanted) noexcept
{
    struct Block
    {
        std::uint16_t type{}, count{};
        std::uint32_t offset{};
    };
    const auto file = pointerAt(found.resource + ResourceFile);
    if (!file || read<std::uint32_t>(file) != FmdlMagic) return false;

    const auto blocksAt = read<std::uint64_t>(file + 8);
    const auto blockCount = read<std::uint32_t>(file + 32), dataAt = read<std::uint32_t>(file + 40);
    if (!blocksAt || !blockCount || !dataAt || *blockCount > 64) return false;

    Block bones{}, names{};
    for (std::uint32_t i = 0; i < *blockCount; ++i)
    {
        const auto block = read<Block>(file + *blocksAt + sizeof(Block) * i);
        if (!block) return false;
        if (block->type == BonesBlock) bones = *block;
        if (block->type == NamesBlock) names = *block;
    }

    std::size_t matched = 0;
    for (std::uint16_t i = 0; i < std::min(bones.count, MaxBones); ++i)
    {
        const auto at = file + *dataAt + bones.offset + 48ull * i;
        const auto name = read<std::uint16_t>(at);
        if (!name || *name >= names.count) return false;

        const auto hash = read<std::uint64_t>(file + *dataAt + names.offset + 8ull * *name);
        const auto joint = std::find(wanted.begin(), wanted.end(), hash.value_or(0));
        if (joint == wanted.end()) continue;

        const auto index = static_cast<std::size_t>(joint - wanted.begin());
        const auto bind = read<std::array<float, 3>>(at + 32);
        if (!bind) return false;
        found.bones[index] = i;
        found.bind[index] = *bind;
        ++matched;
    }

    return matched == N;
}

// Whether `model` is still a shown model within `reach` of `place`.
bool standsNear(std::uintptr_t model, std::uintptr_t vtable, const std::array<float, 3>& place, float reach) noexcept
{
    if (!game_memory::isA(model, vtable) || read<std::uint32_t>(model + ModelHiddenPasses).value_or(HiddenFromEveryPass) == HiddenFromEveryPass) return false;

    const auto at = read<std::array<float, 3>>(model + ModelMatrix + 12 * sizeof(float));
    return at && std::hypot(at->at(0) - place[0], at->at(2) - place[2]) < reach && std::abs(at->at(1) - place[1]) < std::max(reach, 2.5f);
}

template<std::size_t N>
bool find(Followed<N>& found, const std::array<std::uint64_t, N>& names, std::uintptr_t base, const std::array<float, 3>& place, float reach) noexcept
{
    const auto type = read<std::uint32_t>(base + ModelTypeGlobal).value_or(0);
    if (!type || type > MaxTypes) return false;

    std::uint32_t listed = 0;
    auto registry = pointerAt(base + FirstRegistryGlobal);
    for (std::uint32_t r = 0; registry && r < MaxRegistries; ++r, registry = pointerAt(registry + RegistryNext))
    {
        const auto lists = pointerAt(registry + RegistryLists);
        const auto list = lists ? pointerAt(lists + 8ull * (type - 1)) : 0;
        for (auto model = list ? pointerAt(list + ListLast) : 0; model && game_memory::isA(model, base + ModelVtable) && listed < MaxListedModels;
             model = pointerAt(model + ObjectNext), ++listed)
        {
            if (read<std::uint16_t>(model + ModelBoneCount).value_or(0) < N || !standsNear(model, base + ModelVtable, place, reach)) continue;

            found.model = model;
            found.resource = pointerAt(model + ModelResource);
            if (found.resource && findJoints(found, names)) return true;
        }
    }

    return false;
}

// The followed model's origin and joints in the world this frame, looking for the model again when it is gone.
template<std::size_t N>
bool follow(Followed<N>& followed, const std::array<std::uint64_t, N>& names, float reach, std::array<float, 3>& root,
    std::array<std::array<float, 3>, N>& joints) noexcept
{
    static const bool known = game_code::matches(Checked);
    if (!known) return false;

    const auto base = reinterpret_cast<std::uintptr_t>(game_code::image());
    const auto vars = pointerAt(base + VarsRva);
    const auto place = vars ? read<std::array<float, 3>>(vars + VarPlayerPosition) : std::nullopt;
    if (!place) return false;

    if (!followed.model || !standsNear(followed.model, base + ModelVtable, *place, reach)
        || pointerAt(followed.model + ModelResource) != followed.resource)
    {
        followed.model = 0;
        if (followed.untilSearch-- > 0) return false;

        followed.untilSearch = SearchEvery;
        if (!find(followed, names, base, *place, reach))
        {
            followed.model = 0;
            return false;
        }
        followed.untilSearch = 0;
    }

    float matrix[16]{};
    const auto skin = pointerAt(followed.model + ModelSkin);
    const auto palette = skin ? pointerAt(skin + SkinPalette) : 0;
    if (!palette || !readRaw(matrix, followed.model + ModelMatrix, sizeof(matrix))) return false;

    root = {matrix[12], matrix[13], matrix[14]};
    std::array<std::array<float, 3>, N> posed{};
    for (std::size_t j = 0; j < N; ++j)
    {
        // The palette has the bind pose taken out: it moves the joint's place in the file to its place in the model.
        float bone[12]{};
        if (!readRaw(bone, palette + sizeof(bone) * followed.bones[j], sizeof(bone))) return false;

        const auto& bind = followed.bind[j];
        auto& local = posed[j];
        for (int row = 0; row < 3; ++row) local[row] = bone[row * 4] * bind[0] + bone[row * 4 + 1] * bind[1] + bone[row * 4 + 2] * bind[2] + bone[row * 4 + 3];
        for (int axis = 0; axis < 3; ++axis)
        {
            joints[j][axis] = matrix[axis] * local[0] + matrix[4 + axis] * local[1] + matrix[8 + axis] * local[2] + matrix[12 + axis];
            if (!(std::abs(joints[j][axis] - root[axis]) < 5.0f)) return false; // Not posed yet
        }
    }
    if (posed != followed.posed)
    {
        followed.posed = posed;
        ++followed.animation;
    }

    return true;
}
}

std::optional<BodyPose> readPlayerBody() noexcept
{
    BodyPose pose;
    if (!follow(snake, BoneNames, SamePlace, pose.root, pose.joints)) return std::nullopt;

    pose.animation = snake.animation;
    return pose;
}

std::optional<HorsePose> readHorse() noexcept
{
    HorsePose pose;
    if (!follow(horse, HoofNames, HorseReach, pose.root, pose.hooves)) return std::nullopt;

    pose.animation = horse.animation;
    return pose;
}
}
