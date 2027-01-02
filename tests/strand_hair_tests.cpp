#include "features/strand_hair/body.hpp"
#include "features/strand_hair/comb.hpp"
#include "features/strand_hair/debug_mesh.hpp"
#include "features/strand_hair/groom.hpp"
#include "features/strand_hair/guides.hpp"
#include "features/strand_hair/painted.hpp"
#include "features/strand_hair/shading.hpp"
#include "features/strand_hair/stations.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
using namespace phantom_fx::strand_hair;

void expect(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

bool close(float a, float b, float tolerance = 1e-4f)
{
    return std::abs(a - b) <= tolerance;
}

struct CardData
{
    std::vector<Vec3> positions{{0, 0, 0}, {0.1f, 0, 0}, {0, 0.2f, 0}, {0.1f, 0.2f, 0}};
    std::vector<Vec2> uvs{{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    std::vector<std::uint32_t> indices{0, 1, 2, 1, 3, 2};

    CardMesh mesh(std::uint16_t id = 0) const
    {
        return CardMesh{.mesh = id, .positions = positions, .uvs = uvs, .indices = indices};
    }
};

struct ImageData
{
    std::uint32_t width{}, height{};
    std::vector<std::uint8_t> rgba;

    AlphaImage image() const
    {
        return AlphaImage{.width = width, .height = height, .rgba = rgba};
    }
};

// Three vertical hair strands painted on the card, cut off at `tipV`; `fromTop` puts their roots at v = 1.
ImageData stripedImage(bool fromTop)
{
    constexpr std::uint32_t Width = 64, Height = 64;
    ImageData image{Width, Height, std::vector<std::uint8_t>(std::size_t{Width} * Height * 4)};
    for (std::uint32_t y = 0; y < Height; ++y)
        for (std::uint32_t x = 0; x < Width; ++x)
        {
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(Height);
            const bool inBand = fromTop ? v >= 0.4f : v <= 0.6f;
            const bool inStrand = (x >= 10 && x < 15) || (x >= 30 && x < 35) || (x >= 50 && x < 55);
            auto& pixel = image.rgba[(static_cast<std::size_t>(y) * Width + x) * 4];
            if (inBand && inStrand)
            {
                pixel = 255;
                image.rgba[(static_cast<std::size_t>(y) * Width + x) * 4 + 1] = 255;
                image.rgba[(static_cast<std::size_t>(y) * Width + x) * 4 + 2] = 255;
                image.rgba[(static_cast<std::size_t>(y) * Width + x) * 4 + 3] = 255;
            }
        }
    return image;
}

// The head's side of the card, below its lower edge.
const std::vector<Vec3> Below{{0.05f, -0.05f, 0}};
const std::vector<Vec3> Above{{0.05f, 0.25f, 0}};

Settings flatSettings()
{
    Settings settings;
    settings.strands = 200;
    settings.pointsPerStrand = 8;
    settings.spread = 0;
    return settings;
}

void tracesTheHairPaintedOnACard()
{
    const CardData card;
    const auto image = stripedImage(false);
    const std::array cards{card.mesh(18)};
    const auto settings = flatSettings();
    const auto groom = extract(cards, image.image(), Below, settings);
    expect(groom.usedTexture && groom.cards == 1 && groom.strands.size() == settings.strands, "The card's hair is covered with strands.");
    expect(groom.points.size() == groom.strands.size() * settings.pointsPerStrand, "Every strand has its points.");
    for (const auto& strand : groom.strands)
    {
        const auto& root = groom.points[strand.firstPoint];
        const auto& tip = groom.points[strand.firstPoint + strand.pointCount - 1];
        expect(strand.mesh == 18 && strand.sourceTriangle < 2, "A strand names the mesh and triangle it was found on.");
        expect(root[1] < 0.02f && tip[1] > 0.09f && tip[1] < 0.14f, "Wherever it was found, a strand runs from one end of the hair to the other.");
        expect(std::abs(root[0] - tip[0]) < 0.01f && close(root[2], 0) && close(tip[2], 0), "It follows the painted hair on the card.");
        expect(strand.color[0] > 0.3f && strand.tipColor[0] > 0.3f, "Strands take their colour from the card's texture.");
    }

    const auto again = extract(cards, image.image(), Below, settings);
    expect(again.points == groom.points, "The same seed makes the same points.");
    expect(extract(cards, {}, Below, settings).strands.empty(), "Without a texture there is no hair to trace.");
}

void rootsStrandsAtTheScalp()
{
    const CardData card;
    const auto image = stripedImage(false);
    const std::array cards{card.mesh()};
    const auto groom = extract(cards, image.image(), Above, flatSettings());
    expect(!groom.strands.empty(), "The card yields strands.");
    for (const auto& strand : groom.strands)
        expect(groom.points[strand.firstPoint][1] > groom.points[strand.firstPoint + strand.pointCount - 1][1] + 0.05f,
            "With the head above the card, strands hang from its upper end.");
}

// As most of the crown's cards: no edge of the card is opaque.
void findsHairThatTouchesNoEdge()
{
    const CardData card;
    ImageData image{128, 128, std::vector<std::uint8_t>(128u * 128u * 4, 0)};
    for (int i = 0; i < 70; ++i)
        for (int w = 0; w < 5; ++w) image.rgba[(static_cast<std::size_t>(30 + i) * 128 + 30 + i + w) * 4 + 3] = 255;
    const std::array cards{card.mesh()};
    const auto groom = extract(cards, image.image(), Below, flatSettings());
    expect(groom.strands.size() > 80, "Hair in the middle of a card is found.");
    for (const auto& strand : groom.strands)
    {
        const float across = strand.tipUv[0] - strand.rootUv[0], up = strand.tipUv[1] - strand.rootUv[1];
        expect(up > 0.25f && std::abs(across - up) < 0.12f, "A strand follows hair painted at an angle.");
    }
}

void spreadsStrandsOffTheCard()
{
    const CardData card;
    const auto image = stripedImage(false);
    const std::array cards{card.mesh()};
    auto settings = flatSettings();
    settings.spread = 0.01f;
    float most = 0;
    for (const auto& point : extract(cards, image.image(), Below, settings).points) most = std::max(most, std::abs(point[2]));
    expect(most > 0.005f && most <= settings.spread + 1e-5f, "Strands leave the card by no more than the spread.");
}

// A lock that narrows to a point, as those over the forehead.
void followsALockToItsTip()
{
    const CardData card;
    ImageData image{64, 64, std::vector<std::uint8_t>(64u * 64u * 4, 0)};
    for (int y = 0; y < 60; ++y)
        for (int x = 0; x < 64; ++x)
        {
            const float inside = 1 + 10 * (1 - static_cast<float>(y) / 60) - std::abs(static_cast<float>(x) - 32);
            image.rgba[(static_cast<std::size_t>(y) * 64 + x) * 4 + 3] = static_cast<std::uint8_t>(255 * std::clamp(inside, 0.0f, 1.0f));
        }
    const std::array cards{card.mesh()};
    auto settings = flatSettings();
    settings.beyond = {-1, 0.05f, -1};
    const auto reaching = [&](float pull) {
        settings.pull = pull;
        const auto groom = extract(cards, image.image(), Below, settings);
        return std::ranges::count_if(groom.strands, [&](const Strand& strand) { return groom.points[strand.firstPoint + strand.pointCount - 1][1] > 0.17f; });
    };
    expect(reaching(0.7f) > reaching(0) && reaching(0.7f) > 150, "Drawn to where the paint is solid, strands run on into the lock's tip.");

    settings.beyond = {-1, 1, -1};
    expect(extract(cards, image.image(), Below, settings).strands.empty(), "Only hair beyond the given corner is taken.");
}

void growsABeardDownItsCards()
{
    const CardData card;
    const ImageData image{128, 128, std::vector<std::uint8_t>(128u * 128u * 4, 255)};
    const std::array cards{card.mesh()};
    const UvBox all{{0, 0}, {1.01f, 1.01f}}, none{{0.9f, 0.9f}, {1, 1}};
    BeardSettings settings;
    settings.strands = 300;
    const auto groom = extractBeard(cards, image.image(), all, Below, settings);
    expect(groom.strands.size() == settings.strands, "An opaque card is covered with beard.");
    for (const auto& strand : groom.strands)
    {
        const float across = strand.tipUv[0] - strand.rootUv[0], down = strand.tipUv[1] - strand.rootUv[1];
        expect(down > 0 && std::abs(across) < down, "A beard's strands grow down the texture.");
        const auto &root = groom.points[strand.firstPoint], &tip = groom.points[strand.firstPoint + strand.pointCount - 1];
        const float far = std::hypot(tip[0] - root[0], tip[1] - root[1], tip[2] - root[2]);
        expect(far >= settings.shortest * 0.5f && far < settings.longest * 1.5f, "They stay short.");
    }
    expect(extractBeard(cards, image.image(), none, Below, settings).strands.empty(), "Cards elsewhere on the texture have no beard.");
    auto hair = flatSettings();
    hair.leftOut = all;
    expect(extract(cards, image.image(), Below, hair).strands.empty(), "The beard's cards are left out of the hair.");
}

void combsPaintedHairAsTheHairBeside()
{
    Groom hair, painted;
    hair.strands.push_back({.firstPoint = 0, .pointCount = 4});
    hair.points = {{0, 0.1f, 0}, {0, 0.1f, 0.02f}, {0, 0.1f, 0.04f}, {0, 0.1f, 0.06f}};
    painted.strands.push_back({.firstPoint = 0, .pointCount = 2});
    painted.strands.push_back({.firstPoint = 2, .pointCount = 2});
    painted.points = {{0.02f, 0.1f, 0}, {0.02f, 0.1f, 0}, {0.5f, 0.1f, 0}, {0.5f, 0.1f, 0}};
    const std::vector<Vec3> head{{0, 0.1f, 0.03f}, {0, -0.1f, 0}, {0.1f, 0, 0}, {-0.1f, 0, 0}};
    const auto groom = combInto(painted, hair, head);
    expect(groom.strands.size() == 1 && groom.points.size() == 4, "Only roots near the hair grow.");
    expect(groom.points[3][2] > groom.points[0][2] + 0.04f, "A strand runs the way of the one beside it.");
    for (const auto& point : groom.points) expect(std::hypot(point[0], point[1], point[2] - 0.0075f) > 0.1f, "It stays off the head.");
}

void regrowsStrandsOffTheirCards()
{
    // A sheet of level strands that all end on one line, one of them rooted at its wrong end.
    Groom sheet;
    for (std::uint32_t s = 0; s < 60; ++s)
    {
        sheet.strands.push_back({.firstPoint = s * 8, .pointCount = 8});
        for (int i = 0; i < 8; ++i) sheet.points.push_back({0.01f * static_cast<float>(s == 30 ? 7 - i : i), 0.1f, 0.001f * static_cast<float>(s)});
    }
    const auto grown = regrow(sheet, {0, 0, 0});
    expect(grown.strands.size() == sheet.strands.size() && grown.points.size() == sheet.points.size(), "Every strand grows again.");
    float nearest = 1, furthest = 0;
    for (const auto& strand : grown.strands)
    {
        const auto &root = grown.points[strand.firstPoint], &tip = grown.points[strand.firstPoint + strand.pointCount - 1];
        expect(tip[0] > root[0] + 0.03f && std::abs(tip[1] - root[1]) < 0.01f, "It runs the way the hair about it does.");
        nearest = std::min(nearest, tip[0]);
        furthest = std::max(furthest, tip[0]);
    }
    expect(furthest - nearest > 0.02f, "The strands no longer end on one line.");
}

void makesRibbonsForRays()
{
    Groom groom;
    for (std::uint32_t n = 0; n < 9000; ++n)
    {
        groom.strands.push_back({.firstPoint = n * 8, .pointCount = 8, .solidUv = {0.25f, 0.75f}});
        for (int i = 0; i < 8; ++i) groom.points.push_back({0.01f * static_cast<float>(i), 0.1f, 0});
    }
    const auto meshes = ribbonsOf(groom, 1, 0.001f);
    expect(meshes.size() == 2, "Strands past 16-bit indices go into another mesh.");
    std::size_t triangles = 0;
    for (const auto& mesh : meshes)
    {
        expect(mesh.positions.size() <= 65535 && mesh.uvs.size() == mesh.positions.size(), "Every vertex has its place on the texture.");
        for (const auto index : mesh.indices) expect(index < mesh.positions.size(), "A ribbon's triangles stay in its mesh.");
        triangles += mesh.indices.size() / 3;
        expect(close(std::hypot(mesh.positions[0][0] - mesh.positions[1][0], mesh.positions[0][1] - mesh.positions[1][1], mesh.positions[0][2] - mesh.positions[1][2]), 0.001f),
            "A ribbon is as wide as asked.");
        expect(mesh.uvs[0] == Vec2{0.25f, 0.75f}, "It lies where its strand's texture is solid.");
    }
    expect(triangles == 9000 * 8, "Four stretches a strand.");
}

void trimsThePonytail()
{
    Groom groom;
    for (std::uint32_t n = 0; n < 100; ++n)
    {
        groom.strands.push_back({.firstPoint = n * 8, .pointCount = 8});
        for (int i = 0; i < 8; ++i) groom.points.push_back({0.02f, 0, 0.02f - 0.02f * static_cast<float>(i)});
    }
    trim(groom, {.tie = {0, 0, 0}, .length = 0.7f, .thickness = 0.5f, .ragged = 0.3f});
    float longest = 0, shortest = 1;
    for (std::uint32_t n = 0; n < 100; ++n)
    {
        expect(groom.points[n * 8] == Vec3{0.02f, 0, 0.02f}, "Hair before the tie stays.");
        const Vec3& tip = groom.points[n * 8 + 7];
        expect(close(tip[0], 0.01f), "The ponytail is as thick as asked.");
        longest = std::max(longest, -tip[2]);
        shortest = std::min(shortest, -tip[2]);
    }
    expect(longest < 0.0841f && longest > 0.08f && shortest < 0.07f && shortest > 0.058f, "Its hairs end at lengths of their own, up to the longest.");
}

void letsWispsOutOfThePonytail()
{
    Groom groom;
    for (std::uint32_t n = 0; n < 200; ++n)
    {
        groom.strands.push_back({.firstPoint = n * 8, .pointCount = 8});
        for (int i = 0; i < 8; ++i) groom.points.push_back({0.001f * static_cast<float>(n), 0, 0.02f - 0.02f * static_cast<float>(i)});
    }
    const auto before = groom.points;
    addWisps(groom, {0.1f, 0, 0}, {.count = 3, .strands = 5, .shortest = 0.02f, .longest = 0.04f});
    int grown = 0;
    for (std::uint32_t n = 0; n < 200; ++n)
    {
        expect(groom.points[n * 8] == before[n * 8], "Hair before the tie stays.");
        const float fell = before[n * 8 + 7][1] - groom.points[n * 8 + 7][1];
        if (fell == 0) continue;
        ++grown;
        expect(fell > 0.005f && fell < 0.04f, "A wisp hangs down, no longer than asked.");
    }
    expect(grown == 15, "As many wisps as asked, of as many strands.");
}

void combsTheBack()
{
    // A round head, and over its back hair that stands 3 cm off it.
    constexpr float Head = 0.09f;
    constexpr Vec3 Tie{0, -0.02f, -0.09f};
    Groom sites, hair;
    for (int a = 0; a < 60; ++a)
        for (int b = 1; b < 30; ++b)
        {
            const float turn = static_cast<float>(a) * 0.10472f, down = static_cast<float>(b) * 0.10472f;
            const Vec3 out{std::sin(down) * std::sin(turn), std::cos(down), std::sin(down) * std::cos(turn)};
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 1});
            sites.points.push_back({out[0] * Head, out[1] * Head, out[2] * Head});
            if (out[1] < 0.3f || out[1] > 0.9f) continue;
            hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 12});
            for (int i = 0; i < 12; ++i)
            {
                const float off = i ? Head + 0.03f : Head;
                hair.points.push_back({out[0] * off, out[1] * off - 0.004f * static_cast<float>(i), out[2] * off});
            }
        }
    for (int n = 0; n < 40; ++n)
    {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 12});
        const float turn = static_cast<float>(n) * 0.157f;
        for (int i = 0; i < 12; ++i) hair.points.push_back({0.012f * std::cos(turn), -0.02f + 0.012f * std::sin(turn) - 0.0005f * static_cast<float>(i * i), -0.09f - 0.007f * static_cast<float>(i)});
    }
    const auto before = hair.points;
    combBack(hair, sites, {.tie = Tie, .free = -0.05f, .loose = 0});
    const auto far = [](const Vec3& a, const Vec3& b) { return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]); };
    int back = 0, tied = 0;
    for (std::uint32_t s = 0; s < hair.strands.size(); ++s)
    {
        const Strand& strand = hair.strands[s];
        const Vec3& root = before[strand.firstPoint];
        if (s >= hair.strands.size() - 40)
        {
            expect(hair.points[strand.firstPoint + 11] == before[strand.firstPoint + 11], "The ponytail stays as it is.");
            continue;
        }
        if (root[2] > 0.02f && before[strand.firstPoint + 11][2] > 0.06f)
            expect(far(hair.points[strand.firstPoint + 11], before[strand.firstPoint + 11]) < 1e-5f, "The front keeps its own paths.");
        if (root[2] > -0.05f) continue;
        ++back;
        for (std::uint32_t i = 0; i < 12; ++i)
        {
            const Vec3& p = hair.points[strand.firstPoint + i];
            if (far(p, Tie) < 0.035f || p[2] < Tie[2] - 0.003f) break;
            const float height = far(p, {}) - Head;
            expect(height > -0.002f && height < 0.011f, "The back lies flat over the head.");
        }
        tied += isInPonytail(hair, strand, Tie);
    }
    expect(back > 20 && tied * 2 > back, "Most of it runs through the tie into the ponytail.");

    hair.points = before;
    combBack(hair, sites, {.tie = Tie, .free = -0.05f, .loose = 0, .sideHeight = 0.006f, .flatFrom = 0.2f, .flatWithin = 0.05f});
    for (const Strand& strand : hair.strands)
        if (before[strand.firstPoint][1] > 0.03f && before[strand.firstPoint][2] > 0.02f && before[strand.firstPoint + 11][2] > 0.06f)
            expect(far(hair.points[strand.firstPoint + 5], {}) - Head < 0.01f, "Asked to, the front lies close to the head too.");
}

