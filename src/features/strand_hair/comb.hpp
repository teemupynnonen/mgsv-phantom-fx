#pragma once

#include "features/strand_hair/groom.hpp"

#include <cstdint>

// The back of the head combed anew. The game's cards stand off it in steps, which strands traced from them would show.
namespace phantom_fx::strand_hair
{
// Where the ears stand, the same on both sides, in the bind pose. None with its top at 0.
struct Ears
{
    float top{}, front{}, back{};
};

struct CombSettings
{
    Vec3 middle{};  // Inside the skull: seen from it, the head has one side only
    Vec3 tie{};     // Where the hair is tied together
    float free{};   // Below this height hair hangs free of the head
    float thinnest{0.0012f}, thickness{0.005f}; // Metres off the scalp: the lowest hairs, and what lies over them
    float loose{0.11f};                         // The share of hairs that stand off the others, for fullness
    float looseLeast{0.004f}, looseMost{0.013f}; // By how much at their tips, metres
    float hangLonger{0.001f}, hangLongest{0.012f}; // Metres added to what hangs beside the neck: each hair is drawn somewhat shorter
    float hangLowest{-1.0f};                     // The height it reaches down to at the most
    float hangOut{0.14f};                       // How far it leans out where it hangs free, of its way down
    float sideHeight{0.006f};                   // What hair over the ears stands off at the most
    float sideReach{};                          // How much further forward than the back the sides are combed too, metres
    float sideTop{0.555f};                      // Below this height
    Ears ears{};                                // The sides' hair goes over them, or ends before them
    std::uint64_t seed{0x9216D5D98979FB1Bull};
};
// Lays `hair` at the back flat over the scalp, which `sites`' roots mark, and runs it through the tie and out along the
// ponytail's own hairs, which stay as they are; what hangs beside the neck still hangs, and the front keeps its own paths.
void combBack(Groom& hair, const Groom& sites, const CombSettings& settings);

struct SideLocks
{
    std::uint32_t count{10}, strands{12};    // Locks to a side, and the hairs in each
    float shortest{0.030f}, longest{0.055f}; // Metres
    float thickness{0.0022f};                // Half a lock's at its root; it narrows to the tip
    float standsOff{0.0048f};                // Its middle off the scalp, metres
    std::uint32_t wisps{10}, hairs{10};       // To a side, before the ear, where they curve down
    std::uint64_t seed{0xD1310BA698DFB5ACull};
};
// Lets small locks out of the hair combed flat at the sides, that turn off its way and lie over it.
void addSideLocks(Groom& hair, const Groom& sites, const CombSettings& comb, const SideLocks& settings = {});

struct NapeLocks
{
    std::uint32_t count{18}, strands{26};    // Locks, and the hairs in each
    float shortest{0.013f}, longest{0.023f}; // Metres
    float thickness{0.0045f};                // Half a lock's at its root; it narrows to the tip
    float leastOut{0.0f}, mostOut{0.40f};   // How far a lock's tip leans out, of its way down
    std::uint64_t seed{0x24A19947B3916CF7ull};
};
// Lets locks hang from the lowest hair at the back, under the tie, some of them standing out over the collar.
void addNapeLocks(Groom& hair, const Groom& sites, const CombSettings& comb, const NapeLocks& settings = {});

// The hairband: a ring the hair goes through.
struct Band
{
    Vec3 middle{}, axis{};       // The axis out along the ponytail
    float wide{}, high{};        // Half its opening, metres
    float bare{0.004f};          // To either side of its middle the hair runs straight, and leaves it to be seen
    float before{0.022f}, after{0.016f}; // Metres over which the hair draws in to it, and fans out behind it
    std::uint32_t pointsPerStrand{24};   // Of what goes through: it bends more than other hair
    std::uint64_t seed{0x2FFD72DBD01ADFB7ull};
};
// Draws all that reaches the tie in through the band, and lets it fan out into the ponytail behind. The head's hair about the
// band lies lower than it, or would bury it.
void tieUp(Groom& hair, const Vec3& tie, const Band& band);

struct Rounding
{
    Vec3 middle{};       // The head's: what is rounded does not sink towards it
    Band band{};         // Where it is held as it is
    float sharpest{0.3f}; // Radians a hair may turn at a point
    float most{1.7f};     // And in all, unless it is tied: more is a hook
};
// Rounds off the hairs' sharp turns and draws hooks out straight, between their ends, which stay.
void roundOff(Groom& hair, const Rounding& settings);
}
