#pragma once

#include "features/upscaling/render_size_plan.hpp"

#include <filesystem>
#include <string>

struct ID3D11Device;
struct ID3D11Texture2D;

// Intel XeSS Super Resolution in place of DLSS (upscaler.cpp). Its Direct3D 11 library takes Intel GPUs only, so it runs
// as FSR does (fsr_upscaler.hpp): on a native Direct3D 12 device, on textures Direct3D 11 shares.
namespace phantom_fx::xess_upscaler
{
// One frame's inputs: Direct3D 11 textures created shared. All but the output are at render size; XeSS is set up for
// the size of the output texture and the quality setting.
struct Inputs
{
    ID3D11Texture2D* color{};  // Linear light, the game's white at 1; above it with the scene in float
    ID3D11Texture2D* depth{};  // Device depth, reversed-Z
    ID3D11Texture2D* motion{}; // In render pixels toward the previous frame, without the jitter
    ID3D11Texture2D* history{}; // R8_UNORM responsive mask; null when the sea or a forward surface is absent
    ID3D11Texture2D* output{};
    float jitter[2]{}; // In render pixels, +Y down
    upscaler::XessQuality quality{upscaler::XessQuality::NativeAa};
    bool hdr{}, reset{};
};

// On the thread executing Direct3D work, as everything below. Loads libxess.dll from `directory` and makes the
// Direct3D 12 device on `device`'s GPU. Throws when XeSS cannot run here.
void start(ID3D11Device* device, const std::filesystem::path& directory);
// Upscales at this point of the device's immediate context, as fsr_upscaler::evaluate. Returns true when XeSS started
// a new history (a new context or render size). Throws on failure.
bool evaluate(const Inputs& inputs);
// Frees XeSS and Direct3D 12, for another upscaler or the device's end.
void stop() noexcept;
// "XeSS 2.0.2", the library's own version, once it has started; "XeSS" before.
std::string name();
}
