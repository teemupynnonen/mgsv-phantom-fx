#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

// Builds a strand groom from the game's card hair: strands start anywhere on the cards' opaque hair, are traced both ways
// along the hair painted there until it ends, and are rooted at the end nearer the scalp.
namespace phantom_fx::strand_hair
{
using Vec2 = std::array<float, 2>;
using Vec3 = std::array<float, 3>;

// A hair card mesh in bind pose, its UVs indexing the alpha texture directly.
struct CardMesh
{
    std::uint16_t mesh{};
    std::span<const Vec3> positions;
    std::span<const Vec2> uvs;
    std::span<const std::uint32_t> indices;
};

// RGBA8 texture, row-major; invalid when the texture could not be decoded, when strands take the card whole.
struct AlphaImage
{
    std::uint32_t width{}, height{};
    std::span<const std::uint8_t> rgba;

    bool valid() const noexcept;
    // Bilinear sample, wrapped, 0..1 per channel; white when invalid.
    std::array<float, 4> sample(float u, float v) const noexcept;
};

// A part of a texture, by its corners.
struct UvBox
{
    Vec2 from{}, to{};
};

struct Settings
{
    std::uint32_t strands{11000};
    std::uint32_t pointsPerStrand{12};
    float radius{0.00013f};
    std::uint32_t drawnHairs{6};
    UvBox leftOut{}; // Cards whose texture lies here are not hair of this kind
    float alphaThreshold{0.35f};
    float stepTexels{3.0f};
    std::uint32_t maxGapSteps{2};
    std::uint32_t flowCell{4}; // Texels; finer tells thin locks apart, coarser runs smoother
    float shortest{0.012f}, longest{0.2f}; // Metres
    float hangsBelow{-1e9f}; // Strands wholly below this height hang: their root is the upper end
    // Off the card's surface and to its side at the tip, a third of it at the root, so a flat card has some depth.
    float spread{0.0018f};
    float pull{}; // Texels a step towards where the paint is more solid: thin locks keep apart and run out in a tip
    Vec3 beyond{-1e9f, -1e9f, -1e9f}; // Only hair found above and in front of this
    std::uint64_t seed{0x9E3779B97F4A7C15ull};
};

// Short hair painted across its cards, growing down the texture.
struct BeardSettings
{
    std::uint32_t strands{2500};
    std::uint32_t pointsPerStrand{4};
    float radius{0.00009f};
    // Hair painted on skin instead of on a card: it grows where the texture is darker than this, the denser the darker. 0: a card.
    float skinLuma{};
    float alphaThreshold{0.35f};
    float stepTexels{1.5f};
    float shortest{0.004f}, longest{0.009f}; // Metres; most are short, and the longest grow in patches
    float tilt{0.35f};                       // Radians either way from the painted direction
    float curl{0.5f};                        // The most a hair turns from its middle to an end, radians
    float lift{0.0025f};                     // The most a tip stands off its card
    std::uint64_t seed{0x13198A2E03707344ull};
};

struct Strand
{
    std::uint32_t firstPoint{};
    std::uint32_t pointCount{};
    std::uint16_t mesh{};
    std::uint32_t sourceTriangle{};
    Vec2 rootUv{};
    Vec2 tipUv{};
    Vec2 solidUv{}; // Where along it the texture is the most opaque
    float radius{0.0003f}; // At the root, metres
    std::uint32_t drawnHairs{1}; // How many the renderer grows along it
    bool isClose{};              // Those two at most, and close to its line
    Vec3 color{}, tipColor{}; // The texture's, as the game keeps it: sRGB, 0..1
};

// What a point shows of its card's textures.
struct Look
{
    Vec3 color{};      // As Strand::color
    Vec2 uv{-1, -1};   // Its place on them; negative: on none of the hair cards'
    Vec3 normal{};     // Out of what it grows on; zero: not known
};

struct Groom
{
    std::vector<Vec3> points;
    std::vector<Look> looks; // The points'; empty: between their strand's two ends
    std::vector<Strand> strands;
    std::uint32_t rootsTraced{};
    std::uint32_t cards{};
    bool usedTexture{};
};

// `scalp` is points on the head where hair grows. Empty without a texture.
Groom extract(std::span<const CardMesh> cards, const AlphaImage& image, std::span<const Vec3> scalp, const Settings& settings = {});
// The strands of the cards whose texture lies in `box`; of skin, of what is painted in it.
Groom extractBeard(std::span<const CardMesh> cards, const AlphaImage& image, const UvBox& box, std::span<const Vec3> scalp, const BeardSettings& settings = {});
struct Overhang
{
    float share{0.5f};                       // Of the strands
    float shortest{0.002f}, longest{0.008f}; // Metres past their ends
    float lowest{};                          // No tip hangs below
    float forward{0.2f};                     // How far they lean out, of the way down
    std::uint64_t seed{0xBE5466CF34E90C6Cull};
};
// Of `hairs`, some grown past their card's edge, bending down: a moustache over the lip. In as many points as they had.
Groom hangOver(const Groom& hairs, const Overhang& settings);
// Gives `hairs` the colours and places on the cards of `beard`'s about them: skin darkened by hair is not hair's colour.
void colourLike(Groom& hairs, const Groom& beard);

struct RegrowSettings
{
    float reach{0.012f};                     // Metres over which strands lean the way their neighbours run
    float shortest{0.55f}, longest{1.0f};     // Of the length each had
    float ownPath{0.55f};                    // How much of its own path it keeps
    float rootJitter{0.003f}, height{0.0012f}; // Metres: along the scalp, and off it
    std::uint64_t seed{0x452821E638D01377ull};
};

// The groom grown anew along the way its strands run together, each to a length of its own: so the cards it was traced from
// no longer show, as flat sheets that all end on one edge. `middle` is the head's.
Groom regrow(const Groom& groom, const Vec3& middle, const RegrowSettings& settings = {});

// Whether a strand is of the ponytail itself, not of the hair that runs to the tie.
bool isInPonytail(const Groom& hair, const Strand& strand, const Vec3& tie);
// Hair tied together behind the head.
struct Ponytail
{
    Vec3 tie{};             // Its middle, where it is tied; what lies further back is the ponytail
    float length{0.72f};    // Of what it was, the longest hairs
    float thickness{0.8f};
    float taper{1.0f};      // Its thickness at the tip, of that
    float ragged{0.35f};    // The most a hair is shorter than the longest
};
void trim(Groom& groom, const Ponytail& ponytail);

struct WispSettings
{
    std::uint32_t count{9}, strands{50};     // Wisps, and the strands in each, of which many are drawn shorter
    float shortest{0.015f}, longest{0.032f}; // Metres past the ponytail's end
    float apart{0.007f};                     // The least between two wisps' tips before they grow
    std::uint64_t seed{0xC97C50DD3F84D5B5ull};
};
// Lets thin wisps out of the ponytail's end, longer than the rest and hanging down.
void addWisps(Groom& groom, const Vec3& tie, const WispSettings& settings = {});

// Every `every`th strand as a flat ribbon `width` metres wide, for what traces rays and cannot take every hair. In as many
// meshes as 16-bit indices need.
struct Ribbons
{
    std::vector<Vec3> positions;
    std::vector<Vec2> uvs;
    std::vector<std::uint16_t> indices;
};
std::vector<Ribbons> ribbonsOf(const Groom& groom, std::uint32_t every = 3, float width = 0.0008f);
// Each point's.
std::vector<Look> looksOf(const Groom& groom);
// How far along a strand each of its points lies, 0 to 1, as the renderer thins it and cuts its hairs to lengths of their own.
// Towards both ends of a long strand as if it were `longest` metres: a share of all of it would take the whole ponytail.
std::vector<float> placesAlong(std::span<const Vec3> points, float longest = 0.10f);
// Adds `from` onto `into`, offsetting its strand vertex ranges.
void append(Groom& into, Groom&& from);
}
