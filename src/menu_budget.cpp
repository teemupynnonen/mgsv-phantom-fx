// Phantom FX's effects as fxui budget lines (menu_budget.hpp).
#include "menu_budget.hpp"

#include "core.hpp"
#include "dev_tools.hpp"
#include "features/ambient_occlusion/gtvbao.hpp"
#include "features/clouds/clouds.hpp"
#include "features/frame_generation/presenter.hpp"
#include "features/global_illumination/light_combine.hpp"
#include "features/hdr/hdr.hpp"
#include "features/indirect_light/ssgi.hpp"
#include "features/lamp_contact_shadows/lamp_contact_shadows.hpp"
#include "features/lamp_soft_shadows/lamp_soft_shadows.hpp"
#include "features/direct_lighting/direct_lighting.hpp"
#include "features/ray_traced_reflections/reflections.hpp"
#include "features/ray_traced_lights/local_lights.hpp"
#include "features/sea/sea.hpp"
#include "features/terrain_parallax/terrain_parallax.hpp"
#include "features/model_parallax/model_parallax.hpp"
#include "features/water_caustics/water_caustics.hpp"
#include "features/strand_hair/render.hpp"
#include "features/sun_contact_shadows/sun_contact_shadows.hpp"
#include "features/upscaling/upscaler.hpp"
#include "features/volumetric_fog/atmosphere.hpp"
#include "passes/sun_light_pass.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <utility>

