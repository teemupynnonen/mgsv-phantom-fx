#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/model_parallax_blin.hpp"

// HLSL for the buildings' relief (model_parallax.hpp), precompiled at build time (shaders/).
namespace phantom_fx::model_parallax::shaders
{
inline constexpr Shader Blin{g_model_parallax_blin, sizeof(g_model_parallax_blin), "features/model_parallax/shaders/blin.ps.hlsl", "ps_5_0"};
}
