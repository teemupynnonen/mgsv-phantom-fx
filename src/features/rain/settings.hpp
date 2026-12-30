#pragma once

#include "features/setting_visitor.hpp"

namespace phantom_fx
{
// Falling rain drawn as depth-occluded streaks and droplets (rain.hpp): a screen-space overlay after
// the game's grading and before the HUD, shown while the weather is rainy; and puddles on the ground (puddles.hpp).
struct Rain
{
    bool on{true};
    bool streaks{}; // Off: the game's own rain falls alone
    float density{1.0f};
    float length{1.0f};
    float speed{1.0f};
    float brightness{1.0f};
    bool puddles{true};
    float puddleAmount{1.0f};

    bool operator==(const Rain&) const = default;
};

void describe(Rain& rain, SettingVisitor& visit);
}
