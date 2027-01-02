#pragma once

#include "features/strand_hair/groom.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

// The hair that hangs free of the head, the few strands of it that are simulated, and how the others follow them. A guide
// starts where its hair comes loose, so it swings from there; the others move as far off their rest as the guides about them
// do as far along, blended.
namespace phantom_fx::strand_hair
{
// Where a strand comes loose of the head.
struct Loose
{
    static constexpr float Never = std::numeric_limits<float>::max();
    std::uint32_t group{};
    float from{Never};  // Which of its points, and how far to the next
    float skipped{};    // Metres of loose hair before its first point: it starts further along than the others
};

// How a group of loose hair sways.
struct Sway
{
    float share{1};      // Of its guides'
    float most{0.1f};    // Metres off its rest, which it nears but never passes
    float inward{0.01f}; // The same towards the head, which is in the way
    Vec3 along{1, 1, 1}; // How much of it to the side, up and ahead, in the head's space
    float together{0};   // How much of it all its guides share: tied hair swings as one
    std::uint32_t guides{120}; // At the most
};

// Loose strands drawn together towards their tips into locks that end in a point, `apart` metres from each other;
// but for those that keep close to their own paths.
void gather(Groom& hair, std::span<const Loose> loose, float apart, float share);

class Guides
{
public:
    Guides(const Groom& hair, std::vector<Loose> loose, std::vector<Sway> sways, const Vec3& middle);

    const Groom& groom() const noexcept { return guides; }
    // The loose strands' `points`, among the whole hair's, from the guides' simulated ones. Held strands stay as they are.
    void follow(std::span<const Vec3> simulated, std::span<Vec3> points) const;

private:
    static constexpr std::size_t Followed = 8;
    struct Follower
    {
        std::array<std::uint32_t, Followed> guides{};
        std::array<float, Followed> shares{};
    };

    Groom guides;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges; // The groups' first guides and the ones past their last
    std::vector<float> steps; // Metres between a guide's points, by its number
    std::vector<Vec3> rest, outward;
    std::vector<float> alongs; // Metres of loose hair before each point; negative: held
    std::vector<Strand> strands;
    std::vector<Loose> looses;
    std::vector<Sway> sways;
    std::vector<Follower> followers; // A strand's, by its number
};
}
