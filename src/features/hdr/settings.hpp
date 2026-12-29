#pragma once

#include "features/setting_visitor.hpp"

namespace phantom_fx
{
// HDR10 output (hdr.hpp). Read at start: with `hot` the float scene runs from start whatever `on` says
// (and 16-bit color precision is kept on), so HDR output turns on and off while the game runs;
// without it, HDR output takes a restart. The brightnesses apply at once.
struct Hdr
{
    bool on{};
    bool hot{};
    float peakNits{};
    float paperWhiteNits{203};

    bool operator==(const Hdr&) const = default;
};

// The float scene in SDR (hdr.hpp). Read at start: turning it on or off takes a restart.
struct ColorPrecision
{
    bool on{true};

    bool operator==(const ColorPrecision&) const = default;
};

void describe(Hdr& hdr, SettingVisitor& visit);
void describe(ColorPrecision& precision, SettingVisitor& visit);
}
