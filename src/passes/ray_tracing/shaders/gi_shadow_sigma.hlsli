// Bindings for the sun's ray-traced shadows on NVIDIA's NRD SIGMA shadow denoiser path (gi_shadow.hlsl;
// shadow_denoiser.hpp). The trace writes the penumbra input and guides, and UnpackShadow turns its packed
// output into what the sun pass reads.
#ifndef GI_SHADOW_SIGMA_HLSLI
#define GI_SHADOW_SIGMA_HLSLI

#include "gi_shadow.hlsli"

RWTexture2D<float> g_Shadow_Penumbra : register(u80);         // NRD's IN_PENUMBRA: SIGMA_FrontEnd_PackPenumbra (lit >= NRD_FP16_MAX, 0 backfaced)
RWTexture2D<float> g_Shadow_ViewZ : register(u81);            // NRD's IN_VIEWZ: linear view depth
RWTexture2D<float> g_Shadow_LastViewZ : register(u82);        // g_Shadow_ViewZ as the last frame wrote it (moving meshes' motion)
RWTexture2D<float4> g_Shadow_Motion : register(u83);          // NRD's IN_MV: the last frame's uv minus this one's, and view z's change
RWTexture2D<float4> g_Shadow_NormalRoughness : register(u84); // NRD's IN_NORMAL_ROUGHNESS: NRD_FrontEnd_PackNormalAndRoughness
RWTexture2D<float> g_Shadow_Denoised : register(u85);         // NRD's OUT_SHADOW_TRANSLUCENCY: packed shadow (square root)
RWTexture2D<float> g_Shadow_Output : register(u88);           // What the sun pass reads: 1 where the sun reaches

#endif
