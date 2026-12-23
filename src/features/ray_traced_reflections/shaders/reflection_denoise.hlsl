// The reflections' packing for NRD's specular denoiser, when DLSS Ray Reconstruction is not denoising them
// (docs/DEVELOPMENT.md, "Ray-traced reflections and direct lighting"), over the guides PrepareDenoiseGuides made.
// The reflections go in without the surface's specular albedo, which the denoiser would blur. The map goes in as its
// light times how much it blends, with that and its travel in the denoiser's second texture (the SH's direction,
// which it filters by the light's own weights): a ray that got away counts once, and no noise is left in the blend.
// The forward surfaces' reflections have guides of their own, from their depth and normal targets
// (PrepareSurfaceReflectionDenoise).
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

RWTexture2D<float4> g_DenoiseMotion : register(u109);
RWTexture2D<float4> g_DenoiseNormalRoughness : register(u110);
// The forward surfaces' reflections (TraceSurfaceReflections), their guides and the denoiser's input and output.
Texture2D<float> g_SurfaceDepth : register(t26);
Texture2D<float4> g_SurfaceNormal : register(t27);
RWTexture2D<float4> g_SurfaceReflection : register(u99);
RWTexture2D<float4> g_SurfaceDenoiseInput : register(u122);
RWTexture2D<float4> g_SurfaceDenoiseOutput : register(u123);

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

static const float WaterRoughness = 0.05f; // As TraceSurfaceReflections'

[numthreads(8, 8, 1)]
void PrepareSurfaceReflectionDenoise(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions)) return;

    float depth = g_SurfaceDepth.Load(int3(did, 0));
    float4 normalRoughness = g_SurfaceNormal.Load(int3(did, 0));
    if (depth <= 0.0f || dot(normalRoughness.xyz, normalRoughness.xyz) <= 1e-8f)
    {
        g_DenoiseMotion[did] = 0.0f;
        g_DenoiseNormalRoughness[did] = NRD_FrontEnd_PackNormalAndRoughness(float3(0.0f, 0.0f, 1.0f), 1.0f, 0.0f);
        g_DenoiseViewZ[did] = GI_LIGHT_SKY_VIEW_Z;
        g_SurfaceDenoiseInput[did] = 0.0f;
        return;
    }

    const bool isWater = normalRoughness.w < 0.0f;
    if (isWater) normalRoughness.w = WaterRoughness;
    float viewZ = toLinearDepth(depth, g_Frame.nearFar.xy);
    float2 motion;
    float previousViewZ;
    CameraMotionOf(did, depth, motion, previousViewZ);

    g_DenoiseMotion[did] = float4(motion, previousViewZ - viewZ, 0.0f);
    g_DenoiseNormalRoughness[did] = NRD_FrontEnd_PackNormalAndRoughness(normalize(normalRoughness.xyz), saturate(normalRoughness.w), 0.0f);
    g_DenoiseViewZ[did] = viewZ;
    g_SurfaceDenoiseInput[did] = RELAX_FrontEnd_PackRadianceAndHitDist(g_SurfaceReflection[did].rgb, g_SurfaceReflection[did].a, true);
}

[numthreads(8, 8, 1)]
void ApplySurfaceReflectionDenoise(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions) || g_DenoiseViewZ[did] >= GI_LIGHT_DENOISING_RANGE) return;

    float hitDistance = g_SurfaceReflection[did].a;
    float3 reflection = RemoveNaNs(RELAX_BackEnd_UnpackRadiance(g_SurfaceDenoiseOutput[did]).rgb);
    g_SurfaceReflection[did] = float4(reflection, hitDistance);
}
