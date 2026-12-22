#include "features/upscaling/ui_fill_watch.hpp"

namespace phantom_fx::upscaler
{
bool UiFillWatch::shown(bool filled)
{
    if (givenUp) return false;

    // One frame can miss its fill as the targets are made or the mode changes; only a run of them is a fault.
    unfilledInARow = filled ? 0 : unfilledInARow + 1;
    givenUp = unfilledInARow >= Limit;

    return givenUp;
}

void UiFillWatch::notShown()
{
    unfilledInARow = 0;
}

bool UiFillWatch::hasGivenUp() const
{
    return givenUp;
}

void UiFillWatch::reset()
{
    unfilledInARow = 0;
    givenUp = false;
}
}
