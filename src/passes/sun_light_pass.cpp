#include "passes/sun_light_pass.hpp"

#include "constant_capture.hpp"
#include "features/clouds/clouds.hpp"
#include "features/ray_traced_reflections/reflections.hpp"
#include "d3d11_helpers.hpp"
#include "dev/game_shadow.hpp"
#include "dev_tools.hpp"
#include "features/strand_hair/render.hpp"
#include "features/upscaling/upscaler.hpp"
#include "features/sun_contact_shadows/sun_contact_shadows.hpp"
#include "passes/relief_target.hpp"
#include "frame_latch.hpp"
#include "log.hpp"
#include "passes/contact_shadow_trace.hpp"
#include "passes/ray_tracing/ray_tracing.hpp"
#include "passes/sun_light_pass_shaders.hpp"
#include "performance.hpp"

#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

namespace phantom_fx::sun_light_pass
{
using fxcore::FrameLatch;

namespace
{
using Microsoft::WRL::ComPtr;
using game_shaders::GamePass, game_shaders::GameShader;

constexpr UINT DepthSlot = 2;             // t2 of the light passes
constexpr UINT RayTracedSlot = 6;         // t6 of the replacement shaders
constexpr UINT ContactShadowSlot = 7;     // t7 of the replacement shaders
constexpr UINT ReliefShadowSlot = 13;     // t13 of the replacement shaders
constexpr UINT StrandHairSlot = 14;       // t14 of the replacement shaders
constexpr UINT StrandDensitySlot = 16;    // t16 and t17 of the replacement shaders
constexpr UINT OptionsSlot = 6;           // b6 of the replacement shaders
constexpr std::uint32_t PatternTurns = 64; // Frames before the soft shadows' samples repeat

// cSunShadows (b6) of the replacement shaders.
struct ShaderOptions
{
    float soft, sunTangent, frame, screenSpace, rayTraced, ownCloudShadow, reliefShadow, strandHair;
};
static_assert(sizeof(ShaderOptions) % 16 == 0);

// The sun shadow effects the pass adds, by the effect plan, with their settings.
struct Composition
{
    bool softShadows{}, contactShadows{}, rayTracedShadows{};
    // Direct lighting lights the sun with the rays' shadow (direct_lighting.hpp), and traced reflections take the
    // sky's reflection's place (reflections.hpp), while they run.
    bool isDirectLighting{};
    bool isReflecting{};
    Sun sun;
    RayTracedShadows rayTraced;
    bool onlyContactShadows{}; // Diagnostics: the sun is shadowed by its contact shadows alone
    // The add-on's sea hands its sparkles over in the translucency, which the game's shader would light as leaves':
    // the replacement lights them, everywhere, with none of the shadow effects as the game's own shadow.
    bool sea{};
    // The ground's and the buildings' relief shadow the sun alone, so the sun pass takes their shadow (relief_target::drawn); it also
    // carries the sun's direction to them.
    bool reliefShadows{};

    bool strandHair{}; // The strands take the sun as hair does

