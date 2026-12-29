#include "phantom_fx_settings.hpp"

#include "core/settings/ini.hpp"
#include "dev_tools.hpp"

#include <Windows.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <locale>
#include <map>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>

namespace phantom_fx
{
namespace
{
using fxcore::settings::number;
using fxcore::settings::readFlag;
using fxcore::settings::readFloat;
using fxcore::settings::trim;

// The choice PhantomFX.ini names: by its key, or by its value when it has none.
const SettingChoice* choiceNamed(const ChoiceInfo& info, std::string_view text)
{
    for (const auto& choice : info.choices)
    {
        int value{};
        const bool named = choice.iniKey.empty() ? number(text, value) && value == choice.value : text == choice.iniKey;
        if (named) return &choice;
    }

    return nullptr;
}

using IniValues = fxcore::settings::Values;

class IniReader final : public SettingVisitor
{
public:
    explicit IniReader(const IniValues& values) : values(values) {}

    void feature(bool& on, const FeatureInfo& info) override { readFlag(textOf(info.iniKey), on); }

    void toggle(bool& value, const ToggleInfo& info) override { readFlag(textOf(info.iniKey), value); }

    void slider(float& value, const SliderInfo& info) override
    {
        const auto text = textOf(info.iniKey);
        float parsed{};
        if (info.automaticHint && number(text, parsed) && parsed == 0) value = 0;
        else readFloat(text, value, info.min, info.max);
    }

    void choice(int& value, const ChoiceInfo& info) override
    {
        if (const auto choice = choiceNamed(info, textOf(info.iniKey))) value = choice->value;
    }

private:
    // Empty for a key the file leaves out, and for a setting without a key (a feature that shares another's
    // switch), which leaves its setting as it is.
    std::string_view textOf(std::string_view key) const
    {
        if (key.empty()) return {};

        const auto found = values.find(key);

        return found == values.end() ? std::string_view{} : std::string_view(found->second);
    }

    const IniValues& values;
};

class IniWriter final : public SettingVisitor
{
public:
    explicit IniWriter(std::ostream& output) : output(output) {}

    void feature(bool& on, const FeatureInfo& info) override { write(info.iniKey, on); }

    void toggle(bool& value, const ToggleInfo& info) override { write(info.iniKey, value); }

    void slider(float& value, const SliderInfo& info) override { write(info.iniKey, value); }

    void choice(int& value, const ChoiceInfo& info) override
    {
        const auto choice = std::ranges::find(info.choices, value, &SettingChoice::value);
        if (choice->iniKey.empty()) write(info.iniKey, value);
        else write(info.iniKey, choice->iniKey);
    }

private:
    // A feature that shares the switch of the one before it has no key of its own.
    template<class T> void write(std::string_view key, const T& value)
    {
        if (!key.empty()) output << key << '=' << value << '\n';
    }

    std::ostream& output;
};

class RangeCheck final : public SettingVisitor
{
public:
    void slider(float& value, const SliderInfo& info) override
    {
        const bool automatic = info.automaticHint && value == 0;
        valid = valid && (automatic || (std::isfinite(value) && value >= info.min && value <= info.max));
    }

    void choice(int& value, const ChoiceInfo& info) override
    {
        valid = valid && std::ranges::find(info.choices, value, &SettingChoice::value) != info.choices.end();
    }

    bool valid = true;
};

class EffectSwitches final : public SettingVisitor
{
public:
    void feature(bool& on, const FeatureInfo& info) override
    {
        if (info.effect) switches[*info.effect] = &on;
    }

    ByEffect<bool*> switches;
};

class EffectFeatures final : public SettingVisitor
{
public:
    void feature(bool&, const FeatureInfo& info) override
    {
        if (info.effect) features[*info.effect] = info;
    }

