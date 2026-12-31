#include "features/frame_rate/frame_rate.hpp"

#include "device_check.hpp"
#include "game_code.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace phantom_fx::frame_rate
{
namespace
{
// SetGameFrameWaitType picks how the main loop waits for its next frame, by a 48-bit name hash, and
// keeps the last one at CurrentWaitTypeRva. Applying the graphics settings asks for CappedWait with
// framerate_control Auto or Limited30 (it sleeps until the next 60 or 30 fps tick) and VariableWait
// with Variable (it only measures the frame time). Lua scripts can call it too.
constexpr std::uintptr_t SetWaitTypeRva = 0x81090, CurrentWaitTypeRva = 0x29E3D68;
constexpr std::uint64_t CappedWait = 0xA5D6397A8E12;
// The jump to CappedWait's branch is patched, not the function hooked: FoxPhysics hooks its start,
// only over the game's own bytes, and asks for CappedWait whatever the game wanted.
constexpr std::uintptr_t CappedJumpRva = 0x810AA;
// ja +0x15C; je +0x11F (CappedWait's branch); mov rax, 0xA29EF1CEFC2 (VariableWait)
constexpr unsigned char CappedJumpCode[]{0x0F, 0x87, 0x5C, 0x01, 0x00, 0x00, 0x0F, 0x84, 0x1F, 0x01, 0x00, 0x00, 0x48, 0xB8, 0xC2, 0xEF, 0x1C,
    0xEF, 0x29, 0x0A, 0x00, 0x00};
constexpr std::size_t DistanceOffset = 8;
constexpr std::array<unsigned char, 4> ToCapped{0x1F, 0x01, 0x00, 0x00}, ToVariable{0xE8, 0x00, 0x00, 0x00};

using SetWaitType = int (*)(std::uint64_t type);
std::mutex waitMutex;
bool available{};
bool unlocked{};
}

std::string prepare() noexcept
{
    if (!isSupportedGameBuild()) return "Unknown game build; the frame rate is left to the game.";
    if (std::memcmp(game_code::image() + CappedJumpRva, CappedJumpCode, sizeof(CappedJumpCode)))
        return "The frame wait setter has unexpected code; the frame rate is left to the game.";

    available = true;

    return "The frame wait setter is known: the frame rate can be unlocked.";
}

void configure(const Configuration& configuration) noexcept
{
    if (!available) return;

    const bool on = configuration.settings.frameRate.unlocked;
    std::lock_guard lock(waitMutex);
    if (on == unlocked) return;

    auto* const base = game_code::image();
    if (!game_code::patch(base + CappedJumpRva + DistanceOffset, on ? ToVariable : ToCapped)) return;

    unlocked = on;
    // Switches at once. Before the game has asked for a wait, the patch applies when it does.
    if (*reinterpret_cast<const std::uint64_t*>(base + CurrentWaitTypeRva) == CappedWait)
        reinterpret_cast<SetWaitType>(base + SetWaitTypeRva)(CappedWait);
}
}