void combsTheSides()
{
    // A round head, and at its sides hair that runs back a little way and all ends in one line, 2 cm off it.
    constexpr float Head = 0.09f;
    constexpr Vec3 Tie{0, -0.02f, -0.09f};
    Groom sites, hair;
    for (int a = 0; a < 60; ++a)
        for (int b = 1; b < 30; ++b)
        {
            const float turn = static_cast<float>(a) * 0.10472f, down = static_cast<float>(b) * 0.10472f;
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 1});
            sites.points.push_back({std::sin(down) * std::sin(turn) * Head, std::cos(down) * Head, std::sin(down) * std::cos(turn) * Head});
        }
    for (int n = 0; n < 200; ++n)
    {
        const float side = n % 2 ? 1.0f : -1.0f, up = 0.0002f * static_cast<float>(n);
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 12});
        for (int i = 0; i < 12; ++i)
        {
            const float turn = 0.7f + 0.05f * static_cast<float>(i), off = Head + (i ? 0.02f : 0.0f);
            hair.points.push_back({side * std::sin(turn) * off, up, std::cos(turn) * off});
        }
    }
    const CombSettings comb{.tie = Tie, .free = -0.05f, .loose = 0, .sideReach = 0.08f, .sideTop = 0.07f};
    const Groom low = hair;
    combBack(hair, sites, comb);
    float nearest = 1, furthest = -1, highest = 0;
    for (const Strand& strand : hair.strands)
    {
        const Vec3& tip = hair.points[strand.firstPoint + strand.pointCount - 1];
        nearest = std::min(nearest, tip[2]);
        furthest = std::max(furthest, tip[2]);
        for (std::uint32_t i = 0; i < strand.pointCount; ++i)
        {
            const Vec3& p = hair.points[strand.firstPoint + i];
            if (p[2] < 0.03f && p[2] > -0.05f) highest = std::max(highest, std::hypot(p[0], p[1], p[2]) - Head);
        }
    }
    expect(highest < 0.012f, "The sides lie flat over the head.");
    expect(furthest - nearest > 0.03f, "They no longer end in one line.");

    // With ears, nothing runs through them.
    Groom eared = low;
    CombSettings withEars = comb;
    withEars.ears = {.top = 0.02f, .front = 0.03f, .back = 0.0f};
    combBack(eared, sites, withEars);
    std::size_t through = 0, inside = 0;
    for (const Vec3& p : eared.points) through += p[2] < 0.024f && p[2] > 0.004f && p[1] < 0.014f;
    Groom without = low;
    combBack(without, sites, comb);
    for (const Vec3& p : without.points) inside += p[2] < 0.024f && p[2] > 0.004f && p[1] < 0.014f;
    expect(inside > 100 && through * 5 < inside, "The hair goes over the ears, or ends before them.");

    const auto before = hair.strands.size();
    addSideLocks(hair, sites, comb, {.count = 3, .strands = 5});
    expect(hair.strands.size() == before + 30, "Each side has its few locks.");
    for (std::size_t s = before; s < hair.strands.size(); ++s)
        for (std::uint32_t i = 0; i < hair.strands[s].pointCount; ++i)
        {
            const Vec3& p = hair.points[hair.strands[s].firstPoint + i];
            const float height = std::hypot(p[0], p[1], p[2]) - Head;
            expect(height > -0.002f && height < 0.012f, "Locks lie over the hair, not in the head or off it.");
        }
}

