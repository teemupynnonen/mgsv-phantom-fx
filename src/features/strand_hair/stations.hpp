#pragma once

#include "features/strand_hair/groom.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace phantom_fx::strand_hair
{
constexpr std::uint32_t StationsPerSegment = 3;

// Where a ribbon needs corners to follow the curve through a strand's points (strands_vs.hlsl's Curve) to within `tolerance`
// metres: the first point, the last, and as few between them as do. Counted in thirds of a segment.
std::vector<std::uint32_t> stationsOf(std::span<const Vec3> points, float tolerance);
}
