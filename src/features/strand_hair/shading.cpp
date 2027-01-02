// The hair's shading by its density; shading.hpp describes it.
#include "features/strand_hair/shading.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace phantom_fx::strand_hair
{
namespace
{
constexpr float Cell = 0.0025f; // Metres
constexpr int Margin = 8;       // Cells about the hair

Vec3 along(const Vec3& a, const Vec3& way, float far) noexcept
{
    return {a[0] + way[0] * far, a[1] + way[1] * far, a[2] + way[2] * far};
}

Vec3 normalized(const Vec3& a, const Vec3& fallback) noexcept
{
    const float length = std::hypot(a[0], a[1], a[2]);
    return length > 1e-9f ? Vec3{a[0] / length, a[1] / length, a[2] / length} : fallback;
}

class Grid
{
public:
    explicit Grid(std::span<const Vec3> points)
    {
        Vec3 most = least = points.front();
        for (const Vec3& p : points)
            for (int axis = 0; axis < 3; ++axis)
            {
                least[axis] = std::min(least[axis], p[axis]);
                most[axis] = std::max(most[axis], p[axis]);
            }
        for (int axis = 0; axis < 3; ++axis)
        {
            least[axis] -= Margin * Cell;
            size[axis] = static_cast<int>((most[axis] - least[axis]) / Cell) + Margin + 2;
        }
        values.resize(static_cast<std::size_t>(size[0]) * size[1] * size[2]);
    }

    void add(const Vec3& p, float amount)
    {
        eachCorner(p, [&](std::size_t index, float share) { values[index] += amount * share; });
    }

    float at(const Vec3& p) const
    {
        float sum = 0;
        eachCorner(p, [&](std::size_t index, float share) { sum += values[index] * share; });
        return sum;
    }

    void blur(int passes)
    {
        const std::array<std::size_t, 3> strides{1, static_cast<std::size_t>(size[0]), static_cast<std::size_t>(size[0]) * size[1]};
        std::vector<float> from;
        for (int pass = 0; pass < passes; ++pass)
            for (const std::size_t stride : strides)
            {
                from = values;
                // The margin is empty, so what wraps round at the edges is nothing.
                for (std::size_t i = stride; i + stride < values.size(); ++i) values[i] = 0.25f * (from[i - stride] + from[i + stride]) + 0.5f * from[i];
            }
    }

    std::vector<float> values;

private:
    template<class Action>
    void eachCorner(const Vec3& p, Action&& action) const
    {
        std::array<int, 3> cell{};
        Vec3 part{};
        for (int axis = 0; axis < 3; ++axis)
        {
            const float place = (p[axis] - least[axis]) / Cell;
            cell[axis] = static_cast<int>(std::floor(place));
            part[axis] = place - static_cast<float>(cell[axis]);
            if (cell[axis] < 0 || cell[axis] + 1 >= size[axis]) return;
        }
        for (int corner = 0; corner < 8; ++corner)
        {
            const int x = corner & 1, y = corner >> 1 & 1, z = corner >> 2;
            action((static_cast<std::size_t>(cell[2] + z) * size[1] + cell[1] + y) * size[0] + cell[0] + x,
                (x ? part[0] : 1 - part[0]) * (y ? part[1] : 1 - part[1]) * (z ? part[2] : 1 - part[2]));
        }
    }

    Vec3 least{};
    std::array<int, 3> size{};
};
}

Shading shadingOf(const Groom& hair, const Vec3& middle, const Vec3& tie)
{
    Shading shading;
    if (hair.points.empty()) return shading;

    Grid density(hair.points);
    std::vector<Vec3> places; // Along every strand, half a cell apart
    for (const Strand& strand : hair.strands)
        for (std::uint32_t i = strand.firstPoint; i + 1 < strand.firstPoint + strand.pointCount; ++i)
        {
            const Vec3 &a = hair.points[i], &b = hair.points[i + 1];
            const Vec3 between{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const float length = std::hypot(between[0], between[1], between[2]);
            const int steps = std::max(1, static_cast<int>(length / (Cell / 2)));
            for (int step = 0; step < steps; ++step)
            {
                places.push_back(along(a, between, (static_cast<float>(step) + 0.5f) / static_cast<float>(steps)));
                density.add(places.back(), length / static_cast<float>(steps));
            }
        }
    density.blur(2);

    // What the light cannot come through: thick hair, little more than hair of a usual thickness, and the head.
    float sum = 0, count = 0;
    for (const float value : density.values)
        if (value > 0)
        {
            sum += value;
            ++count;
        }
    const float usual = std::max(sum / std::max(count, 1.0f), 1e-9f);
    Grid solid = density;
    for (float& value : solid.values) value /= value + usual;
    const auto outOfHead = [&](const Vec3& p) {
        // Under its middle the head goes on as the neck.
        return normalized({p[0] - middle[0], std::max(0.0f, p[1] - middle[1]), p[2] - middle[2]}, {0, 1, 0});
    };
    Grid head = density;
    std::ranges::fill(head.values, 0.0f);
    for (const Vec3& p : places)
        if (p[2] > tie[2])
            for (int k = 1; k < 16; ++k) head.add(along(p, outOfHead(p), -static_cast<float>(k) * Cell), 1);
    for (std::size_t i = 0; i < solid.values.size(); ++i) solid.values[i] = std::max(solid.values[i], std::min(1.0f, head.values[i]));
    solid.blur(4);

    std::vector<float> depths;
    for (const Vec3& p : hair.points)
    {
        Vec3 thinner{};
        for (int axis = 0; axis < 3; ++axis)
        {
            Vec3 step{};
            step[axis] = Cell;
            thinner[axis] = solid.at(along(p, step, -1)) - solid.at(along(p, step, 1));
        }
        // Deep in the hair it thins no way in particular: out of the head, then.
        const Vec3 normal = normalized(p[2] > tie[2] ? along(thinner, outOfHead(p), 0.2f) : thinner, outOfHead(p));
        shading.normals.push_back(normal);
        float depth = 0;
        for (int step = 2; step <= 10; ++step) depth += density.at(along(p, normal, static_cast<float>(step) * Cell));
        depths.push_back(depth);
    }

    std::vector<float> sorted = depths;
    const auto median = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
    std::ranges::nth_element(sorted, median);
    for (const float depth : depths) shading.openness.push_back(std::exp(-0.7f * depth / std::max(*median, 1e-9f)));

    const auto looks = looksOf(hair);
    Grid counts(hair.points);
    for (const Vec3& p : hair.points) counts.add(p, 1);
    counts.blur(3);
    shading.tones.resize(hair.points.size());
    for (int c = 0; c < 3; ++c)
    {
        Grid sums(hair.points);
        for (std::size_t i = 0; i < hair.points.size(); ++i) sums.add(hair.points[i], looks[i].color[c]);
        sums.blur(3);
        for (std::size_t i = 0; i < hair.points.size(); ++i) shading.tones[i][c] = sums.at(hair.points[i]) / std::max(counts.at(hair.points[i]), 1e-9f);
    }
    return shading;
}
}