void hangsBesideTheNeckAndOverTheNape()
{
    // A round head with its hair down to a little under its middle; beside it hair that hangs, and at its back none.
    constexpr float Head = 0.09f, Free = -0.03f;
    Groom sites, hair;
    for (int a = 0; a < 90; ++a)
        for (int b = 1; b < 56; ++b)
        {
            const float turn = static_cast<float>(a) * 0.0698f, down = static_cast<float>(b) * 0.0436f;
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 1});
            sites.points.push_back({std::sin(down) * std::sin(turn) * Head, std::cos(down) * Head, std::sin(down) * std::cos(turn) * Head});
        }
    for (int n = 0; n < 60; ++n)
    {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 12});
        for (int i = 0; i < 12; ++i) hair.points.push_back({(n % 2 ? 1.0f : -1.0f) * 0.088f, 0.0f - 0.005f * static_cast<float>(i), -0.02f + 0.0003f * static_cast<float>(n)});
    }
    const CombSettings comb{.tie = {0, 0.0f, -0.09f}, .free = Free, .hangLowest = -0.062f};
    const auto lowestOf = [](const Groom& groom, std::size_t s) { return groom.points[groom.strands[s].firstPoint + groom.strands[s].pointCount - 1][1]; };
    Groom hung = hair;
    combBack(hung, sites, comb);
    float sum = 0, was = 0;
    for (std::size_t s = 0; s < hung.strands.size(); ++s)
    {
        sum += lowestOf(hung, s);
        was += lowestOf(hair, s);
        expect(lowestOf(hung, s) > -0.068f, "None hangs far past the lowest it may.");
    }
    expect(sum / 60 < was / 60 + 0.004f, "Combed, it hangs about as low as it did.");

    const auto count = hung.strands.size();
    addNapeLocks(hung, sites, comb);
    expect(hung.strands.size() > count + 100, "Locks grow at the nape.");
    float furthestOut = 0;
    for (std::size_t s = count; s < hung.strands.size(); ++s)
    {
        const Vec3 &root = hung.points[hung.strands[s].firstPoint], &tip = hung.points[hung.strands[s].firstPoint + hung.strands[s].pointCount - 1];
        expect(root[2] < 0 && std::abs(std::hypot(root[0], root[1], root[2]) - Head) < 0.002f, "They start on the scalp, at the back.");
        expect(tip[1] < root[1], "They hang down.");
        furthestOut = std::max(furthestOut, std::hypot(tip[0], tip[1], tip[2]) - Head);
    }
    expect(furthestOut > 0.002f, "Some stand out.");
}

void leavesOutHairAcrossTheRest()
{
    // Down, aside, up under the tie, aside from higher up, up beside the neck, and through the tie.
    Groom hair;
    hair.points = {{0, 0, 0}, {0.01f, -0.03f, 0}, {0, 0, 0}, {0.03f, -0.01f, 0}, {0, 0, 0}, {0.02f, 0.01f, 0}, {0, 0.1f, 0}, {0.03f, 0.09f, 0}, {0.03f, 0, 0}, {0.05f, 0.01f, 0}, {0, 0, 0}, {0, -0.01f, -0.2f}};
    for (std::uint32_t s = 0; s < 6; ++s) hair.strands.push_back({.firstPoint = 2 * s, .pointCount = 2});
    leaveOutCrossing(hair, {0, 0.05f, -0.1f}, 0.05f);
    expect(hair.strands.size() == 4 && hair.strands[1].firstPoint == 4 && hair.strands[2].firstPoint == 6 && hair.strands[3].firstPoint == 10, "Only what lies across the rest is left out.");
}

void leavesOutHairAstrayAtTheSides()
{
    // From the temple back and forward, forward from above it, into the ear, and behind it.
    Groom hair;
    hair.points = {{0.07f, 0.5f, 0.06f}, {0.08f, 0.5f, 0.04f}, {-0.07f, 0.5f, 0.06f}, {-0.07f, 0.51f, 0.07f}, {0.06f, 0.56f, 0.06f}, {0.06f, 0.55f, 0.08f}, {0.08f, 0.5f, 0.02f}, {0.084f, 0.476f, 0}, {0.08f, 0.5f, -0.02f}, {0.084f, 0.45f, -0.02f}};
    for (std::uint32_t s = 0; s < 5; ++s) hair.strands.push_back({.firstPoint = 2 * s, .pointCount = 2});
    // And from the temple up, then back, and a stub.
    hair.strands.push_back({.firstPoint = 10, .pointCount = 3});
    hair.strands.push_back({.firstPoint = 13, .pointCount = 2});
    hair.points.insert(hair.points.end(), {{0.07f, 0.5f, 0.06f}, {0.075f, 0.52f, 0.05f}, {0.08f, 0.53f, 0.01f}, {0.07f, 0.5f, 0.06f}, {0.07f, 0.5f, 0.055f}});
    // And a stub on top.
    hair.strands.push_back({.firstPoint = 15, .pointCount = 2});
    hair.points.insert(hair.points.end(), {{0.02f, 0.57f, 0.06f}, {0.02f, 0.57f, 0.05f}});
    leaveOutAstray(hair, {.ears = {.top = 0.484f, .front = 0.026f, .back = -0.014f}});
    expect(hair.strands.size() == 3 && hair.strands[0].firstPoint == 0 && hair.strands[1].firstPoint == 4 && hair.strands[2].firstPoint == 8, "Only what grows over the face, across the temple or through an ear is left out.");
}

void takesTheLocksDownATemple()
{
    // Down, down but told from its lower end, back, and down from further back.
    Groom hair;
    hair.points = {{0.07f, 0.53f, 0.07f}, {0.07f, 0.5f, 0.06f}, {0.07f, 0.5f, 0.06f}, {0.07f, 0.53f, 0.07f}, {0.07f, 0.53f, 0.07f}, {0.07f, 0.52f, 0.01f}, {0.07f, 0.53f, 0}, {0.07f, 0.5f, 0}};
    for (std::uint32_t s = 0; s < 4; ++s) hair.strands.push_back({.firstPoint = 2 * s, .pointCount = 2});
    const Groom temple = takeTemple(hair, {0.05f, 0.52f, 0.05f}, {0.09f, 0.54f, 0.09f});
    expect(temple.strands.size() == 2 && temple.points.size() == 4 && temple.strands[1].firstPoint == 2, "The temple's locks are taken, whichever end they start from.");
    expect(hair.strands.size() == 2 && hair.strands[0].firstPoint == 4 && hair.strands[1].firstPoint == 6, "The rest stays.");
}

