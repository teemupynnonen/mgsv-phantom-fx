#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

// A model material's heights (model_parallax.hpp): one file a normal map, named by the game's path hash of that normal map,
// "<16 hex digits>.dds". tools/model_height makes them as R8_UNORM DDS files of a square power of two with every mip: 1 the top
// of the relief, 0 its bottom. After the mips, a trailer gives the relief in repeats, a fraction of the texture's width: "PFXM",
// then a float. A model's texture has no size in metres; the shader measures a repeat on the surface it draws.
namespace phantom_fx::model_parallax
{
// Where each mip of a height file is, after its header, and the relief from its trailer.
struct HeightLayout
{
    std::uint32_t size{}, mips{};
    std::array<std::size_t, 16> offsets{}; // Into the file, a mip each
    float reliefRepeats{};
};

// Nullopt when `file` is not a 2D R8_UNORM DDS, square, a power of two up to 32768 texels, with its whole mip chain and its
// trailer, all there, its relief between 0 and a tenth of a repeat.
std::optional<HeightLayout> layoutOf(std::span<const std::uint8_t> file) noexcept;

// The normal map's path hash a height file's name gives; nullopt for another name.
std::optional<std::uint64_t> pathOfFile(const std::string& fileName) noexcept;
}
