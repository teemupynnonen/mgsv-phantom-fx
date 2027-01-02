#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/strands_density.hpp"
#include "phantom_shaders/strands_density_smooth.hpp"
#include "phantom_shaders/strands_fine_ps.hpp"
#include "phantom_shaders/strands_motion_vs.hpp"
#include "phantom_shaders/strands_ps.hpp"
#include "phantom_shaders/strands_soften.hpp"
#include "phantom_shaders/strands_velocity_ps.hpp"
#include "phantom_shaders/strands_vs.hpp"

namespace phantom_fx::strand_hair::shaders
{
inline constexpr Shader Vertex{g_strands_vs, sizeof(g_strands_vs), "features/strand_hair/shaders/strands_vs.hlsl", "vs_5_0"};
inline constexpr Shader MotionVertex{g_strands_motion_vs, sizeof(g_strands_motion_vs), "features/strand_hair/shaders/strands_motion_vs.hlsl", "vs_5_0"};
inline constexpr Shader GBuffer{g_strands_ps, sizeof(g_strands_ps), "features/strand_hair/shaders/strands_ps.hlsl", "ps_5_0"};
inline constexpr Shader Fine{g_strands_fine_ps, sizeof(g_strands_fine_ps), "features/strand_hair/shaders/strands_fine_ps.hlsl", "ps_5_0"};
inline constexpr Shader Soften{g_strands_soften, sizeof(g_strands_soften), "features/strand_hair/shaders/strands_soften.cs.hlsl", "cs_5_0"};
inline constexpr Shader Velocity{g_strands_velocity_ps, sizeof(g_strands_velocity_ps), "features/strand_hair/shaders/strands_velocity_ps.hlsl", "ps_5_0"};
inline constexpr Shader Density{g_strands_density, sizeof(g_strands_density), "features/strand_hair/shaders/strands_density.cs.hlsl", "cs_5_0"};
inline constexpr Shader DensitySmooth{g_strands_density_smooth, sizeof(g_strands_density_smooth), "features/strand_hair/shaders/strands_density_smooth.cs.hlsl", "cs_5_0"};
}
