#pragma once

#include "features/strand_hair/groom.hpp"

#include <vector>

// How hair lies to the light, worked out from how thick it grows about each point: which way is out of its lock, and how deep
// under other hair it is. Neither can be told from a strand alone.
namespace phantom_fx::strand_hair
{
struct Shading
{
    std::vector<Vec3> normals;   // Each point's
    std::vector<float> openness; // 1 outermost, towards 0 under more hair
    std::vector<Vec3> tones;     // The colour of the hair about each point, sRGB
};

// How wet hair is after `seconds` more: soaked in half a minute of rain, and dry a minute and a half after it.
constexpr float wetnessAfter(float wetness, float seconds, bool isRaining)
{
    const float next = wetness + (isRaining ? seconds / 30.0f : -seconds / 90.0f);
    return next < 0.0f ? 0.0f : next > 1.0f ? 1.0f : next;
}

// `middle` is the head's, which fills what the hair on it surrounds; hair behind `tie` hangs free of it.
Shading shadingOf(const Groom& hair, const Vec3& middle, const Vec3& tie);
}
