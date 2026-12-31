// The global illumination's indirect light (docs/DEVELOPMENT.md, "Global illumination"), as path tracers
// with a radiance cache work it out:
// - Rays from each pixel of a grid half the render size each way (1, 2 or 4, the ray quality, twice on
//   foliage), from one render pixel of its 2 x 2 chosen by depth and kept on its surface (PickOf),
//   cosine-weighted from the surface the depth buffer gives (TraceLight).
// - Where it hits, the hit is lit afresh every frame: a shadow ray to a point of the sun's disc, and
//   one to a point or spot light picked in proportion to its light there (weighted reservoir
//   sampling). Its bounce ray takes the sky's light where it gets away, and otherwise the light of the
//   surface it reaches from a world-space radiance cache, NVIDIA's SHaRC (light_cache.hlsli). A few paths
//   of their own fill it before the rays (UpdateLightCache, ResolveLightCache). It ends the path: its lag
//   and coarseness come after a bounce, or some cells away (TraceLight), not in the light a pixel sees first.
// - Foliage's light mostly from cells in the world that keep it over the frames (RememberFoliageLight).
// - NVIDIA's RELAX denoiser in its spherical harmonics form (gi_denoiser.cpp) at the same grid, given the
//   motion without the upscaler's jitter and the game's foliage as strands, then the render size from the four light pixels around each render pixel, weighed by how alike their surfaces
//   are and resolved against the render pixel's own normal (CompositeLight).
// - With DLSS Ray Reconstruction, which denoises the image itself and asks for samples apart at every
//   render pixel, the grid is the render size, a ray a pixel, and the light goes out as the rays found it,
//   without the denoiser or the foliage memory (PerRenderPixel).
//
// Where it deviates from a path tracer, and why:
// - A hit's albedo is the G-buffer's where the hit is on screen; otherwise the game's albedo texture
//   for a model's mesh (taken from its G-buffer draw, engine_scene.hpp), and the mesh's mean albedo,
//   learnt from the screen (LearnAlbedo), for the rest.
// - The lights are the sun and the sky, as the game's own sky light gives them, and the frame's point
//   and spot lights; with path tracing also its self-lit meshes (SampledEmitterLight). Specular light is
//   left out of the cache: the game keeps its own, and path tracing's rays bring theirs.
// - Rays from a surface skip copies of it just above (gi_common.hlsli, "Copies of a surface").
#include "light_cache.hlsli"
#include "NRD.hlsli"

// ---- Bindings, after gi_common.hlsli's and light_cache.hlsli's ----

RWTexture2D<float> g_Light_ViewZ : register(u7);            // The denoiser's guides: NRD's IN_VIEWZ,
RWTexture2D<float4> g_Light_NormalRoughness : register(u8); // IN_NORMAL_ROUGHNESS,
RWTexture2D<float> g_Light_LastViewZ : register(u30);       // g_Light_ViewZ as the last frame wrote it (PrepareGuides)
RWTexture2D<uint> g_Light_Pick : register(u35);             // Which render pixel of its 2 x 2 each light pixel's sample is from (PickOf)
RWTexture2D<unorm float4> g_Light_Validation : register(u36); // NRD's validation layer (OUT_VALIDATION), with its debug view (unorm: read as a UAV)
RWTexture2D<float4> g_Light_Motion : register(u9);          // IN_MV: the last frame's uv minus this one's, and view z's change
RWTexture2D<float4> g_Light_Noisy[2] : register(u10);       // u10, u11: NRD's IN_DIFF_SH0 and SH1
RWTexture2D<float4> g_Light_Denoised[2] : register(u12);    // u12, u13: NRD's OUT_DIFF_SH0 and SH1
RWTexture2D<float4> g_Light_Partial : register(u14);        // The rays' light: rgb; w their hit distance
RWTexture2D<uint2> g_Light_Path : register(u15);            // x the light's direction (packNormal); y the luminance it weighs (asuint)
// The hits TraceLight hands to ShadeLightHits (GI_COUNTER_SHADED_HITS), a light pixel's worth of room a queue: the hit
// (PackVisibility), and its light pixel's index (LIGHT_HIT_PIXEL_BITS) and the pixel's rays less one.
RWStructuredBuffer<float4> g_Light_Hits : register(u37);
RWStructuredBuffer<uint> g_Light_HitPixels : register(u38);

#define LIGHT_HIT_PIXEL_BITS 26u

// The hit distance the denoiser gets for a ray that reaches the sky.
#define MISS_DISTANCE 1000.0f

// ---- The game's frame and the light's grid ----

uint2 LightSize()
{
    return g_Frame.lightLayout.xy;
}

// For DLSS Ray Reconstruction: a light pixel is a render pixel, and nothing is denoised here.
bool PerRenderPixel()
{
    return g_Frame.reconstruction.x != 0u;
}

// Render pixel `index` (x + 2 y) of a light pixel's 2 x 2; the light pixel itself per render pixel.
uint2 RenderPixelAt(uint2 lightPixel, uint index)
{
    if (PerRenderPixel()) return lightPixel;

    return min(lightPixel * 2 + uint2(index & 1u, index >> 1), g_BufferDimensions - 1);
}

