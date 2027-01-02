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

struct TerrainParallax
{
    float depth{1.0f}; // Relief's, set when the module takes its settings; not described here
    float distance{1.0f}; // Relief's, set when the module takes its settings; not described here
    TerrainView view{TerrainView::Ground}; // The Diagnostics page's (Diagnostics::groundReliefView), not saved
    bool isTessellated{}; // The Diagnostics page's (Diagnostics::groundTessellation), not saved

    bool operator==(const TerrainParallax&) const = default;
};

}
