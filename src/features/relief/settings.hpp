#pragma once

#include "features/model_parallax/settings.hpp"
#include "features/setting_visitor.hpp"
#include "features/terrain_parallax/settings.hpp"

namespace phantom_fx
{
// Parallax occlusion mapping, one setting for every surface that has it: the ground (terrain_parallax.hpp) and the buildings, roads
// and ground decals (model_parallax.hpp). One switch and one reach; each keeps its own depth, as its surfaces measure it in different
// units.
struct Relief
{
    bool on{false};
    float depth{1.0f};    // How deep it reaches, 1 as each surface's own relief measures it; the ground and the buildings both take it
    float distance{1.0f}; // How far the relief reaches, 1 as it did before the slider: it fades out as the surface gets small on the screen
    TerrainParallax ground;
    ModelParallax buildings;

    bool operator==(const Relief&) const = default;
};

void describe(Relief& relief, SettingVisitor& visit);
}
