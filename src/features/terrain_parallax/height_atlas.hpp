#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// The terrain's heights (terrain_parallax.hpp): one atlas a map, laid out as the game's packed material atlas, 16 tiles of 1024
// texels, each a 960-texel repeat in a 32-texel wrapped gutter. tools/terrain_height makes them from the game's normal atlas, as
// R8_UNORM DDS files with every mip: 1 the top of a material's relief, 0 its bottom. After the mips, a trailer gives each material's
// relief in metres: "PFXR", then 16 floats, so the depths travel with the heights they were measured from.
namespace phantom_fx::terrain_parallax
{
inline constexpr std::uint32_t AtlasSize = 4096;
inline constexpr std::size_t MaterialCount = 16;

// A map whose terrain has an atlas: the file, and the terrain draws' world scale and offset (cPSObject c10.xyz, c11.xyz), which
// tell its terrain from another's.
struct TerrainMap
{
    const char* file;
    std::array<float, 3> worldScale, worldOffset;
    std::uint32_t sandMaterials{}; // The dune sand that deforms: a bit for each of its materials in the atlas
};

std::span<const TerrainMap> knownMaps() noexcept;
// The map a terrain draw with this world scale and offset belongs to; null for one without an atlas.
const TerrainMap* mapOf(const float worldScale[3], const float worldOffset[3]) noexcept;

// Where each mip of a height atlas file is, after its header, and each material's relief from its trailer.
struct AtlasLayout
{
    std::uint32_t width{}, height{}, mips{};
    std::array<std::size_t, 16> offsets{}; // Into the file, a mip each
    std::array<float, MaterialCount> reliefMetres{};
};

// Nullopt when `file` is not a 2D R8_UNORM DDS of AtlasSize with its whole mip chain and its trailer, all there, each relief
// between 0 and a metre.
std::optional<AtlasLayout> layoutOf(std::span<const std::uint8_t> file) noexcept;
}
