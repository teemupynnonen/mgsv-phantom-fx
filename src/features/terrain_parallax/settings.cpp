#include "features/terrain_parallax/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr TerrainParallax Defaults{};
constexpr SettingChoice Methods[]{
    {static_cast<int>(TerrainMethod::Parallax), "Parallax", "parallax"},
    {static_cast<int>(TerrainMethod::Tessellation), "Tessellation", "tessellation"},
    {static_cast<int>(TerrainMethod::ParallaxOut), "Parallax, out", "parallax_out"},
};
constexpr SettingChoice Views[]{
    {static_cast<int>(TerrainView::Ground), "Ground", "ground"},
    {static_cast<int>(TerrainView::Heights), "Heights", "heights"},
    {static_cast<int>(TerrainView::Offset), "Offset", "offset"},
    {static_cast<int>(TerrainView::Repeat), "Repeat", "repeat"},
};
#if defined(PHANTOM_FX_DEV_TOOLS) && PHANTOM_FX_DEV_TOOLS
constexpr bool HasViews = true;
#else
constexpr bool HasViews = false;
#endif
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
                   "further, and slides them more as you move."});
    visit.choice(parallax.view,
        {.iniKey = "terrain_parallax_view",
            .label = "View",
            .choices = Views,
            .tip = "What the ground shows: its colour; the heights where the eye meets them, white the tops; or how far the relief moved "
                   "the texture, red and green its direction, grey none; or a repeat's size, red under 1.5 m, yellow 3, green 5, blue more. For "
                   "checking the heights in development.",
            .visible = HasViews && parallax.on});
    visit.choice(parallax.method,
        {.iniKey = "terrain_parallax_method",
            .label = "Method",
            .choices = Methods,
            .tip = "How the relief is drawn: marched into the ground's texture, or built as real geometry over the player. The geometry "
                   "gives true outlines and depth; the march costs almost nothing and reaches further. For trying them in development.",
            .visible = HasViews && parallax.on});
}
}
