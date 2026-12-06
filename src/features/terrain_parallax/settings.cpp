#include "features/terrain_parallax/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr TerrainParallax Defaults{};
}

void describe(TerrainParallax& parallax, SettingVisitor& visit)
{
    visit.slider(parallax.depth,
        {.iniKey = "terrain_parallax_depth",
            .label = "Ground depth",
            .min = 0.0f,
            .max = 2.0f,
            .standard = Defaults.depth,
            .tip = "How deep the ground's relief reaches: 1 is each ground's own, up to about 12 cm for rock. Higher makes stones stand out "
                   "further, and slides them more as you move."});
}
}
