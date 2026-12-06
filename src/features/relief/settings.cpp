#include "features/relief/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr Relief Defaults{};
}

void describe(Relief& relief, SettingVisitor& visit)
{
    visit.feature(relief.on,
        {.menuId = "relief",
            .iniKey = "relief",
            .section = Section::World,
            .name = "Ground relief",
            .tech = "POM",
            .tip = "Gives surfaces depth: stones, bricks, ripples and cracks stand out of the ground, walls, roads and the paths and "
                   "patches laid over the ground, and hide what lies behind them as you move, instead of looking painted on. Up close "
                   "only, and only on the surfaces the add-on has heights for.",
            .summary = "Stones and bricks that stand out of the ground and walls.",
            .keywords = "parallax occlusion mapping pom terrain ground building wall brick stone relief depth height decal path sand rock",
            .effect = Effect::TerrainParallax,
            .needsSupportedBuild = true});
    visit.feature(relief.on,
        {.menuId = "relief",
            .section = Section::World,
            .name = "Building relief",
            .tech = "POM",
            .effect = Effect::ModelParallax,
            .needsSupportedBuild = true});
    visit.slider(relief.distance,
        {.iniKey = "relief_distance",
            .label = "Distance",
            .min = 0.5f,
            .max = 3.0f,
            .standard = Defaults.distance,
            .format = "%.2fx",
            .tip = "How far the relief reaches before it fades out. 1 is the default: a few metres, as far as the eye sees the stones "
                   "move. Higher keeps it further out, and costs more as more of the screen is marched; lower fades it sooner. The "
                   "ground still gives way to the game's own distant ground at the distance the game picks."});
    describe(relief.ground, visit);
    describe(relief.buildings, visit);
}
}
