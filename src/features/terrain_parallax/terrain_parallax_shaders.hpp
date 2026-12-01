#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/terrain_parallax.hpp"
#include "phantom_shaders/terrain_parallax_near.hpp"
#include "phantom_shaders/terrain_parallax_tessellate_ds.hpp"
#include "phantom_shaders/terrain_parallax_tessellate_hs.hpp"
#include "phantom_shaders/terrain_parallax_tessellate_near_ps.hpp"
#include "phantom_shaders/terrain_parallax_tessellate_ps.hpp"

// HLSL for the ground's relief (terrain_parallax.hpp), precompiled at build time (shaders/).
namespace phantom_fx::terrain_parallax::shaders
{
inline constexpr Shader Terrain{g_terrain_parallax, sizeof(g_terrain_parallax), "features/terrain_parallax/shaders/terrain.ps.hlsl", "ps_5_0"};
inline constexpr Shader Near{g_terrain_parallax_near, sizeof(g_terrain_parallax_near), "features/terrain_parallax/shaders/terrain_near.ps.hlsl", "ps_5_0"};
// The relief as real geometry (TerrainMethod::Tessellation): the game's own terrain draws, tessellated and lifted.
inline constexpr Shader TessellateHull{g_terrain_parallax_tessellate_hs, sizeof(g_terrain_parallax_tessellate_hs),
    "features/terrain_parallax/shaders/tessellate.hs.hlsl", "hs_5_0"};
inline constexpr Shader TessellateDomain{g_terrain_parallax_tessellate_ds, sizeof(g_terrain_parallax_tessellate_ds),
    "features/terrain_parallax/shaders/tessellate.ds.hlsl", "ds_5_0"};
inline constexpr Shader TessellatePixel{g_terrain_parallax_tessellate_ps, sizeof(g_terrain_parallax_tessellate_ps),
    "features/terrain_parallax/shaders/tessellate.ps.hlsl", "ps_5_0"};
inline constexpr Shader TessellateNearPixel{g_terrain_parallax_tessellate_near_ps, sizeof(g_terrain_parallax_tessellate_near_ps),
    "features/terrain_parallax/shaders/tessellate_near.ps.hlsl", "ps_5_0"};
}
