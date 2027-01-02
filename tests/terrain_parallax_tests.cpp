#include "features/terrain_parallax/height_atlas.hpp"
#include "features/terrain_parallax/trail_stamp.hpp"

#include <cmath>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
// The precompiled shaders are BYTE arrays, which the headers above declare.
#include "phantom_shaders/terrain_parallax.hpp"
#include "phantom_shaders/terrain_parallax_near.hpp"
#include "phantom_shaders/terrain_sand_hs.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// The height atlas's file and the maps are read on the processor; the shaders are checked against the game's vertex shader.
namespace
{
using namespace phantom_fx;
using namespace phantom_fx::terrain_parallax;

void expect(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

void put(std::vector<std::uint8_t>& file, std::size_t offset, std::uint32_t value)
{
    std::memcpy(file.data() + offset, &value, sizeof(value));
}

// A DDS as tools/terrain_height writes it: R8_UNORM through a DX10 header, every mip, then the reliefs' trailer, material i
// i centimetres deep.
std::vector<std::uint8_t> atlasFile(std::uint32_t size, std::uint32_t mips, std::uint32_t format)
{
    std::size_t texels = 0;
    for (std::uint32_t mip = 0; mip < mips; ++mip) texels += std::size_t{size >> mip} * (size >> mip);

    std::vector<std::uint8_t> file(4 + 124 + 20 + texels + 4 + MaterialCount * sizeof(float));
    const std::size_t trailer = 4 + 124 + 20 + texels;
    put(file, trailer, 0x52584650);
    for (std::size_t i = 0; i < MaterialCount; ++i)
    {
        const float relief = 0.01f * static_cast<float>(i);
        std::memcpy(file.data() + trailer + 4 + i * sizeof(float), &relief, sizeof(relief));
    }
    put(file, 0, 0x20534444);
    put(file, 4, 124);
    put(file, 12, size);
    put(file, 16, size);
    put(file, 28, mips);
    put(file, 84, 0x30315844);
    put(file, 128, format);
    put(file, 132, 3);
    return file;
}

void readsTheAtlasFile()
{
    const auto file = atlasFile(AtlasSize, 13, 61);
    const auto layout = layoutOf(file);
    expect(layout.has_value(), "A whole atlas is read.");
    expect(layout->mips == 13 && layout->offsets[0] == 148, "Its top mip starts after the headers.");
    expect(layout->offsets[1] == 148 + std::size_t{AtlasSize} * AtlasSize, "Each mip follows the one above it.");
    expect(layout->offsets[12] + 1 + 4 + MaterialCount * sizeof(float) == file.size(), "The last mip is a texel, before the trailer.");
    expect(layout->reliefMetres[0] == 0.0f && layout->reliefMetres[15] == 0.01f * 15.0f, "Each material's relief is read from the trailer.");

    expect(!layoutOf(atlasFile(AtlasSize, 12, 61)), "An atlas without its whole mip chain is refused.");
    expect(!layoutOf(atlasFile(AtlasSize, 13, 28)), "An atlas in another format is refused.");
    expect(!layoutOf(atlasFile(2048, 12, 61)), "An atlas of another size is refused.");
    auto cut = atlasFile(AtlasSize, 13, 61);
    cut.pop_back();
    expect(!layoutOf(cut), "A file cut short is refused.");
    auto unmarked = atlasFile(AtlasSize, 13, 61);
    unmarked[unmarked.size() - 4 - MaterialCount * sizeof(float)] = 0;
    expect(!layoutOf(unmarked), "A file without the reliefs' trailer is refused.");
    auto deep = atlasFile(AtlasSize, 13, 61);
    const float tooDeep = 2.0f;
    std::memcpy(deep.data() + deep.size() - sizeof(float), &tooDeep, sizeof(tooDeep));
    expect(!layoutOf(deep), "A relief deeper than a metre is refused.");
}

void knowsEachMap()
{
    for (const auto& map : knownMaps())
    {
        expect(mapOf(map.worldScale.data(), map.worldOffset.data()) == &map, std::string(map.file) + " is found by its terrain.");
    }

    for (const auto& map : knownMaps())
        expect((map.sandMaterials != 0) == (std::string_view(map.file) == "afgh.dds"), "Only Afghanistan's dune sand deforms.");

    const float elsewhere[3]{1.0f, 2.0f, 3.0f};
    expect(mapOf(elsewhere, elsewhere) == nullptr, "A terrain without heights is left to the game.");
}

// The trail heightfield as the shader samples it: the texel nearest a world position, wrapped.
float trailAt(const std::vector<float>& depths, float centreX, float centreZ, float x, float z)
{
    const auto texel = [](float world, float centre)
    {
        const int index = static_cast<int>(std::floor((world - centre) / TrailMetres * TrailSize + 0.5f * TrailSize - 0.5f));
        return ((index % static_cast<int>(TrailSize)) + static_cast<int>(TrailSize)) % static_cast<int>(TrailSize);
    };
    return depths[static_cast<std::size_t>(texel(z, centreZ)) * TrailSize + texel(x, centreX)];
}

std::vector<float> flatSand()
{
    return std::vector<float>(static_cast<std::size_t>(TrailSize) * TrailSize, 0.0f);
}

void pressesTheSand()
{
    const float centreX = 2.0f, centreZ = 1.0f;
    const TrailContact limb{.ax = 5.0f, .az = -3.0f, .bx = 5.4f, .bz = -3.0f, .pressA = 0.08f, .pressB = 0.08f, .halfWidth = 0.1f};
    auto depths = flatSand();
    TrailBounds bounds{};
    expect(pressTrail(depths, centreX, centreZ, limb, bounds), "A limb in the sand changes it.");
    expect(bounds.left < bounds.right && bounds.top < bounds.bottom && !bounds.full, "It reports the texels it changed.");
    for (const float x : {5.0f, 5.2f, 5.4f}) expect(trailAt(depths, centreX, centreZ, x, -3.0f) > 0.06f, "The sand is pressed along the whole limb.");
    expect(trailAt(depths, centreX, centreZ, 5.2f, -3.0f + 0.14f) < 0.0f, "Its rim stands above the ground.");
    expect(trailAt(depths, centreX, centreZ, 10.0f, -3.0f) == 0.0f, "The sand away from it is untouched.");

    TrailBounds again{};
    expect(!pressTrail(depths, centreX, centreZ, limb, again), "Lying still digs no further.");
    auto raised = limb;
    raised.pressA = raised.pressB = -0.02f;
    raised.ax += 3.0f;
    raised.bx += 3.0f;
    expect(!pressTrail(depths, centreX, centreZ, raised, again), "A limb above the sand leaves it alone.");

    // A limb at the right edge reaches the left one.
    auto wrapped = flatSand();
    const float edge = centreX + 0.5f * TrailMetres;
    TrailBounds wrappedBounds{};
    pressTrail(wrapped, centreX, centreZ, {edge - 0.05f, centreZ, edge + 0.05f, centreZ, 0.08f, 0.08f, 0.1f}, wrappedBounds);
    expect(trailAt(wrapped, centreX, centreZ, centreX - 0.5f * TrailMetres + 0.03f, centreZ) > 0.02f, "A press wraps around the trail buffer's edge.");
    expect(wrappedBounds.full, "A wrapped press asks for the whole buffer.");
}

// Snake's joints as measured in the game, facing +x, on ground rising `slope` a metre along x.
BodyPose bodyAt(float x, bool isProne, float slope = 0.0f)
{
    static std::uint32_t animation{};
    BodyPose pose{.root = {x, slope * x, 0.0f}, .animation = ++animation};
    if (isProne)
        pose.joints = {{{0.0f, 0.18f, 0.0f}, {0.15f, 0.193f, 0.0f}, {0.55f, 0.051f, -0.22f}, {0.73f, 0.037f, -0.03f}, {0.37f, 0.057f, 0.33f},
            {0.54f, 0.036f, 0.14f}, {-0.1f, 0.13f, -0.08f}, {-0.52f, 0.09f, -0.09f}, {-0.95f, 0.188f, -0.12f}, {-1.1f, 0.092f, -0.11f},
            {-0.09f, 0.18f, 0.1f}, {-0.35f, 0.073f, 0.42f}, {-0.65f, 0.068f, 0.1f}, {-0.83f, 0.058f, 0.13f}, {0.46f, 0.257f, 0.05f},
            {0.45f, 0.29f, -0.12f}, {0.36f, 0.31f, 0.21f}}};
    else
        pose.joints = {{{0.0f, 1.0f, 0.0f}, {0.0f, 1.15f, 0.0f}, {0.0f, 1.12f, -0.25f}, {0.1f, 0.9f, -0.25f}, {0.0f, 1.12f, 0.25f}, {0.1f, 0.9f, 0.25f},
            {0.0f, 0.9f, -0.1f}, {0.03f, 0.53f, -0.1f}, {0.0f, 0.11f, -0.1f}, {0.15f, 0.02f, -0.1f}, {0.0f, 0.9f, 0.1f}, {0.03f, 0.53f, 0.1f},
            {0.0f, 0.11f, 0.1f}, {0.15f, 0.02f, 0.1f}, {0.0f, 1.44f, 0.0f}, {0.0f, 1.38f, -0.19f}, {0.0f, 1.37f, 0.19f}}};
    for (auto& joint : pose.joints)
    {
        joint[1] += slope * (x + joint[0]);
        joint[0] += x;
    }

    return pose;
}

void followsTheBody()
{
    constexpr float Frame = 1.0f / 60.0f;
    const auto press = [](std::vector<float>& depths, const std::vector<TrailContact>& contacts)
    {
        TrailBounds bounds{};
        for (const auto& contact : contacts) pressTrail(depths, 0.0f, 0.0f, contact, bounds);
    };

    // Standing, each foot prints on its own and nothing else of him does.
    BodyTrail standing;
    expect(standing.update(bodyAt(0.0f, false), Frame).empty(), "The first pose only starts the trail.");
    auto sand = flatSand();
    press(sand, standing.update(bodyAt(0.001f, false), Frame)); // Breathing
    expect(trailAt(sand, 0.0f, 0.0f, 0.1f, -0.1f) > 0.03f && trailAt(sand, 0.0f, 0.0f, 0.1f, 0.1f) > 0.03f, "Both planted feet print.");
    expect(trailAt(sand, 0.0f, 0.0f, 0.1f, 0.0f) <= 0.0f, "The sand between his feet is not pressed.");

    // A swinging foot, here both at a walk's pace, leaves nothing.
    expect(standing.update(bodyAt(0.03f, false), Frame).empty(), "A moving foot does not drag through the sand.");
    auto slid = bodyAt(0.06f, false);
    standing.update(slid, Frame);
    for (auto& joint : slid.joints) joint[0] += 0.001f;
    expect(standing.update(slid, Frame).empty(), "Nor does it while the game only slides the pose along.");

    // A crawl presses a furrow as long as the way crawled, as wide as the body.
    BodyTrail crawling;
    auto furrow = flatSand();
    for (int i = 0; i <= 360; ++i) press(furrow, crawling.update(bodyAt(0.008f * static_cast<float>(i), true), Frame));
    for (float x = 0.0f; x < 2.9f; x += 0.05f)
        expect(trailAt(furrow, 0.0f, 0.0f, x, 0.0f) > 0.03f, "A crawl leaves an unbroken furrow.");
    expect(trailAt(furrow, 0.0f, 0.0f, 1.5f, 0.12f) > 0.02f, "The furrow is as wide as the torso.");
    expect(trailAt(furrow, 0.0f, 0.0f, 1.5f, 0.33f) > 0.02f, "His elbow drags a groove beside it.");
    for (const float depth : furrow) expect(depth <= TrailSink && depth >= -TrailRise, "The sand stays within its bounds.");

    // Crawling at speed the game lifts his torso and thighs, and they and his boots still drag.
    BodyTrail fast;
    std::vector<TrailContact> dragged;
    auto wake = flatSand();
    for (int i = 0; i <= 100; ++i)
    {
        auto pose = bodyAt(0.02f * static_cast<float>(i), true);
        pose.joints[static_cast<std::size_t>(Joint::Hips)][1] = 0.4f;
        for (const auto joint : {Joint::Chest, Joint::Neck, Joint::LeftShoulder, Joint::RightShoulder, Joint::LeftThigh, Joint::RightThigh})
            pose.joints[static_cast<std::size_t>(joint)][1] = 0.37f;
        dragged = fast.update(pose, Frame);
        press(wake, dragged);
    }
    for (float x = 0.1f; x < 2.0f; x += 0.05f)
        for (const float z : {-0.1f, 0.0f, 0.1f}) expect(trailAt(wake, 0.0f, 0.0f, x, z) > 0.01f, "A fast crawl leaves a furrow the torso's width.");
    const auto torso = std::max_element(dragged.begin(), dragged.end(), [](const auto& a, const auto& b) { return a.halfWidth < b.halfWidth; });
    expect(torso->pressA <= 0.02f && torso->pressB <= 0.02f, "The lifted torso only grazes the sand.");
    const auto toe = bodyAt(2.0f, true).joints[static_cast<std::size_t>(Joint::RightToe)];
    expect(std::any_of(dragged.begin(), dragged.end(), [&](const auto& contact) { return contact.bx == toe[0] && contact.bz == toe[2]; }),
        "A fast crawl drags the boots.");

    // On a slope the ground under his feet and chest is not at his origin's height.
    BodyTrail climbing;
    std::vector<TrailContact> last;
    for (int i = 0; i <= 360; ++i) last = climbing.update(bodyAt(0.008f * static_cast<float>(i), true, 0.4f), Frame);
    expect(!last.empty(), "He presses the sand on a slope.");
    for (const auto& contact : last)
        expect(std::max(contact.pressA, contact.pressB) < 0.12f, "The slope is not taken for a body sunk in the ground.");

    expect(crawling.update(bodyAt(100.0f, true), Frame).empty(), "A warp presses nothing on the way.");
}

void followsTheHorse()
{
    constexpr float Frame = 1.0f / 60.0f;
    const auto horseAt = [](float x, float planted)
    {
        return HorsePose{.root = {x, 0.0f, 0.0f},
            .hooves = {{{planted + 1.0f, 0.06f, 0.14f}, {2.0f * x + 1.0f, 0.3f, -0.14f}, {2.0f * x - 0.5f, 0.1f, 0.22f}, {planted - 0.5f, 0.07f, -0.22f}}},
            .animation = static_cast<std::uint32_t>(1000.0f * x) + 1};
    };

    HorseTrail galloping;
    galloping.update(horseAt(0.0f, 0.0f), Frame);
    const auto contacts = galloping.update(horseAt(0.1f, 0.0f), Frame); // 6 m/s
    expect(contacts.size() == 2, "Only the planted hooves press the sand.");
    for (const auto& contact : contacts) expect(contact.ax == contact.bx && contact.az == contact.bz, "A hoof leaves a print, not a streak.");
    expect(galloping.update(horseAt(0.3f, 0.06f), 2.0f * Frame).empty(), "A hoof that slips in its stance leaves no second print.");
    galloping.update(horseAt(0.4f, 1.0f), Frame);
    expect(galloping.update(horseAt(0.5f, 1.0f), Frame).size() == 2, "The next step leaves its own.");

    auto rider = bodyAt(0.1f, false);
    rider.root[1] = 1.4f;
    expect(isRiding(rider, horseAt(0.0f, 0.0f)), "A model at the saddle rides.");
    expect(!isRiding(bodyAt(0.1f, false), horseAt(0.0f, 0.0f)), "One standing beside the horse does not.");
}

void marksThePressedCells()
{
    std::vector<float> depths(static_cast<std::size_t>(TrailSize) * TrailSize, 0.0f);
    std::vector<std::uint8_t> cells(static_cast<std::size_t>(PressedSize) * PressedSize, 0);
    const auto marked = [&] { return std::count(cells.begin(), cells.end(), std::uint8_t{255}); };

    markPressed(depths, {0, 0, 64, 64, false}, cells);
    expect(marked() == 0, "Untouched sand has no pressed cell.");
    depths[100 * TrailSize + 100] = 0.05f;
    markPressed(depths, {100, 100, 101, 101, false}, cells);
    expect(marked() == 9 && cells[12 * PressedSize + 12] == 255 && cells[11 * PressedSize + 13] == 255, "A track marks its cell and the eight around it.");
    depths[0] = -0.01f;
    markPressed(depths, {0, 0, 0, 0, true}, cells);
    expect(cells[0] == 255 && cells[PressedSize * PressedSize - 1] == 255, "A rim at the corner marks the cells across the wrapped edge.");
}

// NewTerrain_PackedMaterial_vs's output (its disassembly): each register the replacement's inputs must read from.
struct Element
{
    std::string_view semantic;
    UINT index, registerIndex;
};
constexpr Element GameOutput[]{
    {"TEXCOORD", 0, 0}, {"TEXCOORD", 1, 1}, {"TEXCOORD", 2, 1}, {"TEXCOORD", 5, 2}, {"TEXCOORD", 6, 3}, {"TEXCOORD", 7, 4}, {"SV_Position", 0, 5}};

void readsTheGameVertexShader(const void* code, std::size_t size, const std::string& name)
{
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    expect(SUCCEEDED(D3DReflect(code, size, IID_PPV_ARGS(reflection.GetAddressOf()))), name + " reflects.");

    D3D11_SHADER_DESC desc{};
    reflection->GetDesc(&desc);
    expect(desc.InputParameters == std::size(GameOutput), name + " takes every output of the game's vertex shader.");
    for (UINT i = 0; i < desc.InputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC input{};
        reflection->GetInputParameterDesc(i, &input);
        const auto& expected = GameOutput[i];
        expect(input.SemanticName == expected.semantic && input.SemanticIndex == expected.index && input.Register == expected.registerIndex,
            name + ": input " + std::to_string(i) + " is in the game's register.");
    }
}
}

int main()
{
    try
    {
        readsTheAtlasFile();
        knowsEachMap();
        pressesTheSand();
        followsTheBody();
        followsTheHorse();
        readsTheGameVertexShader(g_terrain_parallax, sizeof(g_terrain_parallax), "terrain.ps.hlsl");
        readsTheGameVertexShader(g_terrain_parallax_near, sizeof(g_terrain_parallax_near), "terrain_near.ps.hlsl");
        readsTheGameVertexShader(g_terrain_sand_hs, sizeof(g_terrain_sand_hs), "sand.hs.hlsl");
        marksThePressedCells();
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cout << "Terrain parallax tests passed.\n";
    return 0;
}
