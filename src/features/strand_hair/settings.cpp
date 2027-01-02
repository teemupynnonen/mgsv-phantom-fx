#include "features/strand_hair/settings.hpp"

namespace phantom_fx
{
void describe(StrandHair& hair, SettingVisitor& visit)
{
    visit.feature(hair.on,
        {.menuId = "strandHair",
            .iniKey = "strand_hair",
            .section = Section::World,
            .name = "Strand hair",
            .tip = "Snake's hair and beard drawn as single strands that move with him, in place of the game's flat hair cards. "
                   "Off goes back to the game's hair at once. "
                   "The budget shows its GPU time; its movement runs on the processor.",
            .summary = "Snake's hair and beard as real strands.",
            .keywords = "snake hair beard ponytail strands physics soft"});
    visit.toggle(hair.hasSoftLight,
        {.iniKey = "strand_hair_soft_light",
            .label = "Soft light",
            .tip = "Without ray tracing: shades whole locks of hair a little, and makes hairs that lie side by side more alike."});
    visit.toggle(hair.hasSoftStrands,
        {.iniKey = "strand_hair_soft_strands",
            .label = "Soft strands",
            .tip = "Blends each hair a little with those beside it, and leaves hair out of the sharpening. Needs DLSS, FSR or XeSS, without Ray Reconstruction."});
    visit.toggle(hair.isSeeThrough,
        {.iniKey = "strand_hair_see_through",
            .label = "Fine, see-through hairs",
            .tip = "Draws the hairs again, thinner than a pixel, so their edges and ends fade into what is behind them. "
                   "Costs the most of the three. Needs DLSS, FSR or XeSS, without Ray Reconstruction."});
}
}
