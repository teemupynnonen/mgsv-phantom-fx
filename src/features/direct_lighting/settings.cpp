#include "features/direct_lighting/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr SettingChoice Counts[]{{1, "1"}, {2, "2"}, {4, "4"}};
}

void describe(DirectLighting& light, SettingVisitor& visit)
{
    visit.feature(light.on,
        {.menuId = "directLighting",
            .iniKey = "direct_lighting",
            .section = Section::Lighting,
            .name = "Direct lighting",
            .tech = "RT",
            .tag = "Experimental",
            .tip = "The sun and every point and spot light traced through the game's scene, each with its shadow ray, in place of the "
                   "game's light shaders: every lamp lights each material with its roughness and shine, and the sun is shadowed by its rays "
                   "alone. DLSS Ray Reconstruction denoises it when on, NRD's denoiser otherwise. It replaces the ray-traced sun and lamp "
                   "shadows while on. Needs bounce light on.",
            .summary = "Traced sunlight and lamplight.",
            .keywords = "direct light direct lighting PT path tracing sunlight lamplight lamps lights sun rays lamp rays shadow rays emission self-lit",
            .effect = Effect::DirectLighting,
            .needs = Effect::GlobalIllumination,
            .needsSupportedBuild = true});
    visit.choice(light.lampRays,
        {.iniKey = "path_traced_lamp_rays",
            .label = "Lamp rays",
            .choices = Counts,
            .tip = "Lights a pixel picks and traces a shadow ray to, in proportion to how much light each gives it. More rays leave less "
                   "noise where several lights overlap; the cost grows with them."});
    visit.toggle(light.selfLit,
        {.iniKey = "self_lit_surfaces",
            .label = "Self-lit surfaces",
            .tip = "Glowing surfaces such as bulbs and signs light what is around them. Off, they still glow and show in reflections, but "
                   "light nothing."});
}
}
