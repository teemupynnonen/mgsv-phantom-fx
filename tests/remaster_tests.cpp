#include "remaster/lamps.hpp"
#include "remaster/rule_file.hpp"
#include "remaster/rules.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
using namespace phantom_fx::remaster;

void expect(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

constexpr std::uint64_t SelfColor = 0x557B9224571E, SelfColorIntensity = 0xE40A3A2518CF;

// The rule file reads as written by hand: a parameter by its name, a material by its hash.
void readsARule()
{
    const auto parsed = parseRules(R"({
        "materials": [{
            "label": "Corridor ceiling lamp",
            "material": "e45333b9516f",
            "parameters": { "SelfColorIntensity": { "from": [221182], "to": [40000] } }
        }]
    })");

    expect(parsed.error.empty(), "A good file reads without an error.");
    expect(parsed.rules.size() == 1, "The file holds one rule.");

    const auto& rule = parsed.rules[0];
    expect(rule.label == "Corridor ceiling lamp", "The rule keeps its label.");
    expect(rule.material == 0xE45333B9516F, "The material is its hash.");
    expect(rule.changes.size() == 1 && rule.changes[0].parameter == SelfColorIntensity, "A parameter's name is its StrCode64.");
    expect(rule.changes[0].from == Value{221182} && rule.changes[0].to == Value{40000}, "The change keeps its values.");
}

// Most parameters' names are unknown: those go by their hash.
void readsAParameterByItsHash()
{
    const auto parsed = parseRules(R"({
        "materials": [{ "material": "ca117249330f", "parameters": { "8a68b3c232ee": { "from": [1, 2], "to": [3, 4] } } }]
    })");

    expect(parsed.error.empty(), "A hash is as good as a name.");
    expect(parsed.rules[0].changes[0].parameter == 0x8A68B3C232EE, "The hash is the parameter.");
    expect(parsed.rules[0].label.empty(), "A label may be left out.");
}

// A hand edit gone wrong gives a reason and no rules, whatever is wrong with the file.
void refusesABrokenFile()
{
    constexpr const char* Broken[]{
        "not json",
        "[]",
        R"({ "rules": [] })",
        R"({ "materials": {} })",
        R"({ "materials": [{ "parameters": {} }] })",
        R"({ "materials": [{ "material": "zz", "parameters": { "SelfColor": { "from": [1], "to": [2] } } }] })",
        R"({ "materials": [{ "material": "e45333b9516f" }] })",
        R"({ "materials": [{ "material": "e45333b9516f", "parameters": {} }] })",
        R"({ "materials": [{ "material": "e45333b9516f", "parameters": { "NoSuchName": { "from": [1], "to": [2] } } }] })",
        R"({ "materials": [{ "material": "e45333b9516f", "parameters": { "SelfColor": { "from": [1] } } }] })",
        R"({ "materials": [{ "material": "e45333b9516f", "parameters": { "SelfColor": { "from": [1, 2], "to": [2] } } }] })",
        R"({ "materials": [{ "material": "e45333b9516f", "parameters": { "SelfColor": { "from": [], "to": [] } } }] })",
        R"({ "materials": [{ "material": "e45333b9516f", "parameters": { "SelfColor": { "from": [1, 2, 3, 4, 5], "to": [1, 2, 3, 4, 5] } } }] })",
        R"({ "materials": [{ "material": "e45333b9516f", "parameters": { "SelfColor": { "from": ["a"], "to": [2] } } }] })",
        R"({ "materials": [{ "material": "e45333b9516f", "parameters": { "SelfColor": { "from": [1], "to": [1e39] } } }] })",
        R"({ "materials": [{ "material": "e45333b9516f", "parameters": { "SelfColor": { "from": [1], "to": [-1e40] } } }] })",
    };

    for (const auto* text : Broken)
    {
        const auto parsed = parseRules(text);
        expect(parsed.rules.empty() && !parsed.error.empty(), text);
    }
}

