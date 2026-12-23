#pragma once

#include "features/setting_visitor.hpp"

namespace phantom_fx
{
// Direct lighting (direct_lighting.hpp): the sun and the point and spot lights traced, in place of the
// game's light shaders, denoised by DLSS Ray Reconstruction or NRD.
struct DirectLighting
{
    bool on{};
    bool selfLit{true}; // Self-lit meshes light what is around them
    int lampRays{2}; // Lights a render pixel picks, each with a shadow ray

    bool operator==(const DirectLighting&) const = default;
};

void describe(DirectLighting& light, SettingVisitor& visit);
}
