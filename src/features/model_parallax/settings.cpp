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
    visit.slider(parallax.depth,
        {.iniKey = "model_parallax_depth",
            .label = "Building depth",
            .min = 0.0f,
            .max = 2.0f,
            .standard = Defaults.depth,
            .tip = "How deep the relief of walls, roads and ground decals reaches: 1 is each surface's own, as its shading measures "
                   "it. Higher makes bricks stand out further, and slides them more as you move."});
    visit.choice(parallax.view,
        {.iniKey = "model_parallax_view",
            .label = "View",
            .choices = Views,
            .tip = "What the walls show: their colour; the heights where the eye meets them, white the tops; or how far the relief moved "
                   "the texture, red and green its direction, grey none. For checking the heights in development.",
            .visible = HasViews});
}
}
