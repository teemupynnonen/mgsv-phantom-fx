#include "features/model_parallax/height_map.hpp"

#include <charconv>
#include <cstring>

namespace phantom_fx::model_parallax
{
namespace
{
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
constexpr std::uint32_t ReliefMagic = 0x4D584650; // "PFXM"
constexpr std::size_t TrailerSize = 4 + sizeof(float);
constexpr std::uint32_t LargestSize = 1u << 15;
}

std::optional<HeightLayout> layoutOf(std::span<const std::uint8_t> file) noexcept
{
    if (file.size() < HeaderSize + Dx10HeaderSize || read<std::uint32_t>(file, 0) != Magic || read<std::uint32_t>(file, 84) != Dx10) return std::nullopt;
    if (read<std::uint32_t>(file, HeaderSize) != R8Unorm || read<std::uint32_t>(file, HeaderSize + 4) != Texture2D) return std::nullopt;

    const auto width = read<std::uint32_t>(file, 16), height = read<std::uint32_t>(file, 12);
    HeightLayout layout{.size = width, .mips = read<std::uint32_t>(file, 28)};
    if (width != height || !width || width > LargestSize || (width & (width - 1))) return std::nullopt;

    std::uint32_t chain = 1;
    for (auto size = width; size > 1; size /= 2) ++chain;
    if (layout.mips != chain) return std::nullopt;

    std::size_t offset = HeaderSize + Dx10HeaderSize;
    for (std::uint32_t mip = 0; mip < layout.mips; ++mip)
    {
        layout.offsets[mip] = offset;
        offset += std::size_t{width >> mip} * (width >> mip);
    }

    const bool hasProud = offset + TrailerSize + sizeof(float) == file.size();
    if ((offset + TrailerSize != file.size() && !hasProud) || read<std::uint32_t>(file, offset) != ReliefMagic) return std::nullopt;

    layout.reliefRepeats = read<float>(file, offset + 4);
    if (!(layout.reliefRepeats >= 0.0f && layout.reliefRepeats <= 0.1f)) return std::nullopt;
    if (hasProud) layout.proud = read<float>(file, offset + TrailerSize);
    if (!(layout.proud >= 0.0f && layout.proud <= 1.0f)) return std::nullopt;

    return layout;
}

std::optional<std::uint64_t> pathOfFile(const std::string& fileName) noexcept
{
    constexpr std::size_t Digits = 16;
    if (fileName.size() != Digits + 4 || fileName.compare(Digits, 4, ".dds") != 0) return std::nullopt;

    std::uint64_t path{};
    const auto [end, error] = std::from_chars(fileName.data(), fileName.data() + Digits, path, 16);
    if (error != std::errc{} || end != fileName.data() + Digits || !path) return std::nullopt;

    return path;
}
}
