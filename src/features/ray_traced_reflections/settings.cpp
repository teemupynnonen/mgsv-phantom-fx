#include "features/ray_traced_reflections/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr RayTracedReflections Defaults{};
constexpr SettingChoice Counts[]{{1, "1"}, {2, "2"}, {4, "4"}};
constexpr SettingChoice Modes[]{
    {static_cast<int>(ReflectionMode::RayTraced), "Ray-traced", "ray_traced"},
    {static_cast<int>(ReflectionMode::PathTraced), "Path-traced", "path_traced"},
};
}

void describe(RayTracedReflections& reflections, SettingVisitor& visit)
{
    visit.feature(reflections.on,
        {.menuId = "rayTracedReflections",
            .iniKey = "ray_traced_reflections",
            .section = Section::Lighting,
            .name = "Reflections",
            .tech = "RT",
            .tip = "A reflection ray from every pixel, sharp on smooth surfaces and spread on rough ones, in place of the game's screen-space "
                   "and sky reflections. Ray-traced takes one ray to its first hit and shades it from the bounce light's cache, glowing surfaces "
                   "or the sky; Path-traced continues the ray and bounces it for reflections in reflections and richer glossy surfaces. DLSS Ray "
                   "Reconstruction denoises them when on; without it NRD does, and glass, mirrors and water keep the game's reflections. Needs "
                   "bounce light on.",
            .summary = "Traced reflections on every surface.",
            .keywords = "RT reflections ray reconstruction screen-space sky glass mirrors water reflection rays rough steady quality path traced",
            .effect = Effect::RayTracedReflections,
            .needs = Effect::GlobalIllumination,
            .needsSupportedBuild = true});
    visit.choice(reflections.mode,
        {.iniKey = "reflections_mode",
            .label = "Quality",
            .choices = Modes,
            .control = ChoiceControl::Dropdown,
            .tip = "Ray-traced casts one reflection ray a pixel and lights its hit from the bounce light's cache, glowing surfaces or the sky; "
                   "it needs nothing else from the lighting. Path-traced continues the ray into what it reflects and bounces it to the light "
                   "cache, for reflections in reflections and bounced light inside them; it costs more."});
    visit.choice(reflections.raysPerPixel,
        {.iniKey = "path_traced_reflection_rays",
            .label = "Reflection rays",
            .choices = Counts,
            .tip = "Reflection rays a render pixel, averaged. More rays leave less noise in reflections, especially on glossy and rough "
                   "surfaces; the cost grows with them."});
    visit.slider(reflections.strength,
        {.iniKey = "path_traced_reflections",
            .label = "Reflections",
            .max = 4,
            .standard = Defaults.strength,
            .tip = "How strongly surfaces reflect. 1 is the strength the game gives each material; higher makes the reflections stronger, 0 leaves them out."});
    visit.toggle(reflections.tracesRoughHits,
        {.iniKey = "path_traced_rough_reflections",
            .label = "Steady rough reflections",
            .tip = "Much more precise reflections, especially on rough materials, but it can be costly.",
            .visible = reflections.mode == ReflectionMode::PathTraced});
}
}
