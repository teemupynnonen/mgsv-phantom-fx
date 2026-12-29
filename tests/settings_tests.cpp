#include "phantom_fx_settings.hpp"

#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

// PhantomFX.ini against the settings it describes: every key describe() visits saved and read back,
// unknown keys ignored, a missing file a first launch, and invalid settings never written. A setting
// describe() omits is outside these tests.
namespace
{
using namespace phantom_fx;
namespace fs = std::filesystem;

void expect(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

// One directory per process, so two test runs at once do not share a fixture.
fs::path settingsRoot()
{
    return fs::temp_directory_path() / (L"phantom-fx-settings-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
}

fs::path settingsPath(const fs::path& root)
{
    return root / L"PhantomFX.ini";
}

// Every setting moved off its default, so a key that is not saved, or not read back, shows in the
// comparison. Both switch overloads exist: a feature without a switch describes itself once.
class Extremes final : public SettingVisitor
{
public:
    void feature(bool& on, const FeatureInfo&) override { on = !on; }
    void toggle(bool& value, const ToggleInfo&) override { value = !value; }

    void slider(float& value, const SliderInfo& info) override { value = info.max; }

    void choice(int& value, const ChoiceInfo& info) override
    {
        if (info.choices.size() < 2) return;

        value = value == info.choices.front().value ? info.choices.back().value : info.choices.front().value;
    }
};

void everySettingSurvivesASaveAndLoad(const fs::path& root)
{
    Settings saved = firstLaunchSettings();
    Extremes extremes;
    describe(saved, extremes);

    const auto path = settingsPath(root);
    saveSettings(path, saved);
    const Settings loaded = loadSettings(path);

    expect(loaded == withDependencies(saved), "Every setting comes back as it was saved.");
}

void hdrKeepsColorPrecisionOn(const fs::path& root)
{
    const auto path = settingsPath(root);
    {
        std::ofstream file(path);
        file << "hdr=1\ncolor_precision=0\n";
    }
    const Settings loaded = loadSettings(path);
    expect(loaded.hdr.on && loaded.colorPrecision.on, "HDR output keeps 16-bit color precision on.");
    {
        std::ofstream file(path);
        file << "hdr=0\nhdr_hot=1\ncolor_precision=0\n";
    }
    const Settings hot = loadSettings(path);
    expect(hot.hdr.hot && hot.colorPrecision.on, "Switch without a restart keeps 16-bit color precision on.");

    const Settings off{.colorPrecision = {.on = false}};
    saveSettings(path, off);
    expect(!loadSettings(path).colorPrecision.on, "With HDR off, 16-bit color precision can be off.");

    saveSettings(path, Settings{.hdr = {.on = true}, .colorPrecision = {.on = false}});
    bool serializedOn{};
    {
        std::ifstream saved(path);
        for (std::string line; std::getline(saved, line);)
            if (line == "color_precision=1") serializedOn = true;
    }
    expect(serializedOn, "Saving with HDR on writes 16-bit color precision on.");
    expect(loadSettings(path).colorPrecision.on, "Loading with HDR on keeps 16-bit color precision on.");
    saveSettings(path, Settings{.hdr = {.hot = true}, .colorPrecision = {.on = false}});
    expect(loadSettings(path).colorPrecision.on, "Saving with Switch without a restart on keeps 16-bit color precision on.");
}

void unknownKeysAreIgnored(const fs::path& root)
{
    const auto path = settingsPath(root);
    const Settings settings = firstLaunchSettings();
    saveSettings(path, settings);
    {
        std::ofstream append(path, std::ios::app);
        append << "NotAKey=42\n";
    }

    const Settings loaded = loadSettings(path);

    expect(loaded == settings, "A key no feature describes changes nothing.");
}

void aMissingFileIsAFirstLaunch(const fs::path& root)
{
    expect(loadSettings(root / L"missing.ini") == firstLaunchSettings(), "Without a file, the first launch's settings.");
}

void sunAndLampLightChoice()
{
    Settings settings;
    expect(sunAndLampLightOf(settings) == SunAndLampLight::Off, "With nothing traced, the sun and lamps are Off.");
    applySunAndLampLight(settings, SunAndLampLight::ShadowsOnly);
    expect(sunAndLampLightOf(settings) == SunAndLampLight::ShadowsOnly && !settings.directLighting.on && settings.rayTracedShadows.on
            && settings.rayTracedLights.on,
        "Shadows only traces the sun's and the lamps' shadows.");
    applySunAndLampLight(settings, SunAndLampLight::TracedLight);
    expect(sunAndLampLightOf(settings) == SunAndLampLight::TracedLight && settings.directLighting.on && settings.rayTracedShadows.on
            && settings.rayTracedLights.on,
        "Traced light replaces both shadows, with their switches left on.");
    applySunAndLampLight(settings, SunAndLampLight::Off);
    expect(sunAndLampLightOf(settings) == SunAndLampLight::Off && !settings.directLighting.on && !settings.rayTracedShadows.on && !settings.rayTracedLights.on,
        "Off turns all three off.");

    applyLightingStep(settings, LightingStep::RayTraced);
    settings.directLighting.on = true;
    settings.rayTracedShadows.on = settings.rayTracedLights.on = false;
    expect(sunAndLampLightOf(settings) == SunAndLampLight::TracedLight && isLightingAsStep(settings),
        "An old file with traced light on and both shadows off is Traced light, not a mix.");
    settings.directLighting.on = false;
    settings.rayTracedShadows.on = true;
    expect(sunAndLampLightOf(settings) == SunAndLampLight::ShadowsOnly && isLightingAsStep(settings), "The sun's shadow alone is Shadows only.");
}

void oldPartialFileKeepsOldDefaults(const fs::path& root)
{
    const auto path = settingsPath(root);
    {
        std::ofstream file(path);
        file << "soft_shadows=1\n";
    }
    const Settings settings = loadSettings(path);
    expect(!settings.clouds.on && settings.clouds.quality == CloudQuality::High && !settings.relief.on,
        "An old file without the Clouds and POM keys keeps them as they were.");
    expect(settings.softShadows.on, "The keys it has are read.");
    expect(settings.colorPrecision.on, "An old file without the key keeps 16-bit color precision on.");

    {
        std::ofstream file(path);
        file << "clouds=1\n";
    }
    expect(loadSettings(path).clouds.quality == CloudQuality::High, "An old file with Clouds on but no quality keeps High.");
}

void firstLaunchDefaults()
{
    const Settings settings = firstLaunchSettings();
    expect(settings.clouds.on && settings.clouds.quality == CloudQuality::Medium, "Clouds start on at Medium quality.");
    expect(settings.relief.on, "POM starts on.");
    expect(!settings.physicalSky.on, "Physical sky starts off.");
    expect(settings.colorPrecision.on, "16-bit color precision starts on.");
}

void invalidSettingsAreNotSaved(const fs::path& root)
{
    class Outside final : public SettingVisitor
    {
    public:
        void slider(float& value, const SliderInfo& info) override
        {
            if (done) return;

            value = info.max + 1;
            done = true;
        }

    private:
        bool done{};
    };

    Settings settings;
    Outside outside;
    describe(settings, outside);

    bool refused{};
    try
    {
        saveSettings(settingsPath(root), settings);
    }
    catch (const std::exception&)
    {
        refused = true;
    }

    expect(refused, "Settings outside their range are not written.");
}
}

int main()
{
    const auto root = settingsRoot();
    try
    {
        fs::create_directories(root);
        sunAndLampLightChoice();
        everySettingSurvivesASaveAndLoad(root);
        hdrKeepsColorPrecisionOn(root);
        unknownKeysAreIgnored(root);
        aMissingFileIsAFirstLaunch(root);
        oldPartialFileKeepsOldDefaults(root);
        firstLaunchDefaults();
        invalidSettingsAreNotSaved(root);
        fs::remove_all(root);
        std::cout << "Settings tests passed.\n";

        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        fs::remove_all(root);

        return 1;
    }
}
