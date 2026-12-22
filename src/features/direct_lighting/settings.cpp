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
        {.menuId = SunAndLampMenuId,
            .iniKey = "direct_lighting",
            .section = Section::Lighting,
            .name = "Traced light",
            .tech = "RT",
            .tip = "In place of the game's sun and lamp shaders: the sun and every point and spot light shade surfaces from traced rays, with "
                   "soft shadows and each material's roughness and shine. The Traced light choice of Sun and lamp light: it replaces traced "
                   "shadows while it runs, and lets Self-lit surfaces light what is around them. DLSS Ray Reconstruction denoises it when on, "
                   "NRD's denoiser otherwise. Needs bounce light on.",
            .summary = "The sun and lamps shade surfaces from the rays, with soft shadows and material shine.",
            .keywords = "traced light direct light direct lighting PT path tracing sunlight lamplight lamps lights sun rays lamp rays shadow rays emission self-lit",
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
