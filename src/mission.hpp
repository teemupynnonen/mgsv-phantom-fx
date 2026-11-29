#pragma once

// Where the game is, from its script variables (vars.missionCode), for effects that have to know.
namespace phantom_fx::mission
{
// The helicopter's cabin, the ACC (missions 4xxxx, TppMission.IsHelicopterSpace), the title screen's included. Its world
// is only a sky seen from 1.2 km up; false when the build is not the supported one.
bool inHelicopter() noexcept;
}
