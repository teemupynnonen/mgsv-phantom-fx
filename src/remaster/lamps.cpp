#include "remaster/lamps.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace phantom_fx::remaster
{
namespace
{
// Float positions read back from the file and from a draw's constants differ by rounding alone.
constexpr float MatchMetres = 0.05f;

std::array<float, 3> transformVector(const std::array<float, 12>& t, const std::array<float, 3>& v)
{
    return {t[0] * v[0] + t[1] * v[1] + t[2] * v[2], t[4] * v[0] + t[5] * v[1] + t[6] * v[2], t[8] * v[0] + t[9] * v[1] + t[10] * v[2]};
}

float distanceSquared(const std::array<float, 3>& a, const std::array<float, 3>& b)
{
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];

    return x * x + y * y + z * z;
}
}

bool isLampAt(const std::array<float, 3>& place, const std::array<float, 3>& at)
{
    return distanceSquared(place, at) <= MatchMetres * MatchMetres;
}

const LampRule* lampRuleAt(std::span<const LampRule> rules, std::uint16_t location, const std::array<float, 3>& at)
{
    const auto found = std::ranges::find_if(rules, [&](const LampRule& rule) { return rule.location == location && isLampAt(rule.at, at); });

    return found != rules.end() ? &*found : nullptr;
}

const LightKindRule* lightKindRuleOf(std::span<const LightKindRule> rules, const std::array<float, 3>& color)
{
    // The game's copies of one lamp differ by under a thousandth.
    constexpr float ColorTolerance = 0.005f;
    const auto found = std::ranges::find_if(rules, [&](const LightKindRule& rule) {
        for (std::size_t i = 0; i < 3; ++i)
            if (std::abs(color[i] - rule.color[i]) > ColorTolerance * rule.color[i]) return false;

        return true;
    });

    return found != rules.end() ? &*found : nullptr;
}

std::array<float, 3> moveAlongAim(const LightKindRule& rule, const std::array<float, 3>& aim)
{
    const float level = std::sqrt(aim[0] * aim[0] + aim[2] * aim[2]);
    const float scale = level > 1e-3f ? rule.forward / level : 0.0f;

    return {aim[0] * scale, -rule.down, aim[2] * scale};
}

std::optional<std::array<float, 3>> toLocal(const std::array<float, 12>& t, const std::array<float, 3>& world)
{
    const float a = t[0], b = t[1], c = t[2], d = t[4], e = t[5], f = t[6], g = t[8], h = t[9], i = t[10];
    const float determinant = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f) return std::nullopt;

    const std::array<float, 3> p{world[0] - t[3], world[1] - t[7], world[2] - t[11]};
    const float inverse = 1.0f / determinant;

    return std::array<float, 3>{((e * i - f * h) * p[0] + (c * h - b * i) * p[1] + (b * f - c * e) * p[2]) * inverse,
        ((f * g - d * i) * p[0] + (a * i - c * g) * p[1] + (c * d - a * f) * p[2]) * inverse,
        ((d * h - e * g) * p[0] + (b * g - a * h) * p[1] + (a * e - b * d) * p[2]) * inverse};
}

std::array<float, 3> toWorldOffset(const std::array<float, 12>& transform, const std::array<float, 3>& offset)
{
    return transformVector(transform, offset);
}

std::optional<PrefabEffect> prefabEffectAt(std::span<const PrefabRule> rules, std::span<const PrefabPlacement> placements,
    const std::array<float, 3>& at)
{
    constexpr float PrefabBoxMetres = 1.0f;
    const PrefabPlacement* bestPlacement{};
    const PrefabRule* bestRule{};
    float bestDistance = PrefabBoxMetres, bestVolume = std::numeric_limits<float>::max();
    for (const auto& rule : rules)
        for (const auto& placement : placements)
        {
            if (placement.model != rule.model) continue;

            const float distance = distanceToBox(placement, at);
            if (distance > bestDistance) continue;

            // A lamp's own small prefab, placed inside a larger one's box, is the more specific rule.
            float volume = placedBoxVolume(placement);
            if (distance > bestDistance || (distance == bestDistance && volume >= bestVolume)) continue;

            bestDistance = distance;
            bestVolume = volume;
            bestPlacement = &placement;
            bestRule = &rule;
        }

    return bestPlacement && bestRule ? std::optional(PrefabEffect{toWorldOffset(bestPlacement->transform, bestRule->offset), bestRule->brightness}) : std::nullopt;
}

float distanceToBox(const PrefabPlacement& placement, const std::array<float, 3>& at)
{
    if (!placement.hasBox) return std::numeric_limits<float>::infinity();

    const auto local = toLocal(placement.transform, at);
    if (!local) return std::numeric_limits<float>::infinity();

    // Each local axis's overshoot in the world, by the placement's scale along that axis.
    const auto& t = placement.transform;
    const float scale[3]{std::sqrt(t[0] * t[0] + t[4] * t[4] + t[8] * t[8]), std::sqrt(t[1] * t[1] + t[5] * t[5] + t[9] * t[9]),
        std::sqrt(t[2] * t[2] + t[6] * t[6] + t[10] * t[10])};
    float outside = 0.0f;
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        const float below = (placement.boxLow[axis] - (*local)[axis]) * scale[axis], above = ((*local)[axis] - placement.boxHigh[axis]) * scale[axis];
        if (below > 0) outside += below * below;
        if (above > 0) outside += above * above;
    }

    return std::sqrt(outside);
}

float placedBoxVolume(const PrefabPlacement& placement)
{
    if (!placement.hasBox) return std::numeric_limits<float>::max();

    const auto& t = placement.transform;
    const float determinant = t[0] * (t[5] * t[10] - t[6] * t[9]) - t[1] * (t[4] * t[10] - t[6] * t[8]) + t[2] * (t[4] * t[9] - t[5] * t[8]);
    const float x = placement.boxHigh[0] - placement.boxLow[0], y = placement.boxHigh[1] - placement.boxLow[1], z = placement.boxHigh[2] - placement.boxLow[2];

    return std::abs(x * y * z * determinant);
}
}