    bool any() const { return strandHair || softShadows || contactShadows || rayTracedShadows || isDirectLighting || isReflecting || sea || reliefShadows; }
};

FrameLatch<Composition> latch;
std::atomic<bool> active{}, pipelineFailed{};
// Counts presents, to turn the soft shadows' samples while DLSS or FSR runs: they accumulate frames.
std::atomic<std::uint32_t> frame{};
std::atomic<bool> turnPattern{};

// ---- Direct3D, guarded by resourceMutex ----
std::mutex resourceMutex;
ComPtr<ID3D11Device> device;
// The game's sun shaders rebuilt: with and without the shadow map, each with and without the sky's
// reflection (game_shaders::GameShader); then direct lighting's, inside the shadow range and beyond it,
// each with and without the sky's reflection too (directLightingOf).
std::array<ComPtr<ID3D11PixelShader>, 8> replacements;
ComPtr<ID3D11Buffer> optionsBuffer;

#if PHANTOM_DEV_SHADERS
// A dev build's hot reload, as the sea's: present looks at the sun pass's .hlsl files twice a second or so and, when
// one was saved, compiles them all again. A failed compile is logged and the shaders in use stay. `sourcesSeen` is
// the newest file the shaders in use were compiled from.
std::filesystem::file_time_type sourcesSeen{};
std::uint64_t sourcesChecked{};

// The newest write among the sun pass's files; none when the folder could not be read through, as a partial scan
// would look like a save or hide one.
std::optional<std::filesystem::file_time_type> newestSource() noexcept
{
    std::filesystem::file_time_type newest{};
    std::error_code error;
    const auto directory = std::filesystem::path(PHANTOM_DEV_SHADER_ROOT) / "passes/shaders";
    for (std::filesystem::directory_iterator entry(directory, error), end; !error && entry != end; entry.increment(error))
    {
        if (!entry->path().filename().native().starts_with(L"sun_light")) continue;
        const auto written = entry->last_write_time(error);
        if (error) return std::nullopt;
        newest = std::max(newest, written);
    }
    if (error) return std::nullopt;

    return newest;
}
#endif

std::size_t replacementOf(bool isShadowMapped, bool reflectsSky)
{
    return (isShadowMapped ? 2 : 0) + (reflectsSky ? 1 : 0);
}

// Direct lighting's: the game's pass inside the shadow range has the clouds' shadow, beyond it none.
std::size_t directLightingOf(bool isShadowMapped, bool reflectsSky)
{
    return 4 + replacementOf(isShadowMapped, reflectsSky);
}

// Makes the shaders once, from their precompiled bytecode (compiled from source in a dev build); call with resourceMutex held. Returns false when they are unavailable.
bool ensurePipeline()
{
    if (optionsBuffer) return true;
    if (!device || pipelineFailed) return false;

#if PHANTOM_DEV_SHADERS
    // Before compiling: a file saved meanwhile is newer, and the next look reloads it.
    if (const auto newest = newestSource()) sourcesSeen = *newest;
#endif
    try
    {
        for (const bool isShadowMapped : {true, false})
            for (const bool reflectsSky : {true, false})
                replacements[replacementOf(isShadowMapped, reflectsSky)] = pixelShader(device.Get(), shaders::SunLight[isShadowMapped][reflectsSky], "sun-light");

        for (const bool isInShadowRange : {true, false})
            for (const bool reflectsSky : {true, false})
                replacements[directLightingOf(isInShadowRange, reflectsSky)] =
                    pixelShader(device.Get(), shaders::PathTraced[isInShadowRange][reflectsSky], "sun-light-path-traced");

        // Last, so it marks a complete pipeline.
        optionsBuffer = makeConstantBuffer(device.Get(), sizeof(ShaderOptions), "Creating the sun shadow options");
        log("Sun light pass shaders ready.");

        return true;
    }
    catch (const std::exception& error)
    {
        pipelineFailed = true;
        for (auto& replacement : replacements) replacement.Reset();
        log(std::string("Sun shadows unavailable: ") + error.what());

        return false;
    }
}

#if PHANTOM_DEV_SHADERS
// Call with resourceMutex held.
void reloadShadersIfSaved()
{
    if (++sourcesChecked % 30 != 1) return;

    const auto newest = newestSource();
    if (!newest || *newest == sourcesSeen) return;
    sourcesSeen = *newest;
    if (!optionsBuffer) return; // ensurePipeline compiles them from the files anyway

    try
    {
        std::array<ComPtr<ID3D11PixelShader>, 8> made;
        for (const bool isShadowMapped : {true, false})
            for (const bool reflectsSky : {true, false})
                made[replacementOf(isShadowMapped, reflectsSky)] = pixelShader(device.Get(), shaders::SunLight[isShadowMapped][reflectsSky], "sun-light");
        for (const bool isInShadowRange : {true, false})
            for (const bool reflectsSky : {true, false})
                made[directLightingOf(isInShadowRange, reflectsSky)] =
                    pixelShader(device.Get(), shaders::PathTraced[isInShadowRange][reflectsSky], "sun-light-path-traced");
        replacements = std::move(made);
        log("Sun light pass shaders reloaded.");
    }
    catch (const std::exception& error)
    {
        log(std::string("Sun light pass shader reload failed, the previous shaders stay: ") + error.what());
    }
}
#endif

// Writes the replacement shaders' options on `context`; call with resourceMutex held. With the
// ray-traced shadow, the shadow map's part is always soft.
void writeOptions(ID3D11DeviceContext* context, const Composition& composition, bool hasContactShadow, bool rayTraced, bool hasReliefShadow, float strandHair)
{
    constexpr float DegreesToRadians = 3.14159265f / 180;
    const ShaderOptions values{composition.softShadows || rayTraced ? 1.0f : 0.0f, std::tan(composition.sun.diameterDegrees * 0.5f * DegreesToRadians),
        turnPattern.load(std::memory_order_relaxed) ? static_cast<float>(frame.load(std::memory_order_relaxed) % PatternTurns) : 0.0f,
        hasContactShadow ? 1.0f : 0.0f, rayTraced ? 1.0f : 0.0f,
        // The rays trace the add-on's clouds' shadow (clouds::shadowTexture) into theirs: the game's cloud texture would shade twice.
        rayTraced && clouds::shadowTexture() ? 1.0f : 0.0f, hasReliefShadow ? 1.0f : 0.0f, strandHair};
    check(write(context, optionsBuffer.Get(), values), "Writing the sun shadow options");
}

// Direct lighting lights this sun pass and traced reflections take the sky's: the main view's, while the rays run.
bool isDirectLighting(ID3D11DeviceContext* context)
{
    return ray_tracing::isDirectLighting() && viewportFillsTarget(context);
}

bool isReflecting(ID3D11DeviceContext* context)
{
    return reflections::isReflecting() && viewportFillsTarget(context);
}

namespace
{
std::mutex sunDirectionMutex;
std::optional<std::array<float, 3>> lastSunDirection;

void recordSunDirection(const std::array<float, 3>& direction) noexcept
{
    std::lock_guard lock(sunDirectionMutex);
    lastSunDirection = direction;
}
}

// The sun pass, drawn with the replacement shaders.
bool drawSun(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, const GameShader& sun, ID3D11PixelShader* gameShader,
    const Composition& composition)
{
    ComPtr<ID3D11ShaderResourceView> depth;
    context->PSGetShaderResources(DepthSlot, 1, depth.GetAddressOf());

    // The ray-traced shadow at the depth's size, once Direct3D 12 has traced one; until then the
    // game's shadows stay. The rays trace the main view only, not a smaller camera's (a mirror's).
    // Direct lighting shades the sun with the rays' shadow alone (direct_lighting.hpp).
    const bool isDirectLightingPass = isDirectLighting(context);
    const bool isReflectingPass = isReflecting(context);
    // Traced reflections bring the sky's themselves, so the pass leaves its own out.
    const bool leavesSkyOut = isReflectingPass && sun.reflectsSky;
    ID3D11ShaderResourceView* rayTraced{};
    if ((composition.rayTracedShadows || isDirectLightingPass) && depth && viewportFillsTarget(context))
    {
        const auto size = contact_shadow_trace::depthSize(depth.Get());
        rayTraced = ray_tracing::sunShadow(static_cast<UINT>(size[0]), static_cast<UINT>(size[1]));
    }

    // The ground relief's stones' shadow, drawn this frame by the main view's terrain at the depth's size.
    ComPtr<ID3D11ShaderResourceView> reliefShadow;
    if (composition.reliefShadows && depth && viewportFillsTarget(context))
    {
        const auto size = contact_shadow_trace::depthSize(depth.Get());
        reliefShadow = relief_target::drawn(static_cast<UINT>(size[0]), static_cast<UINT>(size[1]));
        if (reliefShadow) logOnce("Shadows: the sun pass takes the ground relief's stones' shadow.");
    }

    strand_hair::render::Drawn strandHair;
    if (composition.strandHair && depth && viewportFillsTarget(context))
    {
        const auto size = contact_shadow_trace::depthSize(depth.Get());
        strandHair = strand_hair::render::drawn(static_cast<UINT>(size[0]), static_cast<UINT>(size[1]));
        if (strandHair) logOnce("Strand hair: the sun pass lights the strands as hair.");
    }

    // Beyond the shadow range there is no shadow map to soften; the sea's sparkles reach past it.
    if (!composition.contactShadows && !(composition.softShadows && sun.isShadowMapped) && !rayTraced && !isDirectLightingPass && !composition.sea
        && !reliefShadow && !strandHair && !leavesSkyOut)
        return false;

    const auto scene = constant_capture::pixelShaderReads<game_constants::SceneConstants>(context);
    const auto light = constant_capture::pixelShaderReads<game_constants::SunLightConstants>(context);

    std::lock_guard lock(resourceMutex);
    if (!ensurePipeline()) return false;

    bool isShadowMapped = sun.isShadowMapped;
    // Direct lighting's sun has the rays' shadow alone: no contact shadow to trace. A trace that fails leaves the pass to
    // the game, unless its sky reflection would add to the traced ones.
    ID3D11ShaderResourceView* contactShadow{};
    if (composition.contactShadows && !isDirectLightingPass)
    {
        if (depth && scene && light) contactShadow = sun_contact_shadows::trace(context, depth.Get(), *scene, *light);
        else logOnce("Shadows: a sun pass without its depth or constants keeps the game's shadows.");
        if (!contactShadow && !leavesSkyOut) return false;

        // The diagnostics view lights everything as beyond the shadow range, with the trace's shadow.
        if (contactShadow && composition.onlyContactShadows) isShadowMapped = false;
    }

    // The rays' shadow alone, unless the shadow map's joins it: everything lit as beyond the shadow range.
    if (rayTraced && !composition.rayTraced.withGameShadows) isShadowMapped = false;

    // The game's own pass has no sky in rain alone: one whose sky the reflections bring is no rain.
    const float strandOption = !strandHair ? 0.0f : sun.reflectsSky ? 1.0f : 2.0f;
    writeOptions(context, composition, contactShadow != nullptr, rayTraced != nullptr, reliefShadow != nullptr, strandOption);
    ComPtr<ID3D11ShaderResourceView> gameView, gameRayTracedView, gameReliefView, gameStrandView;
    ComPtr<ID3D11Buffer> gameOptions;
    context->PSGetShaderResources(ContactShadowSlot, 1, gameView.GetAddressOf());
    context->PSGetShaderResources(RayTracedSlot, 1, gameRayTracedView.GetAddressOf());
    context->PSGetShaderResources(ReliefShadowSlot, 1, gameReliefView.GetAddressOf());
    context->PSGetShaderResources(StrandHairSlot, 1, gameStrandView.GetAddressOf());
    std::array<ID3D11ShaderResourceView*, 2> gameDensity{}, strandDensity{strandHair.density.Get(), strandHair.fromView.Get()};
    context->PSGetShaderResources(StrandDensitySlot, 2, gameDensity.data());
    context->PSGetConstantBuffers(OptionsSlot, 1, gameOptions.GetAddressOf());
    // While direct lighting's rays have no shadow yet, the game's pass draws in its place.
    const bool reflectsSky = sun.reflectsSky && !leavesSkyOut;
    const auto replacement = isDirectLightingPass && rayTraced ? directLightingOf(sun.isShadowMapped, reflectsSky) : replacementOf(isShadowMapped, reflectsSky);
    context->PSSetShader(replacements[replacement].Get(), nullptr, 0);
    context->PSSetShaderResources(ContactShadowSlot, 1, &contactShadow);
    context->PSSetShaderResources(RayTracedSlot, 1, &rayTraced);
    context->PSSetShaderResources(ReliefShadowSlot, 1, reliefShadow.GetAddressOf());
    context->PSSetShaderResources(StrandHairSlot, 1, strandHair.record.GetAddressOf());
    context->PSSetShaderResources(StrandDensitySlot, 2, strandDensity.data());
    context->PSSetConstantBuffers(OptionsSlot, 1, optionsBuffer.GetAddressOf());
    if constexpr (DevTools)
    {
        if (game_shadow::isKept() && sun.isShadowMapped && depth && viewportFillsTarget(context))
        {
            const auto size = contact_shadow_trace::depthSize(depth.Get());
            if (SUCCEEDED(write(context, optionsBuffer.Get(), ShaderOptions{})))
                game_shadow::draw(device.Get(), context, call, static_cast<UINT>(size[0]), static_cast<UINT>(size[1]));

            context->PSSetShader(replacements[replacement].Get(), nullptr, 0);
            writeOptions(context, composition, contactShadow != nullptr, rayTraced != nullptr, reliefShadow != nullptr, strandOption);
        }
    }

    performance::Timed timed(context, performance::Pass::SunLight);
    context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);
    timed.end();
    context->PSSetShader(gameShader, nullptr, 0);
    context->PSSetShaderResources(ContactShadowSlot, 1, gameView.GetAddressOf());
    context->PSSetShaderResources(RayTracedSlot, 1, gameRayTracedView.GetAddressOf());
    context->PSSetShaderResources(ReliefShadowSlot, 1, gameReliefView.GetAddressOf());
    context->PSSetShaderResources(StrandHairSlot, 1, gameStrandView.GetAddressOf());
    context->PSSetShaderResources(StrandDensitySlot, 2, gameDensity.data());
    for (auto* view : gameDensity)
        if (view) view->Release();
    context->PSSetConstantBuffers(OptionsSlot, 1, gameOptions.GetAddressOf());
    if (composition.softShadows) logOnce("Shadows: the sun pass draws with soft shadows.");
    if (rayTraced) logOnce("Shadows: the sun pass draws with ray-traced shadows.");