// A light pixel's depth pick of its 2 x 2 (RenderPixelAt): the nearest of the four on light pixels of one
// checkerboard colour, the farthest on the other, as half-resolution effects downsample depth. With the top
// left, a wire, a fence or a grass blade under a pixel wide had it one frame and what lay behind the next as
// the upscaler's jitter moved them, and the denoiser started their light over every frame, the camera still
// (2026-10-25).
uint DepthPickOf(uint2 lightPixel)
{
    bool nearest = ((lightPixel.x + lightPixel.y) & 1u) == 0u;
    uint chosen = 0;
    float chosenDepth = g_Depth.Load(int3(RenderPixelAt(lightPixel, 0), 0));
    for (uint i = 1; i < 4; ++i)
    {
        float depth = g_Depth.Load(int3(RenderPixelAt(lightPixel, i), 0));
        // Reversed Z: the nearer, the greater.
        if (nearest ? depth > chosenDepth : depth < chosenDepth)
        {
            chosen = i;
            chosenDepth = depth;
        }
    }

    return chosen;
}

// The render pixel a light pixel's sample is from this frame, as PrepareGuides chose it (PickOf).
uint2 RenderPixelOf(uint2 lightPixel)
{
    if (PerRenderPixel()) return lightPixel;

    return RenderPixelAt(lightPixel, g_Light_Pick[lightPixel]);
}

// ---- Utilities ----

[numthreads(1, 1, 1)]
void ClearCounters()
{
    for (uint counter = 0; counter < GI_COUNTER_COUNT; ++counter) g_Counters[counter] = 0;
}

// g_Dispatch: x counter, y threads (or tiles) a group handles, z argument slot, w a second counter to add.
[numthreads(1, 1, 1)]
void GenerateDispatch()
{
    uint count = g_Counters[g_Dispatch.x];
    if (g_Dispatch.w != GI_COUNTER_NONE) count += g_Counters[g_Dispatch.w];
    g_DispatchArgs[g_Dispatch.z] = uint4((count + g_Dispatch.y - 1) / g_Dispatch.y, 1, 1, 0);
}

// ---- The light's rays ----

// How far a still render pixel's surface lies from what the light grid held where it was last frame, in
// relative view depth; 1 where that cannot be told (the sky, a moving mesh, off screen last frame).
float LastFrameMismatch(uint2 pixel)
{
    float depth = g_Depth.Load(int3(pixel, 0));
    float3 encoded = g_Normal.Load(int3(pixel, 0)).xyz;
    float2 moved;
    if (depth <= 0.0f || dot(encoded, encoded) == 0.0f || ObjectMotion(int2(pixel), moved)) return 1.0f;

    float2 motion;
    float previousViewZ;
    CameraMotionOf(pixel, depth, motion, previousViewZ);
    float2 lastUv = (pixel + 0.5f) / g_BufferDimensions + motion;
    if (any(lastUv <= 0.0f) || any(lastUv >= 1.0f)) return 1.0f;

    float lastViewZ = g_Light_LastViewZ[min(uint2(lastUv * LightSize()), LightSize() - 1)];
    return abs(lastViewZ - previousViewZ) / max(previousViewZ, 1e-4f);
}

// Which render pixel of its 2 x 2 (RenderPixelAt) a light pixel takes its sample from: the depth pick,
// unless its surface is not the one the light grid held there last frame; then the one whose surface is,
// if one is. As the upscaler's jitter moved an edge across a 2 x 2, the depth pick went from one side of
// it to the other, and the denoiser started the light over there every frame, the camera still: about
// five times the young history in grass (2026-10-29). 3% passes slopes across a 2 x 2 and catches an
// edge's foreground against its background. Against the 2 x 2 light pixels around where it was, as NRD's
// own test takes them, it looked worse in game. A moving mesh keeps the depth pick.
uint PickOf(uint2 lightPixel)
{
    const float threshold = 0.03f;
    uint pick = DepthPickOf(lightPixel);
    uint2 depthPick = RenderPixelAt(lightPixel, pick);
    float2 moved;
    if (ObjectMotion(int2(depthPick), moved) || LastFrameMismatch(depthPick) < threshold) return pick;

    float best = threshold;
    for (uint i = 0; i < 4; ++i)
    {
        float mismatch = LastFrameMismatch(RenderPixelAt(lightPixel, i));
        if (mismatch < best)
        {
            best = mismatch;
            pick = i;
        }
    }

    return pick;
}

