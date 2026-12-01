#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/terrain_parallax.hpp"
#include "phantom_shaders/terrain_parallax_near.hpp"
#include "phantom_shaders/terrain_parallax_relief_depth.hpp"
#include "phantom_shaders/ui_redirect_whole_target.hpp"

// HLSL for the ground's relief (terrain_parallax.hpp), precompiled at build time (shaders/).
namespace phantom_fx::terrain_parallax::shaders
{
inline constexpr Shader Terrain{g_terrain_parallax, sizeof(g_terrain_parallax), "features/terrain_parallax/shaders/terrain.ps.hlsl", "ps_5_0"};
inline constexpr Shader Near{g_terrain_parallax_near, sizeof(g_terrain_parallax_near), "features/terrain_parallax/shaders/terrain_near.ps.hlsl", "ps_5_0"};
inline constexpr Shader ReliefDepth{g_terrain_parallax_relief_depth, sizeof(g_terrain_parallax_relief_depth),
    "features/terrain_parallax/shaders/relief_depth.ps.hlsl", "ps_5_0"};
// The shared triangle over the whole target (passes/shaders), for the relief's depth.
inline constexpr Shader WholeTarget{g_ui_redirect_whole_target, sizeof(g_ui_redirect_whole_target), "passes/shaders/ui_redirect_whole_target.vs.hlsl", "vs_5_0"};
}