    return true;
}
}

std::optional<std::array<float, 3>> sunDirectionWorld() noexcept
{
    std::lock_guard lock(sunDirectionMutex);
    return lastSunDirection;
}

void attach(ID3D11Device* gameDevice) noexcept
{
    const bool wantedOn = latch.latest().any();

    std::lock_guard lock(resourceMutex);
    device = gameDevice;
    if (wantedOn) ensurePipeline();
}

void detach() noexcept
{
    std::lock_guard lock(resourceMutex);
    for (auto& replacement : replacements) replacement.Reset();
    optionsBuffer.Reset();
    if constexpr (DevTools) game_shadow::detach();

    device.Reset();
    pipelineFailed = false;

    // A new device's sun passes carry their own; until one has run, the ground relief casts nothing rather than an old sun's.
    std::lock_guard sunLock(sunDirectionMutex);
    lastSunDirection.reset();
}

void configure(const Configuration& configuration) noexcept
{
    const Composition composition{
        .softShadows = configuration.effects.runs(Effect::SoftShadows),
        .contactShadows = configuration.effects.runs(Effect::SunContactShadows),
        .rayTracedShadows = configuration.effects.runs(Effect::RayTracedShadows),
        .isDirectLighting = configuration.effects.runs(Effect::DirectLighting),
        .isReflecting = configuration.effects.runs(Effect::RayTracedReflections),
        .sun = configuration.settings.sun,
        .rayTraced = configuration.settings.rayTracedShadows,
        .onlyContactShadows = configuration.diagnostics.onlyScreenSpaceShadows,
        .sea = configuration.effects.runs(Effect::Sea),
        .reliefShadows = configuration.effects.runs(Effect::TerrainParallax) || configuration.effects.runs(Effect::ModelParallax),
        .strandHair = configuration.settings.strandHair.on && configuration.areEnhancementsOn,
    };

    latch.set(composition);

    if (!composition.any()) return;

    std::lock_guard lock(resourceMutex);
    ensurePipeline();
}

