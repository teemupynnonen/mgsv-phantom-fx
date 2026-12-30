#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/strands_ps.hpp"
#include "phantom_shaders/strands_velocity_ps.hpp"
#include "phantom_shaders/strands_vs.hpp"

namespace phantom_fx::strand_hair::shaders
{
inline constexpr Shader Vertex{g_strands_vs, sizeof(g_strands_vs), "features/strand_hair/shaders/strands_vs.hlsl", "vs_5_0"};
inline constexpr Shader GBuffer{g_strands_ps, sizeof(g_strands_ps), "features/strand_hair/shaders/strands_ps.hlsl", "ps_5_0"};
inline constexpr Shader Velocity{g_strands_velocity_ps, sizeof(g_strands_velocity_ps), "features/strand_hair/shaders/strands_velocity_ps.hlsl", "ps_5_0"};
}
