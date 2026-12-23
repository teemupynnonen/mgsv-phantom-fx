#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/pt_add_lamp_light.hpp"
#include "phantom_shaders/pt_full_screen.hpp"
#include "phantom_shaders/pt_mask_copy.hpp"

// HLSL for direct lighting on Direct3D 11 (direct_lighting.hpp), precompiled at build time (shaders/).
namespace phantom_fx::direct_lighting::shaders
{
inline constexpr Shader FullScreen{g_pt_full_screen, sizeof(g_pt_full_screen), "features/path_tracing/shaders/full_screen.vs.hlsl", "vs_5_0"};
inline constexpr Shader AddLampLight{g_pt_add_lamp_light, sizeof(g_pt_add_lamp_light), "features/direct_lighting/shaders/add_lamp_light.ps.hlsl", "ps_5_0"};
inline constexpr Shader MaskCopy{g_pt_mask_copy, sizeof(g_pt_mask_copy), "features/direct_lighting/shaders/mask_copy.cs.hlsl", "cs_5_0"};
}
