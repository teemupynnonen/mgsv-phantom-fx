#pragma once

#include "features/strand_hair/groom.hpp"

#include <cstdint>
#include <span>
#include <vector>

// The back of the head combed anew. The game's cards stand off it in steps, which strands traced from them would show.
namespace phantom_fx::strand_hair
{
// Where the ears stand, the same on both sides, in the bind pose. None with its top at 0.
struct Ears
{
    float top{}, front{}, back{};
};

// How the hair of the top lies: from a parting to both sides, and back to the tie.
struct Parting
{
    Vec3 front{}, back{};             // Its ends, where it is strongest and where it is gone
    float low{};                      // What is rooted higher follows it; none at 0
    float right{1.15f}, left{0.6f};   // How much it leads aside, of the way back, and over what distance, metres
    float rightReach{0.055f}, leftReach{0.022f};
    float ragged{0.005f};             // How far off its line single hairs still choose the other side
    Vec3 round{};                     // Hair passes behind this
    float roundReach{};               // Within this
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
    float flatFrom{0.06f}, flatWithin{0.08f};   // And what lies further back than this, wholly so that much behind it
    float sideReach{};                          // How much further forward than the back the sides are combed too, metres
    float sideTop{0.555f};                      // Below this height
    Ears ears{};                                // The sides' hair goes over them, or ends before them
    Parting parting{};
    std::uint64_t seed{0x9216D5D98979FB1Bull};
};
// Lays `hair` at the back flat over the scalp, which `sites`' roots mark, and runs it through the tie and out along the
// ponytail's own hairs, which stay as they are; what hangs beside the neck still hangs, and the front keeps its own paths.
void combBack(Groom& hair, const Groom& sites, const CombSettings& settings);

// A strand of `points` points at each of `sites`' roots, moved by up to `apart`, that looks as one of `like`'s beside it. Only
// its root counts: combing gives it its way.
Groom growAt(const Groom& sites, const Groom& like, std::uint32_t points, std::uint64_t seed, float apart = 0.0015f);

// Leaves out what starts below `free`, is not tied, and goes further aside than down, or up beside the neck: across the hair
// that hangs there it looks tangled.
void leaveOutCrossing(Groom& hair, const Vec3& tie, float free);

// Leaves out what grows forward over the skin from the temples, where hair goes back, what rises there across the rest before
// it goes back, stubs there and on top, and what runs through the ears.
void leaveOutAstray(Groom& hair, const CombSettings& settings);

// Brings the roots that `hair` has off the scalp down to it, each strand over its first `over` metres. Strands that start
// more than `most` off it, or below `low`, grow elsewhere.
void rootDown(Groom& hair, const Groom& sites, const Vec3& middle, float low, float over = 0.012f, float most = 0.012f);

// Takes out of `hair` the locks that hang down a temple: whose upper end lies between `low` and `high`, and that fall as they
// go back. Filling the scalp from them leaves stubs across the rest.
Groom takeTemple(Groom& hair, const Vec3& low, const Vec3& high);

// Up to `most` a side of `hair`'s strands whose lower end lies between `low` and `high`, or as far on his other side.
Groom takeEnding(const Groom& hair, const Vec3& low, const Vec3& high, std::size_t most);

struct Overlay
{
    Vec3 tie{};                  // Hair that reaches it or goes past is left out: the rest is tied there
    float low{};                 // Of what starts higher
    float shortest{0.018f};      // Metres
    float least{0.003f}, most{0.040f}; // How far off the scalp it stands at the most: lower lies buried, higher is no head hair
    float rise{0.0008f};         // That much higher than it lay, to come out of the hair under it
    float over{0.014f};          // Its first metres come up out of that hair
    // Some hairs leave their lock, or it lies there as one leaf: the least of its length such a hair keeps, how far its tip goes
    // aside, in metres, and by how much of its height it lies lower or higher. The others do a part of that, and make the point.
    float strays{0.3f}, others{0.3f};
    float kept{0.6f}, astray{0.006f}, uneven{0.45f};
    float turn{0.9f};            // Radians: where the card bends a hair further round than this, it ends
    // Hairs rooted in one cell of this size go aside and stand up at their tips together, by up to so many metres.
    float lock{0.014f}, lockAside{0.010f}, lockUp{0.011f};
    std::uint64_t seed{0x9B05688C2B3E6C1Full};
};
// Of `hair`, traced on its own paths, the locks that lie loose over the top of the head, rooted in the hair under them.
Groom takeOverlay(const Groom& hair, const Groom& sites, const Vec3& middle, const Overlay& settings);

struct Crossing
{
    Vec3 over{};                     // What is crossed
    float about{0.009f};             // Strands pass this near to it, and end further off on both sides
    float share{0.25f};              // Of them
    float above{0.8f}, beside{0.65f}; // Of their height off the scalp: over it, and away from it
};
// Of `hair` some of the strands that lie across a place where no hair grows, laid lower.
Groom takeAcross(const Groom& hair, const Groom& sites, const Vec3& middle, const Crossing& settings);

// Of `hair` what hangs beside the neck, on its own paths: combed, its tips lose the way they curl. Without what lies more than
// a little above `free`, so that it comes out from under the rest.
Groom hangingBeside(const Groom& hair, const Vec3& tie, float free);

struct Scruff
{
    float low{};                          // Of what is rooted higher
    float apart{0.012f};                  // Between two locks' middles at the scalp, metres
    float gathered{0.9f};                 // How far a lock's hairs draw together to its tip
    float ending{0.72f};                  // The share of locks that end on the head, not at the tie
    float shortest{0.3f}, longest{0.85f}; // Where, of their way
    float wander{0.022f}, lift{0.008f};   // How far locks go aside and stand off towards their tips, metres
    float most{0.0065f}, mostInFront{0.010f}; // And what the hair nears as it stands off the head, and never passes
    float tips{0.011f};                   // The most the ends of locks on the head stand off beyond that: tufts, not bulk
    float alone{0.12f};                   // The share of hairs that leave their lock
    float flatFrom{0.03f}, flatWithin{0.04f}; // Further forward than this they lift less
    std::uint64_t seed{0x5BE0CD19137E2179ull};
};
// Breaks combed hair up into pointed locks of uneven length that each go their own way a little. Roots stay where they are.
void scruff(Groom& hair, const Groom& sites, const CombSettings& comb, const Scruff& settings);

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
    std::uint32_t count{12}, strands{30};    // Locks, and the hairs in each
    float shortest{0.016f}, longest{0.032f}; // Metres
    float halfWide{0.022f};                  // No further from the middle: beside it the nape lies flat
    float thickness{0.0035f};                // Half a lock's at its root; it narrows to the tip
    float leastOut{0.0f}, mostOut{0.15f};   // How far a lock's tip leans out, of its way down
    std::uint64_t seed{0x24A19947B3916CF7ull};
};
// Lets locks hang from the lowest hair at the back, under the tie, over the collar.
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

