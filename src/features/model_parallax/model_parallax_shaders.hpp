#pragma once

#include "d3d11_helpers.hpp"
#include "phantom_shaders/model_parallax_blin.hpp"
#include "phantom_shaders/model_parallax_decal.hpp"
#include "phantom_shaders/model_parallax_decal_orthogonal.hpp"
#include "phantom_shaders/model_parallax_layer.hpp"
#include "phantom_shaders/model_parallax_model_decal.hpp"

// HLSL for the buildings' and ground decals' relief (model_parallax.hpp), precompiled at build time (shaders/).
namespace phantom_fx::model_parallax::shaders
{
inline constexpr Shader Blin{g_model_parallax_blin, sizeof(g_model_parallax_blin), "features/model_parallax/shaders/blin.ps.hlsl", "ps_5_0"};
inline constexpr Shader Decal{g_model_parallax_decal, sizeof(g_model_parallax_decal), "features/model_parallax/shaders/decal.ps.hlsl", "ps_5_0"};
inline constexpr Shader Layer{g_model_parallax_layer, sizeof(g_model_parallax_layer), "features/model_parallax/shaders/layer.ps.hlsl", "ps_5_0"};
inline constexpr Shader ModelDecal{g_model_parallax_model_decal, sizeof(g_model_parallax_model_decal),
    "features/model_parallax/shaders/model_decal.ps.hlsl", "ps_5_0"};
inline constexpr Shader DecalOrthogonal{g_model_parallax_decal_orthogonal, sizeof(g_model_parallax_decal_orthogonal),
    "features/model_parallax/shaders/decal_orthogonal.ps.hlsl", "ps_5_0"};
}