// The file a save writes, as a reviewer sees it in a diff.
void writesTheFile()
{
    const auto text = writeRules({{.label = "Corridor \"ceiling\" lamp", .material = 0xE45333B9516F,
        .changes = {{.parameter = SelfColorIntensity, .from = {221182}, .to = {40000}}, {.parameter = 0x8A68B3C232EE, .from = {1, 2}, .to = {0.5f, 2}}}}});

    expect(text == R"({
  "materials": [
    {
      "label": "Corridor \"ceiling\" lamp",
      "material": "e45333b9516f",
      "parameters": {
        "8a68b3c232ee": { "from": [1.0,2.0], "to": [0.5,2.0] },
        "SelfColorIntensity": { "from": [221182.0], "to": [40000.0] }
      }
    }
  ]
}
)", "The file lays out one rule a block and one parameter a line.");
}

// No edit order shows in the file, so a save changes only the lines that changed.
void writesTheSameFileInAnyOrder()
{
    const Rule first{.material = 1, .changes = {{.parameter = SelfColor, .from = {1}, .to = {2}}}};
    const Rule second{.material = 1, .changes = {{.parameter = SelfColor, .from = {3}, .to = {4}}}};
    const Rule third{.material = 2, .changes = {{.parameter = SelfColor, .from = {1}, .to = {2}}}};

    expect(writeRules({first, second, third}) == writeRules({third, second, first}), "The order of the rules does not show.");

    const Rule color{.material = 1, .changes = {{.parameter = SelfColor, .from = {1}, .to = {2}}}};
    const Rule intensity{.material = 1, .changes = {{.parameter = SelfColorIntensity, .from = {1}, .to = {2}}}};
    expect(writeRules({color, intensity}) == writeRules({intensity, color}), "Nor when two rules change different parameters from one value.");
}

// What a save wrote reads back to the bit: a rule's `from` must equal what the game holds.
void readsBackWhatItWrote()
{
    const Value odd{0.1f, 0.16238699853420258f, 1e-7f, 341182};
    const auto parsed = parseRules(writeRules({{.label = "Lamp", .material = 0xCA117249330F, .changes = {{.parameter = SelfColor, .from = odd, .to = odd}}}}));

    expect(parsed.error.empty() && parsed.rules.size() == 1, "A saved file reads.");
    expect(parsed.rules[0].changes[0].from == odd, "A saved value reads back exactly.");
    expect(parseRules(writeRules({})).error.empty(), "A file without rules reads.");
}

// A lamp's rule reads back to the bit, so a lamp found at a place stays found; files from before lamps still read.
void readsBackItsLamps()
{
    const LampRule corridor{.label = "Corridor spot", .location = 55, .at = {-1.4912f, 3.1734f, 20.9307f}, .brightness = 0.3f};
    const auto parsed = parseRules(writeRules({}, {corridor}));

    expect(parsed.error.empty() && parsed.lamps == std::vector{corridor}, "A lamp reads back as it was.");
    expect(parseRules(R"({ "materials": [] })").lamps.empty() && parseRules(R"({ "materials": [] })").error.empty(), "A file without lamps reads.");
    expect(!parseRules(R"({ "materials": [], "lamps": [{ "location": 55, "at": [1, 2], "brightness": 1 }] })").error.empty(), "A lamp needs three coordinates.");
    expect(!parseRules(R"({ "materials": [], "lamps": [{ "location": 55, "at": [1, 2, 3], "brightness": -1 }] })").error.empty(),
        "A lamp's brightness is never below zero.");
}

// A lamp is its map and its place: a draw's position differs from the file's by rounding, another map's lamp at the same
// coordinates is another lamp, and so is the next lamp along a corridor.
void findsALampByItsPlace()
{
    const std::vector<LampRule> rules{{.location = 55, .at = {-1.49f, 3.17f, 20.93f}, .brightness = 0}};

    expect(lampRuleAt(rules, 55, {-1.4912f, 3.1734f, 20.9307f}) == &rules[0], "The same lamp, drawn, is the rule's.");
    expect(lampRuleAt(rules, 50, {-1.49f, 3.17f, 20.93f}) == nullptr, "On another map it is another lamp.");
    expect(lampRuleAt(rules, 55, {-1.49f, 3.17f, 19.40f}) == nullptr, "The next lamp is not the rule's.");
}

