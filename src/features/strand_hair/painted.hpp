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
// It follows hair that goes on for `least` metres more: copies of a short end are stubs.
Groom combInto(const Groom& painted, const Groom& hair, std::span<const Vec3> head, float reach = 0.045f, float least = 0);
// Moves each strand of `hair` in front of `furthestBack` so that it starts at one of `sites`' roots within `reach`, its tip left in
// place: one that started off the head would hover.
void plant(Groom& hair, const Groom& sites, float furthestBack, float reach = 0.045f);
// Thins `hair` out, and makes it finer, towards the edge of where `sites` grow: `reach` metres in it is whole. `middle` is the head's.
// Not within `about` of `wound`, which hair grows right up to.
void softenHairline(Groom& hair, const Groom& sites, const Vec3& middle, const Vec3& wound = {}, float about = 0, float reach = 0.014f);
// Takes out of `hair`, and returns, the strands that hang over the bare skin of the face: with a point in front of and above
// `face` that is further from every one of `sites`' roots than from the head by more than `over`.
Groom takeFringe(Groom& hair, const Groom& sites, std::span<const Vec3> head, const Vec3& face, float over = 0.01f);
// Of `sites`' strands, those whose root has fewer than `least` of `hair`'s strands within `about` metres: where the scalp shows.
Groom bareOf(const Groom& sites, const Groom& hair, std::size_t least = 40, float about = 0.006f);
// Lifts the points of `hair` above `lowest` that lie in the head, or on it, to `clearance` off it. The head is what `meshes`
// have outside `leftOut` of their texture (the ears).
void liftOff(Groom& hair, std::span<const PaintedMesh> meshes, const UvBox& leftOut, float lowest, float clearance = 0.0022f);
Groom extractPainted(std::span<const PaintedMesh> meshes, const AlphaImage& texture, const PaintedSettings& settings = {});
}
