#pragma once

#include "features/strand_hair/groom.hpp"

#include <cstdint>
#include <span>

// Painted hair on a solid head/face mesh: roots are sampled over the textured surface where the base
// texture is dark hair, and strands flow along the painted strands and downward off the surface.
namespace phantom_fx::strand_hair
{
struct PaintedMesh
{
    std::uint16_t mesh{};
    std::span<const Vec3> positions;
    std::span<const Vec2> uvs;
    std::span<const std::uint32_t> indices;
};

struct PaintedSettings
{
    float hairLuma{0.30f};
    float darkestLuma{0.015f};
    std::uint32_t roots{9000};
    std::uint32_t pointsPerStrand{3};
    // Stubble: the texture already shows the hair, and a longer straight strand leaves the head.
    float strandLength{0.007f};
    float radius{0.00013f};
    float lift{0.001f};
    float flowWeight{0.8f};
    float lateralSpread{0.001f};
    std::uint64_t seed{0x243F6A8885A308D3ull};
};

// The painted strands' roots that lie within `reach` of `hair`, each grown into a strand that runs as the hair beside it does
// and stays off the head: what fills the parting between the cards.
Groom combInto(const Groom& painted, const Groom& hair, std::span<const Vec3> head, float reach = 0.045f);
// Of `sites`' strands, those whose root has fewer than `least` of `hair`'s strands within `about` metres: where the scalp shows.
Groom bareOf(const Groom& sites, const Groom& hair, std::size_t least = 40, float about = 0.006f);
// Lifts the points of `hair` above `lowest` that lie in the head, or on it, to `clearance` off it. The head is what `meshes`
// have outside `leftOut` of their texture (the ears).
void liftOff(Groom& hair, std::span<const PaintedMesh> meshes, const UvBox& leftOut, float lowest, float clearance = 0.0022f);
Groom extractPainted(std::span<const PaintedMesh> meshes, const AlphaImage& texture, const PaintedSettings& settings = {});
}
