#pragma once

#include "features/setting_visitor.hpp"

namespace phantom_fx
{
// The sun's light on rough surfaces as they scatter it (passes/shaders/sun_light.ps.hlsl, RoughDiffuse), in place of the game's
// smooth matte light: the ground and what is laid on it as soil, found by the relief's target (relief/settings.hpp), and anything
// else by its roughness.
struct RoughLight
{
    bool on{false};

    bool operator==(const RoughLight&) const = default;
};

void describe(RoughLight& light, SettingVisitor& visit);
}
