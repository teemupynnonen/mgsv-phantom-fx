#pragma once

#include "features/setting_visitor.hpp"

#include <cstdint>

namespace phantom_fx
{
// Relief on buildings (model_parallax.hpp): bricks and stones stand out of a wall and hide what lies behind them as the eye moves,
// instead of being painted flat on it.
// What the walls show, for development: their colour, or in its place the heights the march meets, or how far it moved the texture.
enum class ModelView : std::uint8_t { Surface, Heights, Offset };

struct ModelParallax
{
    bool on{false};
    bool decals{false}; // The paths and patches laid over the ground, as well as the walls
    float depth{1.0f};
    ModelView view{ModelView::Surface}; // A dev build's alone; a player's build draws the surface

    bool operator==(const ModelParallax&) const = default;
};

void describe(ModelParallax& parallax, SettingVisitor& visit);
}