void followsHairThatGoesOn()
{
    // A stub beside the place, and long hair a little further off.
    Groom painted, hair;
    painted.points = {{0, 0.1f, 0}, {0, 0.1f, 0.001f}};
    painted.strands.push_back({.firstPoint = 0, .pointCount = 2});
    for (const float length : {0.01f, 0.05f})
    {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 6});
        for (int i = 0; i < 6; ++i) hair.points.push_back({length == 0.01f ? 0.001f : 0.01f, 0.1f, -0.2f * length * static_cast<float>(i)});
    }
    const std::array<Vec3, 2> head{{{0, 0.09f, 0}, {0, -0.09f, 0}}};
    const Groom filled = combInto(painted, hair, head, 0.05f, 0.025f);
    expect(filled.strands.size() == 1 && std::abs(filled.points.back()[2] - filled.points.front()[2]) > 0.03f, "A gap is filled from hair that goes on, not from a stub.");
}

void growsHairOutOfTheScalp()
{
    // Over a round head, 3 mm off it: one on top, and one below where hair hangs free.
    constexpr float Head = 0.09f;
    Groom sites, hair;
    for (int a = 0; a < 90; ++a)
        for (int b = 1; b < 45; ++b)
        {
            const float turn = static_cast<float>(a) * 0.0698f, down = static_cast<float>(b) * 0.0698f;
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 1});
            sites.points.push_back({std::sin(down) * std::sin(turn) * Head, std::cos(down) * Head, std::sin(down) * std::cos(turn) * Head});
        }
    for (const float from : {0.3f, 2.0f})
    {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 11});
        for (int i = 0; i < 11; ++i) hair.points.push_back({0, std::cos(from + 0.05f * static_cast<float>(i)) * (Head + 0.003f), std::sin(from + 0.05f * static_cast<float>(i)) * (Head + 0.003f)});
    }
    const auto before = hair.points;
    rootDown(hair, sites, {}, 0);
    const auto height = [&](std::size_t i) { return std::hypot(hair.points[i][1], hair.points[i][2]) - Head; };
    expect(std::abs(height(0)) < 0.0005f && height(1) > height(0) && height(2) > height(1), "It starts on the scalp, and rises from it.");
    expect(hair.points[10] == before[10] && hair.points[11] == before[11], "Further on it stays, and so does what starts lower.");
}

void sweepsTheTopFromAParting()
{
    // A round head with hair above its middle, parted on the left, tied behind.
    constexpr float Head = 0.09f;
    const Vec3 Tie{0, 0, -0.095f};
    Groom sites, card;
    for (int a = 0; a < 60; ++a)
        for (int b = 1; b < 40; ++b)
        {
            const float turn = static_cast<float>(a) * 0.1047f, down = static_cast<float>(b) * 0.0698f;
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 2});
            sites.points.push_back({std::sin(down) * std::sin(turn) * Head, std::cos(down) * Head, std::sin(down) * std::cos(turn) * Head});
            sites.points.push_back(sites.points.back());
        }
    card.strands.push_back({.firstPoint = 0, .pointCount = 2, .radius = 0.00007f});
    card.points = {{0, Head, 0}, {0, Head, -0.01f}};

    Groom hair = growAt(sites, card, 24, 1);
    expect(hair.strands.size() == sites.strands.size() && hair.points.size() == 24 * hair.strands.size() && hair.strands[5].radius == card.strands[0].radius, "One strand grows at each place, and looks as the cards' do.");
    for (std::size_t s = 0; s < hair.strands.size(); ++s)
        expect(std::hypot(hair.points[24 * s][0] - sites.points[2 * s][0], hair.points[24 * s][1] - sites.points[2 * s][1], hair.points[24 * s][2] - sites.points[2 * s][2]) < 0.003f, "Where that is.");

    const CombSettings comb{.tie = Tie, .free = -0.05f, .loose = 0, .parting = {.front = {0.02f, 0, 0.08f}, .back = {0.02f, 0, 0}, .low = 0.03f}};
    combBack(hair, sites, comb);
    int right = 0, rightOut = 0, left = 0, leftOut = 0, swept = 0, long_ = 0;
    for (const Strand& strand : hair.strands)
    {
        const Vec3 &root = hair.points[strand.firstPoint], &next = hair.points[strand.firstPoint + 3], &tip = hair.points[strand.firstPoint + 23];
        if (root[1] < 0.04f || root[2] < 0.02f) continue;
        ++swept;
        long_ += std::hypot(tip[0] - root[0], tip[1] - root[1], tip[2] - root[2]) > 0.05f;
        expect(tip[2] < root[2], "Hair of the top runs back.");
        if (root[0] < 0 && root[0] > -0.03f) ++right, rightOut += next[0] < root[0];
        if (root[0] > 0.035f && root[0] < 0.05f) ++left, leftOut += next[0] > root[0];
    }
    expect(right > 5 && rightOut > 0.9f * right && left > 2 && leftOut > 0.7f * left, "It leaves the parting to both sides.");
    expect(long_ > 0.8f * swept, "And is long.");

    const auto before = hair.points;
    scruff(hair, sites, comb, {.low = 0.03f});
    int moved = 0, shorter = 0;
    for (const Strand& strand : hair.strands)
    {
        const std::size_t first = strand.firstPoint;
        expect(hair.points[first] == before[first], "Scruffy hair keeps its roots.");
        if (before[first][1] <= 0.03f)
        {
            expect(std::equal(hair.points.begin() + static_cast<std::ptrdiff_t>(first), hair.points.begin() + static_cast<std::ptrdiff_t>(first) + 24, before.begin() + static_cast<std::ptrdiff_t>(first)), "Lower hair is left alone.");
            continue;
        }
        moved += hair.points[first + 12] != before[first + 12];
        shorter += hair.points[first + 23][2] > before[first + 23][2] + 0.01f;
        for (std::size_t i = first; i < first + 24; ++i)
            expect(hair.points[i][2] < Tie[2] || std::hypot(hair.points[i][0], hair.points[i][1], hair.points[i][2]) > Head - 0.004f, "None goes into the head.");
    }
    expect(moved > swept / 2 && shorter > swept / 5, "Its locks go their own ways, and many end on the head.");
}

void cutsLongHairNoShorterThanOther()
{
    const auto straight = [](float whole) {
        std::vector<Vec3> points;
        for (int i = 0; i <= 100; ++i) points.push_back({0, 0, whole * 0.01f * static_cast<float>(i)});
        return placesAlong(points);
    };
    expect(std::abs(straight(0.05f)[40] - 0.4f) < 0.001f, "A short strand's places are its shares.");
    const auto places = straight(0.25f);
    expect(places.front() == 0 && places.back() == 1 && std::ranges::is_sorted(places), "A long one's run from root to tip too.");
    expect(std::abs(places[90] - 0.75f) < 0.001f && std::abs(places[4] - 0.1f) < 0.001f, "Its ends count as those of a strand of 10 cm.");
}

void laysTheStrapOnTheHair()
{
    // A round head, a strap 4 mm wide around it over the top, and hair 6 mm off it that runs across the strap.
    constexpr float Head = 0.09f;
    Groom sites, hair;
    for (int a = 0; a < 90; ++a)
        for (int b = 1; b < 45; ++b)
        {
            const float turn = static_cast<float>(a) * 0.0698f, down = static_cast<float>(b) * 0.0698f;
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 1});
            sites.points.push_back({std::sin(down) * std::sin(turn) * Head, std::cos(down) * Head, std::sin(down) * std::cos(turn) * Head});
        }
    const auto onHead = [](float x, float z, float height) {
        const float y = std::sqrt(std::max(Head * Head - x * x - z * z, 0.0f)), far = (Head + height) / Head;
        return Vec3{x * far, y * far, z * far};
    };
    std::vector<Vec3> corners;
    std::vector<std::uint16_t> triangles;
    for (int i = 0; i <= 20; ++i)
    {
        const float x = -0.05f + 0.005f * static_cast<float>(i);
        corners.push_back(onHead(x, -0.002f, 0.0005f));
        corners.push_back(onHead(x, 0.002f, 0.0005f));
        const auto at = static_cast<std::uint16_t>(2 * i);
        if (i < 20)
            for (const int corner : {0, 1, 2, 2, 1, 3}) triangles.push_back(static_cast<std::uint16_t>(at + corner));
    }
    for (int s = 0; s < 60; ++s)
    {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 11});
        for (int i = 0; i < 11; ++i) hair.points.push_back(onHead(-0.03f + 0.001f * static_cast<float>(s), 0.05f - 0.0095f * static_cast<float>(i), 0.006f));
    }
    const auto before = hair;
    const auto lines = strapLinesOf(corners, triangles);
    expect(lines.size() == 1 && lines[0].size() == 39 && std::abs(lines[0][7][2]) < 0.0001f, "The strap's line runs along its middle.");
    const auto heightOf = [](const Vec3& p) { return std::hypot(p[0], p[1], p[2]) - Head; };
    const auto underIt = [&](float over) {
        hair = before;
        const Groom threads = layStrap(hair, sites, {}, {.lines = lines, .low = -1, .beside = 0.016f, .over = over});
        expect(threads.strands.size() > 20, "It is woven from threads.");
        for (const Vec3& p : threads.points)
            if (std::abs(p[0]) < 0.02f) expect(std::abs(p[2]) < 0.003f && heightOf(p) > 0.003f, "They lie where the strap does, on the hair.");
        int under = 0;
        for (const Strand& strand : hair.strands)
        {
            expect(strand.pointCount > 11 && std::size_t{strand.firstPoint} + strand.pointCount <= hair.points.size(), "Hair has more points there.");
            bool isUnder = true;
            for (std::uint32_t i = strand.firstPoint; i < strand.firstPoint + strand.pointCount; ++i)
            {
                const Vec3& p = hair.points[i];
                if (std::abs(p[2]) < 0.002f) isUnder &= heightOf(p) < 0.0060f;
                expect(heightOf(p) > 0.002f, "None is pressed into the head.");
                if (std::abs(p[2]) > 0.018f) expect(heightOf(p) > 0.005f, "It rises again on both sides.");
            }
            under += isUnder;
        }
        return under;
    };
    expect(underIt(-1) == 60, "Hair passes under the strap.");
    const int some = underIt(0.5f);
    expect(some > 5 && some < 55, "Here and there a lock lies over it.");

    hair = before;
    const Groom stretch = layStrap(hair, sites, {}, {.lines = lines, .low = -1, .shown = {0, Head, 0}, .shownWithin = 0.015f, .over = -1});
    expect(!stretch.strands.empty() && std::ranges::all_of(stretch.points, [](const Vec3& p) { return std::abs(p[0]) < 0.03f; }), "Asked to, only a stretch of it lies on the hair.");
}

