#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/pt_full_screen.hpp"
#include "phantom_shaders/rain_puddle_reflections.hpp"
#include "phantom_shaders/rain_puddles.hpp"
#include "phantom_shaders/rain_streaks_ps.hpp"
#include "phantom_shaders/rain_streaks_vs.hpp"

// HLSL for the rain (rain.hpp, puddles.hpp), precompiled at build time (shaders/).
namespace phantom_fx::rain::shaders
{
inline constexpr Shader StreaksVertex{g_rain_streaks_vs, sizeof(g_rain_streaks_vs), "features/rain/shaders/streaks.vs.hlsl", "vs_5_0"};
inline constexpr Shader StreaksPixel{g_rain_streaks_ps, sizeof(g_rain_streaks_ps), "features/rain/shaders/streaks.ps.hlsl", "ps_5_0"};
inline constexpr Shader FullScreen{g_pt_full_screen, sizeof(g_pt_full_screen), "passes/shaders/full_screen.vs.hlsl", "vs_5_0"};
inline constexpr Shader Puddles{g_rain_puddles, sizeof(g_rain_puddles), "features/rain/shaders/puddles.ps.hlsl", "ps_5_0"};
inline constexpr Shader PuddleReflections{g_rain_puddle_reflections, sizeof(g_rain_puddle_reflections),
    "features/rain/shaders/puddle_reflections.ps.hlsl", "ps_5_0"};
}
