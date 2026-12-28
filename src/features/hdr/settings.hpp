#pragma once

#include "features/setting_visitor.hpp"

namespace phantom_fx
{
// HDR10 output (hdr.hpp). Turning it on or off takes a restart: the swap chain and the scene targets
// are made for it. The brightnesses apply at once.
struct Hdr
{
    bool on{};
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
