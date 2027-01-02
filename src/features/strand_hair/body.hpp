#pragma once

#include "features/strand_hair/groom.hpp"
#include "features/strand_hair/simulation.hpp"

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

Matrix product(const Matrix& a, const Matrix& b) noexcept;

// The game poses the head and the body one after the other, and a reading in between has one a pose ahead: the shoulders, centimetres
// off, would strike the hair. The body has a head bone too, always as far from the hair's, which tells how far off it is.
class HeadLink
{
public:
    void reset() noexcept { *this = {}; }
    // What takes the body's bones to where they belong under `head`; nothing until the two have stood in step for a while.
    Matrix step(const Matrix& head, const Matrix& bodysHead) noexcept;

private:
    Matrix last{}, settled{}; // The body's head bone in the head's space
    std::uint32_t steady{};
    bool isSettled{};
};
}
