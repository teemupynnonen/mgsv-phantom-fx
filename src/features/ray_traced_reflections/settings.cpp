#include "features/ray_traced_reflections/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr RayTracedReflections Defaults{};
constexpr SettingChoice Counts[]{{1, "1"}, {2, "2"}, {4, "4"}};
}

void describe(RayTracedReflections& reflections, SettingVisitor& visit)
{
    visit.feature(reflections.on,
        {.menuId = "rayTracedReflections",
            .iniKey = "ray_traced_reflections",
            .section = Section::Lighting,
            .name = "Reflections",
            .tech = "RT",
            .tag = "Experimental",
            .tip = "A reflection ray from every pixel, sharp on smooth surfaces and spread on rough ones, in place of the game's screen-space "
                   "and sky reflections. Rays that hit a surface see its real material, reflect on from shiny surfaces, take light from glowing "
                   "ones and see the game's own sky where they get away. DLSS Ray Reconstruction denoises them when on; without it NRD does, and "
                   "glass, mirrors and water keep the game's reflections. Needs bounce light on.",
            .summary = "Traced reflections on every surface.",
            .keywords = "RT reflections ray reconstruction screen-space sky glass mirrors water reflection rays rough steady",
            .effect = Effect::RayTracedReflections,
            .needs = Effect::GlobalIllumination,
            .needsSupportedBuild = true});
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
            .tip = "Much more precise reflections, especially on rough materials, but it can be costly."});
}
}