void laysHairAcrossTheHorn()
{
    // Over a round head, 1 cm off it: across the top, beside it, and one that ends on it.
    constexpr float Head = 0.09f;
    Groom sites, hair;
    for (int a = 0; a < 90; ++a)
        for (int b = 1; b < 45; ++b)
        {
            const float turn = static_cast<float>(a) * 0.0698f, down = static_cast<float>(b) * 0.0698f;
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 1});
            sites.points.push_back({std::sin(down) * std::sin(turn) * Head, std::cos(down) * Head, std::sin(down) * std::cos(turn) * Head});
        }
    for (int s = 0; s < 3; ++s)
    {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 11});
        for (int i = 0; i < 11; ++i)
        {
            const float angle = 0.1f * static_cast<float>(s == 2 ? i - 10 : i - 5), x = s == 1 ? 0.04f : 0, far = 0.1f / std::hypot(x, 0.1f);
            hair.points.push_back({x * far, std::cos(angle) * 0.1f * far, std::sin(angle) * 0.1f * far});
        }
    }
    const Groom across = takeAcross(hair, sites, {}, {.over = {0, 0.1f, 0}, .share = 1});
    expect(across.strands.size() == 1, "Only what crosses it is taken.");
    const auto height = [&](std::size_t i) { return std::hypot(across.points[i][0], across.points[i][1], across.points[i][2]) - Head; };
    expect(height(5) > 0.007f && height(0) < 0.007f && height(10) < 0.007f, "It clears what it crosses, and lies down on both sides.");
}

void keepsTheWayTipsCurlBesideTheNeck()
{
    Groom hair;
    const auto add = [&](float x, float z) {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 12});
        for (int i = 0; i < 12; ++i) hair.points.push_back({x, 0.05f - 0.01f * static_cast<float>(i), z + 0.0004f * static_cast<float>(i * i)});
    };
    add(0.05f, 0);
    add(0, 0);           // Under the tie
    add(0.05f, -0.1f);   // The ponytail's
    const Groom hanging = hangingBeside(hair, {0, 0, -0.1f}, 0);
    expect(hanging.strands.size() == 1 && hanging.strands[0].isClose, "Only what hangs beside the neck is taken.");
    expect(hanging.points.front()[1] < 0.02f && hanging.points.back() == hair.points[11], "It loses its upper end, and keeps its tip.");
}

void putsStationsWhereAHairBends()
{
    // Straight, then round a quarter of a circle.
    std::vector<Vec3> bent;
    for (int i = 0; i < 6; ++i) bent.push_back({0, 0.01f * static_cast<float>(i - 5), 0});
    for (int i = 1; i <= 6; ++i) bent.push_back({0.02f * (1 - std::cos(0.2618f * static_cast<float>(i))), 0.02f * std::sin(0.2618f * static_cast<float>(i)), 0});
    const auto end = static_cast<std::uint32_t>(bent.size() - 1) * StationsPerSegment;
    const auto fine = stationsOf(bent, 0.00004f), coarse = stationsOf(bent, 0.0008f);
    for (const auto& stations : {fine, coarse})
    {
        expect(stations.front() == 0 && stations.back() == end, "A ribbon runs from the root to the tip.");
        expect(std::ranges::adjacent_find(stations, std::greater_equal{}) == stations.end(), "Its stations follow each other.");
    }
    const auto before = [](const std::vector<std::uint32_t>& stations, std::uint32_t bend) { return std::ranges::count_if(stations, [bend](std::uint32_t s) { return s < bend; }); };
    const auto straight = before(fine, 4 * StationsPerSegment), round = static_cast<std::ptrdiff_t>(fine.size()) - before(fine, 6 * StationsPerSegment);
    expect(straight <= 2 && round >= 6, "They lie where it bends.");
    expect(coarse.size() < fine.size() && fine.size() < end, "Fewer do from far away.");
    expect(stationsOf(std::vector<Vec3>{{0, 0, 0}, {0, 1, 0}}, 0.001f) == std::vector<std::uint32_t>{0, 3}, "Two points are one piece.");
}

void roundsSharpTurns()
{
    // Over a round head, hairs that turn square at their middle.
    Groom hair;
    for (int n = 0; n < 20; ++n)
    {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 12});
        for (int i = 0; i < 12; ++i)
        {
            const float x = 0.004f * static_cast<float>(std::min(i, 6)), y = 0.004f * static_cast<float>(std::max(i - 6, 0)), far = 0.09f / std::hypot(x, y, 0.09f);
            hair.points.push_back({x * far, y * far, 0.09f * far});
        }
    }
    const auto before = hair.points;
    roundOff(hair, {.band = {.middle = {0, 0, -1}, .wide = 0.01f}});
    const auto turnAt = [&](std::size_t i) {
        const auto &a = hair.points[i - 1], &b = hair.points[i], &c = hair.points[i + 1];
        const Vec3 u{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v{c[0] - b[0], c[1] - b[1], c[2] - b[2]};
        return std::acos(std::clamp((u[0] * v[0] + u[1] * v[1] + u[2] * v[2]) / (std::hypot(u[0], u[1], u[2]) * std::hypot(v[0], v[1], v[2])), -1.0f, 1.0f));
    };
    for (std::size_t i = 1; i < 11; ++i) expect(turnAt(i) < 0.5f, "No sharp turn is left.");
    expect(hair.points[0] == before[0] && hair.points[11] == before[11], "The ends stay.");
    for (const Vec3& p : hair.points) expect(std::hypot(p[0], p[1], p[2]) > 0.0899f, "It does not sink into the head.");

    // A curl that would pass for a hook.
    Groom curl;
    curl.strands.push_back({.pointCount = 16, .isClose = true});
    for (int i = 0; i < 16; ++i) curl.points.push_back({0.2f + 0.01f * std::cos(0.25f * static_cast<float>(i)), 0.01f * std::sin(0.25f * static_cast<float>(i)), 0});
    const auto curled = curl.points;
    roundOff(curl, {});
    for (std::size_t i = 0; i < curled.size(); ++i) expect(std::hypot(curl.points[i][0] - curled[i][0], curl.points[i][1] - curled[i][1]) < 0.001f, "What keeps its own path keeps its curl.");
}

void tiesTheHairThroughTheBand()
{
    const Vec3 Tie{0, 0, -0.1f};
    const Band band{.middle = Tie, .axis = {0, 0, -1}, .wide = 0.009f, .high = 0.008f};
    Groom hair;
    const auto add = [&](auto pointAt) {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 12});
        for (int i = 0; i < 12; ++i) hair.points.push_back(pointAt(static_cast<float>(i) / 11));
    };
    for (int n = 0; n < 40; ++n)
    {
        const float turn = static_cast<float>(n) * 0.157f, x = std::cos(turn), y = std::sin(turn);
        // Off the head, wide of the tie, and on into the ponytail; and the ponytail's own, which start behind it.
        add([&](float t) { return Vec3{x * (0.08f - 0.06f * std::min(1.0f, 2 * t)), y * (0.08f - 0.06f * std::min(1.0f, 2 * t)) - 0.03f * t, -0.04f - 0.12f * t}; });
        add([&](float t) { return Vec3{x * 0.02f, y * 0.02f - 0.04f * t, -0.105f - 0.06f * t}; });
    }
    add([](float t) { return Vec3{0.08f, 0.05f - 0.05f * t, 0.02f}; });
    const Groom before = hair;
    tieUp(hair, Tie, band);
    expect(hair.looks.size() == hair.points.size(), "Every point still has its look.");
    for (std::size_t s = 0; s < hair.strands.size(); ++s)
    {
        const Strand &strand = hair.strands[s], &old = before.strands[s];
        const Vec3* points = hair.points.data() + strand.firstPoint;
        if (s + 1 == hair.strands.size())
        {
            expect(std::equal(points, points + 12, before.points.data() + old.firstPoint), "Hair away from the tie stays as it is.");
            continue;
        }
        if (s % 2 == 0) expect(points[0] == before.points[old.firstPoint], "A root stays where it grows.");
        for (std::uint32_t i = 0; s % 2 == 0 && i < strand.pointCount; ++i)
        {
            const float out = std::hypot(points[i][0], points[i][1]);
            expect(points[i][2] - Tie[2] > 0.0005f || points[i][2] - Tie[2] < -0.0035f || out < 0.0095f || out > 0.015f, "Nothing about the band covers it.");
        }
        float crossed = 1; // How far from the middle it last passes the band's plane
        for (std::uint32_t i = 1; i < strand.pointCount; ++i)
        {
            const Vec3 &a = points[i - 1], &b = points[i];
            if (a[2] < Tie[2] || b[2] > Tie[2]) continue;
            const float t = (a[2] - Tie[2]) / std::max(a[2] - b[2], 1e-9f);
            crossed = std::hypot(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t);
        }
        expect(crossed < 0.0095f, "All of the ponytail comes through the band.");
        const Vec3 &tip = points[strand.pointCount - 1], &oldTip = before.points[old.firstPoint + 11];
        expect(std::hypot(tip[0] - oldTip[0], tip[1] - oldTip[1], tip[2] - oldTip[2]) < 1e-4f, "Its tips stay where they were.");
    }
}

