#include "features/rain/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr Rain Defaults{};
}

void describe(Rain& rain, SettingVisitor& visit)
{
    visit.feature(rain.on,
        {.menuId = "rain",
            .iniKey = "rain",
            .section = Section::World,
            .name = "Rain",
            .tip = "Puddles that gather on level ground while the game's weather is rainy, and extra falling drops if you want them. Off "
                   "leaves the game's rain alone.",
            .summary = "Puddles in rainy weather.",
            .keywords = "rain rainy storm weather droplets streaks wet puddles water ground",
            .effect = Effect::Rain,
            .needsSupportedBuild = true});
    visit.toggle(rain.puddles,
        {.iniKey = "rain_puddles",
            .label = "Puddles",
            .tip = "Water gathers on level ground while it rains and dries up after. Puddles mirror their surroundings with ray-traced "
                   "reflections on; without them they reflect little more than the sky.",
            .visible = rain.on});
    visit.slider(rain.puddleAmount,
        {.iniKey = "rain_puddle_amount",
            .label = "Puddle amount",
            .min = 0.2f,
            .max = 2.0f,
            .standard = Defaults.puddleAmount,
            .format = "%.1fx",
            .tip = "How much of the ground the puddles cover once they have filled.",
            .visible = rain.on && rain.puddles});
    visit.toggle(rain.streaks,
        {.iniKey = "rain_streaks",
            .label = "Extra falling rain",
            .tip = "More drops than the game's own, as streaks falling through the world around the camera, hidden behind walls, terrain "
                   "and characters.",
            .visible = rain.on});
    visit.slider(rain.density,
        {.iniKey = "rain_density",
            .label = "Density",
            .min = 0.0f,
            .max = 3.0f,
            .standard = Defaults.density,
            .format = "%.1fx",
            .tip = "How many drops fall around the camera. 1 is the default rain; higher fills the air, lower thins it.",
            .visible = rain.on && rain.streaks});
    visit.slider(rain.length,
        {.iniKey = "rain_length",
            .label = "Streak length",
            .min = 0.4f,
            .max = 2.0f,
            .standard = Defaults.length,
            .format = "%.1fx",
            .tip = "How long each streak trails behind its drop. Shorter reads as falling droplets; longer as fast, wind-driven rain.",
            .visible = rain.on && rain.streaks});
    visit.slider(rain.speed,
        {.iniKey = "rain_speed",
            .label = "Fall speed",
            .min = 0.4f,
            .max = 2.0f,
            .standard = Defaults.speed,
            .format = "%.1fx",
            .tip = "How quickly the drops cross the screen.",
            .visible = rain.on && rain.streaks});
    visit.slider(rain.brightness,
        {.iniKey = "rain_brightness",
            .label = "Brightness",
            .min = 0.2f,
            .max = 2.0f,
            .standard = Defaults.brightness,
            .format = "%.1fx",
            .tip = "How strongly the streaks show against the scene. Lower is subtle; higher makes heavy rain stand out.",
            .visible = rain.on && rain.streaks});
}
}
