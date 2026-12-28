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
            .tip = "Falling rain as streaks and individual droplets, falling through the world around the camera, hidden behind walls, "
                   "terrain and characters. Shows while the game's weather is rainy, and leaves the HUD sharp. Off leaves the game's rain alone.",
            .summary = "Streaks and droplets in rainy weather.",
            .keywords = "rain rainy storm weather droplets streaks wet",
            .effect = Effect::Rain,
            .needsSupportedBuild = true});
    visit.slider(rain.density,
        {.iniKey = "rain_density",
            .label = "Density",
            .min = 0.0f,
            .max = 3.0f,
            .standard = Defaults.density,
            .format = "%.1fx",
            .tip = "How many drops fall around the camera. 1 is the default rain; higher fills the air, lower thins it.",
            .visible = rain.on});
    visit.slider(rain.length,
        {.iniKey = "rain_length",
            .label = "Streak length",
            .min = 0.4f,
            .max = 2.0f,
            .standard = Defaults.length,
            .format = "%.1fx",
            .tip = "How long each streak trails behind its drop. Shorter reads as falling droplets; longer as fast, wind-driven rain.",
            .visible = rain.on});
    visit.slider(rain.speed,
        {.iniKey = "rain_speed",
            .label = "Fall speed",
            .min = 0.4f,
            .max = 2.0f,
            .standard = Defaults.speed,
            .format = "%.1fx",
            .tip = "How quickly the drops cross the screen.",
            .visible = rain.on});
    visit.slider(rain.brightness,
        {.iniKey = "rain_brightness",
            .label = "Brightness",
            .min = 0.2f,
            .max = 2.0f,
            .standard = Defaults.brightness,
            .format = "%.1fx",
            .tip = "How strongly the streaks show against the scene. Lower is subtle; higher makes heavy rain stand out.",
            .visible = rain.on});
}
}