void softensTheHairline()
{
    Groom sites;
    for (int x = 0; x < 60; ++x)
        for (int y = 0; y < 60; ++y)
        {
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 2, .radius = 0.0001f});
            sites.points.push_back({0.001f * static_cast<float>(x), 0.001f * static_cast<float>(y), 0});
            sites.points.push_back({0.001f * static_cast<float>(x), 0.001f * static_cast<float>(y), 0.01f});
        }
    Groom hair = sites;
    softenHairline(hair, sites, {0.03f, 0.03f, -1}, {0, 0.055f, 0}, 0.004f);
    expect(std::ranges::count_if(hair.strands, [&](const Strand& s) { return hair.points[s.firstPoint][0] < 0.0005f && std::abs(hair.points[s.firstPoint][1] - 0.055f) < 0.0035f; }) == 7, "Beside a wound none is left out.");
    int edge = 0, inside = 0;
    for (const Strand& strand : hair.strands)
    {
        const Vec3& root = hair.points[strand.firstPoint];
        if (root[1] < 0.02f || root[1] > 0.04f) continue;
        if (root[0] < 0.0005f)
        {
            ++edge;
            expect(strand.radius < 0.00008f, "Hair at the edge is finer.");
        }
        if (root[0] > 0.0285f && root[0] < 0.0315f) ++inside;
    }
    expect(inside > 57, "Hair inside stays whole.");
    expect(edge * 3 < inside / 2, "Hair at the edge thins out.");
}

void plantsRootsAndTakesTheFringe()
{
    // A face in the plane z = 0.1, with hair growing above y = 0.1 only.
    std::vector<Vec3> head;
    for (int x = -5; x <= 5; ++x)
        for (int y = 0; y <= 20; ++y) head.push_back({0.01f * static_cast<float>(x), 0.01f * static_cast<float>(y), 0.1f});
    Groom sites, hair;
    for (const Vec3& p : head)
        if (p[1] > 0.105f)
        {
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 1});
            sites.points.push_back(p);
        }
    for (const float down : {0.0f, 0.08f})
    {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 5});
        for (int i = 0; i < 5; ++i) hair.points.push_back({0, 0.16f - down * static_cast<float>(i) / 4, 0.12f});
    }
    auto rest = hair;
    const auto fringe = takeFringe(rest, sites, head, {0, 0, 0.05f});
    expect(rest.strands.size() == 1 && fringe.strands.size() == 1 && close(fringe.points[4][1], 0.08f), "The strand over the bare forehead is the fringe.");

    plant(hair, sites, 0, 0.045f);
    for (const Strand& strand : hair.strands)
        expect(std::ranges::find(sites.points, hair.points[strand.firstPoint]) != sites.points.end(), "Every strand starts where hair grows.");
    expect(close(hair.points[9][1], 0.08f) && close(hair.points[9][2], 0.12f), "Its tip stays.");
}

// `count` strands side by side, hanging seven centimetres down.
Groom curtain(std::uint32_t count)
{
    Groom hair;
    for (std::uint32_t n = 0; n < count; ++n)
    {
        hair.strands.push_back({.firstPoint = n * 8, .pointCount = 8});
        for (int i = 0; i < 8; ++i) hair.points.push_back({0.001f * static_cast<float>(n), -0.01f * static_cast<float>(i), 0});
    }
    return hair;
}

void laysLocksOverTheTop()
{
    // A flat scalp 10 cm wide, and over it a lock 8 mm high whose strands run either way, one that is buried, and one that is tied.
    Groom sites, hair;
    for (int x = -10; x <= 10; ++x)
        for (int z = -10; z <= 10; ++z)
        {
            sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 2});
            sites.points.push_back({0.005f * static_cast<float>(x), 0.1f, 0.005f * static_cast<float>(z)});
            sites.points.push_back({0.005f * static_cast<float>(x), 0.101f, 0.005f * static_cast<float>(z)});
        }
    const auto add = [&](float height, float from, float to) {
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 9});
        for (int i = 0; i < 9; ++i) hair.points.push_back({0, 0.1f + height, std::lerp(from, to, static_cast<float>(i) / 8)});
    };
    add(0.008f, 0.03f, -0.01f);
    add(0.008f, -0.01f, 0.03f);
    add(0.0005f, 0.03f, -0.01f);
    add(0.008f, 0.03f, -0.045f);
    const Groom over = takeOverlay(hair, sites, {0, 0, 0}, {.tie = {0, 0.1f, -0.04f}, .low = 0.05f});
    expect(over.strands.size() == 2 && over.looks.size() == over.points.size(), "What is buried or tied is no loose lock.");
    for (const Strand& strand : over.strands)
    {
        const Vec3 &root = over.points[strand.firstPoint], &tip = over.points[strand.firstPoint + strand.pointCount - 1];
        expect(root[2] > tip[2] && root[1] < 0.102f && tip[1] > 0.104f, "A loose lock is rooted at its front end, in the hair under it, and stands off at its tip.");
    }

    // One that runs back 3 cm, rising, and then comes round in a loop.
    Groom looped;
    looped.strands.push_back({.firstPoint = 0, .pointCount = 16});
    for (int i = 0; i < 8; ++i) looped.points.push_back({0, 0.101f + 0.001f * static_cast<float>(i), 0.03f - 0.004f * static_cast<float>(i)});
    for (int i = 1; i <= 8; ++i)
    {
        const float angle = 0.39f * static_cast<float>(i);
        looped.points.push_back({0.008f * (1 - std::cos(angle)), 0.108f, 0.002f - 0.008f * std::sin(angle)});
    }
    const Groom open = takeOverlay(looped, sites, {0, 0, 0}, {.tie = {0, 0.1f, -0.04f}, .low = 0.05f, .astray = 0, .lockAside = 0});
    expect(open.strands.size() == 1, "A lock that loops is kept as far as it runs on.");
    for (std::size_t i = 1; i < open.points.size(); ++i) expect(open.points[i][2] < open.points[i - 1][2], "A loose lock ends before it turns back.");
}

void takesTheLocksThatEndThere()
{
    // Ten strands a side that end at the ear, whichever end their root is, and ten that end further back.
    Groom hair;
    for (int s = 0; s < 30; ++s)
    {
        const float side = s % 2 ? 0.08f : -0.08f, end = s < 20 ? 0.02f : -0.05f;
        hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 2});
        hair.points.push_back({side, 0.50f, 0.05f});
        hair.points.push_back({side, 0.46f, end});
        if (s < 4) std::swap(hair.points[hair.points.size() - 2], hair.points.back());
    }
    const auto taken = [&](std::size_t most) { return takeEnding(hair, {0.05f, 0.44f, 0.01f}, {0.1f, 0.48f, 0.04f}, most); };
    expect(taken(100).strands.size() == 20, "Only the locks that end there are taken, on both sides.");
    const Groom few = taken(3);
    expect(few.strands.size() == 6 && few.points.size() == 12 && few.looks.size() == 12, "And no more than asked for a side.");
}

void keepsTheBodyUnderTheHead()
{
    // His head comes down and nods, his shoulders 0.2 m below it; the body's pose is read one behind every other time.
    const auto posed = [](int pose, float height) {
        const float down = 1.5f - 0.1f * static_cast<float>(pose), nod = 0.1f * static_cast<float>(pose);
        return Matrix{1, 0, 0, 0, 0, std::cos(nod), -std::sin(nod), down + height * std::cos(nod), 0, std::sin(nod), std::cos(nod), height * std::sin(nod), 0, 0, 0, 1};
    };
    HeadLink link;
    const Matrix early = link.step(posed(0, 0), posed(1, -0.15f));
    expect(early == Matrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, "Nothing moves before it knows how the two belong.");
    for (int i = 0; i < 30; ++i) link.step(posed(0, 0), posed(0, -0.15f));
    for (int pose = 1; pose < 6; ++pose)
        for (const int behind : {1, 0})
        {
            const Matrix shoulders = product(link.step(posed(pose, 0), posed(pose - behind, -0.15f)), posed(pose - behind, -0.2f)), wanted = posed(pose, -0.2f);
            for (int i = 0; i < 12; ++i) expect(std::abs(shoulders[i] - wanted[i]) < 1e-4f, "The shoulders stay under the head, whichever was read first.");
        }
}

