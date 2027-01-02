// Where the strands' ribbons have corners; stations.hpp describes it.
#include "features/strand_hair/stations.hpp"

#include <algorithm>
#include <cmath>

namespace phantom_fx::strand_hair
{
namespace
{
// A straight ribbon is still cut there, for its colour and its sway.
constexpr std::uint32_t LongestStep = 4 * StationsPerSegment;

Vec3 onCurve(std::span<const Vec3> points, std::uint32_t station)
{
    const std::size_t last = points.size() - 1, i = std::min<std::size_t>(station / StationsPerSegment, last - 1);
    const float t = static_cast<float>(station - i * StationsPerSegment) / StationsPerSegment;
    const Vec3 &a = points[i ? i - 1 : 0], &b = points[i], &c = points[i + 1], &d = points[std::min(i + 2, last)];
    Vec3 at{};
    for (int k = 0; k < 3; ++k)
        at[k] = b[k] + 0.5f * t * (c[k] - a[k] + t * (2 * a[k] - 5 * b[k] + 4 * c[k] - d[k] + t * (3 * (b[k] - c[k]) + d[k] - a[k])));
    return at;
}

float distanceToLine(const Vec3& p, const Vec3& from, const Vec3& to)
{
    float along = 0, whole = 0;
    for (int k = 0; k < 3; ++k)
    {
        along += (p[k] - from[k]) * (to[k] - from[k]);
        whole += (to[k] - from[k]) * (to[k] - from[k]);
    }
    const float t = whole > 0 ? std::clamp(along / whole, 0.0f, 1.0f) : 0.0f;
    return std::hypot(p[0] - from[0] - t * (to[0] - from[0]), p[1] - from[1] - t * (to[1] - from[1]), p[2] - from[2] - t * (to[2] - from[2]));
}
}

std::vector<std::uint32_t> stationsOf(std::span<const Vec3> points, float tolerance)
{
    if (points.size() < 2) return {};

    std::vector<Vec3> curve(static_cast<std::size_t>(points.size() - 1) * StationsPerSegment + 1);
    for (std::uint32_t i = 0; i < curve.size(); ++i) curve[i] = onCurve(points, i);
    const auto end = static_cast<std::uint32_t>(curve.size() - 1);
    std::vector<std::uint32_t> stations{0};
    while (stations.back() < end)
    {
        const std::uint32_t from = stations.back();
        std::uint32_t to = from + 1;
        const auto isNear = [&](std::uint32_t further) {
            for (std::uint32_t i = from + 1; i < further; ++i)
                if (distanceToLine(curve[i], curve[from], curve[further]) > tolerance) return false;
            return true;
        };
        while (to < end && to < from + LongestStep && isNear(to + 1)) ++to;
        stations.push_back(to);
    }
    return stations;
}
}