// The denoiser's guides for each light pixel: its view depth (the sky's beyond the denoising range), its
// normal and material (foliage's or not), and where it was on screen last frame, without the upscaler's
// jitter: the camera's motion, or a moving mesh's from the game's velocity, with the view depth's change by
// the camera's.
[numthreads(8, 8, 1)]
void PrepareGuides(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= LightSize())) return;

    uint pick = PickOf(did);
    g_Light_Pick[did] = pick;
    uint2 pixel = RenderPixelAt(did, pick);
    float depth = g_Depth.Load(int3(pixel, 0));
    float4 packedNormal = g_Normal.Load(int3(pixel, 0));
    float3 encoded = packedNormal.xyz;
    if (depth <= 0.0f || dot(encoded, encoded) == 0.0f)
    {
        g_Light_ViewZ[did] = GI_LIGHT_SKY_VIEW_Z;
        g_Light_NormalRoughness[did] = NRD_FrontEnd_PackNormalAndRoughness(float3(0.0f, 0.0f, 1.0f), 1.0f, 0.0f);
        g_Light_Motion[did] = 0.0f;
        return;
    }

    float viewZ = toLinearDepth(depth, g_NearFar);
    float2 motion;
    float previousViewZ;
    CameraMotionOf(pixel, depth, motion, previousViewZ);

    // NRD takes the motion without the jitter, as its projections (denoiserCamera in gi_renderer.cpp); the
    // game's velocity runs from this frame's jittered place to the last frame's unjittered one.
    float2 moved;
    bool movingMesh = ObjectMotion(int2(pixel), moved);
    if (movingMesh) motion = JitterUv(g_Frame.jitter.xy) - moved / g_BufferDimensions;

    // A moving mesh's view depth last frame: the last frame's where it was, when that lies within 10% of its own
    // now; else as if it stood still, which takes it as new where it was something else. As if it stood still
    // always, the change was off by the camera's movement where the camera follows it, as it does the player:
    // a few percent a frame, past NRD's 1%, and the player's light started over every frame (2026-10-25).
    float depthChange = previousViewZ - viewZ;
    if (movingMesh)
    {
        float2 lastUv = (did + 0.5f) / LightSize() + motion;
        if (all(lastUv > 0.0f) && all(lastUv < 1.0f))
        {
            float lastViewZ = g_Light_LastViewZ[min(uint2(lastUv * LightSize()), LightSize() - 1)];
            if (abs(lastViewZ - viewZ) < 0.1f * viewZ) depthChange = lastViewZ - viewZ;
        }
    }

    bool foliage = packedNormal.w < 0.5f;
    CountDiagnostic(GI_COUNTER_FOLIAGE, foliage);
    g_Light_ViewZ[did] = viewZ;
    g_Light_NormalRoughness[did] = NRD_FrontEnd_PackNormalAndRoughness(DecodeNormal(packedNormal), 1.0f, foliage ? GI_LIGHT_FOLIAGE_MATERIAL : 0.0f);
    g_Light_Motion[did] = float4(motion, depthChange, 0.0f);
}

// A first hit lit afresh: its own light from the sun and a light, and its bounce, the sky's light or that of what it
// reaches.
float3 ShadeLightHit(HitVisibility visibility, inout Random random)
{
    float3 direction = visibility.direction;
    HitMaterial material = HitMaterialOf(visibility, 0.0f, true);
    float3 hitWorld = material.world, hitNormal = material.geometric, albedo = material.albedo;
    float3 hitOrigin = LiftOffTriangle(hitWorld, hitNormal);
    float tolerance = CopyTolerance(hitWorld);
    float3 light = DiffuseRayEmission(visibility, material.emission);
    // Raw glow strength here matches the cache cells, so a distant first hit does not change brightness when its cell takes over.
    if (!(g_Frame.lightRays.w & 2u)) light += HitOwnLight(material, -direction, hitOrigin, tolerance, random, false);
    MaxDiagnostic(GI_COUNTER_MAX_ALBEDO, albedo);
    MaxDiagnostic(GI_COUNTER_MAX_DIRECT, light);

    // The Lambert BRDF over the cosine-weighted pdf is the albedo.
    float weight;
    float3 side = BounceSide(hitNormal, material.isLeaf, random, weight);
    if (g_Frame.lightRays.w & 1u) return light;

    float3 bounceDirection = mapToCosineHemisphere(random.rand2(), side);
    float3 bounceOrigin = all(side == hitNormal) ? hitOrigin : LiftOffTriangle(hitWorld, side);
    SceneHit bounce = TraceFromSurface(bounceOrigin, side, tolerance, bounceDirection, LightRayReach());
    CountDiagnostic(GI_COUNTER_BOUNCE_HITS, bounce.hit);
    float3 throughput = albedo * weight;
    return light + throughput * (bounce.hit ? BounceHitLight(bounce, bounceDirection, random) : SkyRadiance(bounceDirection));
}

// A slot of g_Light_Hits in `queue` for each lane that asks, one counter add a wave and queue. A wave's lanes can ask for
// different queues, so each queue counts its own. The lanes are counted before the first lane's branch: inside it, it is
// the only lane.
uint AppendLightHit(uint queue)
{
    uint slot = 0;
    [unroll]
    for (uint each = 0; each < LIGHT_HIT_QUEUES; ++each)
    {
        bool isAsked = queue == each;
        uint count = WaveActiveCountBits(isAsked), before = WavePrefixCountBits(isAsked), first = 0;
        if (WaveIsFirstLane() && count > 0u) InterlockedAdd(g_Counters[GI_COUNTER_SHADED_HITS + each], count, first);
        first = WaveReadLaneFirst(first);
        if (isAsked) slot = each * g_Frame.lightLayout.z + first + before;
    }

    return slot;
}