namespace phantom_fx::menu
{
namespace
{
using fxui::State;
using performance::Pass;

constexpr std::array<fxui::Section, 8> all{{
    {"Lighting", fxui::hue::Blue, false, "Graphics"},
    {"Image", fxui::hue::Teal, false, "Graphics"},
    {"World", fxui::hue::Violet, false, "Graphics"},
    {"Camera", fxui::hue::Pink, false, "Graphics"},
    {"Sandbox"},
    {"Budget", 0, true},
    {"Diagnostics"},
    {"Developer"},
}};

struct Timed
{
    Pass pass;
    std::string_view name;
};

// A lighting effect's budget line, beside what its feature says (features/): its timed passes, and
// how it is doing while the plan runs it.
struct EffectLine
{
    Effect effect;
    std::initializer_list<Timed> passes;
    Health (*health)();
};

// In the budget's order. Not constexpr: MSVC leaves a constexpr table's initializer lists empty at run
// time.
const EffectLine EffectLines[]{
    {.effect = Effect::RayTracedShadows, .passes = {{Pass::SunShadowRays, "Shadow rays"}, {Pass::SunShadowDenoiser, "Denoiser"}},
        .health = sun_light_pass::rayTracedShadowHealth},
    {.effect = Effect::RayTracedLights, .passes = {{Pass::LightShadowRays, "Shadow rays"}, {Pass::LightShadowFilter, "Shadow filter"}, {Pass::LocalLights, "Lights with their traced shadows"}},
        .health = local_lights::health},
    {.effect = Effect::SoftShadows, .health = sun_light_pass::softShadowHealth},
    {.effect = Effect::LampSoftShadows, .passes = {{Pass::LampSoftLight, "Lamps: light draws, with the soft shadow"}}, .health = lamp_soft_shadows::health},
    {.effect = Effect::SunContactShadows, .passes = {{Pass::SunTrace, "Sun: contact shadow trace"}}, .health = sun_contact_shadows::health},
    {.effect = Effect::LampContactShadows, .passes = {{Pass::LampShadows, "Lamps: shadow draws"}}, .health = lamp_contact_shadows::health},
    // With Ray Reconstruction the sun's rays and traced lamps run alongside the light's rays, so their time is in its.
    {.effect = Effect::GlobalIllumination, .passes = {{Pass::GiRays, "Rays and the light cache (with Ray Reconstruction, the sun's and lamps' rays too)"}, {Pass::GiDenoiser, "Denoiser and render size"},
            {Pass::GiProbeLight, "The game's probe light, copied"}, {Pass::GiCombine, "Adding the light"}},
        .health = light_combine::health},
    {.effect = Effect::RayTracedReflections, .passes = {{Pass::Reflections, "Reflections"}, {Pass::AddReflections, "Adding the reflections"}},
        .health = reflections::health},
    {.effect = Effect::DirectLighting, .passes = {{Pass::LampLight, "Lamp rays and their denoiser"}, {Pass::AddDirectLighting, "Adding the light"}}, .health = direct_lighting::health},
    {.effect = Effect::AmbientOcclusion, .passes = {{Pass::OcclusionPrefilter, "Depth prefilter"}, {Pass::OcclusionMarch, "March"}, {Pass::OcclusionDenoise, "Denoise"},
            {Pass::OcclusionApply, "Applying to the indirect light"}},
        .health = gtvbao::health},
    {.effect = Effect::IndirectLight, .passes = {{Pass::SsgiPrefilter, "Depth prefilter"}, {Pass::SsgiGather, "Gather"}, {Pass::SsgiAccumulate, "Temporal accumulation"}, {Pass::SsgiFilter, "Denoise"},
            {Pass::SsgiResolve, "Resolve to the render size"}},
        .health = ssgi::health},
    // The fill's scattering and integration run for either; they count with the light shafts.
    {.effect = Effect::VolumetricFog, .passes = {{Pass::FogPass, "The game's fog pass, larger"}, {Pass::FogShadow, "Sun shadow in the fog"},
            {Pass::FogScattering, "Scattering"}, {Pass::FogIntegration, "Integration"}},
        .health = atmosphere::health},
    {.effect = Effect::PhysicalSky, .passes = {{Pass::SkyTables, "Sky tables"}, {Pass::Sky, "Sky draw"}}, .health = atmosphere::health},
    {.effect = Effect::Sea, .passes = {{Pass::SeaWaves, "Waves: spectrum, FFT and maps"}, {Pass::SeaSurface, "Surface into the G-buffer"}},
        .health = sea::health},
    {.effect = Effect::WaterCaustics, .passes = {{Pass::WaterCaustics, "Webs over the rivers"}}, .health = water_caustics::health},
    {.effect = Effect::TerrainParallax, .passes = {{Pass::TerrainParallax, "Ground drawn with its relief"}}, .health = terrain_parallax::health},
    {.effect = Effect::ModelParallax, .passes = {{Pass::ModelParallax, "Walls drawn with their relief"}}, .health = model_parallax::health},
    {.effect = Effect::Clouds, .passes = {{Pass::CloudShadow, "Ground shadow map"}, {Pass::Clouds, "Ray march over the sky"}}, .health = clouds::health},
};
static_assert(std::size(EffectLines) == static_cast<std::size_t>(Effect::Count));

std::string_view lineOf(Effect effect)
{
    return featureOf(effect).menuId;
}

// What a Lacking effect needs, in its features' words.
std::string needsOf(Effect effect)
{
    const auto& feature = featureOf(effect);
    return std::string("Needs ") + (feature.needs ? featureOf(*feature.needs).name : "") + " on.";
}

// A lighting effect's line state, and its message.
struct Report
{
    State state;
    std::string message;
};

// From the plan, then, while it runs, from its health.
Report reportOf(Effect effect, EffectState planned, Health health)
{
    if (planned == EffectState::Off) return {State::Off};
    if (planned == EffectState::Unsupported) return {State::Unavailable, "This game version is not supported, so it stays off."};
    if (planned == EffectState::Held) return {State::Held};
    if (planned == EffectState::Replaced) return {State::Replaced};
    if (planned == EffectState::Lacking) return {State::NotRunning, needsOf(effect)};
    if (health.kind == Health::Kind::Unavailable) return {State::Unavailable, std::move(health.reason)};
    if (health.kind == Health::Kind::Waiting) return {State::NotRunning, std::move(health.reason)};

    return {State::Working};
}

using LineState = std::pair<std::string_view, State>; // A line's id and state

// A pass several effects share counts under the first of them that works, else the first that is on.
std::string_view owner(std::span<const LineState> effects)
{
    for (const auto& [id, state] : effects)
        if (state == State::Working) return id;
    for (const auto& [id, state] : effects)
        if (state != State::Off) return id;

    return effects.begin()->first;
}

// What the upscaler is doing right now, for its line.
std::string upscalerMessage(const upscaler::Status& state, const Upscaling& wanted)
{
    const auto& name = state.upscalerName;
    const auto nativeMode = upscaler::label(upscaler::Mode::Dlaa, wanted.upscaler);
    std::string message;
    if (!state.supportedBuild) message = "This game version is not supported, so upscaling stays off.";
    else if (wanted.mode == upscaler::Mode::Off) message = "Upscaling is off. The game's FXAA is in use.";
    else if (state.failed) message = std::format("{} stopped: {} Choose a mode or upscaler again to retry.", name, state.failure);
    else if (upscaler::upscales(wanted.mode) && !state.upscalingAvailable) message = std::format("Upscaling is unavailable (see PhantomFX.log); {} still works.", nativeMode);
    else if (core::currentDiagnostics().gameFxaa) message = "Showing the game's FXAA for comparison (Diagnostics).";
    else if (!state.fxaaRecognised) message = "Waiting for the game to draw its anti-aliasing.";
    else if (!state.running && state.lastFallback.empty()) message = std::format("{} is waiting for the game's 3D view.", name);
    else if (!state.running) message = std::format("{} is waiting: {}.", name, state.lastFallback);
    else if (state.renderWidth == state.outputWidth && state.renderHeight == state.outputHeight)
        message = std::format("{} {} at {}\xC3\x97{}.", name, nativeMode, state.outputWidth, state.outputHeight);
    else
        message = std::format("{} {}: {}\xC3\x97{} upscaled to {}\xC3\x97{}.", name, upscaler::label(wanted.mode, wanted.upscaler), state.renderWidth, state.renderHeight,
            state.outputWidth, state.outputHeight);

    if (wanted.upscaler != upscaler::Upscaler::Dlss || !wanted.rayReconstruction || !state.running || state.rayReconstruction) return message;
    if (!hdr::isSceneFloat()) return message + " Ray Reconstruction needs 16-bit color precision on; turn it on and restart the game. DLSS runs meanwhile.";

    return message + (state.reconstructionAvailable ? " Ray Reconstruction waits for a ray-traced effect; DLSS runs meanwhile."
                                                     : " Ray Reconstruction could not run here (see PhantomFX.log); DLSS runs instead.");
}

int at(Section section)
{
    return static_cast<int>(section);
}
}

std::span<const fxui::Section> sections()
{
    return std::span(all).first(DevTools ? all.size() : all.size() - 1);
}

fxui::Budget budget(Settings& wanted, const performance::Costs& costs)
{
    const auto status = upscaler::status();
    const State upscaling = wanted.upscaling.mode == upscaler::Mode::Off ? State::Off
        : !status.supportedBuild || status.failed                ? State::Unavailable
        : status.running                                          ? State::Working
                                                                  : State::NotRunning;

    const auto plan = core::effectPlan(wanted);
    ByEffect<Report> reports;
    for (const auto& line : EffectLines) reports[line.effect] = reportOf(line.effect, plan[line.effect], line.health());

    const auto lineState = [&](Effect effect) { return LineState{lineOf(effect), reports[effect].state}; };

    State output = State::Working;
    std::string outputMessage;
    if (!status.supportedBuild && wanted.hdr.on)
    {
        output = State::Unavailable;
        outputMessage = "This game version is not supported, so HDR output stays off.";
    }
    else if (wanted.hdr.on && hdr::output() == hdr::Output::Unavailable)
    {
        output = State::Unavailable;
        outputMessage = "HDR output is unavailable (see PhantomFX.log).";
    }
    else if (wanted.hdr.on != hdr::active())
    {
        output = State::Restart;
        outputMessage = wanted.hdr.on ? "Restart the game to turn HDR on: 'Switch without a restart' was off when it started."
                                     : "Restart the game to turn HDR off: 'Switch without a restart' was off when it started.";
    }
    else if (!wanted.hdr.on) output = State::Off;
    else if (hdr::output() == hdr::Output::Sdr)
    {
        output = State::NotRunning;
        outputMessage = "HDR is off for this display in Windows, so the game shows SDR.";
    }

    const bool floatScene = hdr::isSceneFloat();
    const bool forcedPrecision = wanted.hdr.on || wanted.hdr.hot;
    State precision = State::Working;
    std::string precisionMessage;
    if (wanted.hdr.on)
    {
        if (!status.supportedBuild)
        {
            precision = State::Unavailable;
            precisionMessage = "This game version is not supported, so HDR output stays off.";
        }
        else if (floatScene) precisionMessage = "HDR output keeps it on.";
        else if (hdr::output() == hdr::Output::Unavailable)
        {
            precision = State::Unavailable;
            precisionMessage = "HDR output is unavailable (see PhantomFX.log).";
        }
        else
        {
            precision = State::Restart;
            precisionMessage = "Restart the game to turn HDR on.";
        }
    }
    else if (wanted.hdr.hot)
    {
        if (!status.supportedBuild)
        {
            precision = State::Unavailable;
            precisionMessage = "This game version is not supported, so it stays off.";
        }
        else if (floatScene) precisionMessage = "'Switch without a restart' keeps it on.";
        else if (hdr::output() == hdr::Output::Unavailable)
        {
            precision = State::Unavailable;
            precisionMessage = "16-bit color precision is unavailable (see PhantomFX.log).";
        }
        else
        {
            precision = State::Restart;
            precisionMessage = "Restart the game to turn 'Switch without a restart' on.";
        }
    }
    else if (!wanted.colorPrecision.on)
    {
        if (floatScene)
        {
            precision = State::Restart;
            precisionMessage = "Restart the game to turn 16-bit color precision off.";
        }
        else precision = State::Off;
    }
    else if (!floatScene)
    {
        if (!status.supportedBuild)
        {
            precision = State::Unavailable;
            precisionMessage = "This game version is not supported, so it stays off.";
        }
        else if (hdr::output() == hdr::Output::Unavailable)
        {
            precision = State::Unavailable;
            precisionMessage = "16-bit color precision is unavailable (see PhantomFX.log).";
        }
        else
        {
            precision = State::Restart;
            precisionMessage = "Restart the game to turn 16-bit color precision on.";
        }
    }

    const auto timed = [&](Pass pass) { return costs.passes[static_cast<std::size_t>(pass)]; };

    // The replacement sun light pass runs for direct lighting's sun, every sun shadow and, without the sky, the reflections.
    const LineState sunShadows[]{lineState(Effect::DirectLighting), lineState(Effect::RayTracedShadows), lineState(Effect::SoftShadows),
        lineState(Effect::SunContactShadows), lineState(Effect::RayTracedReflections)};
    const auto sunLight = owner(sunShadows);

    // Each ray-traced effect has its own rays on Direct3D 12. What they share, the scene and handing the
    // frame over to Direct3D 12 and back, splits evenly between those working. Direct3D 11 waits while
    // Direct3D 12 works, so its inputs and wait, less all the Direct3D 12 passes, are the hand-over.
    std::array<LineState, RayTracedEffects.size()> tracers;
    std::ranges::transform(RayTracedEffects, tracers.begin(), lineState);

    float traced{};
    for (const auto pass : {Pass::RayTracedScene, Pass::SunShadowRays, Pass::SunShadowDenoiser, Pass::LightShadowRays, Pass::LightShadowFilter, Pass::GiRays,
             Pass::GiDenoiser, Pass::Reflections, Pass::LampLight})
        traced += timed(pass);

    const float handOver = std::max(0.0f, timed(Pass::GiInputs) + timed(Pass::GiWait) - traced);
    const auto working = std::ranges::count(tracers, State::Working, &LineState::second);
    const auto rays = owner(tracers);
    // How much of what the ray tracing shares a line carries: an even share while any of them works,
    // else all of it on the first that is on.
    const auto shareOf = [&](std::string_view id, State state) {
        if (std::ranges::find(tracers, id, &LineState::first) == std::ranges::end(tracers)) return 0.0f;
        if (working) return state == State::Working ? 1.0f / static_cast<float>(working) : 0.0f;

        return id == rays ? 1.0f : 0.0f;
    };

    fxui::Budget result;
    result.gpuMs = costs.gpuFrame;
    result.frameMs = costs.frame;
    result.presented = presenter::presentedPerFrame();
    const auto add = [&](fxui::Line line, std::initializer_list<Timed> passes) {
        const auto addPass = [&](std::string_view name, float ms) {
            line.passes.push_back({name, ms});
            line.ms += ms;
        };
        // Effects that share a switch share a line (FeatureInfo::menuId): their passes add up, and it says
        // what the one that does most says: one that works, else one that is on.
        const auto shared = std::ranges::find(result.lines, line.id, &fxui::Line::id);
        for (const auto& [pass, name] : passes) addPass(name, timed(pass));
        // On the line once, whichever effect shares it.
        if (line.id == sunLight && shared == result.lines.end()) addPass("Sun light pass (with the game's lighting)", timed(Pass::SunLight));
        // While any tracer works, each of its effects adds its own share; with none working the line the owner
        // names takes all of it, once.
        if (const float share = shareOf(line.id, line.state); share > 0 && (working > 0 || shared == result.lines.end()))
        {
            const bool split = share < 1;
            addPass(split ? "Its share of the ray-traced scene" : "The ray-traced scene", timed(Pass::RayTracedScene) * share);
            addPass(split ? "Its share of the hand-over to Direct3D 12" : "Hand-over to Direct3D 12 (G-buffer pack, waits)", handOver * share);
        }
        if (shared == result.lines.end())
        {
            result.lines.push_back(std::move(line));
            return;
        }

        shared->ms += line.ms;
        std::ranges::move(line.passes, std::back_inserter(shared->passes));
        const bool doesMore = line.state == State::Working ? shared->state != State::Working : line.state != State::Off && shared->state == State::Off;
        if (!doesMore) return;

        shared->state = line.state;
        shared->replacedBy = line.replacedBy;
        shared->message = std::move(line.message);
    };

    const auto upscalerFeature = infoOf<Upscaling>();
    add({.id = upscalerFeature.menuId, .name = upscalerFeature.name, .tech = upscaler::label(wanted.upscaling.upscaler), .section = at(upscalerFeature.section),
            .state = upscaling, .message = upscalerMessage(status, wanted.upscaling)},
        {{Pass::UpscalerInputs, "Motion vectors and inputs"}, {Pass::Upscaler, "DLSS, FSR or XeSS"}, {Pass::UpscalerOutput, "Sharpening and output"}});

    // Sun and lamp light is one line with a choice in place of a switch. Traced light that cannot run says what
    // the shadows do instead.
    const auto sunAndLamp = sunAndLampLightOf(wanted);
    if (sunAndLamp == SunAndLampLight::TracedLight && plan[Effect::DirectLighting] == EffectState::Lacking
        && (plan.runs(Effect::RayTracedShadows) || plan.runs(Effect::RayTracedLights)))
        reports[Effect::DirectLighting].message += " Shadows only runs meanwhile.";

    for (const auto& line : EffectLines)
    {
        const auto& feature = featureOf(line.effect);
        const auto& [state, message] = reports[line.effect];
        const bool isSunAndLamp = std::string_view(feature.menuId) == SunAndLampMenuId;
        add({.id = feature.menuId, .name = isSunAndLamp ? "Sun and lamp light" : feature.name, .tech = feature.tech ? feature.tech : "",
                .section = at(feature.section), .state = state, .toggle = isSunAndLamp ? nullptr : &switchOf(wanted, line.effect),
                .replacedBy = plan.replacers[line.effect] ? lineOf(*plan.replacers[line.effect]) : std::string_view{}, .message = message},
            line.passes);
    }
    // The line says what the choice does: Traced light's own state, or the shadows' (Off when neither is on).
    if (const auto group = std::ranges::find(result.lines, std::string_view(SunAndLampMenuId), &fxui::Line::id); group != result.lines.end())
    {
        group->replacedBy = {};
        if (sunAndLamp == SunAndLampLight::TracedLight)
        {
            group->state = reports[Effect::DirectLighting].state;
            group->message = reports[Effect::DirectLighting].message;
        }
    }

    if constexpr (DevTools)
    {
        const auto hairFeature = infoOf<StrandHair>();
        auto [state, message] = reportOf(Effect::Count, !wanted.strandHair.on ? EffectState::Off : !core::enhancementsOn() ? EffectState::Held : EffectState::Running, strand_hair::render::health());
        add({.id = hairFeature.menuId, .name = hairFeature.name, .section = at(hairFeature.section), .state = state, .toggle = &wanted.strandHair.on, .message = std::move(message)},
            {{Pass::StrandHair, "Strands into the G-buffer"}, {Pass::StrandDensity, "How dense they are, for light and shadow"}, {Pass::StrandVelocity, "Motion vectors"},
                {Pass::StrandFine, "Fine, see-through hairs"}, {Pass::StrandSoften, "Softening"}});
    }

    const auto hdrFeature = infoOf<Hdr>();
    add({.id = hdrFeature.menuId, .name = hdrFeature.name, .tech = hdrFeature.tech, .section = at(hdrFeature.section), .state = output,
            .toggle = &wanted.hdr.on, .message = outputMessage},
        {});

    const auto precisionFeature = infoOf<ColorPrecision>();
    add({.id = precisionFeature.menuId, .name = precisionFeature.name, .tech = precisionFeature.tech ? precisionFeature.tech : "",
            .section = at(precisionFeature.section), .state = precision, .toggle = &wanted.colorPrecision.on, .toggleEnabled = !forcedPrecision,
            .message = precisionMessage},
        {{Pass::HdrEncode, "Encoding the scene"}, {Pass::HdrDecode, "Decoding copies"}, {Pass::HdrGrade, "Grading"}});

    return result;
}
}
