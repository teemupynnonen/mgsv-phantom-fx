#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

// The game's point and spot lights the rules tune (README.md, "Lamps"). The game has no name for a lamp, so a lamp is where
// it stands on a map, as its light draw puts it, and a rule scales its light. A prefab rule moves a light inside the
// prefab model it belongs to, by a local offset, so every placement of that model moves with it.
namespace phantom_fx::remaster
{
struct LampRule
{
    std::string label;
    std::uint16_t location{}; // vars.locationCode
    std::array<float, 3> at{};
    float brightness{1};

    bool operator==(const LampRule&) const = default;
};

// A move of every light a prefab model holds, in the model's own space: the light moves by local `offset`, turned and
// scaled with each placement of the model.
struct PrefabRule
{
    std::string label;
    std::uint64_t model{}; // The model file's path hash
    std::array<float, 3> offset{};
    float brightness{1}; // Multiplies the light of every lamp the prefab holds

    bool operator==(const PrefabRule&) const = default;
};

// A change to every spot light of one kind, which the game tells apart by nothing but its colour: the same lamp repeated,
// with a model of its own or built into a wall. The move is along the light's own aim, so it suits a lamp facing any way.
struct LightKindRule
{
    std::string label;
    std::array<float, 3> color{}; // As its light draw has it
    float forward{}, down{};      // Metres: the way it points, level, and straight down
    float brightness{1};
    bool isWide{}; // Shines all round instead of in its cone, so on the wall behind it too

    bool operator==(const LightKindRule&) const = default;
};

// One placement of a game model: its hash, object-to-world matrix (three rows of four, translation in column 3) and
// local box (min, max) when the game gave one.
struct PrefabPlacement
{
    std::uint64_t model{};
    std::array<float, 12> transform{};
    std::array<float, 3> boxLow{}, boxHigh{};
    bool hasBox{};
};

// Whether a lamp at `at` is the one at `place`.
bool isLampAt(const std::array<float, 3>& place, const std::array<float, 3>& at);

// The rule for the lamp at `at` on `location`, null for none. Lamps stand where the game's files put them, so a lamp within
// a few centimetres of a rule's place is its lamp.
const LampRule* lampRuleAt(std::span<const LampRule> rules, std::uint16_t location, const std::array<float, 3>& at);

// The rule for a spot of this colour, null for none, and where it moves one that points along `aim` (world).
const LightKindRule* lightKindRuleOf(std::span<const LightKindRule> rules, const std::array<float, 3>& color);
std::array<float, 3> moveAlongAim(const LightKindRule& rule, const std::array<float, 3>& aim);

// A world point or direction in a placement's local space, and a local offset in the world. Null for a singular matrix.
std::optional<std::array<float, 3>> toLocal(const std::array<float, 12>& transform, const std::array<float, 3>& world);
std::array<float, 3> toWorldOffset(const std::array<float, 12>& transform, const std::array<float, 3>& offset);

// What a prefab rule does to a lamp in one of its placements.
struct PrefabEffect
{
    std::array<float, 3> offset{};
    float brightness{1};

    bool operator==(const PrefabEffect&) const = default;
};

// The prefab effect whose model is placed at `at` (its box within a metre), null when none is.
std::optional<PrefabEffect> prefabEffectAt(std::span<const PrefabRule> rules, std::span<const PrefabPlacement> placements,
    const std::array<float, 3>& at);

// Whether `at` lies within a placement's local box (with a little margin), and how far outside when not, in metres.
float distanceToBox(const PrefabPlacement& placement, const std::array<float, 3>& at);
// The world volume of the placement's box, zero when it has none.
float placedBoxVolume(const PrefabPlacement& placement);
}
