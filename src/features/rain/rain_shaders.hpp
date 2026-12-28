#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/rain_streaks_ps.hpp"
#include "phantom_shaders/rain_streaks_vs.hpp"

// HLSL for the rain overlay (rain.hpp), precompiled at build time (shaders/).
namespace phantom_fx::rain::shaders
{
inline constexpr Shader StreaksVertex{g_rain_streaks_vs, sizeof(g_rain_streaks_vs), "features/rain/shaders/streaks.vs.hlsl", "vs_5_0"};
inline constexpr Shader StreaksPixel{g_rain_streaks_ps, sizeof(g_rain_streaks_ps), "features/rain/shaders/streaks.ps.hlsl", "ps_5_0"};
}
