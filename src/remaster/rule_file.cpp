#include "remaster/rule_file.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <exception>
#include <format>
#include <stdexcept>
#include <utility>

namespace phantom_fx::remaster
{
namespace
{
// Floats, so that a value reads back as the very number the game has.
using Json = nlohmann::basic_json<nlohmann::ordered_map, std::vector, std::string, bool, std::int64_t, std::uint64_t, float>;

constexpr std::size_t MostComponents = 4;

Value parsedValue(const Json& entry)
{
    auto value = entry.get<Value>();
    if (value.empty() || value.size() > MostComponents) throw std::runtime_error("a value has one to four components");

    return value;
}

Rule parsedRule(const Json& entry)
{
    const auto material = hashOf(entry.at("material").get<std::string>());
    if (!material) throw std::runtime_error("the material is no hash of twelve digits");

    Rule rule{.label = entry.value("label", ""), .material = *material};
    for (const auto& [name, change] : entry.at("parameters").items())
    {
        const auto parameter = parameterOf(name);
        if (!parameter) throw std::runtime_error(std::format("no parameter is called {}", name));

        rule.changes.push_back({.parameter = *parameter, .from = parsedValue(change.at("from")), .to = parsedValue(change.at("to"))});
        if (rule.changes.back().from.size() != rule.changes.back().to.size()) throw std::runtime_error(std::format("{} changes its number of components", name));
    }

    if (rule.changes.empty()) throw std::runtime_error("it changes nothing");

    return rule;
}

// A hex model hash, up to 16 digits.
std::uint64_t parsedModel(const Json& entry)
{
    const auto text = entry.get<std::string>();
    std::uint64_t model{};
    const auto [stop, error] = std::from_chars(text.data(), text.data() + text.size(), model, 16);
    if (text.empty() || error != std::errc{} || stop != text.data() + text.size() || !model) throw std::runtime_error("the model is not a hex hash");

    return model;
}

PrefabRule parsedPrefab(const Json& entry)
{
    const auto coordinates = [&](const char* name) {
        const auto point = entry.at(name).get<std::vector<float>>();
        if (point.size() != 3) throw std::runtime_error(std::format("the prefab's {} needs three coordinates", name));
        for (const float value : point)
            if (!std::isfinite(value)) throw std::runtime_error(std::format("the prefab's {} is not finite", name));

        return std::array<float, 3>{point[0], point[1], point[2]};
    };

    const float brightness = entry.value("brightness", 1.0f);
    if (!(brightness >= 0) || !std::isfinite(brightness)) throw std::runtime_error("the prefab's brightness is below zero or not finite");

    return {.label = entry.value("label", ""), .model = parsedModel(entry.at("model")), .offset = coordinates("offset"), .brightness = brightness};
}

LightKindRule parsedKind(const Json& entry)
{
    const auto color = entry.at("color").get<std::vector<float>>();
    if (color.size() != 3) throw std::runtime_error("the light kind's color needs three values");

    LightKindRule rule{.label = entry.value("label", ""), .color = {color[0], color[1], color[2]}, .forward = entry.value("forward", 0.0f),
        .down = entry.value("down", 0.0f), .brightness = entry.value("brightness", 1.0f), .isWide = entry.value("wide", false)};
    for (const float value : {color[0], color[1], color[2], rule.brightness})
        if (!(value >= 0) || !std::isfinite(value)) throw std::runtime_error("the light kind's color or brightness is below zero or not finite");
    if (!std::isfinite(rule.forward) || !std::isfinite(rule.down)) throw std::runtime_error("the light kind's move is not finite");

    return rule;
}

LampRule parsedLamp(const Json& entry)
{
    const auto at = entry.at("at").get<std::vector<float>>();
    if (at.size() != 3) throw std::runtime_error("a place has three components");

    const auto location = entry.at("location").get<std::int64_t>();
    if (location < 0 || location > 0xFFFF) throw std::runtime_error("the location is out of range");

    const auto brightness = entry.at("brightness").get<float>();
    if (!(brightness >= 0)) throw std::runtime_error("the brightness is below zero");

    return {.label = entry.value("label", ""), .location = static_cast<std::uint16_t>(location), .at = {at[0], at[1], at[2]}, .brightness = brightness};
}
}

ParsedRules parseRules(std::string_view text)
{
    const auto file = Json::parse(text, nullptr, false);
    if (file.is_discarded()) return {.error = "The file is not JSON."};
    if (!file.is_object() || !file.contains("materials") || !file["materials"].is_array()) return {.error = "The file has no list of materials."};

    std::vector<Rule> rules;
    const auto& materials = file["materials"];
    for (std::size_t i = 0; i < materials.size(); ++i)
    {
        try
        {
            rules.push_back(parsedRule(materials[i]));
        }
        catch (const std::exception& error)
        {
            return {.error = std::format("Rule {}: {}", i + 1, error.what())};
        }
    }

    sortRules(rules);

    std::vector<LampRule> lamps;
    if (file.contains("lamps"))
    {
        const auto& list = file["lamps"];
        if (!list.is_array()) return {.error = "The lamps are no list."};

        for (std::size_t i = 0; i < list.size(); ++i)
        {
            try
            {
                lamps.push_back(parsedLamp(list[i]));
            }
            catch (const std::exception& error)
            {
                return {.error = std::format("Lamp {}: {}", i + 1, error.what())};
            }
        }
    }

    std::vector<PrefabRule> prefabs;
    if (file.contains("prefabs"))
    {
        const auto& list = file["prefabs"];
        if (!list.is_array()) return {.error = "The prefabs are no list."};

        for (std::size_t i = 0; i < list.size(); ++i)
        {
            try
            {
                prefabs.push_back(parsedPrefab(list[i]));
            }
            catch (const std::exception& error)
            {
                return {.error = std::format("Prefab {}: {}", i + 1, error.what())};
            }
        }
    }

    std::vector<LightKindRule> kinds;
    if (file.contains("lightKinds"))
    {
        const auto& list = file["lightKinds"];
        if (!list.is_array()) return {.error = "The light kinds are no list."};

        for (std::size_t i = 0; i < list.size(); ++i)
        {
            try
            {
                kinds.push_back(parsedKind(list[i]));
            }
            catch (const std::exception& error)
            {
                return {.error = std::format("Light kind {}: {}", i + 1, error.what())};
            }
        }
    }

    return {.rules = std::move(rules), .lamps = std::move(lamps), .prefabs = std::move(prefabs), .kinds = std::move(kinds)};
}

#if PHANTOM_FX_DEV_TOOLS
std::string writeRules(std::vector<Rule> rules, const std::vector<LampRule>& lamps, const std::vector<PrefabRule>& prefabs, const std::vector<LightKindRule>& kinds)
{
    sortRules(rules);
    std::vector<PrefabRule> ordered = prefabs;
    std::ranges::sort(ordered, [](const PrefabRule& a, const PrefabRule& b) { return a.model < b.model; });

    const auto dump = [](const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); };