// A light pixel's rays (the ray quality, 1, 2 or 4, twice on foliage). Where a ray gets away, or its hit takes its cell's
// light, its light is known here. The first hits to light afresh, one a queue, are handed to ShadeLightHits, which runs those
// of every light pixel in full waves: about two thirds of the light pixels hit nothing near, and a wave that lit its few hits
// here ran its shadow rays and bounce with the rest of its lanes idle. A light pixel's hits past the queues are lit here
// (ShadeLightHit). Their light is averaged; their directions, weighed by it, give the denoiser's spherical harmonics
// (shorter than 1 where the rays' light spreads).
[numthreads(8, 8, 1)]
void TraceLight(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= LightSize())) return;

    uint2 pixel = RenderPixelOf(did);
    float depth = g_Depth.Load(int3(pixel, 0));
    float3 encoded = g_Normal.Load(int3(pixel, 0)).xyz;
    if (depth <= 0.0f || dot(encoded, encoded) == 0.0f)
    {
        g_Light_Partial[did] = 0.0f;
        g_Light_Path[did] = 0u;
        return;
    }

    float3 normal = DecodeNormal(float4(encoded, 0.0f));
    float3 world = DepthPosition(pixel, depth);
    Random random = MakeRandom(did.x + did.y * LightSize().x, g_FrameIndex);
    PixelSurface surface = PixelSurfaceAt(pixel, world, normal);
    float3 origin;
    float surfaceTolerance;
    PixelRayStart(surface, surface.normal, origin, surfaceTolerance);
    uint rays = clamp(g_Frame.lightRays.x, 1u, 4u);
    // Foliage (the normals' alpha under a half, PrepareGuides) takes twice: swaying and thin, it restarts its
    // denoiser history every few frames, so its light is mostly the frame's rays; shaded grass boiled (2026-10-25).
    if (g_Normal.Load(int3(pixel, 0)).w < 0.5f) rays *= 2u;
    float3 total = 0.0f, weightedDirection = 0.0f, firstDirection = 0.0f;
    float totalLuminance = 0.0f, totalDistance = 0.0f;
    uint lightIndex = did.x + did.y * LightSize().x;
    uint handedOff = 0;
    for (uint ray = 0; ray < rays; ++ray)
    {
        float3 direction = MirrorAboveSurface(mapToCosineHemisphere(random.rand2(), normal), surface.normal);
        if (ray == 0) firstDirection = direction;
        SceneHit hit = TraceFromSurface(origin, surface.normal, surfaceTolerance, direction, LightRayReach());
        CountDiagnostic(GI_COUNTER_HITS, hit.hit);
        CountDiagnostic(GI_COUNTER_NEAR_HITS, hit.hit && hit.distance < 0.25f);
        float3 light;
        // Sunk under the terrain, a ray heading down meets the game's ground just below, which the scene lacks: it passed under
        // the one-sided terrain into the sky, and lit a prone arm's underside above the open ground (a debug case, 2026-11-05).
        // Its distance is how deep the surface is sunk, the ground's distance as near as it is known. Only a miss heading down
        // reads the terrain: read for every pixel, it cost 0.05 ms at 4K.
        float sunkDepth = !hit.hit && direction.y < 0.0f ? SunkUnderTerrain(surface) : 0.0f;
        if (sunkDepth > 0.0f)
        {
            light = 0.0f;
            totalDistance += sunkDepth;
        }
        else if (!hit.hit)
        {
            light = SkyRadiance(direction);
            totalDistance += MISS_DISTANCE;
        }
        else
        {
            HitVisibility visibility = VisibilityOf(hit, direction);
            // A distant hit takes the light leaving its cell, which holds what its own rays would find (the sun, the sky, the lights, and its
            // bounce): about four rays fewer. Not a self-lit mesh (its light is its own). "Distant" is counted in the hit's own cells, not metres:
            // the cell's average only blurs the light by a cell over the ray's length, so a hit a few cells away loses nothing a ray would
            // show, near the eye (small cells) as well as far from it, where a fixed distance took too few hits to matter.
            if (g_Frame.lightRays.z > 0u && hit.distance >= float(g_Frame.lightRays.z) * LightCacheCellSize(origin + hit.distance * direction) &&
                !(HitFlags(visibility) & GI_GEOMETRY_EMISSIVE))
            {
                float3 hitWorld, hitNormal;
                HitSurface(visibility, hitWorld, hitNormal);
                if (CachedLight(hitWorld, hitNormal, light))
                {
                    CountDiagnostic(GI_COUNTER_CACHED_HITS, true);
                    MaxDiagnostic(GI_COUNTER_MAX_DIRECT, light);
                    totalDistance += hit.distance;
                    total += light;
                    float cachedLuminance = luminance(light);
                    weightedDirection += cachedLuminance * direction;
                    totalLuminance += cachedLuminance;
                    continue;
                }
            }

            totalDistance += hit.distance;
            if (handedOff < LIGHT_HIT_QUEUES)
            {
                uint slot = AppendLightHit(handedOff);
                g_Light_Hits[slot] = PackVisibility(visibility);
                g_Light_HitPixels[slot] = lightIndex | ((rays - 1u) << LIGHT_HIT_PIXEL_BITS);
                ++handedOff;
                continue;
            }

            light = ShadeLightHit(visibility, random);
        }

        total += light;
        float rayLuminance = luminance(light);
        weightedDirection += rayLuminance * direction;
        totalLuminance += rayLuminance;
    }

    // The self-lit meshes' light on the pixel's own surface, which its rays would rarely meet.
    total += rays * SampledEmitterLight(world, normal, origin, surfaceTolerance, random);

    // ShadeLightHits weighs the handed-off rays' directions against these rays'.
    g_Light_Partial[did] = float4(total / rays, totalDistance / rays);
    g_Light_Path[did] = uint2(packNormal(totalLuminance > 0.0f ? weightedDirection / totalLuminance : firstDirection), asuint(totalLuminance));
}