    ByEffect<FeatureInfo> features;
};

// These take the settings by value: describe() takes settings it may change.
bool inRange(Settings settings)
{
    RangeCheck check;
    describe(settings, check);

    return check.valid;
}

void writeDescribed(std::ostream& output, Settings settings)
{
    IniWriter writer(output);
    describe(settings, writer);
}
}

void describe(Settings& settings, SettingVisitor& visit)
{
    forEachFeature(settings, [&](auto& feature) { describe(feature, visit); });
}

const FeatureInfo& featureOf(Effect effect)
{
    static const auto features = [] {
        Settings settings;
        EffectFeatures described;
        describe(settings, described);
        return described.features;
    }();

    return features[effect];
}

bool& switchOf(Settings& settings, Effect effect)
{
    EffectSwitches described;
    describe(settings, described);

    return *described.switches[effect];
}

std::span<const Effect> effectsAddedBy(LightingStep step)
{
    static constexpr Effect ScreenSpace[]{Effect::SoftShadows, Effect::SunContactShadows, Effect::AmbientOcclusion, Effect::IndirectLight};
    static constexpr Effect RayTraced[]{Effect::RayTracedShadows, Effect::RayTracedLights, Effect::GlobalIllumination,
        Effect::RayTracedReflections, Effect::DirectLighting};
    switch (step)
    {
    case LightingStep::ScreenSpace: return ScreenSpace;
    case LightingStep::RayTraced: return RayTraced;
    default: return {};
    }
}

void applyLightingStep(Settings& settings, LightingStep step)
{
    EffectSwitches described;
    describe(settings, described);
    for (int index = 1; index < static_cast<int>(LightingStep::Count); ++index)
        for (const auto effect : effectsAddedBy(static_cast<LightingStep>(index))) *described.switches[effect] = index <= static_cast<int>(step);
}

LightingStep lightingStepOf(const Settings& settings)
{
    // A copy, as describe() takes settings it may change.
    auto copy = settings;
    EffectSwitches described;
    describe(copy, described);
    for (int index = static_cast<int>(LightingStep::Count) - 1; index > 0; --index)
    {
        const auto step = static_cast<LightingStep>(index);
        if (std::ranges::any_of(effectsAddedBy(step), [&](Effect effect) { return *described.switches[effect]; })) return step;
    }

    return LightingStep::Game;
}

SunAndLampLight sunAndLampLightOf(const Settings& settings)
{
    if (settings.directLighting.on) return SunAndLampLight::TracedLight;

    return settings.rayTracedShadows.on || settings.rayTracedLights.on ? SunAndLampLight::ShadowsOnly : SunAndLampLight::Off;
}

void applySunAndLampLight(Settings& settings, SunAndLampLight light)
{
    settings.directLighting.on = light == SunAndLampLight::TracedLight;
    settings.rayTracedShadows.on = settings.rayTracedLights.on = light != SunAndLampLight::Off;
}

Settings asLightingStep(const Settings& settings)
{
    auto switched = settings;
    const auto step = lightingStepOf(settings);
    applyLightingStep(switched, step);
    if (step == LightingStep::RayTraced)
    {
        // The sun and lamps' choice stays as the settings have it, whichever shadows are on.
        switched.directLighting.on = settings.directLighting.on;
        switched.rayTracedShadows.on = settings.rayTracedShadows.on;
        switched.rayTracedLights.on = settings.rayTracedLights.on;
    }

    return switched;
}

bool isLightingAsStep(const Settings& settings)
{
    return asLightingStep(settings) == settings;
}

Settings withDependencies(Settings settings)
{
    if (settings.hdr.on || settings.hdr.hot) settings.colorPrecision.on = true;

    return settings;
}

Settings firstLaunchSettings()
{
    Settings settings{.upscaling = {.mode = upscaler::Mode::Quality}};
    applyLightingStep(settings, LightingStep::ScreenSpace);
    settings.frameRate.unlocked = true;
    settings.volumetricFog.on = true;

    return settings;
}

EffectState EffectPlan::operator[](Effect effect) const
{
    return states[effect];
}

bool EffectPlan::runs(Effect effect) const
{
    return states[effect] == EffectState::Running;
}

bool EffectPlan::tracesScene() const
{
    return std::ranges::any_of(RayTracedEffects, [this](Effect effect) { return runs(effect); });
}

EffectPlan planEffects(const Settings& settings, const EffectConditions& conditions)
{
    auto copy = settings; // describe() takes settings it may change
    EffectSwitches described;
    describe(copy, described);
    const auto on = [&](Effect effect) { return *described.switches[effect]; };
    const auto asksForNeeds = [&](Effect effect) {
        const auto& feature = featureOf(effect);
        return !feature.needs || on(*feature.needs);
    };
    const auto replacerOf = [&](Effect effect) {
        std::optional<Effect> replacer;
        for (auto next = featureOf(effect).replacedBy; next; next = featureOf(*next).replacedBy)
            if (on(*next) && asksForNeeds(*next)) replacer = next;

        return replacer;
    };

    EffectPlan plan;
    for (const auto effect : AllEffects)
    {
        const auto& feature = featureOf(effect);
        plan.replacers[effect] = replacerOf(effect);
        plan.states[effect] = !on(effect)                               ? EffectState::Off
            : feature.needsSupportedBuild && !conditions.supportedBuild ? EffectState::Unsupported
            : !conditions.enhancements                                  ? EffectState::Held
            : plan.replacers[effect]                                    ? EffectState::Replaced
            : conditions.leftOut.effects[effect]                        ? EffectState::LeftOut
                                                                        : EffectState::Running;
    }

    // Once every effect has its state: what it builds on may come later in the order.
    for (const auto effect : AllEffects)
    {
        const auto needs = featureOf(effect).needs;
        if (plan.runs(effect) && (!asksForNeeds(effect) || (needs && !plan.runs(*needs)))) plan.states[effect] = EffectState::Lacking;
    }

    return plan;
}

Configuration::Configuration(const Settings& settings, const Diagnostics& diagnostics, const EffectConditions& conditions)
    : settings(settings), diagnostics(diagnostics), leftOut(conditions.leftOut), supportedBuild(conditions.supportedBuild), areEnhancementsOn(conditions.enhancements),
      effects(planEffects(settings, conditions))
{
}

Settings loadSettings(const std::filesystem::path& path)
{
    std::ifstream input(path);
    if (!input)
    {
        if (!std::filesystem::exists(path)) return withDependencies(firstLaunchSettings());

        throw std::runtime_error("Cannot read the Phantom FX settings.");
    }

    IniValues values = fxcore::settings::read(input);

    Settings settings;
    IniReader reader(values);
    describe(settings, reader);

    // An older file that left these keys out keeps the defaults it had before they started on.
    if (!values.contains("clouds")) settings.clouds.on = false;
    if (!values.contains("clouds_quality")) settings.clouds.quality = CloudQuality::High;
    if (!values.contains("pom")) settings.relief.on = false;

    // Until the physical sky had its own switch, Volumetric fog ran it with atmosphere_look=physical.
    if (!values.contains("physical_sky"))
        if (const auto look = values.find("atmosphere_look"); look != values.end())
            settings.physicalSky.on = settings.volumetricFog.on && trim(look->second) == "physical";

    // Reflections and direct lighting shared one switch before they were split, and direct lighting had a
    // path-traced name before it was renamed.
    if (const auto old = values.find("path_tracing"); old != values.end())
    {
        bool wasOn{};
        readFlag(trim(old->second), wasOn);
        if (!values.contains("ray_traced_reflections")) settings.rayTracedReflections.on = wasOn;
        if (!values.contains("direct_lighting") && !values.contains("path_traced_light")) settings.directLighting.on = wasOn;
    }
    if (const auto old = values.find("path_traced_light"); !values.contains("direct_lighting") && old != values.end())
    {
        bool wasOn{};
        readFlag(trim(old->second), wasOn);
        settings.directLighting.on = wasOn;
    }
    // Self-lit surfaces had a strength before they had a switch.
    if (const auto old = values.find("path_traced_emission"); !values.contains("self_lit_surfaces") && old != values.end())
    {
        float strength = 1;
        readFloat(trim(old->second), strength, 0, 4);
        settings.directLighting.selfLit = strength > 0;
    }

    return withDependencies(settings);
}

#if PHANTOM_FX_DEV_TOOLS
Settings withLine(Settings settings, std::string_view key, std::string_view value)
{
    IniValues values;
    values.insert_or_assign(std::string(trim(key)), std::string(trim(value)));
    IniReader reader(values);
    describe(settings, reader);

    return withDependencies(settings);
}

std::string iniText(const Settings& settings)
{
    std::ostringstream output;
    output.imbue(std::locale::classic());
    writeDescribed(output, settings);

    return output.str();
}
#endif

void saveSettings(const std::filesystem::path& path, const Settings& settings)
{
    const auto resolved = withDependencies(settings);
    if (!inRange(resolved)) throw std::runtime_error("Cannot save invalid Phantom FX settings.");

    auto temporary = path;
    temporary += L".tmp";
    try
    {
        std::ofstream output(temporary, std::ios::trunc);
        output.imbue(std::locale::classic());
        writeDescribed(output, resolved);
        output.close();
        if (!output) throw std::runtime_error("Cannot write the Phantom FX settings.");

        // Keep the last complete file if writing or replacing it fails.
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Cannot replace the Phantom FX settings");
    }
    catch (...)
    {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw;
    }
}
}
