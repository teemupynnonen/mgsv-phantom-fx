#pragma once

#include "features/setting_visitor.hpp"

namespace phantom_fx
{
// Snake's hair and beard as strands (render.hpp) in place of the game's cards. Dev builds alone describe it.
struct StrandHair
{
    bool on{true};
    // render.hpp's Softness
    bool hasSoftLight{true}; // Without a ray-traced effect alone
    bool hasSoftStrands{true};
    bool isSeeThrough{true};

    bool operator==(const StrandHair&) const = default;
};

void describe(StrandHair& hair, SettingVisitor& visit);
}
