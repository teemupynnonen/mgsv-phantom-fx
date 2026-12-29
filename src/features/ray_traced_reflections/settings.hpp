#pragma once

#include "features/setting_visitor.hpp"

namespace phantom_fx
{
// How a reflection ray finds what it reflects: one hit from the light cache, or the full path traced through
// reflections and bounces.
enum class ReflectionMode : std::uint8_t { RayTraced, PathTraced };

// Ray-traced reflections (reflections.hpp): a reflection ray from every pixel, sharp on smooth surfaces and
// spread on rough ones, denoised by DLSS Ray Reconstruction or NRD.
struct RayTracedReflections
{
    bool on{};
    float strength{1};
    int raysPerPixel{1};  // Reflection rays a render pixel
    bool tracesRoughHits{}; // In path-traced mode, a rough surface's reflection traces its hits' light, not the light cache's
    ReflectionMode mode{ReflectionMode::RayTraced};

    bool operator==(const RayTracedReflections&) const = default;
};

void describe(RayTracedReflections& reflections, SettingVisitor& visit);
}
