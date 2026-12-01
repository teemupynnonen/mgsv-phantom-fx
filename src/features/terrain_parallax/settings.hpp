#pragma once

#include "features/setting_visitor.hpp"

#include <cstdint>

namespace phantom_fx
{
// Relief on the ground (terrain_parallax.hpp): its stones, ripples and rocks stand out of the surface and hide what lies behind
// them as the eye moves, instead of being painted flat on it.
// What the ground shows, for development: its colour, or in its place the heights the march meets, how far it moved the texture,
// or a material repeat's size on the ground.
enum class TerrainView : std::uint8_t { Ground, Heights, Offset, Repeat };
// How the relief is drawn: marched into each pixel's texture coordinates (parallax occlusion mapping), or built as real geometry
// from the game's own ground draws, which the pixel shader then shades (the tessellation in shaders/tessellate.*.hlsl), or marched
// standing out of the surface rather than sunk into it.
enum class TerrainMethod : std::uint8_t { Parallax, Tessellation, ParallaxOut };

struct TerrainParallax
{
    bool on{false};
    float depth{1.0f};
    TerrainView view{TerrainView::Ground}; // A dev build's alone; a player's build draws the ground
    TerrainMethod method{TerrainMethod::Parallax}; // A dev build's alone while the geometry is tried

    bool operator==(const TerrainParallax&) const = default;
};

void describe(TerrainParallax& parallax, SettingVisitor& visit);
}
