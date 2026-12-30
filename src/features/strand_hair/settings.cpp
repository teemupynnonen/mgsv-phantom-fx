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
            .tip = "Snake's hair and beard drawn as single strands that move with him, in place of the game's flat hair cards. Needs a "
                   "ray-traced effect on. Off goes back to the game's hair at once. "
                   "The budget shows its GPU time; its movement runs on the processor.",
            .summary = "Snake's hair and beard as real strands.",
            .keywords = "snake hair beard ponytail strands physics"});
}
}
