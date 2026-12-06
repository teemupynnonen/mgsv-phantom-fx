#include "features/model_parallax/settings.hpp"

namespace phantom_fx
{
namespace
{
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

    visit.choice(parallax.view,
        {.iniKey = "model_parallax_view",
            .label = "View",
            .choices = Views,
            .tip = "What the walls show: their colour; the heights where the eye meets them, white the tops; or how far the relief moved "
                   "the texture, red and green its direction, grey none. For checking the heights in development.",
            .visible = HasViews});
}
}