// A queue (g_Dispatch.x) of the hits TraceLight handed off, lit afresh (ShadeLightHit), each added to its light pixel's light
// and direction. A light pixel has one hit a queue at most, so nothing else writes its light here.
[numthreads(64, 1, 1)]
void ShadeLightHits(uint did : SV_DispatchThreadID)
{
    uint queue = g_Dispatch.x;
    if (did >= g_Counters[GI_COUNTER_SHADED_HITS + queue]) return;

    uint slot = queue * g_Frame.lightLayout.z + did;
    uint packed = g_Light_HitPixels[slot];
    uint lightIndex = packed & ((1u << LIGHT_HIT_PIXEL_BITS) - 1u);
    uint rays = (packed >> LIGHT_HIT_PIXEL_BITS) + 1u;
    uint2 lightPixel = uint2(lightIndex % LightSize().x, lightIndex / LightSize().x);
    HitVisibility visibility = UnpackVisibility(g_Light_Hits[slot]);
    Random random = MakeRandom(lightIndex ^ 0x7F4A7C15u ^ (queue * 0x9E3779B9u), g_FrameIndex);
    float3 light = ShadeLightHit(visibility, random);

    float4 partial = g_Light_Partial[lightPixel];
    g_Light_Partial[lightPixel] = float4(partial.rgb + light / rays, partial.w);
    uint2 path = g_Light_Path[lightPixel];
    float rayLuminance = luminance(light), otherLuminance = asfloat(path.y);
    if (rayLuminance > 0.0f)
    {
        float weight = otherLuminance + rayLuminance;
        g_Light_Path[lightPixel] = uint2(packNormal((otherLuminance * unpackNormal(path.x) + rayLuminance * visibility.direction) / weight), asuint(weight));
    }
}

// Teaches each mesh its mean albedo from the screen: a ray from the camera finds which mesh a pixel
// shows. One light pixel of each 16 x 16 a frame, moving over them; counts stop at 4096, so a mesh's
// albedo settles.
[numthreads(64, 1, 1)]
void LearnAlbedo(uint did : SV_DispatchThreadID)
{
    uint2 tiles = (LightSize() + 15) / 16;
    if (did >= tiles.x * tiles.y) return;

    uint2 jitter = min(uint2(CalculateHaltonSequence(g_FrameIndex) * 16.0f), 15u);
    uint2 lightPixel = uint2(did % tiles.x, did / tiles.x) * 16 + jitter;
    if (any(lightPixel >= LightSize())) return;

    uint2 seed = RenderPixelOf(lightPixel);
    float depth = g_Depth.Load(int3(seed, 0));
    if (depth <= 0.0f) return;

    float3 world = DepthPosition(seed, depth);
    float3 offset = world - g_Eye;
    float seedDistance = sqrt(dot(offset, offset));
    SceneHit hit = TraceClosest(g_Eye, offset / seedDistance, 1.05f * seedDistance + 0.5f);
    if (!hit.hit || abs(hit.distance - seedDistance) > 0.03f * seedDistance + 0.05f) return;

    uint row = FirstGeometry(g_Instances[hit.instance]) + hit.geometry;
    if (g_GeometryAlbedo[row].w >= 4096) return;

    uint3 albedo = uint3(round(saturate(g_Albedo.Load(int3(seed, 0)).rgb) * 255.0f));
    InterlockedAdd(g_GeometryAlbedo[row].x, albedo.x);
    InterlockedAdd(g_GeometryAlbedo[row].y, albedo.y);
    InterlockedAdd(g_GeometryAlbedo[row].z, albedo.z);
    InterlockedAdd(g_GeometryAlbedo[row].w, 1);
}

// ---- The light cache ----

// The hits a path lights at most: SHaRC ends most at their second or third, in a cell that has light.
#define LIGHT_CACHE_PATH_HITS 4u
// The most light a hit brings its cell, so a frame's sum fits SHaRC's 32 bits: ten times the sun's.
#define LIGHT_CACHE_BRIGHTEST 200.0f

