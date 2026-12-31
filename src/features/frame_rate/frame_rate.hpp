#pragma once

#include "phantom_fx_settings.hpp"

#include <string>

// The game's main loop waits for the next 60 fps tick unless framerate_control in
// TPP_GRAPHICS_CONFIG says "Variable". A patch in the engine's frame wait setter (docs/DEVELOPMENT.md,
// "Frame rate") lets the add-on choose the Variable wait without touching that file.
namespace phantom_fx::frame_rate
{
// Checks the setter's code on the supported build; returns what was found, for the log. Until it passes,
// the game's own setting stays in charge.
std::string prepare() noexcept;
// While its setting is on, the main loop runs as with "Variable"; off gives the wait back to the game's
// setting.
void configure(const Configuration& configuration) noexcept;
}
