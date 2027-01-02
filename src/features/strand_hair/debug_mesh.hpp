#pragma once

#include "features/strand_hair/groom.hpp"

#include <filesystem>
#include <iosfwd>

// Debug copy of a groom as a Wavefront OBJ: points as vertices and each strand as a polyline.
namespace phantom_fx::strand_hair
{
bool writeObj(const Groom& groom, std::ostream& out);
bool writeObj(const Groom& groom, const std::filesystem::path& file) noexcept;
}
