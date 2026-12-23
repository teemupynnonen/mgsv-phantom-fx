#include "passes/ray_tracing/kick_traces.hpp"

#include "phantom_fx_settings.hpp"

#include <iostream>
#include <stdexcept>

namespace
{
using namespace phantom_fx;
using namespace phantom_fx::kick_traces;

void expect(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

Settings directLightingSettings()
{
    Settings settings;
    settings.rayTracedShadows.on = settings.rayTracedLights.on = true;
    settings.globalIllumination.on = settings.directLighting.on = settings.upscaling.rayReconstruction = true;

    return settings;
}

Settings reflectedSettings()
{
    Settings settings;
    settings.globalIllumination.on = settings.rayTracedReflections.on = settings.upscaling.rayReconstruction = true;

    return settings;
}

Settings hybridSettings()
{
    Settings settings;
    settings.rayTracedShadows.on = settings.rayTracedLights.on = settings.globalIllumination.on = true;

    return settings;
}

Asked askedOf(const Settings& settings, const Diagnostics& diagnostics = {}, const LeftOut& leftOut = {})
{
    return askedBy(Configuration(settings, diagnostics, {.leftOut = leftOut}));
}

constexpr KickFacts Everything{.isDenoisedByReconstruction = true, .hasSun = true, .hasLights = true, .hasMaterialTables = true, .hasGlassTargets = true};

// Replaced as they are, direct lighting still needs their rays. Commit e2852d5 fixed this for the readers alone.
void directLightingKeepsTheRaysOfWhatItReplaces()
{
    const auto asked = askedOf(directLightingSettings());
    expect(!asked.runsRayTracedShadows && !asked.runsRayTracedLights, "Direct lighting replaces the ray-traced shadows and lights.");
    expect(asked.needsSunRays() && asked.needsLampRays(), "Their readers stay on for direct lighting.");

    const auto traces = tracesOf(asked, Everything);
    expect(traces.isDirectLighting && !traces.isReflecting && traces.tracesSun && traces.tracesLampLight && traces.tracesLight && !traces.tracesReflections
            && !traces.tracesGlass,
        "A direct lighting kick traces the sun, the lamps' light and the light, no reflections.");
    expect(!traces.tracesLampShadows, "The lamps' light takes the place of their shadow rays.");
}

// Without Ray Reconstruction direct lighting traces the same: the sun and the lamps' light, which NRD denoises.
void directLightingRunsTheSameWithoutRayReconstruction()
{
    const auto asked = askedOf(directLightingSettings());
    KickFacts notDenoised = Everything;
    notDenoised.isDenoisedByReconstruction = false;
    expect(takesLights(asked), "Direct lighting takes the lights.");

    const auto alone = tracesOf(asked, notDenoised);
    expect(alone.isDirectLighting && !alone.isForReconstruction, "Direct lighting runs without a denoised frame.");
    expect(alone.tracesSun && alone.tracesLampLight && !alone.tracesLampShadows && alone.tracesLight,
        "Without Ray Reconstruction the lamps' light is still traced, in place of their shadow rays.");

    const auto denoised = tracesOf(asked, Everything);
    expect(denoised.isForReconstruction && denoised.tracesLampLight && !denoised.tracesLampShadows,
        "With Ray Reconstruction it traces the same, noisy for it.");

    auto withoutReconstruction = directLightingSettings();
    withoutReconstruction.upscaling.rayReconstruction = false;
    const auto off = tracesOf(askedOf(withoutReconstruction), Everything);
    expect(off.isDirectLighting && !off.isForReconstruction && off.tracesLampLight, "With Ray Reconstruction off it runs whole.");
}

void reflectionsRunOnTheirOwn()
{
    const auto asked = askedOf(reflectedSettings());
    expect(asked.runsReflections && !asked.runsDirectLighting, "Reflections are their own effect.");
    const auto traces = tracesOf(asked, Everything);
    expect(traces.isReflecting && !traces.isDirectLighting && traces.tracesReflections && traces.tracesGlass,
        "Reflections trace the scene's reflections and glass without direct lighting.");
    expect(!traces.tracesSun && !traces.tracesLampLight && !traces.tracesLampShadows,
        "Reflections alone trace neither the sun's shadow rays nor the lamps' light.");
}

void reflectionsRunWithoutRayReconstruction()
{
    const auto asked = askedOf(reflectedSettings());
    KickFacts notDenoised = Everything;
    notDenoised.isDenoisedByReconstruction = false;
    const auto traces = tracesOf(asked, notDenoised);
    expect(traces.isReflecting && !traces.isForReconstruction && traces.tracesReflections && !traces.tracesGlass,
        "Reflections run without Ray Reconstruction; glass waits for it.");
}

void lampsWaitForTheGamesTables()
{
    KickFacts noTables = Everything;
    noTables.hasMaterialTables = false;
    const auto traces = tracesOf(askedOf(directLightingSettings()), noTables);
    expect(traces.isDirectLighting && traces.tracesLampShadows && !traces.tracesLampLight, "Until the tables come the game's shaders light the lamps, with the rays' shadows.");
}

void noLightsNoLampRays()
{
    KickFacts noLights = Everything;
    noLights.hasLights = false;
    const auto traces = tracesOf(askedOf(directLightingSettings()), noLights);
    expect(traces.isDirectLighting && !traces.tracesLampLight && !traces.tracesLampShadows, "A kick without lights traces neither.");
}

void noSunNoSunRays()
{
    KickFacts noSun = Everything;
    noSun.hasSun = false;
    expect(!tracesOf(askedOf(directLightingSettings()), noSun).tracesSun, "Direct lighting's sun needs its direction.");
    expect(!tracesOf(askedOf(hybridSettings()), noSun).tracesSun, "So do the ray-traced shadows.");
}

void withoutDirectLightingEachEffectTracesItsOwn()
{
    const auto asked = askedOf(hybridSettings());
    expect(asked.runsRayTracedShadows && asked.runsRayTracedLights && !asked.runsDirectLighting && !asked.runsReflections, "Nothing replaces them.");
    expect(takesLights(asked), "The ray-traced lights take the lights.");

    const auto traces = tracesOf(asked, Everything);
    expect(traces.tracesSun && traces.tracesLampShadows && traces.tracesLight, "Each runs.");
    expect(!traces.isDirectLighting && !traces.isReflecting && !traces.tracesLampLight && !traces.tracesReflections && !traces.tracesGlass, "Nothing of theirs runs.");
    expect(!traces.isForReconstruction, "Without Ray Reconstruction nothing is noisy for it.");
}

void noisyForRayReconstructionWithoutDirectLighting()
{
    auto settings = hybridSettings();
    settings.upscaling.rayReconstruction = true;
    const auto traces = tracesOf(askedOf(settings), Everything);
    expect(traces.isForReconstruction && !traces.isDirectLighting && !traces.isReflecting, "Ray Reconstruction denoises the light and the shadows of a kick without direct lighting.");
}

void leavingOutTheLightStopsTracingItsCache()
{
    LeftOut light;
    light.globalLight = true;
    auto settings = reflectedSettings();
    settings.directLighting.on = true;
    const auto asked = askedOf(settings, {}, light);
    expect(asked.runsGlobalIllumination && !asked.runsLight && asked.needsScene(), "The output keeps its last light, on a scene still built.");

    const auto traces = tracesOf(asked, Everything);
    expect(!traces.isDirectLighting && !traces.isReflecting && !traces.tracesLight && !traces.tracesReflections,
        "Direct lighting and the reflections read the light's cache.");
}

// As before the decision was one: the frame stays reflecting, its reflections as last traced.
void sceneViewLeavesOutTheReflections()
{
    Diagnostics diagnostics;
    diagnostics.showTracedScene = true;
    const auto traces = tracesOf(askedOf(reflectedSettings(), diagnostics), Everything);
    expect(traces.isReflecting && !traces.tracesReflections && !traces.tracesGlass, "The scene view runs no reflections.");
}

void glassNeedsItsTargets()
{
    KickFacts noTargets = Everything;
    noTargets.hasGlassTargets = false;
    const auto traces = tracesOf(askedOf(reflectedSettings()), noTargets);
    expect(traces.tracesReflections && !traces.tracesGlass, "The kick's reflections do not need the glass.");
}

void reflectionsAndTracedLightTogether()
{
    auto settings = reflectedSettings();
    settings.rayTracedShadows.on = settings.rayTracedLights.on = settings.directLighting.on = true;
    const auto traces = tracesOf(askedOf(settings), Everything);
    expect(traces.isDirectLighting && traces.isReflecting && traces.isForReconstruction && traces.tracesSun && traces.tracesLampLight && traces.tracesLight
            && traces.tracesReflections && traces.tracesGlass,
        "Both trace together, reflections in place of the game's.");
}

void offPlanTracesNothing()
{
    const auto asked = askedOf(Settings{});
    expect(!asked.needsScene() && !asked.needsSunRays() && !asked.needsLampRays(), "No effect asks for the scene.");

    const auto traces = tracesOf(asked, {.isDenoisedByReconstruction = true, .hasSun = true, .hasMaterialTables = true, .hasGlassTargets = true});
    expect(!traces.isDirectLighting && !traces.isReflecting && !traces.tracesSun && !traces.tracesLight && !traces.tracesLampShadows && !traces.tracesLampLight,
        "Nothing runs.");
}
}

int main()
{
    try
    {
        directLightingKeepsTheRaysOfWhatItReplaces();
        directLightingRunsTheSameWithoutRayReconstruction();
        reflectionsRunOnTheirOwn();
        reflectionsRunWithoutRayReconstruction();
        lampsWaitForTheGamesTables();
        noLightsNoLampRays();
        noSunNoSunRays();
        withoutDirectLightingEachEffectTracesItsOwn();
        noisyForRayReconstructionWithoutDirectLighting();
        leavingOutTheLightStopsTracingItsCache();
        sceneViewLeavesOutTheReflections();
        glassNeedsItsTargets();
        reflectionsAndTracedLightTogether();
        offPlanTracesNothing();
        std::cout << "Kick traces tests passed.\n";

        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';

        return 1;
    }
}
