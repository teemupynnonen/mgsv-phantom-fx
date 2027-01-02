#pragma once

#include "dev_tools.hpp"
#include "effects.hpp"
#include "features/ambient_occlusion/settings.hpp"
#include "features/clouds/settings.hpp"
#include "features/contact_shadows/settings.hpp"
#include "features/depth_of_field/settings.hpp"
#include "features/frame_generation/settings.hpp"
#include "features/frame_rate/settings.hpp"
#include "features/global_illumination/settings.hpp"
#include "features/hdr/settings.hpp"
#include "features/indirect_light/settings.hpp"
#include "features/motion_blur/settings.hpp"
#include "features/direct_lighting/settings.hpp"
#include "features/photo_mode/settings.hpp"
#include "features/ray_traced_lights/settings.hpp"
#include "features/ray_traced_reflections/settings.hpp"
#include "features/ray_traced_shadows/settings.hpp"
#include "features/sea/settings.hpp"
#include "features/setting_visitor.hpp"
#include "features/soft_shadows/settings.hpp"
#include "features/strand_hair/settings.hpp"
#include "features/sun/settings.hpp"
#include "features/upscaling/settings.hpp"
#include "features/volumetric_fog/settings.hpp"
#include "features/relief/settings.hpp"
#include "features/water_caustics/settings.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>

// Phantom FX's settings (PhantomFX.ini): its features' together. Also the diagnostics, the effect plan,
// and what each module configures itself from.
namespace phantom_fx
{
struct Settings
{
    Upscaling upscaling;
    FrameGeneration frameGeneration;
    Sun sun;
    RayTracedShadows rayTracedShadows;
    SoftShadows softShadows;
    ContactShadows contactShadows;
    RayTracedLights rayTracedLights;
    GlobalIllumination globalIllumination;
    RayTracedReflections rayTracedReflections;
    DirectLighting directLighting;
    AmbientOcclusion ambientOcclusion;
    IndirectLight indirectLight;
    VolumetricFog volumetricFog;
    PhysicalSky physicalSky;
    Clouds clouds;
    Sea sea;
    WaterCaustics waterCaustics;
    Relief relief;
    StrandHair strandHair;
    DepthOfField depthOfField;
    MotionBlur motionBlur;
    PhotoMode photoMode;
    Hdr hdr;
    ColorPrecision colorPrecision;
    FrameRate frameRate;

