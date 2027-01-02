#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/terrain_parallax.hpp"
#include "phantom_shaders/terrain_sand_ds.hpp"
#include "phantom_shaders/terrain_sand_hs.hpp"
#include "phantom_shaders/terrain_sand_mask.hpp"
#include "phantom_shaders/terrain_parallax_near.hpp"

// HLSL for the ground's relief (terrain_parallax.hpp), precompiled at build time (shaders/).
namespace phantom_fx::terrain_parallax::shaders
{
inline constexpr Shader Terrain{g_terrain_parallax, sizeof(g_terrain_parallax), "features/terrain_parallax/shaders/terrain.ps.hlsl", "ps_5_0"};
inline constexpr Shader Near{g_terrain_parallax_near, sizeof(g_terrain_parallax_near), "features/terrain_parallax/shaders/terrain_near.ps.hlsl", "ps_5_0"};
inline constexpr Shader SandHull{g_terrain_sand_hs, sizeof(g_terrain_sand_hs), "features/terrain_parallax/shaders/sand.hs.hlsl", "hs_5_0"};
inline constexpr Shader SandDomain{g_terrain_sand_ds, sizeof(g_terrain_sand_ds), "features/terrain_parallax/shaders/sand.ds.hlsl", "ds_5_0"};
inline constexpr Shader SandMask{g_terrain_sand_mask, sizeof(g_terrain_sand_mask), "features/terrain_parallax/shaders/sand_mask.cs.hlsl", "cs_5_0"};
}