// A prefab rule moves a light in its model's local space; the rule file keeps it, and every placement moves with it.
void movesAPrefabLight()
{
    const PrefabRule rule{.label = "Wall lamp", .model = 0x84A1909ED59BCD81ull, .offset = {0, -0.25f, 0}};
    const auto parsed = parseRules(writeRules({}, {}, {rule}));
    expect(parsed.error.empty() && parsed.prefabs == std::vector{rule}, "A prefab rule reads back as it was.");
    expect(parseRules(R"({ "materials": [] })").prefabs.empty(), "A file without prefabs reads.");

    // A placement turned a quarter turn about y and scaled twice: the lamp's local place is rotated and scaled in the world.
    const std::array<float, 12> transform{0, 0, 2, 10, 0, 2, 0, 20, -2, 0, 0, 30};
    const std::array<float, 3> world{10, 20, 30};
    const std::array<float, 3> at{0.25f, 0.5f, -0.1f};
    const std::array<float, 3> lampWorld{10 + 2 * (-0.1f), 20 + 2 * 0.5f, 30 + (-2) * 0.25f};
    const auto roundTrip = toLocal(transform, lampWorld);
    expect(roundTrip && std::abs((*roundTrip)[0] - at[0]) < 1e-4f && std::abs((*roundTrip)[1] - at[1]) < 1e-4f && std::abs((*roundTrip)[2] - at[2]) < 1e-4f,
        "A world place maps back to its local place.");

    const std::vector<PrefabRule> rules{rule};
    const std::vector<PrefabPlacement> placements{{.model = rule.model, .transform = transform, .boxLow = {-1, -1, -1}, .boxHigh = {1, 1, 1}, .hasBox = true}};
    const auto offset = prefabEffectAt(rules, placements, lampWorld);
    expect(offset && std::abs(offset->offset[0]) < 1e-4f && std::abs(offset->offset[1] + 0.5f) < 1e-4f && std::abs(offset->offset[2]) < 1e-4f
            && offset->brightness == 1,
        "The prefab's local move is rotated and scaled with its placement.");
    expect(prefabEffectAt(rules, placements, {10.6f, 20.4f, 29.0f}) == offset, "Every light the prefab holds moves with its placement.");
    expect(!prefabEffectAt(rules, placements, {lampWorld[0] + 100, lampWorld[1], lampWorld[2]}), "A lamp outside the prefab is not the rule's.");
    const std::vector<PrefabRule> other{{PrefabRule{.model = 1, .offset = {1, 0, 0}}}};
    expect(!prefabEffectAt(other, placements, lampWorld), "Another model is not the rule's.");

    const PrefabRule dimmed{.label = "Wall lamp dimmed", .model = rule.model, .offset = {}, .brightness = 0.5f};
    const auto dimParsed = parseRules(writeRules({}, {}, {dimmed}));
    expect(dimParsed.error.empty() && dimParsed.prefabs == std::vector{dimmed}, "A prefab brightness reads back as it was.");
    const auto dimEffect = prefabEffectAt(std::vector<PrefabRule>{dimmed}, placements, lampWorld);
    expect(dimEffect && dimEffect->brightness == 0.5f && dimEffect->offset == std::array<float, 3>{}, "A prefab brightness multiplies every light it holds.");

    // A tiny prefab placed inside a larger model's box is the lamp's own prefab, and its rule wins.
    const std::vector<PrefabPlacement> nested{
        {.model = 2, .transform = transform, .boxLow = {-10, -10, -10}, .boxHigh = {10, 10, 10}, .hasBox = true},
        {.model = 3, .transform = transform, .boxLow = {-1, -1, -1}, .boxHigh = {1, 1, 1}, .hasBox = true}};
    const std::vector<PrefabRule> nestedRules{
        {.model = 2, .offset = {1, 0, 0}}, {.model = 3, .offset = {}, .brightness = 1}};
    const auto nestedEffect = prefabEffectAt(nestedRules, nested, lampWorld);
    expect(nestedEffect && nestedEffect->offset == std::array<float, 3>{} && nestedEffect->brightness == 1,
        "The smaller prefab's rule wins over the larger model's rule that contains it.");
}

