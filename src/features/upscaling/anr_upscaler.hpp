#pragma once

#include <filesystem>
#include <string>

struct ID3D11Device;
struct ID3D11Texture2D;

// Apex Neural Rendering's Super Resolution in place of DLSS (upscaler.cpp). It has no Direct3D 11 path, so it runs as
// FSR does (fsr_upscaler.hpp): on a native Direct3D 12 device, on textures Direct3D 11 shares.
namespace phantom_fx::anr_upscaler
{
// One frame's inputs: Direct3D 11 textures created shared. All but the output are at render size; ANR is set up for
// the sizes of the colour and output textures.
struct Inputs
{
    ID3D11Texture2D* color{};   // Linear light, the game's white at 1; above it with the scene in float
    ID3D11Texture2D* depth{};   // Device depth, reversed-Z
    ID3D11Texture2D* motion{};  // In render pixels toward the previous frame, without the jitter
    ID3D11Texture2D* history{}; // R8_UNORM reactive mask; null when the sea or a forward surface is absent
    ID3D11Texture2D* output{};
    float jitter[2]{};               // In render pixels, +Y down
    float cameraNear{}, cameraFar{}; // In metres
    bool reset{};
};

// On the thread executing Direct3D work, as everything below. Loads anr.dll from PhantomFX\ANR in `directory` and
// makes the Direct3D 12 device on `device`'s GPU. Throws when ANR cannot run here.
void start(ID3D11Device* device, const std::filesystem::path& directory);
// Upscales at this point of the device's immediate context, as fsr_upscaler::evaluate. Returns true when ANR started a
// new history (a new feature). Throws on failure.
bool evaluate(const Inputs& inputs);
// Frees ANR and Direct3D 12, for another upscaler or the device's end.
void stop() noexcept;
// "ANR (xmx)", with the path ANR chose for the GPU, once it has run; "ANR" before.
std::string name();
}