void looseHairFollowsItsGuides()
{
    // Held for its first two centimetres; the last fifty strands are held all along.
    const Groom hair = curtain(200);
    std::vector<Loose> loose(200, Loose{.group = 0, .from = 2});
    std::fill(loose.begin() + 150, loose.end(), Loose{});
    const Guides guides(hair, loose, {{.share = 1, .most = 0.05f, .inward = 0.001f, .guides = 20}}, {0.1f, -0.03f, -1});
    expect(guides.groom().strands.size() == 20, "A few strands guide the rest.");
    expect(close(guides.groom().points.front()[1], -0.02f), "A guide starts where its hair comes loose.");
    std::vector<Vec3> points = hair.points;
    const auto still = guides.groom().points;
    guides.follow(still, points);
    expect(points == hair.points, "Guides at rest leave the hair at rest.");

    const auto swung = [&](float metres) {
        auto simulated = still;
        const std::size_t each = still.size() / 20;
        for (std::size_t p = 0; p < simulated.size(); ++p) simulated[p][2] += metres * static_cast<float>(p % each) / static_cast<float>(each - 1);
        guides.follow(simulated, points);
    };
    swung(0.02f);
    for (std::uint32_t n = 0; n < 150; ++n)
    {
        expect(points[n * 8 + 2] == hair.points[n * 8 + 2], "Hair stays put up to where it comes loose.");
        expect(points[n * 8 + 7][2] > 0.015f && points[n * 8 + 7][2] < 0.02f, "Tips sway with their guides.");
        if (n) expect(std::abs(points[n * 8 + 7][2] - points[n * 8 - 1][2]) < 0.002f, "Strands side by side move alike.");
    }
    expect(points[199 * 8 + 7] == hair.points[199 * 8 + 7], "Held hair does not sway.");
    swung(5.0f);
    expect(points[7][2] < 0.0501f, "Nothing sways past the most.");
    swung(-0.02f);
    expect(points[7][2] > -0.0015f, "Hair does not sway into the head.");

    const Guides sideways(hair, loose, {{.share = 1, .most = 0.05f, .inward = 0.05f, .along = {1, 0, 0}, .guides = 20}}, {0.1f, -0.03f, -1});
    auto simulated = still;
    for (Vec3& p : simulated) p = {p[0] + 0.01f, p[1] + 0.01f, p[2] + 0.01f};
    sideways.follow(simulated, points);
    expect(points[7][0] > hair.points[7][0] + 0.005f && std::abs(points[7][1] - hair.points[7][1]) < 0.004f && close(points[7][2], hair.points[7][2]), "Hair kept to one way sways no other.");

    // One half of the guides swings against the other.
    const auto apart = [&](float together) {
        const Guides tied(hair, loose, {{.share = 1, .most = 0.05f, .inward = 0.05f, .together = together, .guides = 20}}, {0.1f, -0.03f, -1});
        simulated = still;
        const std::size_t each = still.size() / 20;
        for (std::size_t p = 0; p < simulated.size(); ++p) simulated[p][2] += (p / each < 10 ? 0.02f : -0.02f) * static_cast<float>(p % each) / static_cast<float>(each - 1);
        tied.follow(simulated, points);
        float most = 0;
        for (std::size_t n = 0; n < 150; ++n) most = std::max(most, std::abs(points[n * 8 + 7][2] - hair.points[n * 8 + 7][2]));
        return most;
    };
    expect(apart(0) > 0.005f && apart(1) < 0.001f, "Tied hair swings as one.");

    swung(0.02f);
    for (std::size_t i = 1; i < 8; ++i)
        expect(std::abs(std::hypot(points[i][0] - points[i - 1][0], points[i][1] - points[i - 1][1], points[i][2] - points[i - 1][2])
            - std::hypot(hair.points[i][0] - hair.points[i - 1][0], hair.points[i][1] - hair.points[i - 1][1], hair.points[i][2] - hair.points[i - 1][2])) < 1e-5f, "Swinging hair keeps its length.");
}

void gathersLooseHairIntoLocks()
{
    Groom hair = curtain(40);
    const Groom before = hair;
    std::vector<Loose> loose(40, Loose{.group = 0, .from = 0});
    loose[39] = {};
    gather(hair, loose, 0.02f, 0.75f);
    expect(close(hair.points[5 * 8][0], before.points[5 * 8][0]), "Roots stay apart.");
    expect(std::abs(hair.points[8 * 8 + 7][0] - hair.points[7][0]) < 0.003f, "Tips come together.");
    expect(hair.points[39 * 8 + 7] == before.points[39 * 8 + 7], "Held hair is not gathered.");
    hair = before;
    hair.strands[8].isClose = true;
    gather(hair, loose, 0.02f, 0.75f);
    expect(hair.points[8 * 8 + 7] == before.points[8 * 8 + 7], "Nor is what keeps close to its own path.");
}

void hangsTheMoustacheOverTheLip()
{
    const Groom hairs = curtain(40);
    float end = 1;
    for (const auto& p : hairs.points) end = std::min(end, p[1]);
    const float lowest = end - 0.004f;
    const Groom longer = hangOver(hairs, {.share = 0.5f, .shortest = 0.002f, .longest = 0.02f, .lowest = lowest});
    expect(longer.strands.size() == hairs.strands.size() && longer.points.size() == hairs.points.size(), "No hair is lost.");
    std::size_t hanging = 0;
    for (std::size_t s = 0; s < hairs.strands.size(); ++s)
    {
        const Strand &was = hairs.strands[s], &is = longer.strands[s];
        expect(close(longer.points[is.firstPoint][1], hairs.points[was.firstPoint][1]), "Roots stay.");
        const float tip = longer.points[is.firstPoint + is.pointCount - 1][1];
        expect(tip >= lowest - 1e-5f, "None hangs past the mouth.");
        if (tip < hairs.points[was.firstPoint + was.pointCount - 1][1] - 0.001f) ++hanging;
    }
    expect(hanging > 8 && hanging < 32, "Some hang over the lip, not all.");
}

void coloursSkinHairLikeTheCards()
{
    Groom beard = curtain(3), hairs = curtain(20);
    beard.looks.assign(beard.points.size(), {{0.5f, 0.4f, 0.2f}, {0.1f, 0.3f}});
    hairs.looks.assign(hairs.points.size(), {{0.9f, 0.1f, 0.1f}, {-1, -1}, {0, 0, 1}});
    colourLike(hairs, beard);
    expect(hairs.looks.back().color == Vec3{0.5f, 0.4f, 0.2f} && hairs.looks.back().uv == Vec2{0.1f, 0.3f}, "Hair on the skin takes the cards' colour.");
    expect(hairs.looks.back().normal == Vec3{0, 0, 1}, "It keeps the way it faces.");
}

void shadesByDepth()
{
    // A mat of hair twelve millimetres thick over a head below it.
    Groom hair;
    for (int layer = 0; layer < 5; ++layer)
        for (int n = 0; n < 60; ++n)
        {
            hair.strands.push_back({.firstPoint = static_cast<std::uint32_t>(hair.points.size()), .pointCount = 5, .rootUv = {0.2f, 0}, .tipUv = {0.2f, 1}});
            for (int i = 0; i < 5; ++i) hair.points.push_back({0.001f * static_cast<float>(n), 0.1f + 0.003f * static_cast<float>(layer), 0.012f * static_cast<float>(i)});
        }
    const auto shading = shadingOf(hair, {0.03f, 0, 0.024f}, {0, 0, -1});
    const std::size_t inner = 30 * 5 + 2, outer = (4 * 60 + 30) * 5 + 2;
    expect(shading.normals.size() == hair.points.size() && shading.normals[outer][1] > 0.95f && shading.normals[inner][1] > 0.8f, "Hair faces away from the head.");
    expect(shading.openness[outer] > 0.4f && shading.openness[inner] < shading.openness[outer] * 0.6f, "Hair under other hair is darker.");
    hair.looks = looksOf(hair);
    for (std::size_t i = 0; i < hair.looks.size(); ++i) hair.looks[i].color = i / 5 % 2 ? Vec3{1, 1, 1} : Vec3{};
    const auto tones = shadingOf(hair, {0.03f, 0, 0.024f}, {0, 0, -1}).tones;
    expect(tones.size() == hair.points.size() && std::abs(tones[outer][0] - 0.5f) < 0.1f && std::abs(tones[outer + 5][0] - 0.5f) < 0.1f, "Hairs side by side share a tone.");
    const auto looks = looksOf(hair);
    expect(close(looks[2].uv[0], 0.2f) && close(looks[2].uv[1], 0.5f), "A point knows its place on the card.");
}

void coversTheBareScalp()
{
    // A flat top of a head, with hair on its left half only.
    const std::vector<Vec3> corners{{-0.05f, 0.1f, -0.05f}, {0.05f, 0.1f, -0.05f}, {0.05f, 0.1f, 0.05f}, {-0.05f, 0.1f, 0.05f}, {0, -0.1f, 0}};
    const std::vector<Vec2> uvs(5, Vec2{0.1f, 0.1f});
    const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
    const std::array meshes{PaintedMesh{.positions = corners, .uvs = uvs, .indices = indices}};
    Groom hair, sites;
    for (std::uint32_t n = 0; n < 50; ++n)
    {
        hair.strands.push_back({.firstPoint = n * 2, .pointCount = 2});
        hair.points.push_back({-0.05f + 0.001f * static_cast<float>(n), 0.1f, -0.05f});
        hair.points.push_back({-0.05f + 0.001f * static_cast<float>(n), 0.1f, 0.05f});
    }
    for (const float x : {-0.03f, 0.03f})
    {
        sites.strands.push_back({.firstPoint = static_cast<std::uint32_t>(sites.points.size()), .pointCount = 2});
        sites.points.insert(sites.points.end(), 2, {x, 0.1f, 0});
    }
    const auto bare = bareOf(sites, hair, 5);
    expect(bare.strands.size() == 1 && bare.points[0][0] > 0, "Only where there is no hair does the scalp show.");

    // The middle is under the top, as a head's is.
    Groom sunk;
    for (int n = -3; n <= 3; ++n) sunk.points.push_back({0.01f * static_cast<float>(n), 0.096f, 0.005f});
    sunk.points.push_back({0, 0.12f, 0});
    liftOff(sunk, meshes, {}, -0.2f, 0.002f);
    expect(close(sunk.points.back()[1], 0.12f), "Hair off the head stays where it is.");
    sunk.points.pop_back();
    for (const auto& point : sunk.points) expect(point[1] > 0.0995f && point[1] < 0.11f, "Hair in the head is lifted onto it.");
}

