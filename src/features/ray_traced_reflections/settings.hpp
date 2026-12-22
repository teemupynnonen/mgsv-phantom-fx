#pragma once

#include "features/setting_visitor.hpp"

namespace phantom_fx
{
// Ray-traced reflections (reflections.hpp): a reflection ray from every pixel, sharp on smooth surfaces and
// spread on rough ones, denoised by DLSS Ray Reconstruction or NRD.
struct RayTracedReflections
{
    bool on{};
    float strength{1};
    int raysPerPixel{1};  // Reflection rays a render pixel
    bool tracesRoughHits{}; // A rough surface's reflection traces its hits' light, not the light cache's

    bool operator==(const RayTracedReflections&) const = default;
};

void describe(RayTracedReflections& reflections, SettingVisitor& visit);
}
