#pragma once

#include "render_scale.hpp"

#include <algorithm>
#include <string>

// The game works on bloom and its lens flares in a fixed 246x138 corner of targets a quarter of the
// render size. Below a render size of 984x552 the corner is cut off and its last pixels smear over
// the right and bottom of the screen (docs/DEVELOPMENT.md, "Bloom at low render sizes").
namespace phantom_fx::bloom_area
{
inline constexpr render_scale::Size GameArea{246, 138};

// The part of the bloom targets to work in: the game's own, or the whole target when that is smaller.
constexpr render_scale::Size areaFor(render_scale::Size render) noexcept
{
    if (render.width < 4 || render.height < 4) return GameArea;

    return {std::min(GameArea.width, render.width / 4), std::min(GameArea.height, render.height / 4)};
}

// Hooks the pass on the supported build, with MinHook initialised; returns what was done, for the log.
std::string hook() noexcept;
}
