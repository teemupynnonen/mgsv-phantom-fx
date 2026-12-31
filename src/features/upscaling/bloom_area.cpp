#include "features/upscaling/bloom_area.hpp"

#include "device_check.hpp"
#include "game_code.hpp"

#include <Windows.h>
#include <MinHook.h>
#include <array>
#include <bit>
#include <cstdint>

namespace phantom_fx::bloom_area
{
namespace
{
// The bloom filter's Exec, called while the frame is recorded, and where it keeps the area's size.
constexpr std::uintptr_t ExecRva = 0x30C8A0;
constexpr std::uintptr_t ViewportWidth = 0x30D095, ViewportHeight = 0x30D0A5; // Immediates
constexpr std::uintptr_t Sizes = 0x2120308;     // Half height, half width, height, width
constexpr std::uintptr_t BufferSize = 0x2120320; // Width, height and their inverses

// mov rax, rsp; mov [rax + 8], rbx; push rbp; push rsi; push rdi; push r12
constexpr unsigned char ExecStart[]{0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54};
// mov r9d, 246; xor r8d, r8d; xor edx, edx; mov rcx, rbx; mov dword ptr [rsp + 0x20], 138
constexpr unsigned char SetViewport[]{0x41, 0xB9, 0xF6, 0x00, 0x00, 0x00, 0x45, 0x33, 0xC0, 0x33, 0xD2, 0x48, 0x8B, 0xCB, 0xC7, 0x44, 0x24, 0x20, 0x8A, 0x00,
    0x00, 0x00};
constexpr std::uintptr_t SetViewportRva = 0x30D093;

using Bytes = std::array<unsigned char, 16>;

Bytes sizesOf(render_scale::Size area) noexcept
{
    const auto width = static_cast<float>(area.width), height = static_cast<float>(area.height);
    return std::bit_cast<Bytes>(std::array{height / 2, width / 2, height, width});
}

Bytes bufferSizeOf(render_scale::Size area) noexcept
{
    const auto width = static_cast<float>(area.width), height = static_cast<float>(area.height);
    return std::bit_cast<Bytes>(std::array{width, height, 1 / width, 1 / height});
}

using Exec = void (*)(void* filter, void* view, void* sameView);
Exec originalExec{};
render_scale::Size written = GameArea;

void write(render_scale::Size area) noexcept
{
    written = {}; // A write that fails part way is tried again at any size
    auto* image = game_code::image();
    const auto width = std::bit_cast<std::array<unsigned char, 4>>(area.width), height = std::bit_cast<std::array<unsigned char, 4>>(area.height);
    if (game_code::patch(image + ViewportWidth, width) && game_code::patch(image + ViewportHeight, height)
        && game_code::patch(image + Sizes, sizesOf(area)) && game_code::patch(image + BufferSize, bufferSizeOf(area)))
        written = area;
}

void exec(void* filter, void* view, void* sameView)
{
    // Written here, not when the render size is asked for: only this function reads them once the game runs.
    if (const auto area = areaFor(render_scale::current()); area != written) write(area);

    originalExec(filter, view, sameView);
}
}

std::string hook() noexcept
{
    if (!isSupportedGameBuild()) return "Unknown game build; bloom is left to the game.";

    const auto sizes = sizesOf(GameArea), bufferSize = bufferSizeOf(GameArea);
    const game_code::Expected expected[]{{ExecRva, ExecStart}, {SetViewportRva, SetViewport}, {Sizes, sizes}, {BufferSize, bufferSize}};
    if (!game_code::matches(expected)) return "The bloom filter has unexpected code; bloom is left to the game.";

    if (const auto status = game_code::hookAt(game_code::image() + ExecRva, &exec, originalExec); status != MH_OK)
        return std::string("Hooking the bloom filter failed (") + MH_StatusToString(status) + "); bloom is left to the game.";

    return "The bloom filter is hooked: bloom stays in place at low render resolutions.";
}
}