bool failed() noexcept
{
    return pipelineFailed;
}

Health softShadowHealth()
{
    if (pipelineFailed) return Health::unavailable("Soft shadows are unavailable (see PhantomFX.log).");

    return {};
}

Health rayTracedShadowHealth()
{
    if (pipelineFailed) return Health::unavailable("Ray-traced shadows are unavailable (see PhantomFX.log).");

    return ray_tracing::health();
}

bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (call.indexed || call.instances != 1 || call.count != 3) return false;
    const bool isActive = active.load(std::memory_order_relaxed);
    const bool wantsSun = latch.latest().reliefShadows;
    if (!isActive && !wantsSun) return false;

    try
    {
        const auto* sun = shader.row();
        if (!sun || (sun->pass != GamePass::Sun && sun->pass != GamePass::SkySpecular)) return false;

        // The sun in the world, turned as ray_tracing::noteSun turns it, for the ground relief's shadows: even when the
        // replacement shaders are off (their pipeline failed), so the game's own sun draw still carries it.
        if (sun->pass == GamePass::Sun && wantsSun)
        {
            const auto scene = constant_capture::pixelShaderReads<game_constants::SceneConstants>(context);
            const auto light = constant_capture::pixelShaderReads<game_constants::SunLightConstants>(context);
            if (scene && light) recordSunDirection(game_constants::toWorld(*scene, light->direction, 0));
        }
        if (!isActive) return false;

        const auto composition = latch.frame();
        // Indoors, the sky's specular alone: traced reflections take its place.
        if (sun->pass == GamePass::SkySpecular) return isReflecting(context);

        return drawSun(context, call, *sun, shader.object(), composition);
    }
    catch (const std::exception& error)
    {
        std::lock_guard lock(resourceMutex);
        logOnce(std::string("Shadows: a sun pass kept the game's shadows: ") + error.what());
    }
    catch (...)
    {
    }

    return false;
}

void present() noexcept
{
    frame.fetch_add(1, std::memory_order_relaxed);
    turnPattern = upscaler::replaces();
    const auto current = latch.present();
    active = current.any() && !pipelineFailed;
    contact_shadow_trace::tracesThisFrame(contact_shadow_trace::Tracer::Sun, active && current.contactShadows);
#if PHANTOM_DEV_SHADERS
    std::lock_guard lock(resourceMutex);
    reloadShadersIfSaved();
#endif
}
}
