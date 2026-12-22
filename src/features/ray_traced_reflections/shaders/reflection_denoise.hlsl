// The reflections' packing for NRD's specular denoiser, when DLSS Ray Reconstruction is not denoising them
// (docs/DEVELOPMENT.md, "Ray-traced reflections and direct lighting"): the reflections and their map with their
// hit distances, over the guides PrepareDenoiseGuides made. ApplyReflectionDenoise puts the denoised light back
// into the game's textures, keeping the rays' travel and fade in alpha. The forward surfaces' reflections have
// guides of their own, from their depth and normal targets (PrepareSurfaceReflectionDenoise).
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
RWTexture2D<float4> g_DenoiseMotion : register(u109);
RWTexture2D<float4> g_DenoiseNormalRoughness : register(u110);
RWTexture2D<float4> g_ReflectionDenoiseOutput : register(u116);
RWTexture2D<float4> g_ReflectionMapDenoiseOutput : register(u117);
// The forward surfaces' reflections (TraceSurfaceReflections), their guides and the denoiser's input and output.
Texture2D<float> g_SurfaceDepth : register(t26);
Texture2D<float4> g_SurfaceNormal : register(t27);
RWTexture2D<float4> g_SurfaceReflection : register(u99);
RWTexture2D<float4> g_SurfaceDenoiseInput : register(u122);
RWTexture2D<float4> g_SurfaceDenoiseOutput : register(u123);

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