// A light kind's rule finds its lamps by colour and moves each the way it points.
void movesALightKind()
{
    const LightKindRule rule{.label = "Wall lamp", .color = {60.14f, 110.08f, 64.93f}, .forward = 0.5f, .down = 0.25f, .brightness = 0.5f, .isWide = true};
    const std::vector<LightKindRule> rules{rule};
    const auto parsed = parseRules(writeRules({}, {}, {}, rules));
    expect(parsed.error.empty() && parsed.kinds == rules, "A light kind reads back as it was.");
    expect(lightKindRuleOf(rules, {60.17f, 110.09f, 64.96f}) == &rules[0], "A copy of the lamp a little off in colour is of the kind.");
    expect(!lightKindRuleOf(rules, {301.31f, 198.36f, 99.7f}), "A lamp of another colour is not.");

    const auto east = moveAlongAim(rule, {0.8f, -0.6f, 0}), south = moveAlongAim(rule, {0, -0.6f, -0.8f});
    expect(std::abs(east[0] - 0.5f) < 1e-5f && east[1] == -0.25f && east[2] == 0, "A lamp moves the way it points.");
    expect(south[0] == 0 && south[1] == -0.25f && std::abs(south[2] + 0.5f) < 1e-5f, "One on another wall moves its own way.");
    expect(moveAlongAim(rule, {0, -1, 0}) == std::array<float, 3>{0, -0.25f, 0}, "One pointing straight down has no way forward.");
}

// A self-lit material as the game holds one (measured in the game, 2026-11-01): the technique's parameters by the
// low half of their names; a byte for each register component, parameter << 2 | the value's component;
// SelfColor in register 0, SelfColorIntensity in x of register 1, a third parameter in the rest.
struct LampMaterial
{
    std::array<std::uint32_t, 3> parameters{static_cast<std::uint32_t>(SelfColor), static_cast<std::uint32_t>(SelfColorIntensity), 0x1234};
    std::array<std::uint8_t, 8> packing{0, 1, 2, 3, 1 << 2, 2 << 2, 2 << 2 | 1, 2 << 2 | 2};
    std::array<float, 8> registers{1, 1, 1, 1, 221182, 7, 8, 9};

    PackedMaterial packed() { return {parameters, packing, registers}; }
};

const Rule DimLamp{.material = 0xCA117249330F, .changes = {{.parameter = SelfColorIntensity, .from = {221182}, .to = {40000}}}};

void readsAParameter()
{
    LampMaterial lamp;
    expect(valueOf(lamp.packed(), SelfColor) == Value{1, 1, 1, 1}, "A parameter fills a register.");
    expect(valueOf(lamp.packed(), SelfColorIntensity) == Value{221182}, "A parameter takes part of a register.");
    expect(valueOf(lamp.packed(), 0x8A68B3C232EE).empty(), "A technique without the parameter has no value.");

    lamp.packing = {1, 0, 3, 2, 1 << 2, 2 << 2, 2 << 2 | 1, 2 << 2 | 2};
    lamp.registers = {20, 10, 40, 30, 221182, 7, 8, 9};
    expect(valueOf(lamp.packed(), SelfColor) == Value{10, 20, 30, 40}, "The packing says which component goes where.");
}

void aRuleReplacesItsValue()
{
    LampMaterial lamp;
    expect(applyRule(lamp.packed(), DimLamp, Direction::Forward), "The rule meets its value.");
    expect(lamp.registers == std::array<float, 8>{1, 1, 1, 1, 40000, 7, 8, 9}, "Only the parameter's register component changes.");
}

// ca117249330f names lamps of 221182, 100000 and 600 in the game: the rule is for one of them.
void aRuleLeavesOtherValuesAlone()
{
    LampMaterial other;
    other.registers[4] = 100000;
    expect(!applyRule(other.packed(), DimLamp, Direction::Forward), "Another value of the name is not the rule's.");
    expect(other.registers[4] == 100000, "Another value stays, as the game animating one would.");
}

// The game clones and merges materials again at run time, so a rule meets its own result.
void aRuleAppliesOnce()
{
    LampMaterial lamp;
    applyRule(lamp.packed(), DimLamp, Direction::Forward);
    expect(!applyRule(lamp.packed(), DimLamp, Direction::Forward), "A tuned material is no longer the rule's.");
    expect(lamp.registers[4] == 40000, "Applying again changes nothing.");
}

void aRuleNeedsAllItsValues()
{
    const Rule tinted{.material = 1,
        .changes = {{.parameter = SelfColor, .from = {1, 1, 1, 1}, .to = {1, 0, 0, 1}}, {.parameter = SelfColorIntensity, .from = {600}, .to = {300}}}};

    LampMaterial lamp;
    expect(!applyRule(lamp.packed(), tinted, Direction::Forward), "The intensity differs, so this is another lamp.");
    expect(lamp.registers[1] == 1, "Nothing of the rule applies to another lamp.");
}