    // By hand, for one line a parameter: a dump has a line for each component.
    std::string text = "{\n  \"materials\": [";
    for (std::size_t i = 0; i < rules.size(); ++i)
    {
        const auto& rule = rules[i];
        text += std::format("{}\n    {{\n      \"label\": {},\n      \"material\": \"{}\",\n      \"parameters\": {{", i ? "," : "", dump(rule.label), hashText(rule.material));
        for (std::size_t c = 0; c < rule.changes.size(); ++c)
        {
            const auto& change = rule.changes[c];
            text += std::format("{}\n        \"{}\": {{ \"from\": {}, \"to\": {} }}", c ? "," : "", parameterText(change.parameter), dump(change.from), dump(change.to));
        }

        text += "\n      }\n    }";
    }

    text += rules.empty() ? "]" : "\n  ]";
    if (!lamps.empty())
    {
        text += ",\n  \"lamps\": [";
        for (std::size_t i = 0; i < lamps.size(); ++i)
        {
            const auto& lamp = lamps[i];
            text += std::format("{}\n    {{ \"label\": {}, \"location\": {}, \"at\": {}, \"brightness\": {} }}", i ? "," : "", dump(lamp.label), lamp.location,
                dump(lamp.at), dump(lamp.brightness));
        }

        text += "\n  ]";
    }
    if (!ordered.empty())
    {
        text += ",\n  \"prefabs\": [";
        for (std::size_t i = 0; i < ordered.size(); ++i)
        {
            const auto& prefab = ordered[i];
            text += std::format("{}\n    {{ \"label\": {}, \"model\": \"{:x}\", \"offset\": {}", i ? "," : "", dump(prefab.label), prefab.model, dump(prefab.offset));
            if (prefab.brightness != 1) text += std::format(", \"brightness\": {}", dump(prefab.brightness));
            text += " }";
        }

        text += "\n  ]";
    }

    if (!kinds.empty())
    {
        text += ",\n  \"lightKinds\": [";
        for (std::size_t i = 0; i < kinds.size(); ++i)
        {
            const auto& kind = kinds[i];
            text += std::format("{}\n    {{ \"label\": {}, \"color\": {}, \"forward\": {}, \"down\": {}, \"brightness\": {}, \"wide\": {} }}", i ? "," : "",
                dump(kind.label), dump(kind.color), dump(kind.forward), dump(kind.down), dump(kind.brightness), kind.isWide);
        }

        text += "\n  ]";
    }

    return text + "\n}\n";
}
#endif
}
