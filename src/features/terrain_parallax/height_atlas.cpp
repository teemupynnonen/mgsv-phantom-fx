#include "features/terrain_parallax/height_atlas.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace phantom_fx::terrain_parallax
{
namespace
{
// Each terrain's world scale and offset as its draws carry them (logged in free roam, 2026-11-30): the maps share their size and
// differ in their heights' range.
constexpr TerrainMap Maps[]{
    {.file = "afgh.dds",
        .worldScale = {8192.0f, 566.5686f, 8192.0f},
        .worldOffset = {-4096.0f, 188.44354f, -4096.0f},
        // Its two rippled sands; the grit between them (2) keeps its shape.
        .sandMaterials = 1u << 1 | 1u << 9},
    {.file = "mafr.dds",
        .worldScale = {8192.0f, 266.26337f, 8192.0f},
        .worldOffset = {-4096.0f, -32.023075f, -4096.0f}},
};

bool isClose(float a, float b) noexcept
{
    return std::abs(a - b) <= 1e-3f * std::max(1.0f, std::abs(b));
}

template<class T> T read(std::span<const std::uint8_t> file, std::size_t offset) noexcept
{
    T value{};
    std::memcpy(&value, file.data() + offset, sizeof(T));
    return value;
}

// DDS: "DDS ", a 124-byte header, then with the DX10 four-character code a 20-byte header (DXGI format, dimension).
constexpr std::size_t HeaderSize = 4 + 124, Dx10HeaderSize = 20;
constexpr std::uint32_t Magic = 0x20534444, Dx10 = 0x30315844;
constexpr std::uint32_t R8Unorm = 61, Texture2D = 3;
// The reliefs' trailer, after the last mip.
constexpr std::uint32_t ReliefMagic = 0x52584650; // "PFXR"
constexpr std::size_t TrailerSize = 4 + MaterialCount * sizeof(float);
}

std::span<const TerrainMap> knownMaps() noexcept
{
    return Maps;
}

const TerrainMap* mapOf(const float worldScale[3], const float worldOffset[3]) noexcept
{
    for (const auto& map : Maps)
    {
        bool same = true;
        for (int i = 0; i < 3; ++i) same = same && isClose(worldScale[i], map.worldScale[i]) && isClose(worldOffset[i], map.worldOffset[i]);
        if (same) return &map;
    }

    return nullptr;
}

std::optional<AtlasLayout> layoutOf(std::span<const std::uint8_t> file) noexcept
{
    if (file.size() < HeaderSize + Dx10HeaderSize || read<std::uint32_t>(file, 0) != Magic || read<std::uint32_t>(file, 84) != Dx10) return std::nullopt;
    if (read<std::uint32_t>(file, HeaderSize) != R8Unorm || read<std::uint32_t>(file, HeaderSize + 4) != Texture2D) return std::nullopt;

    AtlasLayout layout{.width = read<std::uint32_t>(file, 16), .height = read<std::uint32_t>(file, 12), .mips = read<std::uint32_t>(file, 28)};
    if (layout.width != AtlasSize || layout.height != AtlasSize) return std::nullopt;

    std::uint32_t chain = 1;
    for (auto size = AtlasSize; size > 1; size /= 2) ++chain;
    if (layout.mips != chain) return std::nullopt;

    std::size_t offset = HeaderSize + Dx10HeaderSize;
    for (std::uint32_t mip = 0; mip < layout.mips; ++mip)
    {
        const std::size_t size = std::size_t{AtlasSize >> mip} * (AtlasSize >> mip);
        layout.offsets[mip] = offset;
        offset += size;
    }

    if (offset + TrailerSize != file.size() || read<std::uint32_t>(file, offset) != ReliefMagic) return std::nullopt;

    for (std::size_t i = 0; i < MaterialCount; ++i)
    {
        const auto relief = read<float>(file, offset + 4 + i * sizeof(float));
        if (!(relief >= 0.0f && relief <= 1.0f)) return std::nullopt;
        layout.reliefMetres[i] = relief;
    }

    return layout;
}
}