// SHaRC's update: a path from one light pixel of each lightCache.w x lightCache.w block, another every frame. Each hit
// brings its cell its own light and what the path finds after it.
[numthreads(8, 8, 1)]
void UpdateLightCache(uint2 did : SV_DispatchThreadID)
{
    uint2 block = did * g_Frame.lightCache.w;
    if (any(block >= LightSize())) return;

    // Apart from TraceLight's rays from the same pixels.
    Random random = MakeRandom((did.x + did.y * LightSize().x) ^ 0x9E3779B9u, g_FrameIndex);
    uint2 lightPixel = min(block + uint2(random.rand2() * g_Frame.lightCache.w), LightSize() - 1);
    uint2 pixel = RenderPixelOf(lightPixel);
    float depth = g_Depth.Load(int3(pixel, 0));
    float3 encoded = g_Normal.Load(int3(pixel, 0)).xyz;
    if (depth <= 0.0f || dot(encoded, encoded) == 0.0f) return;

    float3 pixelNormal = DecodeNormal(float4(encoded, 0.0f));
    PixelSurface surface = PixelSurfaceAt(pixel, DepthPosition(pixel, depth), pixelNormal);
    float3 normal = surface.normal, origin;
    float tolerance;
    PixelRayStart(surface, normal, origin, tolerance);
    float3 direction = MirrorAboveSurface(mapToCosineHemisphere(random.rand2(), pixelNormal), normal);

    SharcParameters cache = LightCacheParameters();
    SharcState path;
    SharcInit(path);
    for (uint i = 0; i < LIGHT_CACHE_PATH_HITS; ++i)
    {
        SceneHit hit = TraceFromSurface(origin, normal, tolerance, direction, LightRayReach());
        if (!hit.hit)
        {
            SharcUpdateMiss(cache, path, SkyRadiance(direction));
            return;
        }

        HitVisibility visibility = VisibilityOf(hit, direction);
        HitMaterial material = HitMaterialOf(visibility, 0.0f, true);
        origin = LiftOffTriangle(material.world, material.geometric);
        tolerance = CopyTolerance(material.world);
        // Raw glow strength: the cache holds light before the exposure.
        float3 light = DiffuseRayEmission(visibility, material.emission) + HitOwnLight(material, -direction, origin, tolerance, random, false);
        CountDiagnostic(GI_COUNTER_CACHE_HITS_LIT, true);
        if (!SharcUpdateHit(cache, path, LightCacheHit(material.world, material.geometric), min(RemoveNaNs(light), LIGHT_CACHE_BRIGHTEST), random.rand()))
            return;

        // The Lambert BRDF over the cosine-weighted pdf is the albedo.
        float weight;
        normal = BounceSide(material.geometric, material.isLeaf, random, weight);
        if (any(normal != material.geometric)) origin = LiftOffTriangle(material.world, normal);
        direction = mapToCosineHemisphere(random.rand2(), normal);
        SharcSetThroughput(path, material.albedo * weight);
    }
}

// SHaRC's resolve: the frame's light into each cell's average, and the cells no path met for a while go.
[numthreads(256, 1, 1)]
void ResolveLightCache(uint did : SV_DispatchThreadID)
{
    if (g_Frame.lightCacheGrid.w != 0.0f)
    {
        g_LightCache_Keys[did] = HASH_GRID_INVALID_HASH_KEY;
        g_LightCache_Added[did] = SharcZeroAccumulationData();
        g_LightCache_Light[did] = SharcZeroPackedData();
    }
    else
    {
        SharcResolveParameters parameters = (SharcResolveParameters)0;
        parameters.cameraPositionPrev = g_Eye;
        parameters.accumulationFrameNum = g_Frame.lightCache.y;
        parameters.staleFrameNumMax = g_Frame.lightCache.z;
        parameters.frameIndex = g_FrameIndex;
        SharcResolveEntry(did, LightCacheParameters(), parameters);
    }

    // Diagnostics from a sixteenth of the cells, another each frame: an atomic for every wave took 5 ms.
    if (((did / 256u + g_FrameIndex) & 15u) != 0u || did >= g_Frame.lightCache.x) return;

    bool isUsed = g_LightCache_Keys[did] != HASH_GRID_INVALID_HASH_KEY;
    uint cells = 16u * WaveActiveCountBits(isUsed);
    if (WaveIsFirstLane() && cells) InterlockedAdd(g_Counters[GI_COUNTER_CACHE_CELLS], cells);
    MaxDiagnostic(GI_COUNTER_MAX_CELL, isUsed ? float3(g_LightCache_Light[did].radianceData.xyz) : 0.0f);
}

// ---- Foliage's light by world position ----

// Grass and leaves sway, and the denoiser starts their light over every few frames, so shaded foliage boiled
// with each frame's rays (2026-10-25); a cell in the world stays where it is. Cells about 8 light pixels across where they lie (power-of-two sizes, 6.25 cm at the least), in
// a hash table of buckets (GI_FOLIAGE_MEMORY_SLOTS, GI_FOLIAGE_MEMORY_BUCKET). Each frame a foliage light pixel
// adds its light to its cell, found at a point jittered by up to half a cell each way (blending neighbouring
// cells over the frames), and takes FOLIAGE_MEMORY_SHARE of its light from the cell as the last frame left it,
// once the cell has 8 frames. UpdateFoliageMemory blends the frame's light into each cell over half a second
// (FOLIAGE_MEMORY_FRAMES) and frees the cells no foliage took for 2 seconds.
RWStructuredBuffer<uint> g_FoliageMemory_Keys : register(u31);    // A cell's key, 0 for a free slot
RWStructuredBuffer<uint> g_FoliageMemory_Touched : register(u32); // The frame foliage last took the cell
RWStructuredBuffer<uint> g_FoliageMemory_Added : register(u33);   // The frame's light into it, four a slot: rgb quantised
                                                                  // (QuantizeRadiance), and the light pixels'
RWStructuredBuffer<uint2> g_FoliageMemory_Light : register(u34);  // Its light (packHalf4): rgb, and w its frames

#define RadianceQuantum 1e3f
#define NoSlot 0xFFFFFFFFu

uint4 QuantizeRadiance(float3 radiance)
{
    return uint4(uint3(round(RadianceQuantum * radiance)), 1);
}

float4 RecoverRadiance(uint4 quantized)
{
    return float4(quantized.xyz / RadianceQuantum, quantized.w);
}

// The four sums from `first` (rgb quantised, and the samples), zeroed for the next frame's adds.
uint4 TakeQuantizedRadiance(RWStructuredBuffer<uint> sums, uint first)
{
    uint4 taken = uint4(sums[first + 0], sums[first + 1], sums[first + 2], sums[first + 3]);
    sums[first + 0] = 0;
    sums[first + 1] = 0;
    sums[first + 2] = 0;
    sums[first + 3] = 0;
    return taken;
}

