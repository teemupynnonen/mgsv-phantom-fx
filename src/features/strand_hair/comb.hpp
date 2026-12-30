#pragma once

#include "features/strand_hair/groom.hpp"

#include <cstdint>

// The back of the head combed anew. The game's cards stand off it in steps, which strands traced from them would show.
namespace phantom_fx::strand_hair
{
struct CombSettings
{
    Vec3 middle{};  // Inside the skull: seen from it, the head has one side only
    Vec3 tie{};     // Where the hair is tied together
    float free{};   // Below this height hair hangs free of the head
    float thinnest{0.0012f}, thickness{0.005f}; // Metres off the scalp: the lowest hairs, and what lies over them
    float loose{0.11f};                         // The share of hairs that stand off the others, for fullness
    float looseLeast{0.004f}, looseMost{0.013f}; // By how much at their tips, metres
    float sideHeight{0.006f};                   // What hair over the ears stands off at the most
    std::uint64_t seed{0x9216D5D98979FB1Bull};
};
// Lays `hair` at the back flat over the scalp, which `sites`' roots mark, and runs it to the tie; what hangs beside the
// neck still hangs, and the front keeps its own paths.
void combBack(Groom& hair, const Groom& sites, const CombSettings& settings);
}