void aRuleLeavesATechniqueWithoutItsParameter()
{
    const Rule other{.material = 1, .changes = {{.parameter = 0x8A68B3C232EE, .from = {0}, .to = {1}}}};

    LampMaterial lamp;
    expect(!applyRule(lamp.packed(), other, Direction::Forward), "A technique without the parameter does not match.");
}

void aRuleGoesBack()
{
    LampMaterial lamp;
    applyRule(lamp.packed(), DimLamp, Direction::Forward);
    expect(applyRule(lamp.packed(), DimLamp, Direction::Back), "A tuned material goes back.");
    expect(lamp.registers == LampMaterial{}.registers, "It goes back to what the game gave it.");
    expect(!applyRule(lamp.packed(), DimLamp, Direction::Back), "An untuned material has nothing to go back from.");
}

void retuningStartsAChange()
{
    Rule rule{.material = 1};
    retune(rule, SelfColorIntensity, {221182}, {40000});

    expect(rule.changes.size() == 1 && rule.changes[0].parameter == SelfColorIntensity, "The first move of a slider starts a change.");
    expect(rule.changes[0].from == Value{221182} && rule.changes[0].to == Value{40000}, "It goes from what the material held.");
}

void retuningKeepsWhereItStarted()
{
    Rule rule{.material = 1};
    retune(rule, SelfColorIntensity, {221182}, {40000});
    retune(rule, SelfColorIntensity, {40000}, {20000});

    expect(rule.changes[0].from == Value{221182} && rule.changes[0].to == Value{20000}, "A later move changes only where it goes.");
}

void retuningBackDropsTheChange()
{
    Rule rule{.material = 1};
    retune(rule, SelfColorIntensity, {221182}, {40000});
    retune(rule, SelfColorIntensity, {40000}, {221182});

    expect(rule.changes.empty(), "A value back where it started changes nothing.");
}

// A file's rule may give fewer components than the material holds, and a tuned one must still read back:
// the file refuses a `to` of another size than its `from`, and with it every rule.
void retuningKeepsAHandWrittenChangesSize()
{
    Rule rule{.label = "Lamp", .material = 1, .changes = {{.parameter = SelfColor, .from = {1}, .to = {0.5f}}}};
    retune(rule, SelfColor, {0.5f, 1, 1, 1}, {0.25f, 1, 1, 1});

    expect(rule.changes[0].to == Value{0.25f}, "A hand-written change keeps its components.");
    expect(parseRules(writeRules({rule})).error.empty(), "The tuned rule still reads.");

    Rule longer{.material = 1, .changes = {{.parameter = SelfColorIntensity, .from = {600, 7}, .to = {300, 7}}}};
    retune(longer, SelfColorIntensity, {300}, {150});

    expect(longer.changes[0].to == Value{150, 7}, "What the material does not hold stays as it was.");

    Rule moved{.material = 1, .changes = {{.parameter = SelfColorIntensity, .from = {600, 7}, .to = {300, 9}}}};
    retune(moved, SelfColorIntensity, {300}, {150});

    expect(moved.changes[0].to == Value{150, 9}, "A component the file changed and the material does not hold keeps the file's value.");
}

// The panel's Rules tab: how each rule stands against the file after each kind of edit.
std::vector<RuleState> statesOf(const std::vector<Rule>& now, const std::vector<Rule>& saved)
{
    std::vector<RuleState> states;
    for (const auto& pair : paired(now, saved, isSameMaterialRule)) states.push_back(stateOf(pair));

    return states;
}

