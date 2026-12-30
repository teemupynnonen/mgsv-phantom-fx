// The simulated strands and their followers; guides.hpp describes them.
#include "features/strand_hair/guides.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace phantom_fx::strand_hair
{
namespace
{
float distance(const Vec3& a, const Vec3& b) noexcept
{
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

float lengthOf(const Groom& groom, const Strand& strand) noexcept
{
    float length = 0;
    for (std::uint32_t i = 1; i < strand.pointCount; ++i) length += distance(groom.points[strand.firstPoint + i], groom.points[strand.firstPoint + i - 1]);
    return length;
}
}

Guides::Guides(const Groom& hair, std::uint32_t count, std::size_t apart, std::vector<float> freedom)
    : rest(hair.points), freedoms(std::move(freedom)), strands(hair.strands)
{
    if (hair.strands.empty() || !count) throw std::runtime_error("no strands to guide the hair");
    if (freedoms.size() != rest.size()) throw std::runtime_error("the hair's points differ in number from their freedoms");
    const std::uint32_t points = hair.strands.front().pointCount;
    if (std::ranges::any_of(hair.strands, [&](const Strand& strand) { return strand.pointCount != points; }))
        throw std::runtime_error("the hair's strands differ in their number of points");

    // Strands come in no order, so every so manieth is spread evenly.
    const std::size_t every = std::max<std::size_t>(1, hair.strands.size() / count);
    std::vector<float> lengths;
    std::uint32_t guidesApart = 0; // The first of those apart
    constexpr std::size_t EveryApart = 4;
    for (std::size_t s = 0; s < hair.strands.size(); s = s < apart ? std::min(s + every, std::max(apart, s + 1)) : s + EveryApart)
    {
        if (s < apart) ++guidesApart;
        Strand guide = hair.strands[s];
        const auto first = hair.points.begin() + guide.firstPoint;
        lengths.push_back(lengthOf(hair, guide));
        guide.firstPoint = static_cast<std::uint32_t>(guides.points.size());
        guides.points.insert(guides.points.end(), first, first + points);
        guides.strands.push_back(guide);
    }

    std::vector<std::pair<float, std::uint32_t>> nearest;
    for (std::size_t s = 0; s < hair.strands.size(); ++s)
    {
        const Strand& strand = hair.strands[s];
        // Near at the root, the middle and the tip: the ponytail and the neck behind it are near at one end only.
        nearest.clear();
        const auto last = s < apart ? guidesApart : static_cast<std::uint32_t>(guides.strands.size());
        for (std::uint32_t g = s < apart ? 0 : guidesApart; g < last; ++g)
        {
            float far = 0;
            for (const std::uint32_t at : {0u, points / 2, points - 1}) far += distance(hair.points[strand.firstPoint + at], guides.points[guides.strands[g].firstPoint + at]);
            nearest.push_back({far, g});
        }
        const std::size_t taken = std::min(Followed, nearest.size());
        const std::size_t sorted = std::min(taken + 1, nearest.size());
        std::ranges::partial_sort(nearest, nearest.begin() + static_cast<std::ptrdiff_t>(sorted));

        // Down to nothing at the first guide left out, so that strands side by side move alike.
        const float reach = std::max(nearest[sorted - 1].first * 1.01f, 1e-6f), length = lengthOf(hair, strand);
        Follower follower;
        float total = 0;
        for (std::size_t i = 0; i < taken; ++i)
        {
            const float near = 1 - nearest[i].first / reach;
            follower.guides[i] = nearest[i].second;
            follower.shares[i] = near * near + 1e-6f;
            total += follower.shares[i];
        }
        // A strand shorter than its guide sways less.
        for (std::size_t i = 0; i < taken; ++i)
            follower.shares[i] *= std::min(1.0f, length / std::max(lengths[follower.guides[i]], 1e-6f)) / total;
        followers.push_back(follower);
    }
}

void Guides::follow(std::span<const Vec3> simulated, float most, std::span<Vec3> points) const
{
    std::vector<Vec3> moved(guides.points.size());
    for (std::size_t i = 0; i < moved.size(); ++i)
    {
        const float away = distance(simulated[i], guides.points[i]), share = away > most ? most / away : 1;
        for (int axis = 0; axis < 3; ++axis) moved[i][axis] = (simulated[i][axis] - guides.points[i][axis]) * share;
    }
    for (std::size_t s = 0; s < strands.size(); ++s)
    {
        const Strand& strand = strands[s];
        for (std::uint32_t i = 0; i < strand.pointCount; ++i)
        {
            Vec3 point = rest[strand.firstPoint + i];
            for (std::size_t g = 0; g < Followed; ++g)
            {
                const Vec3& by = moved[guides.strands[followers[s].guides[g]].firstPoint + i];
                for (int axis = 0; axis < 3; ++axis) point[axis] += by[axis] * followers[s].shares[g] * freedoms[strand.firstPoint + i];
            }
            points[strand.firstPoint + i] = point;
        }
    }
}
}
