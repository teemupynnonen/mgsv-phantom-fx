#include "features/hdr/settings.hpp"

namespace phantom_fx
{
namespace
{
constexpr Hdr Defaults{};
}

void describe(Hdr& hdr, SettingVisitor& visit)
{
    visit.feature(hdr.on,
        {.menuId = "hdr",
            .iniKey = "hdr",
            .section = Section::Image,
            .name = "HDR output",
            .tech = "HDR10",
            .tip = "The game in HDR10 on an HDR display: the sun, lamps, fire and reflections shine brighter than the game's white. It needs HDR "
                   "on for the display in Windows, and a restart unless 'Switch without a restart' is on.",
            .summary = "Brighter sun, lamps and fire. Turn HDR on in Windows first.",
            .keywords = "peak brightness paper white nits"});
    visit.toggle(hdr.hot,
        {.iniKey = "hdr_hot",
            .label = "Switch without a restart",
            .tip = "Turns HDR output on and off while the game runs, keeping 16-bit color precision on so the scene runs in float. Read at "
                   "start. Turning it off makes HDR output take a restart."});
    visit.slider(hdr.peakNits,
        {.iniKey = "hdr_peak_nits",
            .label = "Peak brightness",
            .min = 400,
            .max = 10000,
            .format = "%.0f nits",
            .logarithmic = true,
            .tip = "The brightest your display shows; by default, what it reports. The brightest the game gets lands on it.",
            .automaticHint = "What this display reports."});
    visit.slider(hdr.paperWhiteNits,
        {.iniKey = "hdr_paper_white_nits",
            .label = "Paper white",
            .min = 80,
            .max = 500,
            .standard = Defaults.paperWhiteNits,
            .format = "%.0f nits",
            .tip = "How bright the game's white is, the HUD and menus included. 203 nits is the HDR reference; raise it in a bright room."});
}

void describe(ColorPrecision& precision, SettingVisitor& visit)
{
    visit.feature(precision.on,
        {.menuId = "colorPrecision",
            .iniKey = "color_precision",
            .section = Section::Image,
            .name = "16-bit color precision",
            .tip = "Keeps the scene in 16-bit float per channel until the game's grading instead of 8 bits: smooth fog and sky without banding, and "
                   "glass, particles and reflections blending more cleanly. Costs about 0.3 ms at 4K. HDR output and 'Switch without a restart' "
                   "keep it on. Turning it on or off takes a restart.",
            .summary = "Smooth fog and sky without banding, and cleaner glass, particles and reflections.",
            .keywords = "float scene banding gradients smooth dither 16 bit high precision"});
}
}
