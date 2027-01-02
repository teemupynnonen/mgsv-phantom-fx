#pragma once

#include "features/terrain_parallax/trail_stamp.hpp"

#include <optional>

namespace phantom_fx::terrain_parallax
{
// Snake's joints in the world this frame, from the model the game draws him with. Null when the game's build is not the one the
// offsets were read from, or he is not shown. One caller at a time: it remembers the model it found.
std::optional<BodyPose> readPlayerBody() noexcept;
// The horse's hooves in the world this frame, near Snake; null without one. One caller at a time, as above.
std::optional<HorsePose> readHorse() noexcept;
}
