#include "mission.hpp"

#include "device_check.hpp"
#include "game_code.hpp"

#include <cstddef>
#include <cstdint>

namespace phantom_fx::mission
{
namespace
{
// The script variables' block (character.cpp has the rest of it): its address at VarsRva, vars.missionCode at + 0x12, as the
// variable's registration "mov r8, [VarsRva]; add r8, 0x12" at 0x996FB8 says.
constexpr std::uintptr_t VarsRva = 0x2C16920;
constexpr std::size_t MissionCode = 0x12;
constexpr unsigned char MissionCodeCode[]{0x4C, 0x8B, 0x05, 0x61, 0xF9, 0x27, 0x02, 0x49, 0x83, 0xC0, 0x12};
const game_code::Expected Checked[]{{0x996FB8, MissionCodeCode}};
}

bool inHelicopter() noexcept
{
    static const bool supported = isSupportedGameBuild() && game_code::matches(Checked);
    if (!supported) return false;

    const auto* vars = *reinterpret_cast<const std::uint8_t* const*>(game_code::image() + VarsRva);
    // A 16-bit value the game thread writes whole; read on any thread.
    return vars && *reinterpret_cast<const volatile std::uint16_t*>(vars + MissionCode) / 10000 == 4;
}
}