#define FOLIAGE_MEMORY_SHARE 0.8f
#define FOLIAGE_MEMORY_FRAMES 30.0f
#define FOLIAGE_MEMORY_IDLE_FRAMES 120u

// The slot of the cell at `world`, found at a point `jitter` (-0.5 to 0.5 each way) cells off; NoSlot
// when its bucket is full.
uint FoliageMemorySlot(float3 world, float3 jitter)
{
    float size = max(distance(g_Eye, world) * g_Frame.rayCone.x * 16.0f, 1.0f / 16.0f);
    int level = int(ceil(log2(size)));
    float cellSize = exp2(level);
    uint3 c = asuint(int3(floor(world / cellSize + jitter)));
    uint l = asuint(level);
    uint key = max(1u, xxHash(l + xxHash(c.x + xxHash(c.y + xxHash(c.z)))));
    uint bucket = pcgHash(l + pcgHash(c.x + pcgHash(c.y + pcgHash(c.z)))) % (GI_FOLIAGE_MEMORY_SLOTS / GI_FOLIAGE_MEMORY_BUCKET);
    for (uint i = 0; i < GI_FOLIAGE_MEMORY_BUCKET; ++i)
    {
        uint slot = bucket * GI_FOLIAGE_MEMORY_BUCKET + i;
        uint previous;
        InterlockedCompareExchange(g_FoliageMemory_Keys[slot], 0u, key, previous);
        if (previous == 0u || previous == key) return slot;
    }

    return NoSlot;
}

// A light pixel's light with its cell's, if it shows foliage: adds its own to the cell's frame.
float3 RememberFoliageLight(uint2 lightPixel, float3 radiance)
{
    uint2 pixel = RenderPixelOf(lightPixel);
    float depth = g_Depth.Load(int3(pixel, 0));
    float4 packedNormal = g_Normal.Load(int3(pixel, 0));
    if (depth <= 0.0f || dot(packedNormal.xyz, packedNormal.xyz) == 0.0f || packedNormal.w >= 0.5f) return radiance;

    Random random = MakeRandom(lightPixel.x + lightPixel.y * LightSize().x + g_Frame.lightLayout.z, g_FrameIndex);
    float3 jitter = float3(random.rand2(), random.rand()) - 0.5f;
    uint slot = FoliageMemorySlot(DepthPosition(pixel, depth), jitter);
    CountDiagnostic(GI_COUNTER_FOLIAGE_MEMORY_FULL, slot == NoSlot);
    if (slot == NoSlot) return radiance;

    uint4 quantized = QuantizeRadiance(RemoveNaNs(radiance));
    InterlockedAdd(g_FoliageMemory_Added[4 * slot + 0], quantized.x);
    InterlockedAdd(g_FoliageMemory_Added[4 * slot + 1], quantized.y);
    InterlockedAdd(g_FoliageMemory_Added[4 * slot + 2], quantized.z);
    InterlockedAdd(g_FoliageMemory_Added[4 * slot + 3], quantized.w);
    g_FoliageMemory_Touched[slot] = g_FrameIndex;
    float4 kept = unpackHalf4(g_FoliageMemory_Light[slot]);
    return lerp(radiance, kept.rgb, FOLIAGE_MEMORY_SHARE * saturate(kept.w / 8.0f));
}

[numthreads(64, 1, 1)]
void UpdateFoliageMemory(uint did : SV_DispatchThreadID)
{
    if (did >= GI_FOLIAGE_MEMORY_SLOTS || g_FoliageMemory_Keys[did] == 0u) return;

    if (g_FoliageMemory_Added[4 * did + 3] == 0u)
    {
        if (g_FrameIndex - g_FoliageMemory_Touched[did] > FOLIAGE_MEMORY_IDLE_FRAMES)
        {
            g_FoliageMemory_Keys[did] = 0u;
            g_FoliageMemory_Light[did] = uint2(0, 0);
        }
        return;
    }

    uint4 added = TakeQuantizedRadiance(g_FoliageMemory_Added, 4 * did);
    float4 kept = unpackHalf4(g_FoliageMemory_Light[did]);
    float frames = min(kept.w + 1.0f, FOLIAGE_MEMORY_FRAMES);
    float3 light = RecoverRadiance(added).rgb / added.w;
    g_FoliageMemory_Light[did] = packHalf4(float4(lerp(kept.rgb, light, 1.0f / frames), frames));
}

// ---- Denoising and the render size ----

// Each light pixel's light, foliage's with its cell in the foliage memory, as the denoiser takes it.
[numthreads(8, 8, 1)]
void ResolveLight(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= LightSize())) return;

    float4 partial = g_Light_Partial[did];
    float3 radiance = partial.rgb;
    MaxDiagnostic(GI_COUNTER_MAX_TRACED, radiance);
    // Ray Reconstruction takes the light as the pixel's own rays found it. The foliage memory would mix
    // in other pixels' and other frames' light, and Ray Reconstruction assumes samples apart (NVIDIA's
    // guide, "Sampling and Noise").
    if (PerRenderPixel())
    {
        g_Light_Noisy[0][did] = float4(radiance, partial.w);
        return;
    }

    radiance = RememberFoliageLight(did, radiance);

    // The rays' direction, at most 1 long (TraceLight).
    float3 direction = unpackNormal(g_Light_Path[did].x);
    float4 second;
    g_Light_Noisy[0][did] = RELAX_FrontEnd_PackSh(radiance, partial.w, direction * rsqrt(max(dot(direction, direction), 1.0f)), second, true);
    g_Light_Noisy[1][did] = second;
}