    bool operator==(const Settings&) const = default;
};

// Calls `visit` with each feature's settings, in the menu's order.
template<class Visit> void forEachFeature(Settings& settings, Visit&& visit)
{
    visit(settings.upscaling);
    visit(settings.frameGeneration);
    visit(settings.frameRate);
    visit(settings.sun);
    visit(settings.rayTracedReflections);
    visit(settings.rayTracedShadows);
    visit(settings.rayTracedLights);
    visit(settings.directLighting);
    visit(settings.softShadows);
    visit(settings.contactShadows);
    visit(settings.globalIllumination);
    visit(settings.ambientOcclusion);
    visit(settings.indirectLight);
    visit(settings.volumetricFog);
    visit(settings.physicalSky);
    visit(settings.clouds);
    visit(settings.sea);
    visit(settings.waterCaustics);
    visit(settings.relief);
    if constexpr (DevTools) visit(settings.strandHair);
    visit(settings.depthOfField);
    visit(settings.motionBlur);
    visit(settings.photoMode);
    visit(settings.hdr);
    visit(settings.colorPrecision);
}

void describe(Settings& settings, SettingVisitor& visit);

// What a feature is: the start of its description.
template<class Feature> FeatureInfo infoOf()
{
    class Start final : public SettingVisitor
    {
    public:
        void feature(bool&, const FeatureInfo& feature) override { info = feature; }

        void feature(const FeatureInfo& feature) override { info = feature; }

        FeatureInfo info{};
    };

    Feature feature;
    Start start;
    describe(feature, start);

    return start.info;
}

// What a lighting effect is, from its feature's description.
const FeatureInfo& featureOf(Effect effect);
bool& switchOf(Settings& settings, Effect effect);

// How the game is lit, each step replacing the one before: the game's own light, the screen-space
// effects, and the ray-traced ones, with their reflections and direct lighting.
enum class LightingStep : std::uint8_t { Game, ScreenSpace, RayTraced, Count };

// The lighting effects a step switches on, beside those of the steps before it.
std::span<const Effect> effectsAddedBy(LightingStep step);
// Sun and lamp light: the game's own, traced shadows with the game's shading, or traced light (Direct lighting) in
// place of both. One structural choice, in one menu item.
enum class SunAndLampLight : std::uint8_t { Off, ShadowsOnly, TracedLight, Count };
// The choice the settings have: Traced light when direct lighting is on, Shadows only when either traced shadow is.
SunAndLampLight sunAndLampLightOf(const Settings& settings);
// The settings switched to the choice: Off, both traced shadows, or traced light and the shadows it replaces.
void applySunAndLampLight(Settings& settings, SunAndLampLight light);
// Switches the step's lighting effects on and the others off. Ray traced keeps the screen-space effects
// on beneath it, so each ray-traced effect switched off leaves its screen-space one. The sun and lamps'
// choice is its own: as the settings have it (Off, Shadows only or Traced light). Each effect stays a
// switch of its own: DLSS Ray Reconstruction is not asked for here. The effects' own settings (radius,
// strength, ray quality) stay as they are.
void applyLightingStep(Settings& settings, LightingStep step);
// The furthest step with an effect on.
LightingStep lightingStepOf(const Settings& settings);
// The settings with their step's effects on, but for the sun and lamps: Off, Shadows only and Traced light are each a
// way to have Ray traced, so the one chosen stays, with whichever of the sun's and lamps' shadows are on.
Settings asLightingStep(const Settings& settings);
// The lighting effects are switched as their step switches them: no effect of it switched off.
bool isLightingAsStep(const Settings& settings);
// The settings as they run: HDR output and switching it without a restart need the float scene, so they keep 16-bit color precision on.
Settings withDependencies(Settings settings);
// A first launch, without a settings file: screen-space lighting, upscaled at Quality, the frame rate
// unlocked, light shafts and the physical sky.
Settings firstLaunchSettings();

// What the image shows for troubleshooting. The Shadow views, of the ray-traced shadows, and the Light
// views, of the global illumination's light, blend over the image; the Shadow ones with the shadows'
// probe at the screen's centre.
enum class DebugView : std::uint8_t
{
    FinalImage,
    MotionVectors,
    ObjectMotion,    // Where the engine's velocity was used
    ShadowRays,      // What blocks each pixel's ray to the sun
    ShadowStarts,    // Where each pixel's shadow rays leave
    LightHistory,    // The denoiser's history
    LightValidation, // NRD's validation layer
};

// The diagnostic views and switches. Not saved.
struct Diagnostics
{
    DebugView debugView{};
    bool noJitter{};
    bool gameFxaa{}; // Comparison: leave the frame to the game's FXAA, keeping DLSS ready
    bool skipUiFill{}; // A fault, for checking the guard against it: the UI target never gets the engine's scene (issue #188)
    bool onlyScreenSpaceShadows{}; // The sun shadowed by the screen-space shadows alone
    bool showAmbientOcclusion{};   // GTVBAO's occlusion alone in place of the lit scene
    bool showIndirectLight{};      // VB-SSGI's light alone in place of the lit scene
    bool showGlobalIllumination{}; // The global illumination's light alone in place of the lit scene
    bool showTracedScene{};        // The global illumination's traced scene from the camera
    bool twoSidedShadows{};        // Rays towards lights blocked by every surface from both sides, as until 2026-10-26
    bool mainViewCastsSun{};       // The sun's rays blocked by a main-view-only mesh where its model has a sun stand-in (GI_GEOMETRY_STOOD_IN)
    int standInLamps{};            // A building's sun stand-in against lamp rays: 0 passed from a lamp within it, 1 passed, 2 blocking
    int lightVolumes{};            // 0 the ray-traced lights within the game's volumes, 1 those with a shadow map beyond, 2 every one beyond
    bool logGlobalIlluminationOften{}; // The global illumination's light logged every few frames, not every ten seconds
    // The light cache's part in the light (docs/DEVELOPMENT.md, "Making it cheaper"): how distant a hit takes its light
    // from a cell, in cells of the hit's own size (0: never), and the samples a cell averages over (fewer follow a change
    // sooner, more noise).
    float lightCacheReach{4};
    float hashMaxSamples{16};
    // What the light's rays leave out, to time what each part costs (Developer page, Light cache). Both change the
    // picture, so they are for measuring.
    bool lightBounces{true};  // The hits' bounce ray, the sky's or the cache's light after it
    bool lightHitLight{true}; // The light a hit's own surface and the game's lights give it
    TerrainView groundReliefView{}; // What the ground relief's ground shows in place of its colour
};

// Effects a cost measurement's step runs without (performance.hpp), while the settings, PhantomFX.ini
// and the overlay keep them on. Leaving out the upscaler shows the game's FXAA at the same render size.
struct LeftOut
{
    ByEffect<bool> effects;
    bool upscaler{}, sharpening{};
    // Part of the global illumination, left out before all of it: its light passes.
    bool globalLight{};
};

// What an effect is: the first of these that applies. Lacking: what it builds on (FeatureInfo::needs)
// does not run, or is not asked for.
enum class EffectState : std::uint8_t { Off, Unsupported, Held, Replaced, LeftOut, Lacking, Running };

struct EffectPlan
{
    ByEffect<EffectState> states;
    ByEffect<std::optional<Effect>> replacers; // The effect that takes a Replaced one's place

