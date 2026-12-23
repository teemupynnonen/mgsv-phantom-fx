// The reflections' packing for NRD's specular denoiser, when DLSS Ray Reconstruction is not denoising them
// (docs/DEVELOPMENT.md, "Ray-traced reflections and direct lighting"), over the guides PrepareDenoiseGuides made.
// The reflections go in without the surface's specular albedo, which the denoiser would blur. The map goes in as its
// light times how much it blends, with that and its travel in the denoiser's second texture (the SH's direction,
// which it filters by the light's own weights): a ray that got away counts once, and no noise is left in the blend.
#include "gi_hit_light.hlsli"
#include "NRD.hlsli"

Texture2D<float4> g_Guide_SpecularAlbedo : register(t19);
RWTexture2D<float4> g_Reflection : register(u93);
RWTexture2D<float> g_ReflectionDistance : register(u94);
RWTexture2D<float4> g_ReflectionMap : register(u98);

RWTexture2D<float> g_DenoiseViewZ : register(u111);
RWTexture2D<float4> g_ReflectionDenoiseInput : register(u112);
RWTexture2D<float4> g_ReflectionMapDenoiseBlend : register(u113); // x: how much the map blends; y: that times the rays' travel
RWTexture2D<float4> g_ReflectionMapDenoiseInput : register(u114);
RWTexture2D<float4> g_ReflectionMapDenoiseBlendOutput : register(u115);
RWTexture2D<float4> g_ReflectionDenoiseOutput : register(u116);
RWTexture2D<float4> g_ReflectionMapDenoiseOutput : register(u117);

// Past the blend's reach (reflections.hlsl, BehindTheEye), and the farthest travel worth averaging, in screens.
static const float NoTravel = 1000.0f, FarthestTravel = 4.0f;

float3 SpecularAlbedoAt(uint2 did)
{
    return max(g_Guide_SpecularAlbedo.Load(int3(did, 0)).rgb, 1e-3f);
}

[numthreads(8, 8, 1)]
void PrepareReflectionDenoise(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions)) return;

    if (g_DenoiseViewZ[did] >= GI_LIGHT_DENOISING_RANGE)
    {
        g_ReflectionDenoiseInput[did] = 0.0f;
        g_ReflectionMapDenoiseInput[did] = 0.0f;
        g_ReflectionMapDenoiseBlend[did] = 0.0f;
        return;
    }

    float4 reflection = g_Reflection[did];
    float4 reflectionMap = g_ReflectionMap[did];
    float hitDistance = g_ReflectionDistance[did];
    g_ReflectionDenoiseInput[did] = RELAX_FrontEnd_PackRadianceAndHitDist(reflection.rgb / SpecularAlbedoAt(did), hitDistance, true);
    g_ReflectionMapDenoiseInput[did] = RELAX_FrontEnd_PackRadianceAndHitDist(reflectionMap.rgb * reflectionMap.a, hitDistance, true);
    g_ReflectionMapDenoiseBlend[did] = float4(reflectionMap.a, reflectionMap.a * min(reflection.a, FarthestTravel), 0.0f, 0.0f);
}

[numthreads(8, 8, 1)]
void ApplyReflectionDenoise(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions) || g_DenoiseViewZ[did] >= GI_LIGHT_DENOISING_RANGE) return;

    float4 specularAlbedo = g_Guide_SpecularAlbedo.Load(int3(did, 0));
    // As the trace leaves a surface that reflects nothing.
    if (all(specularAlbedo.rgb < 1e-3f)) return;

    float3 reflection = RemoveNaNs(RELAX_BackEnd_UnpackRadiance(g_ReflectionDenoiseOutput[did]).rgb) * SpecularAlbedoAt(did);
    float2 blend = g_ReflectionMapDenoiseBlendOutput[did].xy;
    // The sea has no part in the game's blend (reflections.hlsl).
    bool isBlended = specularAlbedo.a > 0.0f && blend.x > 1e-3f;
    float3 mapLight = max(RemoveNaNs(NRD_SG_ExtractColor(RELAX_BackEnd_UnpackSh(g_ReflectionMapDenoiseOutput[did], 0.0f))), 0.0f);
    g_Reflection[did] = float4(reflection, isBlended ? blend.y / blend.x : NoTravel);
    g_ReflectionMap[did] = isBlended ? float4(min(mapLight / blend.x, 4.0f), saturate(blend.x)) : 0.0f;
}