void pairsRulesWithTheFile()
{
    using enum RuleState;
    const Rule lamp{.material = 1, .changes = {{.parameter = SelfColorIntensity, .from = {600}, .to = {300}}}};
    const Rule sign{.material = 2, .changes = {{.parameter = SelfColorIntensity, .from = {80}, .to = {40}}}};
    const Rule twin{.material = 1, .changes = {{.parameter = SelfColorIntensity, .from = {2500}, .to = {1250}}}};
    Rule tuned = lamp;
    tuned.changes[0].to = {150};
    Rule renamed = lamp;
    renamed.label = "Hangar floods";

    expect(statesOf({lamp}, {lamp}) == std::vector{Saved}, "Nothing changed, nothing unsaved.");
    expect(statesOf({tuned}, {lamp}) == std::vector{Changed}, "A rule retuned is the file's rule changed.");
    expect(statesOf({renamed}, {lamp}) == std::vector{Changed}, "A rule named is changed.");
    expect(statesOf({lamp, sign}, {lamp}) == std::vector{Saved, New}, "A rule not in the file is new.");
    expect(statesOf({lamp}, {lamp, sign}) == std::vector{Saved, Removed}, "A rule gone from the file's is removed.");
    expect(statesOf({tuned}, {lamp, sign}) == std::vector{Changed, Removed}, "A retuned rule and a removed one are two.");
    expect(statesOf({lamp}, {lamp, lamp}) == std::vector{Saved, Removed}, "One of two equal rules taken out is removed.");
    expect(statesOf({twin}, {lamp}) == std::vector{New, Removed}, "A material of the same name that starts elsewhere is another rule.");
    expect(statesOf({lamp, tuned}, {lamp, lamp}) == std::vector{Saved, Changed}, "A changed rule pairs with the file's rule its twin left.");
}

void findsTheRulesOfAMaterial()
{
    std::vector<Rule> rules{{.material = 2}, {.material = 1}, {.material = 2}};
    sortRules(rules);

    expect(rulesOf(rules, 2).size() == 2, "Both of a material's rules are found.");
    expect(rulesOf(rules, 3).empty(), "A material without rules has none.");
}

// The ray-traced scene reads a model file, not the game's materials, and must see what the game draws.
void tunesASelfLitMaterialAsAFileHasIt()
{
    const std::vector rules{DimLamp};

    std::array<float, 4> color{1, 1, 1, 1}, intensity{221182, 0, 0, 0};
    tuneSelfLight(rules, DimLamp.material, color, intensity);
    expect(intensity == std::array<float, 4>{40000, 0, 0, 0}, "The file's value becomes the rule's.");

    intensity = {100000, 0, 0, 0};
    tuneSelfLight(rules, DimLamp.material, color, intensity);
    expect(intensity[0] == 100000, "Another value of the name stays.");

    intensity = {221182, 0, 0, 0};
    tuneSelfLight(rules, 0x123, color, intensity);
    expect(intensity[0] == 221182, "Another material stays.");
}

void aSelfLitRuleNeedsBothValues()
{
    const std::vector<Rule> rules{{.material = 1,
        .changes = {{.parameter = SelfColor, .from = {1, 1, 1, 1}, .to = {1, 0, 0, 1}}, {.parameter = SelfColorIntensity, .from = {600}, .to = {300}}}}};

    std::array<float, 4> color{1, 1, 1, 1}, intensity{221182, 0, 0, 0};
    tuneSelfLight(rules, 1, color, intensity);
    expect(color[1] == 1, "The same name at another intensity is another lamp.");

    intensity[0] = 600;
    tuneSelfLight(rules, 1, color, intensity);
    expect(color == std::array<float, 4>{1, 0, 0, 1} && intensity[0] == 300, "Both values change together.");
}
}

int main()
{
    try
    {
        readsARule();
        readsAParameterByItsHash();
        refusesABrokenFile();
        writesTheFile();
        writesTheSameFileInAnyOrder();
        readsBackWhatItWrote();
        readsAParameter();
        aRuleReplacesItsValue();
        aRuleLeavesOtherValuesAlone();
        aRuleAppliesOnce();
        aRuleNeedsAllItsValues();
        aRuleLeavesATechniqueWithoutItsParameter();
        aRuleGoesBack();
        retuningStartsAChange();
        retuningKeepsWhereItStarted();
        retuningBackDropsTheChange();
        retuningKeepsAHandWrittenChangesSize();
        pairsRulesWithTheFile();
        findsTheRulesOfAMaterial();
        tunesASelfLitMaterialAsAFileHasIt();
        aSelfLitRuleNeedsBothValues();
        readsBackItsLamps();
        findsALampByItsPlace();
        movesAPrefabLight();
        movesALightKind();
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }

    return 0;
}