// The lines along the middle of the straps among a mesh's pieces: those one quad wide and longer than a few centimetres.
std::vector<std::vector<Vec3>> strapLinesOf(std::span<const Vec3> positions, std::span<const std::uint16_t> indices);

struct Strap
{
    std::vector<std::vector<Vec3>> lines; // As the game has it: on the scalp, where strands bury it
    float low{};                 // Lower than this hair hangs over it, and it stays where it is
    Vec3 shown{};                // The middle of the stretch that lies on the hair: the rest stays buried
    float shownWithin{1.0f};     // Metres to either side of it
    float high{0.0045f}, highest{0.009f}; // Off the scalp where hair grows, metres: as high as half the hair about it
    float wide{0.004f};
    std::uint32_t rows{14};      // Threads side by side
    float threadLength{0.06f};   // They overlap: a thread ends, the strap does not
    Vec3 color{0.20f, 0.21f, 0.22f}; // As Strand::color
    float clear{0.0012f};        // How far under it hair passes: drawn hairs stray from their strand
    float beside{0.026f}, slope{0.3f}; // Over what distance the hair next to it rises again, metres, and how steeply at the most
    float over{0.25f};           // The share of it that locks lie across
    float apart{0.0025f};        // Between two points of a strand next to it
    std::uint64_t seed{0x3C6EF372FE94F82Bull};
};
// Lifts the strap onto the hair, and presses the hair in under it; strands get more points there. Here and there a lock lies
// over it. Returns the strap, woven from threads: the game's own stays below, and shows where no hair grows.
Groom layStrap(Groom& hair, const Groom& sites, const Vec3& middle, const Strap& strap);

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
