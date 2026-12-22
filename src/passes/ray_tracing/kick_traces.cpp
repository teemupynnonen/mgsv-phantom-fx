#include "passes/ray_tracing/kick_traces.hpp"

#include "phantom_fx_settings.hpp"

namespace phantom_fx::kick_traces
{
Asked askedBy(const Configuration& configuration)
{
    const auto& effects = configuration.effects;
    const bool runsGlobalIllumination = effects.runs(Effect::GlobalIllumination);

    return {.runsGlobalIllumination = runsGlobalIllumination,
        .runsLight = runsGlobalIllumination && !configuration.leftOut.globalLight,
        .runsRayTracedShadows = effects.runs(Effect::RayTracedShadows),
        .runsRayTracedLights = effects.runs(Effect::RayTracedLights),
        .runsReflections = effects.runs(Effect::RayTracedReflections),
        .runsDirectLighting = effects.runs(Effect::DirectLighting),
        .asksRayReconstruction = configuration.settings.upscaling.isRayReconstructionAsked(),
        .showsScene = configuration.diagnostics.showTracedScene};
}

bool isDirectLighting(const Asked& asked)
{
    return asked.runsDirectLighting && asked.runsLight;
}

bool isReflecting(const Asked& asked)
{
    return asked.runsReflections && asked.runsLight;
}

bool takesLights(const Asked& asked)
{
    return asked.runsRayTracedLights || isDirectLighting(asked);
}

KickTraces tracesOf(const Asked& asked, const KickFacts& facts)
{
    const bool direct = isDirectLighting(asked);
    const bool reflecting = isReflecting(asked);
    // Only while Ray Reconstruction denoised the frame before: a frame it left to the game's denoisers takes
    // their path instead.
    const bool isForReconstruction = asked.asksRayReconstruction && facts.isDenoisedByReconstruction;
    // With Ray Reconstruction or without: NRD denoises the lamps' light when it does not.
    const bool tracesLampLight = direct && facts.hasLights && facts.hasMaterialTables;
    // The reflections read the light's cache, which the scene view leaves out.
    const bool tracesReflections = reflecting && !asked.showsScene;
    const bool wantsLampShadows = asked.runsRayTracedLights || direct;

    return {.isDirectLighting = direct,
        .isReflecting = reflecting,
        .isForReconstruction = isForReconstruction,
        .tracesLampShadows = facts.hasLights && !tracesLampLight && wantsLampShadows,
        .tracesLampLight = tracesLampLight,
        .tracesSun = facts.hasSun && (asked.runsRayTracedShadows || direct),
        .tracesLight = asked.runsLight,
        .tracesReflections = tracesReflections,
        .tracesGlass = tracesReflections && isForReconstruction && facts.hasGlassTargets};
}
}
