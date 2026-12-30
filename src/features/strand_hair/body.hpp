#pragma once

#include "features/strand_hair/groom.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace phantom_fx::scene_description
{
struct Model;
}

// What of a character's body and clothes is near enough to the neck for the hair to touch: the collar, the shoulders, the back.
namespace phantom_fx::strand_hair
{
// A model's points there that move with one bone, in the bind pose, and the mesh group they are of.
struct BodyPiece
{
    std::uint32_t group{}, bone{};
    std::vector<Vec3> points;
};

std::vector<BodyPiece> bodyPiecesOf(const scene_description::Model& model);

// A bone's points, of all the pieces whose group is shown; those too few to make a solid are left out.
struct BodyShape
{
    std::uint32_t bone{};
    std::vector<Vec3> points;
};

std::vector<BodyShape> bodyShapesOf(std::span<const BodyPiece> pieces, const std::vector<bool>& shownGroups);
}
