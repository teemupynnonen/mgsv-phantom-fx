#include "features/terrain_parallax/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr TerrainParallax Defaults{};
}

void describe(TerrainParallax& parallax, SettingVisitor& visit)
{
    visit.feature(parallax.on,
        {.menuId = "terrainParallax",
            .iniKey = "terrain_parallax",
            .section = Section::World,
            .name = "Ground relief",
            .tip = "Gives the ground depth: stones, sand ripples and rock stand out of it and hide what lies behind them as you move, "
                   "instead of looking painted on. Up close only; it fades out over the first few metres.",
            .summary = "Stones and ripples that stand out of the ground.",
            .keywords = "parallax occlusion mapping pom terrain ground relief depth height stones sand rock",
            .effect = Effect::TerrainParallax,
            .needsSupportedBuild = true});
    visit.slider(parallax.depth,
        {.iniKey = "terrain_parallax_depth",
            .label = "Depth",
            .min = 0.0f,
            .max = 2.0f,
            .standard = Defaults.depth,
            .tip = "How deep the ground's relief reaches: 1 is each ground's own, up to about 12 cm for rock. Higher makes stones stand out "
                   "further, and slides them more as you move.",
            .visible = false}); // PhantomFX.ini's alone: the menu has no options for it
}
}
