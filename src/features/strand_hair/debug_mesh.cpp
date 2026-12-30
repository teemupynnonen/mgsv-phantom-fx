// Debug OBJ writer for a strand groom; debug_mesh.hpp describes it.
#include "features/strand_hair/debug_mesh.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <fstream>
#include <ostream>

namespace phantom_fx::strand_hair
{
bool writeObj(const Groom& groom, std::ostream& out)
{
    out << "# PhantomFX strand hair groom: " << groom.strands.size() << " strands, " << groom.points.size() << " points\n";
    out << "o strand_hair\n";
    for (const auto& point : groom.points)
        out << std::format("v {:.6f} {:.6f} {:.6f}\n", point[0], point[1], point[2]);

    for (const auto& strand : groom.strands)
    {
        if (strand.pointCount < 2 || strand.firstPoint >= groom.points.size()) continue;
        const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(strand.pointCount, groom.points.size() - strand.firstPoint));
        out << 'l';
        for (std::uint32_t i = 0; i < count; ++i) out << ' ' << (strand.firstPoint + i + 1);
        out << '\n';
    }
    return static_cast<bool>(out);
}

bool writeObj(const Groom& groom, const std::filesystem::path& file) noexcept
{
    try
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        return static_cast<bool>(out) && writeObj(groom, out);
    }
    catch (...)
    {
        return false;
    }
}
}
