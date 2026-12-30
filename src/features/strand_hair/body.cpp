// The body the hair touches; body.hpp describes it.
#include "features/strand_hair/body.hpp"

#include "passes/ray_tracing/scene_description.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace phantom_fx::strand_hair
{
namespace
{
// In the bind pose all the player's bodies share.
constexpr Vec3 Neck{0.0f, 0.45f, -0.03f};
constexpr float Reach = 0.25f, Lowest = 0.25f;
constexpr std::size_t FewestPoints = 12;
}

std::vector<BodyPiece> bodyPiecesOf(const scene_description::Model& model)
{
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<Vec3>> pieces;
    for (const auto& part : model.parts)
        for (std::size_t v = 0; v < std::min({part.vertices.size(), part.bones.size(), part.weights.size()}); ++v)
        {
            const Vec3& p = part.vertices[v];
            if (p[1] < Lowest || std::hypot(p[0] - Neck[0], p[1] - Neck[1], p[2] - Neck[2]) > Reach) continue;

            std::uint32_t bone = 0, most = 0;
            for (int k = 0; k < 4; ++k)
                if (const std::uint32_t weight = (part.weights[v] >> (8 * k)) & 0xFFu; weight > most)
                {
                    most = weight;
                    bone = static_cast<std::uint32_t>((part.bones[v] >> (16 * k)) & 0xFFFFu);
                }
            if (most) pieces[{part.group, bone}].push_back(p);
        }

    std::vector<BodyPiece> result;
    for (auto& [key, points] : pieces) result.push_back({key.first, key.second, std::move(points)});
    return result;
}

std::vector<BodyShape> bodyShapesOf(std::span<const BodyPiece> pieces, const std::vector<bool>& shownGroups)
{
    std::map<std::uint32_t, std::vector<Vec3>> bones;
    for (const BodyPiece& piece : pieces)
        if (piece.group < shownGroups.size() && shownGroups[piece.group]) bones[piece.bone].insert(bones[piece.bone].end(), piece.points.begin(), piece.points.end());

    std::vector<BodyShape> result;
    for (auto& [bone, points] : bones)
        if (points.size() >= FewestPoints) result.push_back({bone, std::move(points)});
    return result;
}
}