    EffectState operator[](Effect effect) const;
    bool runs(Effect effect) const;
    // A ray-traced effect runs, so the ray-traced scene is needed.
    bool tracesScene() const;
};

// What holds the effects back besides their settings; by default nothing does.
struct EffectConditions
{
    bool supportedBuild{true};
    bool enhancements{true}; // The enhancements switch (F1)
    LeftOut leftOut;
};

// A replaced effect stays off while a replacer's setting is on, with what that one needs, even when the
// replacer is left out or waits. Replacers chain (soft shadows by the ray-traced shadows, those by path
// traced light): the farthest along that is on takes the place.
EffectPlan planEffects(const Settings& settings, const EffectConditions& conditions);

// What each module configures itself from (its configure): core.cpp passes it to them all whenever any
// of it changes, with its lock held, so a module's configure keeps what it needs and calls nothing in
// core.
struct Configuration
{
    // The plan comes from the settings and the conditions, so the two always agree.
    Configuration(const Settings& settings, const Diagnostics& diagnostics, const EffectConditions& conditions);

    const Settings& settings;
    const Diagnostics& diagnostics;
    LeftOut leftOut; // By a cost measurement's step: what the plan does not cover
    bool supportedBuild{};
    bool areEnhancementsOn{}; // The enhancements switch (F1)
    EffectPlan effects;
};

// A missing file gives the first launch's settings; invalid fields keep their defaults; I/O failures throw.
Settings loadSettings(const std::filesystem::path& path);
void saveSettings(const std::filesystem::path& path, const Settings& settings);
// `settings` with one line of PhantomFX.ini applied; an unknown key or an invalid value changes nothing.
Settings withLine(Settings settings, std::string_view key, std::string_view value);
// The lines PhantomFX.ini holds for `settings`, which that file has only once they settle.
std::string iniText(const Settings& settings);
}
