#include "features/model_parallax/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr ModelParallax Defaults{};
constexpr SettingChoice Views[]{
    {static_cast<int>(ModelView::Surface), "Surface", "surface"},
    {static_cast<int>(ModelView::Heights), "Heights", "heights"},
    {static_cast<int>(ModelView::Offset), "Offset", "offset"},
};
#if defined(PHANTOM_FX_DEV_TOOLS) && PHANTOM_FX_DEV_TOOLS
constexpr bool HasViews = true;
#else
constexpr bool HasViews = false;
#endif
}

void describe(ModelParallax& parallax, SettingVisitor& visit)
{
    visit.feature(parallax.on,
        {.menuId = "modelParallax",
            .iniKey = "model_parallax",
            .section = Section::World,
            .name = "Building relief",
            .tip = "Gives walls depth: bricks and stones stand out of them and hide the mortar behind them as you move, instead of "
                   "looking painted on. Up close only, and only on the walls the add-on has heights for.",
            .summary = "Bricks and stones that stand out of walls.",
            .keywords = "parallax occlusion mapping pom building wall brick stone relief depth height",
            .effect = Effect::ModelParallax,
            .needsSupportedBuild = true});
    visit.toggle(parallax.decals,
        {.iniKey = "model_parallax_decals",
            .label = "Ground decals",
            .tip = "The same relief on the stone paths and patches laid over the ground, on the ones the add-on has heights for.",
            .visible = parallax.on});
    visit.slider(parallax.depth,
        {.iniKey = "model_parallax_depth",
            .label = "Depth",
            .min = 0.0f,
            .max = 2.0f,
            .standard = Defaults.depth,
            .tip = "How deep the walls' relief reaches: 1 is each wall's own, as its surface's shading measures it. Higher makes bricks "
                   "stand out further, and slides them more as you move."});
    visit.choice(parallax.view,
        {.iniKey = "model_parallax_view",
            .label = "View",
            .choices = Views,
            .tip = "What the walls show: their colour; the heights where the eye meets them, white the tops; or how far the relief moved "
                   "the texture, red and green its direction, grey none. For checking the heights in development.",
            .visible = HasViews && parallax.on});
}
}
