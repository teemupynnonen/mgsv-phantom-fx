#pragma once

// Whether the UI target held the frame when GammaControl showed it. The UI target is filled when a
// command list that draws on it runs (DLSS's image, or the engine's scene stretched); a frame whose notes
// went missing shows the UI over an empty target: black (issue #188). After Limit such frames in a row
// the UI target is given up until the output size changes, and the game draws its UI at the render size
// and stretches the frame itself, as in exclusive fullscreen: a softer UI, never a black frame.
namespace phantom_fx::upscaler
{
class UiFillWatch
{
public:
    static constexpr unsigned Limit = 3;

    // At present, for a frame whose GammaControl read the UI target: whether it was filled first. True the
    // frame the watch gives up.
    bool shown(bool filled);
    // At present, for a frame that showed no UI target: the run ends; giving up stays.
    void notShown();
    bool hasGivenUp() const;
    // The output size changed: the UI target is made again, and tried again.
    void reset();

private:
    unsigned unfilledInARow{};
    bool givenUp{};
};
}