void writesDebugObjAndAppends()
{
    const CardData card;
    const auto image = stripedImage(false);
    auto settings = flatSettings();
    settings.strands = 4;
    const std::array cards{card.mesh()};
    const auto groom = extract(cards, image.image(), Below, settings);

    std::ostringstream text;
    expect(writeObj(groom, text), "The OBJ writer succeeds.");
    std::istringstream lines(text.str());
    std::size_t vertices = 0, polylines = 0;
    for (std::string line; std::getline(lines, line);)
    {
        if (line.starts_with("v ")) ++vertices;
        else if (line.starts_with("l "))
        {
            ++polylines;
            std::istringstream indices(line.substr(2));
            std::size_t index = 0, count = 0;
            while (indices >> index)
            {
                expect(index >= 1 && index <= groom.points.size(), "OBJ indices are one-based and in range.");
                ++count;
            }
            expect(count == settings.pointsPerStrand, "Each OBJ line has the strand's points.");
        }
    }
    expect(vertices == groom.points.size() && polylines == groom.strands.size(), "The OBJ holds every point and strand.");

    Groom first = groom;
    const std::array cards19{card.mesh(19)};
    Groom second = extract(cards19, image.image(), Below, settings);
    const auto offset = static_cast<std::uint32_t>(first.points.size());
    append(first, std::move(second));
    expect(first.strands.size() == groom.strands.size() * 2 && first.points.size() == groom.points.size() * 2, "Append keeps both grooms.");
    expect(first.strands[groom.strands.size()].firstPoint == offset && first.strands.back().mesh == 19, "Append offsets the second groom's vertices.");

    const auto file = std::filesystem::temp_directory_path() / "phantom_fx_strand_hair_test.obj";
    expect(writeObj(groom, file), "The OBJ file can be written.");
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    std::filesystem::remove(file, error);
    expect(!error && size > 0, "The OBJ file is not empty.");
}

void extractsEveryUvIslandInACardMesh()
{
    CardData card;
    // Two separately UV-mapped quads in one mesh, as a hair-card mesh from the atlas has.
    card.positions = {{0, 0, 0}, {0.1f, 0, 0}, {0, 0.2f, 0}, {0.1f, 0.2f, 0}, {0.2f, 0, 0}, {0.3f, 0, 0}, {0.2f, 0.2f, 0}, {0.3f, 0.2f, 0}};
    card.uvs = {{0, 0}, {0.4f, 0}, {0, 0.5f}, {0.4f, 0.5f}, {0.6f, 0.5f}, {1, 0.5f}, {0.6f, 1}, {1, 1}};
    card.indices = {0, 1, 2, 1, 3, 2, 4, 5, 6, 5, 7, 6};

    ImageData image{128, 128, std::vector<std::uint8_t>(128u * 128u * 4, 0)};
    const auto paint = [&](int x0, int x1, int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
                image.rgba[(static_cast<std::size_t>(y) * 128 + x) * 4 + 3] = 255;
    };
    // Island one: roots at v = 0, strands to v = 0.4, columns inside u = 0..0.4.
    paint(10, 16, 0, 52);
    paint(30, 36, 0, 52);
    // Island two: roots at v = 1, strands down to v = 0.6, columns inside u = 0.6..1.
    paint(80, 86, 76, 128);
    paint(105, 111, 76, 128);

    const std::array cards{card.mesh()};
    const auto groom = extract(cards, image.image(), Below, flatSettings());
    expect(groom.cards == 2, "Each UV island is a card of its own.");
    int first = 0, second = 0;
    for (const auto& strand : groom.strands)
    {
        const auto& root = groom.points[strand.firstPoint];
        const auto& tip = groom.points[strand.firstPoint + strand.pointCount - 1];
        ++(root[0] < 0.15f ? first : second);
        expect((root[0] < 0.15f) == (tip[0] < 0.15f) && tip[1] > root[1], "A strand stays on its island.");
    }
    expect(first > 0 && second > 0, "Both islands contribute strands.");
}

void tracesPaintedHairOnDarkRegions()
{
    const std::vector<Vec3> positions{{0, 0, 0}, {0.1f, 0, 0}, {0, 0.1f, 0}, {0.1f, 0.1f, 0}};
    const std::vector<Vec2> uvs{{0, 1}, {1, 1}, {0, 0}, {1, 0}};
    const std::vector<std::uint32_t> indices{0, 1, 2, 1, 3, 2};
    const std::array meshes{PaintedMesh{.mesh = 10, .positions = positions, .uvs = uvs, .indices = indices}};

    ImageData image{128, 128, std::vector<std::uint8_t>(128u * 128u * 4, 255)};
    for (std::size_t i = 0; i < 128u * 128u; ++i)
    {
        image.rgba[4 * i] = 200;
        image.rgba[4 * i + 1] = 180;
        image.rgba[4 * i + 2] = 160;
    }
    for (int y = 0; y < 128; ++y)
        for (int x = 20; x < 30; ++x)
            for (const int xx : {x, x + 50})
            {
                auto& p = image.rgba[(static_cast<std::size_t>(y) * 128 + xx) * 4];
                p = 60;
                image.rgba[(static_cast<std::size_t>(y) * 128 + xx) * 4 + 1] = 50;
                image.rgba[(static_cast<std::size_t>(y) * 128 + xx) * 4 + 2] = 40;
            }

    PaintedSettings settings;
    settings.roots = 50;
    settings.pointsPerStrand = 8;
    settings.strandLength = 0.05f;
    settings.lateralSpread = 0;
    const auto groom = extractPainted(meshes, image.image(), settings);
    expect(groom.usedTexture && groom.rootsTraced == 50 && groom.strands.size() == 50, "Painted hair samples its root mask over the mesh.");
    for (const auto& strand : groom.strands)
    {
        expect(strand.pointCount == settings.pointsPerStrand && strand.mesh == 10, "Painted strands keep their source mesh and point count.");
        const float x = strand.rootUv[0] * 128.0f;
        expect((x >= 18.0f && x <= 31.0f) || (x >= 68.0f && x <= 81.0f), "Painted roots fall only on the dark hair mask.");
        expect(strand.color[0] < 0.4f, "Painted strands take their colour from the hair texture.");
        const auto& root = groom.points[strand.firstPoint];
        const auto& tip = groom.points[strand.firstPoint + strand.pointCount - 1];
        expect(tip[1] < root[1] - 0.01f, "Painted strands flow down the face of the head mesh.");
        expect(tip[2] > root[2] + 0.0005f && std::abs(root[2] - settings.lift * 0.25f) < 1e-5f, "Painted strands lift off the surface along its normal.");
    }
}

void samplesAlphaImages()
{
    ImageData image{2, 2, std::vector<std::uint8_t>(16, 0)};
    for (std::size_t i = 0; i < 4; ++i) image.rgba[4 * i + 3] = static_cast<std::uint8_t>(i * 60);
    const auto alpha = image.image();
    expect(close(alpha.sample(0.25f, 0.25f)[3], 0.0f) && close(alpha.sample(0.75f, 0.75f)[3], 180.0f / 255.0f),
        "Sampling at texel centres reads that texel.");
    expect(close(alpha.sample(-0.25f, 0.25f)[3], 60.0f / 255.0f, 1e-6f) && close(AlphaImage{}.sample(0.5f, 0.5f)[3], 1.0f, 1e-6f),
        "Sampling wraps, and an unknown texture is solid.");
}
}

void soaksInTheRain()
{
    expect(wetnessAfter(0, 1, false) == 0 && wetnessAfter(1, 1, true) == 1, "Dry hair stays dry without rain, and soaked hair soaked in it.");
    expect(wetnessAfter(0.4f, 0, true) == 0.4f && wetnessAfter(0.4f, 0, false) == 0.4f, "Hair stays as wet as it is while the game is paused.");
    expect(std::abs(wetnessAfter(0, 15, true) - 0.5f) < 1e-4f && wetnessAfter(0.5f, 46, false) == 0, "Hair is half soaked after 15 seconds of rain, and dry 46 after it.");
}

int main()
{
    try
    {
        tracesTheHairPaintedOnACard();
        rootsStrandsAtTheScalp();
        findsHairThatTouchesNoEdge();
        spreadsStrandsOffTheCard();
        followsALockToItsTip();
        growsABeardDownItsCards();
        combsPaintedHairAsTheHairBeside();
        regrowsStrandsOffTheirCards();
        makesRibbonsForRays();
        trimsThePonytail();
        letsWispsOutOfThePonytail();
        combsTheBack();
        combsTheSides();
        roundsSharpTurns();
        putsStationsWhereAHairBends();
        hangsBesideTheNeckAndOverTheNape();
        leavesOutHairAcrossTheRest();
        leavesOutHairAstrayAtTheSides();
        takesTheLocksDownATemple();
        followsHairThatGoesOn();
        growsHairOutOfTheScalp();
        sweepsTheTopFromAParting();
        laysHairAcrossTheHorn();
        cutsLongHairNoShorterThanOther();
        laysTheStrapOnTheHair();
        keepsTheWayTipsCurlBesideTheNeck();
        tiesTheHairThroughTheBand();
        softensTheHairline();
        plantsRootsAndTakesTheFringe();
        laysLocksOverTheTop();
        soaksInTheRain();
        takesTheLocksThatEndThere();
        keepsTheBodyUnderTheHead();
        looseHairFollowsItsGuides();
        gathersLooseHairIntoLocks();
        hangsTheMoustacheOverTheLip();
        coloursSkinHairLikeTheCards();
        shadesByDepth();
        coversTheBareScalp();
        writesDebugObjAndAppends();
        extractsEveryUvIslandInACardMesh();
        tracesPaintedHairOnDarkRegions();
        samplesAlphaImages();
    }
    catch (const std::exception& error)
    {
        std::cerr << "strand_hair_tests: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
