// The light cache rays end at: NVIDIA's SHaRC (docs/DEVELOPMENT.md, "Global illumination"). The light's passes fill it
// (gi_light.hlsl, UpdateLightCache and ResolveLightCache); they and the reflections read it.
#ifndef LIGHT_CACHE_HLSLI
#define LIGHT_CACHE_HLSLI

#include "gi_hit_light.hlsli"

#define SHARC_UPDATE 1
// 32-bit keys need no 64-bit atomics, which Windows 10's own Direct3D 12 lacks.
#define HASH_GRID_COMPACT 1
// A compact key holds too little of a cell's position to find the cell one level up.
#define SHARC_BLEND_ADJACENT_LEVELS 0
#include "SharcCommon.h"

RWStructuredBuffer<uint> g_LightCache_Keys : register(u16);
RWStructuredBuffer<SharcAccumulationData> g_LightCache_Added : register(u17);
RWStructuredBuffer<SharcPackedData> g_LightCache_Light : register(u18);

SharcParameters LightCacheParameters()
{
    SharcParameters parameters;
    parameters.hashGridParameters.cameraPosition = g_Eye;
    parameters.hashGridParameters.logarithmBase = SHARC_GRID_LOGARITHM_BASE;
    parameters.hashGridParameters.sceneScale = g_Frame.lightCacheGrid.x;
    parameters.hashGridParameters.levelBias = g_Frame.lightCacheGrid.y;
    parameters.hashGridData.capacity = g_Frame.lightCache.x;
    parameters.hashGridData.hashEntriesBuffer = g_LightCache_Keys;
    parameters.radianceScale = g_Frame.lightCacheGrid.z;
    parameters.accumulationBuffer = g_LightCache_Added;
    parameters.resolvedBuffer = g_LightCache_Light;
    return parameters;
}

// How wide a cell is there: it grows with the distance from the eye, in steps of two.
float LightCacheCellSize(float3 world)
{
    HashGridParameters grid = LightCacheParameters().hashGridParameters;
    return HashGridGetVoxelSize(HashGridGetLevel(world, grid), grid);
}

SharcHitData LightCacheHit(float3 world, float3 normal)
{
    SharcHitData hit;
    hit.positionWorld = world;
    hit.normalWorld = normal;
    return hit;
}

// The diffuse light leaving a surface, every bounce included; false where the cache has none. `normal`: its triangle's,
// towards where the ray came from, so a wall's two sides have cells apart.
bool CachedLight(float3 world, float3 normal, out float3 light)
{
    light = 0.0f;
    // Without the global illumination there is no cache, and a reset frame ignores the old cells.
    if (g_Frame.lightCache.x == 0u || g_Frame.lightCacheGrid.w != 0.0f) return false;

    float3 cached = 0.0f;
    if (!SharcGetCachedRadiance(LightCacheParameters(), LightCacheHit(world, normal), cached, true)) return false;

    light = cached;
    return true;
}

// The light leaving what a bounce ray met: the cache's, or its own light worked out here where the cache has none.
float3 BounceHitLight(SceneHit hit, float3 direction, inout Random random)
{
    HitVisibility visibility = VisibilityOf(hit, direction);
    float3 world, normal, light;
    HitSurface(visibility, world, normal);
    bool isCached = CachedLight(world, normal, light);
    CountDiagnostic(GI_COUNTER_BOUNCES_CACHED, isCached);
    if (isCached) return light;

    light = HitDirectLight(world, normal, HitAlbedo(world, visibility), HitIsLeaf(visibility), random);
    if (HitFlags(visibility) & GI_GEOMETRY_EMISSIVE)
    {
        SceneTriangle t = LoadTriangle(visibility.instanceIndex, visibility.geometryIndex, visibility.primitiveIndex);
        light += DiffuseRayEmission(visibility, EmissionAt(t, visibility.barycentrics));
    }

    return light;
}

#endif
