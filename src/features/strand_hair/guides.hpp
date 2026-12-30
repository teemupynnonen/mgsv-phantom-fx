#pragma once

#include "features/strand_hair/groom.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

// The few strands that are simulated, and how the others follow them: each moves as far off its rest as the guides about it
// do, blended. No guide's turning is passed on: about a guide a little way off, it swung a strand on a lever.
namespace phantom_fx::strand_hair
{
class Guides
{
public:
    // `count` of `hair`'s strands, spread over it. Every strand has as many points. Those from `apart` on follow none of the
    // others, nor they them, and every few of them is a guide. `freedom` is how much of its guides' sway each point takes.
    Guides(const Groom& hair, std::uint32_t count, std::size_t apart, std::vector<float> freedom);

    const Groom& groom() const noexcept { return guides; }
    // `points` for the whole of the hair from the guides' simulated points; no guide moves it further than `most` metres.
    void follow(std::span<const Vec3> simulated, float most, std::span<Vec3> points) const;

private:
    static constexpr std::size_t Followed = 8;
    struct Follower
    {
        std::array<std::uint32_t, Followed> guides{};
        std::array<float, Followed> shares{};
    };

    Groom guides;
    std::vector<Vec3> rest;
    std::vector<float> freedoms;
    std::vector<Strand> strands;
    std::vector<Follower> followers; // A strand's, by its number
};
}
