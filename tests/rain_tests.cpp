#include "features/rain/puddles.hpp"

#include <cmath>
#include <cstdio>

namespace
{
int failures{};

void expect(bool holds, const char* what)
{
    if (holds) return;

    std::printf("FAILED: %s\n", what);
    ++failures;
}
}

int main()
{
    using phantom_fx::rain::puddles::wetnessAfter;

    expect(wetnessAfter(0, 1, false) == 0, "dry ground stays dry");
    expect(wetnessAfter(1, 1, true) == 1, "full puddles stay full");
    expect(wetnessAfter(0.4f, 0, true) == 0.4f && wetnessAfter(0.4f, 0, false) == 0.4f, "nothing changes while the game is paused");

    using phantom_fx::rain::puddles::fallingAfter;
    expect(fallingAfter(0, 4, true) == 1 && fallingAfter(1, 4, false) == 0, "drops land within seconds of the rain and stop with it");
    expect(fallingAfter(0.5f, 0, true) == 0.5f, "drops hold still while the game is paused");

    float wetness = 0;
    for (int frame = 0; frame < 15 * 60; ++frame) wetness = wetnessAfter(wetness, 1 / 60.0f, true);
    expect(std::abs(wetness - 0.5f) < 0.01f, "half full after 15 seconds of rain");
    for (int frame = 0; frame < 46 * 60; ++frame) wetness = wetnessAfter(wetness, 1 / 60.0f, false);
    expect(wetness == 0, "dry again after 46 seconds without");

    return failures ? 1 : 0;
}