// A light pixel's denoised light at a surface of `normal`, its own normal being `ownNormal`: its spherical
// harmonics resolved against the normal (NRD_SH_ResolveDiffuse), scaled to keep the light it has at its own.
float3 DenoisedLight(uint2 lightPixel, float3 normal, float3 ownNormal)
{
    NRD_SG sg = RELAX_BackEnd_UnpackSh(g_Light_Denoised[0][lightPixel], g_Light_Denoised[1][lightPixel].xyz);
    float3 color = NRD_SG_ExtractColor(sg);
    float own = luminance(NRD_SH_ResolveDiffuse(sg, ownNormal));
    float here = luminance(NRD_SH_ResolveDiffuse(sg, normal));
    return own > 1e-6f ? color * clamp(here / own, 0.5f, 2.0f) : color;
}

// Diagnostics, blended over the image by its alpha: the denoiser's history at each render pixel
// (DebugView::LightHistory, phantom_fx_settings.hpp), red where it started the light over within three
// frames, yellow under ten; or NRD's validation layer (DebugView::LightValidation).
RWTexture2D<float4> g_LightDebug : register(u79);

float4 HistoryColor(float frames)
{
    if (frames < 3.0f) return float4(1.0f, 0.1f, 0.1f, 0.75f);
    if (frames < 10.0f) return float4(1.0f, 0.85f, 0.1f, 0.5f);
    return 0.0f;
}

void WriteLightDebug(uint2 pixel, float4 history)
{
    if (g_Frame.lightDiagnostics.z == GI_LIGHT_DEBUG_VALIDATION) g_LightDebug[pixel] = g_Light_Validation[min(pixel / 2, LightSize() - 1)];
    else if (g_Frame.lightDiagnostics.z == GI_LIGHT_DEBUG_HISTORY) g_LightDebug[pixel] = history;
}

// The light at every render pixel, irradiance over pi times the exposure: from the four light pixels
// around it, as a bilinear filter weighs them, times how alike their view depth and normal are to its own.
[numthreads(8, 8, 1)]
void CompositeLight(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions)) return;

    float depth = g_Depth.Load(int3(did, 0));
    float3 encoded = g_Normal.Load(int3(did, 0)).xyz;
    if (depth <= 0.0f || dot(encoded, encoded) == 0.0f)
    {
        g_Output[did] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        WriteLightDebug(did, 0.0f);
        return;
    }

    // For Ray Reconstruction, the render pixel's own rays' light (ResolveLight).
    if (PerRenderPixel())
    {
        float3 traced = g_Light_Noisy[0][did].rgb;
        MaxDiagnostic(GI_COUNTER_MAX_OUTPUT, traced);
        g_Output[did] = float4(RemoveNaNs(traced) * g_Frame.nearFar.w, 1.0f); // Ray Reconstruction spreads one infinite pixel into a white blob
        return;
    }

    float3 normal = DecodeNormal(float4(encoded, 0.0f));
    float viewZ = toLinearDepth(depth, g_NearFar);
    // Light pixel p's ray left from render pixel 2p: an even render pixel is a light pixel, an odd one
    // halfway between two.
    float2 position = did * 0.5f;
    int2 base = int2(floor(position));
    float2 f = position - base;
    float3 total = 0.0f, nearest = 0.0f;
    float nearestHistory = 0.0f; // RELAX's history length in frames, with the light (OUT_DIFF_SH0.w)
    float weight = 0.0f, nearestDepth = FLT_MAX;
    for (uint i = 0; i < 4; ++i)
    {
        int2 offset = int2(i & 1, i >> 1);
        uint2 tap = uint2(clamp(base + offset, 0, int2(LightSize()) - 1));
        float tapViewZ = g_Light_ViewZ[tap];
        if (tapViewZ >= GI_LIGHT_DENOISING_RANGE) continue;

        float3 tapNormal = DecodeNormal(g_Normal.Load(int3(RenderPixelOf(tap), 0)));
        float3 light = DenoisedLight(tap, normal, tapNormal);
        MaxDiagnostic(GI_COUNTER_MAX_DENOISED, light);
        float depthDifference = abs(tapViewZ - viewZ) / viewZ;
        if (depthDifference < nearestDepth)
        {
            nearestDepth = depthDifference;
            nearest = light;
            nearestHistory = g_Light_Denoised[0][tap].w;
        }

        float bilinear = (offset.x ? f.x : 1.0f - f.x) * (offset.y ? f.y : 1.0f - f.y);
        float w = bilinear * saturate(1.0f - depthDifference / 0.05f) * pow(saturate(dot(tapNormal, normal)), 8.0f);
        total += w * light;
        weight += w;
    }

    // No light pixel of the same surface around (a thin edge): the one nearest in depth.
    float3 light = weight > 1e-4f ? total / weight : nearest;
    WriteLightDebug(did, HistoryColor(nearestHistory));
    MaxDiagnostic(GI_COUNTER_MAX_OUTPUT, light);
    g_Output[did] = float4(light * g_Frame.nearFar.w, 1.0f);
}
