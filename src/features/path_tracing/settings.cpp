#include "features/path_tracing/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr PathTracing Defaults{};
}

void describe(PathTracing& pathTracing, SettingVisitor& visit)
{
    visit.feature(pathTracing.on,
        {.menuId = "pathTracing",
            .iniKey = "path_tracing",
            .section = Section::Lighting,
            .name = "Reflections and light",
            .tech = "RT",
            .tag = "Experimental",
            .tip = "With DLSS Ray Reconstruction denoising, the reflections and the direct light are traced too. A reflection ray from every "
                   "pixel, sharp on smooth surfaces and spread on rough ones, in place of the game's screen-space and sky reflections; water "
                   "keeps the game's, and glass and mirrors reflect what is really around them. The sun lit by its traced shadow alone, and "
                   "every point and spot light by the path tracer, "
                   "each with a shadow ray, in place of the game's light shaders. Rays that hit a surface see its real material, reflect on from "
                   "shiny surfaces, take light from glowing ones and see the game's own sky where they get away. The "
                   "sun's and the lights' rays are its own: it replaces the ray-traced sun and lamp shadows while on. Needs bounce light on "
                   "and DLSS Ray Reconstruction running.",
            .summary = "Traced reflections, sunlight and lamplight.",
            .keywords = "PT path tracing reflections ray reconstruction lamps lights sun",
            .effect = Effect::PathTracing,
            .needs = Effect::GlobalIllumination,
            .needsRayReconstruction = true,
            .needsSupportedBuild = true});
    visit.slider(pathTracing.reflections,
        {.iniKey = "path_traced_reflections",
            .label = "Reflections",
            .max = 4,
            .standard = Defaults.reflections,
            .tip = "How strongly surfaces reflect. 1 is the strength the game gives each material; higher makes the reflections stronger, 0 leaves them out."});
    visit.slider(pathTracing.emission,
        {.iniKey = "path_traced_emission",
            .label = "Self-lit surfaces",
            .max = 4,
            .standard = Defaults.emission,
            .tip = "How strongly glowing surfaces such as bulbs and signs light what is around them. At 1 a ceiling tube adds a third of "
                   "the light of the game's own lamp beside it; 0 leaves their light out."});
    visit.toggle(pathTracing.tracesRoughHits,
        {.iniKey = "path_traced_rough_reflections",
            .label = "Steady rough reflections",
            .tip = "Rough surfaces such as painted walls and matte panels trace the light of what they reflect, instead of reading the "
                   "bounce light's cache. Their reflections stop crawling in squares, even with the game paused, at about 2 ms a frame "
                   "more in the prologue's hospital."});
}
}
