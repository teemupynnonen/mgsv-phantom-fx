#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace denoiser_compare
{
// Writes 8-bit RGB as a PNG of stored (uncompressed) deflate blocks: no zlib needed. False when it cannot write.
bool writePng(const std::string& path, int width, int height, const std::vector<std::uint8_t>& rgb);
}
