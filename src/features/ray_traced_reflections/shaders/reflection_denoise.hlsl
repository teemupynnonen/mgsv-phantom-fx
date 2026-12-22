// The reflections' packing for NRD's specular denoiser, when DLSS Ray Reconstruction is not denoising them
// (docs/DEVELOPMENT.md, "Ray-traced reflections and direct lighting"): the reflections and their map with their
// hit distances, over the guides PrepareDenoiseGuides made. ApplyReflectionDenoise puts the denoised light back
// into the game's textures, keeping the rays' travel and fade in alpha.
#include "gi_hit_light.hlsli"
#include "NRD.hlsli"

RWTexture2D<float4> g_Reflection : register(u93);
RWTexture2D<float> g_ReflectionDistance : register(u94);
RWTexture2D<float4> g_ReflectionMap : register(u98);

RWTexture2D<float> g_DenoiseViewZ : register(u111);
RWTexture2D<float4> g_ReflectionDenoiseInput : register(u112);
RWTexture2D<float> g_ReflectionTravel : register(u113);
RWTexture2D<float4> g_ReflectionMapDenoiseInput : register(u114);
RWTexture2D<float> g_ReflectionMapTravel : register(u115);
RWTexture2D<float4> g_ReflectionDenoiseOutput : register(u116);
RWTexture2D<float4> g_ReflectionMapDenoiseOutput : register(u117);

[numthreads(8, 8, 1)]
void PrepareReflectionDenoise(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions)) return;

    float4 reflection = g_Reflection[did];
    float4 reflectionMap = g_ReflectionMap[did];
    g_ReflectionTravel[did] = reflection.a;
    g_ReflectionMapTravel[did] = reflectionMap.a;
    if (g_DenoiseViewZ[did] >= GI_LIGHT_DENOISING_RANGE)
    {
        g_ReflectionDenoiseInput[did] = 0.0f;
        g_ReflectionMapDenoiseInput[did] = 0.0f;
        return;
    }

    float hitDistance = g_ReflectionDistance[did];
    g_ReflectionDenoiseInput[did] = RELAX_FrontEnd_PackRadianceAndHitDist(reflection.rgb, hitDistance, true);
    g_ReflectionMapDenoiseInput[did] = RELAX_FrontEnd_PackRadianceAndHitDist(reflectionMap.rgb, hitDistance, true);
}

[numthreads(8, 8, 1)]
void ApplyReflectionDenoise(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions) || g_DenoiseViewZ[did] >= GI_LIGHT_DENOISING_RANGE) return;

    float3 reflection = RemoveNaNs(RELAX_BackEnd_UnpackRadiance(g_ReflectionDenoiseOutput[did]).rgb);
    float3 reflectionMap = min(RemoveNaNs(RELAX_BackEnd_UnpackRadiance(g_ReflectionMapDenoiseOutput[did]).rgb), 4.0f);
    g_Reflection[did] = float4(reflection, g_ReflectionTravel[did]);
    g_ReflectionMap[did] = float4(reflectionMap, g_ReflectionMapTravel[did]);
}
