#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/pt_add_reflections.hpp"
#include "phantom_shaders/pt_full_screen.hpp"
#include "phantom_shaders/pt_reflection_blend.hpp"

// HLSL for ray-traced reflections on Direct3D 11 (reflections.hpp), precompiled at build time (shaders/).
namespace phantom_fx::reflections::shaders
{
inline constexpr Shader AddReflections{g_pt_add_reflections, sizeof(g_pt_add_reflections), "features/ray_traced_reflections/shaders/add_reflections.cs.hlsl", "cs_5_0"};
inline constexpr Shader FullScreen{g_pt_full_screen, sizeof(g_pt_full_screen), "features/path_tracing/shaders/full_screen.vs.hlsl", "vs_5_0"};
inline constexpr Shader ReflectionBlend{g_pt_reflection_blend, sizeof(g_pt_reflection_blend), "features/ray_traced_reflections/shaders/reflection_blend.ps.hlsl", "ps_5_0"};
}
