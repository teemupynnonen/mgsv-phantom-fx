#include "features/rough_light/settings.hpp"

namespace phantom_fx
{
void describe(RoughLight& light, SettingVisitor& visit)
{
    visit.feature(light.on,
        {.menuId = "roughLight",
            .iniKey = "rough_light",
            .section = Section::World,
            .name = "Rough surface light",
            .tip = "The sun lights rough surfaces as they really scatter it: the ground, rock, concrete, sandbags and cloth glow brighter with "
                   "the sun behind you and turn flatter facing into it, where the game lights them as smooth matte paint. Metal, glass, "
                   "vehicles, grass, leaves and the sea stay as they were. Needs POM on to light all of the ground and the paths and patches "
                   "laid on it as soil; without it they are lit by their shine alone, and some not at all.",
            .summary = "Ground and rock that catch the sun as rough surfaces do.",
            .keywords = "rough diffuse oren nayar ground soil rock terrain decal sun backscatter matte light",
            .needsSupportedBuild = true});
}
}
