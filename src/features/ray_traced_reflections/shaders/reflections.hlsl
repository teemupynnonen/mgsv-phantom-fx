// Ray-traced reflections (docs/DEVELOPMENT.md, "Ray-traced reflections and direct lighting"): g_Frame.rayCounts.y
// rays from every render pixel (one by default) along a reflection its surface's roughness spreads (GGX's visible
// normals), averaged.
// In Ray-traced mode (g_Frame.rayCounts.w = 0) each ray stops at its first hit, which takes its light from the
// light cache (CachedLight) or its own glow (a self-lit mesh). Only a hit the cache has nothing for, one no ray has
// lit yet or nearer than a cell is wide, is shaded afresh as the diffuse rays shade theirs.
// In Path-traced mode (g_Frame.rayCounts.w = 1) the hit has its material (HitMaterialOf): the sun, a light and a
// self-lit mesh afresh (HitOwnLight), then a choice by their shares between its specular lobe, whose ray goes on
// the same way where it is glossy too (a reflection in a reflection), and its diffuse one, whose ray ends the
// path at the sky's light or the light cache.
// A ray that gets away takes the sky as the game draws it (SkySeen). The light goes out times the surface's
// specular albedo (the Ray Reconstruction guide) and the exposure, for the resolve to add to the game's specular
// light, and the first hit's distance goes to Ray Reconstruction to move the reflection with what it reflects. A ray
// that hit something also writes the game's reflection map, which its blend reads as it reads the screen-space one's.
// Glass and mirrors have their own pass, once the game has drawn them (TraceSurfaceReflections).
#include "gi_hit_light.hlsli"

Texture2D<float4> g_Guide_NormalRoughness : register(t18); // The world-space normal, the roughness in w (ray_tracing::ReconstructionGuides)
Texture2D<float4> g_Guide_SpecularAlbedo : register(t19);  // The share of light the surface reflects towards the eye; a: the G-buffer's roughness, 0 on the sea
RWTexture2D<float4> g_Reflection : register(u93);          // The reflected light times the specular albedo and the exposure; a: how far across the screen its hit is
RWTexture2D<float> g_ReflectionDistance : register(u94);   // The ray's hit distance; FP16's largest where it got away
RWTexture2D<float4> g_ReflectionMap : register(u98);       // The hit as the game's reflection map holds it (ReflectionBlend): rgb its light, a how much it blends
Texture2D<float> g_SurfaceDepth : register(t26);           // The nearest glass, mirror or water the game drew at each pixel (forward_surfaces.hpp); 0 without
Texture2D<float4> g_SurfaceNormal : register(t27);         // Its world-space normal, its roughness in w; water's w is negative
RWTexture2D<float4> g_SurfaceReflection : register(u99);   // What it reflects, times the exposure; a: the ray's hit distance
RWTexture2D<float> g_ForwardShadow : register(u100);       // The sun's visibility at the surface itself, for the composite to dim it by

// Water's reflectance (F0 0.02) at the eye's angle over GGX's lobe: Karis' fit of the split sum ("Physically
// Based Shading on Mobile", 2014), as the sea's guides use it. A water surface with its ripples' roughness,
// not a perfect mirror's.
float WaterReflectance(float toEyeN, float roughness)
{
    const float4 c0 = float4(-1, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * toEyeN)) * r.x + r.y;
    float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
    return 0.02 * ab.x + ab.y;
}

// A river's or a liquid's, near a mirror as the game's shader samples its cube map: the ripples' normal does the rest.
// The guides take the same (reconstruction_guides.cs.hlsl).
static const float WaterRoughness = 0.05f;
// FP16's largest, which Ray Reconstruction takes as the sky.
static const float SkyHitDistance = 65504.0f;

// A visible normal of GGX of roughness `alpha` around +z, seen from `view` (Heitz, "Sampling the GGX
// Distribution of Visible Normals", JCGT 2018).
float3 SampleVisibleNormal(float3 view, float alpha, float2 u)
{
    float3 stretched = normalize(float3(alpha * view.xy, view.z));
    float lengthSquared = dot(stretched.xy, stretched.xy);
    float3 t1 = lengthSquared > 0.0f ? float3(-stretched.y, stretched.x, 0.0f) * rsqrt(lengthSquared) : float3(1.0f, 0.0f, 0.0f);
    float3 t2 = cross(stretched, t1);
    float r = sqrt(u.x);
    float sinPhi, cosPhi;
    sincos(TWO_PI * u.y, sinPhi, cosPhi);
    float p1 = r * cosPhi;
    float s = 0.5f * (1.0f + stretched.z);
    float p2 = (1.0f - s) * sqrt(1.0f - p1 * p1) + s * r * sinPhi;
    float3 normal = p1 * t1 + p2 * t2 + sqrt(max(0.0f, 1.0f - p1 * p1 - p2 * p2)) * stretched;
    return normalize(float3(alpha * normal.xy, max(normal.z, 0.0f)));
}

// The specular rays a path takes at most, the pixel's first among them: a reflection, in it a reflection, and in that one more.
static const uint SpecularRays = 3;
// From this roughness a surface's reflection is a blur (GGX's alpha 0.25 and up): a path leaving it needs no more than
// the cache gives, and a hit of it no specular ray of its own. Most of what the game draws is rougher than this.
static const float RoughSurface = 0.5f;
// The game's screen-space reflections (LocalReflectionMask and LocalReflectionTPP's disassembly) leave out surfaces
// rougher than this (their cPSObject c11.z), and those their Fresnel takes less than this much from, and fade away
// over this far from the eye, in metres.
static const float MostReflectingRoughness = 0.9f, LeastGameFresnel = 0.1f, GameReflectionReach = 100.0f;
// The brightest hit the game's blend takes, the scene's value at the top of the game's tonemap: a ray's light is
// not filtered as the screen's is, and at the blend's strength one bright hit would be a firefly.
static const float BrightestHit = 4.0f;
// Past the blend's reach however far that is (ReflectionBlend).
static const float BehindTheEye = 1000.0f;
// The panes a ray goes on past at most: the two sides of a helicopter, a window behind a window.
static const uint MostPanes = 4;

// Where a specular ray goes from a surface: GGX's visible normals of `alpha`, around `normal`, seen from `toEye`;
// `cosineToEye` is the chosen one's with the eye, for its Fresnel.
float3 SpecularDirection(float3 normal, float3 toEye, float alpha, float2 u, out float cosineToEye)
{
    // In the surface's frame, the eye above it: a normal map can tilt the normal away from the eye.
    float3 tangent, bitangent;
    GetOrthoVectors(normal, tangent, bitangent);
    float3 view = normalize(float3(dot(toEye, tangent), dot(toEye, bitangent), max(dot(toEye, normal), 1e-3f)));
    float3 halfway = SampleVisibleNormal(view, alpha, u);
    cosineToEye = saturate(dot(view, halfway));
    float3 reflected = reflect(-view, halfway);
    // Below the surface: the mirror direction in its place.
    if (reflected.z <= 0.0f) reflected = float3(-view.xy, view.z);

    return normalize(reflected.x * tangent + reflected.y * bitangent + reflected.z * normal);
}

// Smith's masking of a direction at `cosine` to the normal.
float SmithMasking(float cosine, float alpha)
{
    float a2 = alpha * alpha;
    return 2.0f * cosine / max(cosine + sqrt(a2 + (1.0f - a2) * cosine * cosine), 1e-4f);
}

// The Fresnel of the game's screen-space reflections, which goes by the roughness and not by the material's F0.
float GameFresnel(float roughness, float toEyeN)
{
    float rate = 1.0f - roughness;
    rate *= rate;
    rate *= rate;

    return rate + (1.0f - rate) * (1.0f - toEyeN);
}

// How much of a ray's hit the game's blend takes at a surface: nothing where its screen-space reflections leave the
// surface out, and fading with the surface's distance and as the ray turns towards the eye.
float GameReflectionFade(float3 world, float3 normal, float3 direction, float roughness, float fresnel)
{
    if (roughness > MostReflectingRoughness || fresnel < LeastGameFresnel) return 0.0f;

    float3 forward = normalize(g_Frame.viewProjection[3].xyz);
    float distanceFade = 1.0f - saturate(dot(world - g_Frame.eye.xyz, forward) / GameReflectionReach);
    return distanceFade * saturate(1.0f + 2.0f * min(dot(direction + 0.05f * normal, forward), 0.0f));
}

// How far across the screen a ray went, as a share of the screen's width and height.
float ScreenTravel(float3 from, float3 to)
{
    float4 start = mul(g_Frame.viewProjection, float4(from, 1.0f));
    float4 end = mul(g_Frame.viewProjection, float4(to, 1.0f));
    if (end.w <= 0.0f) return BehindTheEye;

    return length((end.xy / end.w - start.xy / start.w) * float2(0.5f, -0.5f));
}

// The light the cache holds for a hit, its own and what it reflects, diffuse; false where no ray has lit that cell yet, and
// for a hit nearer than a cell is wide, which the cache cannot tell from what lies around it. A cell is a tile deep along the
// ray's main axis, a metre at a room's distance, through the wall: the cell at the back of a pipe 2 cm off a dark room's wall
// held light that the pipe lit afresh had none of, and the rays from the wall beside the pipe drew a pale line along it at
// 4 to 10 times the wall's light (a debug case, 2026-11-06).
bool CachedLight(float3 position, float3 direction, float hitDistance, out float3 light)
{
    light = 0.0f;
    if (hitDistance < HashGridCache_CellSize(position)) return false;

    uint tileIndex;
    bool isNewTile;
    uint cellIndex = HashGridCache_InsertCell(position, direction, hitDistance, tileIndex, isNewTile);
    if (cellIndex == kGI1_InvalidId) return false;

    HashGridCache_TouchCell(tileIndex, isNewTile);
    float4 direct = HashGridCache_FilteredRadiance(g_HashGridCache_ValueBuffer, cellIndex, HASH_MAX_SAMPLE_COUNT);
    if (!(direct.w > 0.0f)) return false;

    light = direct.rgb / direct.w + HashGridCache_FilteredIndirect(cellIndex);
    return true;
}

// The closest hit along a specular ray, past glass (GI_GEOMETRY_GLASS). A pane reflects the ray by chance, as much of it
// as HitMaterialOf says, and lets it through otherwise: `origin`, `normal`, `tolerance` and `direction` are left as the
// ray goes on from the last pane, and `travelled` grows by the way to it. Past `reach` from where `travelled` was, it gets away.
SceneHit TraceReflectionRay(inout float3 origin, inout float3 normal, inout float tolerance, inout float3 direction, float2 cone, float reach, inout float travelled, inout Random random)
{
    SceneHit hit;
    float end = travelled + reach;
    for (uint pane = 0; pane <= MostPanes; ++pane)
    {
        uint copies;
        // The alpha test reads cut-outs at the ray's own cone, as wide as it has spread by here and spreading as the roughness
        // makes it: at a pixel's spread alone, a rough surface's ray read foliage at sharper mips than its hit's shading does.
        float2 rayCone = float2(cone.x + travelled * cone.y, cone.y);
        hit = TraceFromSurface(origin, normal, tolerance, direction, end - travelled, GI_MASK_SCENE, true, rayCone, RayAlongReflection, copies);
        if (!hit.hit || !(g_Geometries[FirstGeometry(g_Instances[hit.instance]) + hit.geometry].flags & GI_GEOMETRY_GLASS)) return hit;

        travelled += hit.distance;
        HitMaterial glass = HitMaterialOf(VisibilityOf(hit, direction), cone.x + travelled * cone.y, false);
        bool isReflected = random.rand() < luminance(glass.specularColor);
        normal = isReflected ? glass.geometric : -glass.geometric;
        if (isReflected) direction = reflect(direction, glass.normal);
        origin = LiftOffTriangle(glass.world, normal);
        // Going on, a wall behind the pane is no copy of it: a mirror's would be skipped, and the room behind it shown.
        tolerance = isReflected ? CopyTolerance(glass.world) : 0.0f;
    }

    hit.hit = false;
    return hit;
}

// The light along a ray from a surface. In Ray-traced mode (rayCounts.w = 0): its first hit, lit from the
// light cache or its own glow, and shaded matte where the cache has nothing. In Path-traced mode: at each hit its own light (HitOwnLight), and what it
// reflects: its specular lobe's ray, or its diffuse lobe's, which ends at the sky's light or the cache as it stands.
// From a rough surface (`isRough`) the first ray looks as far as the light's rays (LightRayReach) and its hit's light
// comes from the cache where it has any. `cone` as PixelCone gives it, which reads the hits' textures as sharp as the
// ray shows them.
float3 ReflectedLight(float3 origin, float3 normal, float tolerance, float3 direction, float2 cone, bool isRough, inout Random random, out float hitDistance)
{
    hitDistance = SkyHitDistance;
    float3 light = 0.0f, throughput = 1.0f;
    float travelled = 0.0f;
    bool isPathTraced = g_Frame.rayCounts.w != 0u;
    // Whether the first hit's light comes from the cache. A rough surface's does unless the menu traces it
    // (reconstruction.w): more precise, at the cost of a trace per hit.
    bool takesCache = !isPathTraced || (isRough && !g_Frame.reconstruction.w);
    for (uint ray = 1; ray <= SpecularRays; ++ray)
    {
        // A rough surface's blur takes no more from far off than the diffuse rays do, which stop at their reach and take the
        // sky past it: the long rays cost the most to trace.
        float reach = ray == 1 && isRough ? LightRayReach() : MAX_HIT_DISTANCE;
        SceneHit hit = TraceReflectionRay(origin, normal, tolerance, direction, cone, reach, travelled, random);
        if (!hit.hit) return light + throughput * SkySeen(direction);

        travelled += hit.distance;
        if (ray == 1) hitDistance = min(travelled, SkyHitDistance);
        uint hitFlags = g_Geometries[FirstGeometry(g_Instances[hit.instance]) + hit.geometry].flags;
        float3 cached;
        if (ray == 1 && takesCache && !(hitFlags & GI_GEOMETRY_EMISSIVE) && CachedLight(origin + hit.distance * direction, direction, hit.distance, cached)) return cached;

        HashGridCache_Visibility visibility = VisibilityOf(hit, direction);
        // Where the cache has nothing for a Ray-traced or a rough surface's hit, it is shaded as the diffuse rays shade theirs: under the blur its
        // specular light and normal map do not show, and matte it reads neither, may leave out a dim sun's ray (SunRayChance)
        // and ends at its diffuse bounce, with no specular ray of its own.
        HitMaterial material = HitMaterialOf(visibility, cone.x + travelled * cone.y, ray == 1 && (isRough || !isPathTraced));
        light += throughput * material.emission;
        if (material.isSelfLit) return light;

        float3 toEye = -direction;
        origin = LiftOffTriangle(material.world, material.geometric);
        normal = material.geometric;
        tolerance = CopyTolerance(material.world);
        light += throughput * HitOwnLight(material, toEye, origin, tolerance, random, true);

        // Which lobe's ray goes on, by what each reflects. The hit's own light above uses its base material; its reflection
        // lobe also carries the painted cube map's weight and sharpness, as the primary guide adds them.
        float cosine = saturate(dot(material.normal, toEye));
        float3 baseFresnel = material.specularColor + (1.0f - material.specularColor) * pow(1.0f - cosine, 5.0f);
        float3 fresnel = baseFresnel;
        float reflectionRoughness = material.roughness;
        if (any(material.painted > 0.0f))
        {
            float3 baseReflectance = saturate(baseFresnel * ((1.0f - material.roughness) * 0.5f));
            float share = dot(material.painted, 1) / max(dot(material.painted + baseReflectance, 1), 1e-5f);
            reflectionRoughness = lerp(material.roughness, min(material.roughness, material.paintedRoughness), share);
            fresnel = saturate(baseFresnel + material.painted);
        }
        bool hasSpecular = any(material.specularColor > 0.0f) && reflectionRoughness < RoughSurface;
        float specularShare = hasSpecular ? clamp(luminance(fresnel) / max(luminance(fresnel) + luminance(material.albedo), 1e-4f), 0.05f, 0.95f) : 0.0f;
        if (ray == SpecularRays) specularShare = 0.0f;

        if (random.rand() < specularShare)
        {
            float alpha = max(reflectionRoughness * reflectionRoughness, 1e-3f);
            float cosineToEye;
            direction = SpecularDirection(material.normal, toEye, alpha, random.rand2(), cosineToEye);
            float3 weight = saturate(material.specularColor + (1.0f - material.specularColor) * pow(1.0f - cosineToEye, 5.0f) + material.painted);
            throughput *= weight * (SmithMasking(saturate(dot(material.normal, direction)), alpha) / specularShare);
            if (dot(direction, material.geometric) <= 0.0f) return light;

            continue;
        }

        float weight;
        float3 side = BounceSide(material.geometric, material.isLeaf, random, weight);
        float3 bounceDirection = mapToCosineHemisphere(random.rand2(), side);
        float3 bounceOrigin = all(side == material.geometric) ? origin : LiftOffTriangle(material.world, side);
        SceneHit bounce = TraceFromSurface(bounceOrigin, side, tolerance, bounceDirection, LightRayReach());
        throughput *= material.albedo * (weight / (1.0f - specularShare));
        if (!bounce.hit) return light + throughput * SkyRadiance(bounceDirection);

        float3 bounceHit = bounceOrigin + bounce.distance * bounceDirection;
        uint tileIndex;
        bool isNewTile;
        uint cellIndex = HashGridCache_InsertCell(bounceHit, bounceDirection, bounce.distance, tileIndex, isNewTile);
        if (cellIndex == kGI1_InvalidId) return light;

        HashGridCache_TouchCell(tileIndex, isNewTile);
        return light + throughput * (HashGridCache_FilteredDirect(cellIndex) + HashGridCache_FilteredIndirect(cellIndex));
    }

    return light;
}

[numthreads(8, 8, 1)]
void TraceReflections(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions)) return;

    float depth = g_Depth.Load(int3(did, 0));
    float4 specularAlbedo = g_Guide_SpecularAlbedo.Load(int3(did, 0));
    if (depth <= 0.0f || all(specularAlbedo.rgb < 1e-3f))
    {
        g_Reflection[did] = 0.0f;
        g_ReflectionMap[did] = 0.0f;
        g_ReflectionDistance[did] = depth <= 0.0f ? SkyHitDistance : 0.0f;
        return;
    }

    float4 normalRoughness = g_Guide_NormalRoughness.Load(int3(did, 0));
    float3 normal = normalize(normalRoughness.xyz);
    float alpha = max(normalRoughness.w * normalRoughness.w, 1e-3f);
    float3 world = DepthPosition(did, depth);
    float3 toEye = normalize(g_Frame.eye.xyz - world);

    uint rays = clamp(g_Frame.rayCounts.y, 1u, 4u);
    uint pixels = g_BufferDimensions.x * g_BufferDimensions.y;
    PixelSurface surface = PixelSurfaceAt(did, world, normal);
    float3 origin;
    float tolerance;
    PixelRayStart(surface, surface.normal, origin, tolerance);
    float2 cone = PixelCone(world, g_Frame.rayCone.x + alpha);
    bool isRough = normalRoughness.w >= RoughSurface;
    // The game's blend goes by the G-buffer's roughness, not by the sharper one a painted reflection gives the ray.
    float fresnel = GameFresnel(specularAlbedo.a, saturate(dot(normal, toEye)));
    float3 reflectedLight = 0.0f;
    float3 reflectionMapRadiance = 0.0f;
    float reflectionMapAlpha = 0.0f;
    float travel = 0.0f;
    uint blended = 0;
    float hitDistance = SkyHitDistance;
    for (uint ray = 0; ray < rays; ++ray)
    {
        // Apart from the global illumination's rays from the same pixel (TraceLight seeds by the pixel alone).
        Random random = MakeRandom(did.x + did.y * g_BufferDimensions.x + (1u + 4u * ray) * pixels, g_FrameIndex);
        float cosineToEye;
        float3 direction = MirrorAboveSurface(SpecularDirection(normal, toEye, alpha, random.rand2(), cosineToEye), surface.normal);
        float rayHitDistance;
        float3 light = ReflectedLight(origin, surface.normal, tolerance, direction, cone, isRough, random, rayHitDistance);
        // Sunk under the terrain, a ray heading down meets the game's ground just below, which the scene lacks, not the sky
        // (TraceLight). Read only when the ray met nothing: read for every ray heading down, it cost 0.05 ms at 4K on a sloped roof.
        float sunkDepth = rayHitDistance == SkyHitDistance && direction.y < 0.0f ? SunkUnderTerrain(surface) : 0.0f;
        if (sunkDepth > 0.0f)
        {
            light = 0.0f;
            rayHitDistance = sunkDepth;
        }

        if (ray == 0) hitDistance = rayHitDistance;
        float3 exposed = RemoveNaNs(light) * g_Frame.nearFar.w;
        reflectedLight += exposed;
        bool isGameBlended = rayHitDistance < SkyHitDistance && specularAlbedo.a > 0.0f;
        if (isGameBlended)
        {
            // A hit behind the eye fades to nothing in ReflectionBlend; reject it per ray so it cannot
            // suppress the other rays' travel.
            float rayTravel = ScreenTravel(world, origin + rayHitDistance * direction);
            if (rayTravel < BehindTheEye)
            {
                float fade = GameReflectionFade(world, normal, direction, specularAlbedo.a, fresnel);
                reflectionMapRadiance += min(exposed, BrightestHit) * fresnel * fade;
                reflectionMapAlpha += fade;
                travel += rayTravel;
                ++blended;
            }
        }
    }

    float count = float(rays);
    g_Reflection[did] = float4(reflectedLight / count * specularAlbedo.rgb, blended > 0 ? travel / float(blended) : BehindTheEye);
    // ReflectionBlend multiplies map RGB by map alpha: store the fade-weighted mean radiance and the
    // mean fade, so the product is the mean contribution over rays.
    g_ReflectionMap[did] = reflectionMapAlpha > 0.0f ? float4(reflectionMapRadiance / reflectionMapAlpha, reflectionMapAlpha / count) : 0.0f;
    g_ReflectionDistance[did] = hitDistance;
}

// What glass, mirrors and water reflect, from the surfaces the game drew in front of the rest (forward_surfaces.hpp): as a mirror does, spread
// by the material's roughness, g_Frame.rayCounts.y rays a pixel. Nothing to the game's blend or to the resolve: their weights are the game's
// own, in the surface's draw, and this frame's scene is built.
[numthreads(8, 8, 1)]
void TraceSurfaceReflections(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions)) return;

    float depth = g_SurfaceDepth.Load(int3(did, 0));
    if (depth <= 0.0f) return;

    float4 normalRoughness = g_SurfaceNormal.Load(int3(did, 0));
    // A river or a liquid (water_surface.ps.hlsl) marks itself with a negative w.
    const bool isWater = normalRoughness.w < 0.0f;
    if (isWater) normalRoughness.w = WaterRoughness;
    float3 normal = normalize(normalRoughness.xyz);
    float alpha = max(normalRoughness.w * normalRoughness.w, 1e-3f);
    float3 world = DepthPosition(did, depth);
    float3 toEye = normalize(g_Frame.eye.xyz - world);

    uint rays = clamp(g_Frame.rayCounts.y, 1u, 4u);
    uint pixels = g_BufferDimensions.x * g_BufferDimensions.y;
    float3 origin = OffsetFromScreenSurface(world, normal);
    float tolerance = CopyTolerance(world);
    float2 cone = PixelCone(world, g_Frame.rayCone.x + alpha);
    bool isRough = normalRoughness.w >= RoughSurface;
    // Water reflects as water does: its reflectance at the eye's angle. Glass's is in its weights, from the game's own shader.
    float waterReflectance = isWater ? WaterReflectance(saturate(dot(normal, toEye)), normalRoughness.w) : 1.0f;
    float3 reflectedLight = 0.0f;
    float hitDistance = SkyHitDistance;
    for (uint ray = 0; ray < rays; ++ray)
    {
        // Apart from the rays from the surface behind it (TraceReflections).
        Random random = MakeRandom(did.x + did.y * g_BufferDimensions.x + (2u + 4u * ray) * pixels, g_FrameIndex);
        float cosineToEye;
        float3 direction = SpecularDirection(normal, toEye, alpha, random.rand2(), cosineToEye);
        float rayHitDistance;
        float3 light = ReflectedLight(origin, normal, tolerance, direction, cone, isRough, random, rayHitDistance);
        if (ray == 0) hitDistance = rayHitDistance;
        if (isWater) light *= waterReflectance;
        reflectedLight += min(RemoveNaNs(light) * g_Frame.nearFar.w, BrightestHit);
    }
    g_SurfaceReflection[did] = float4(reflectedLight / float(rays), hitDistance);

    // The surface's own sun shadow, for the composite to dim what it covers (surface_shaders.hpp, Composite): a ray from
    // the surface towards a point on the sun's disc, one sample, seeded by the pixel alone. Water takes no sun shadow
    // (the composite reads 1 at its pixels), so it traces none: the ray would never be read. Nor does a frame without a
    // sun: its direction is zero, and the ray would have none.
    if (isWater || dot(g_Frame.sunColor.rgb, 1.0f) <= 0.0f)
    {
        g_ForwardShadow[did] = 1.0f;
        return;
    }
    Random sunRandom = MakeRandom(did.x + did.y * g_BufferDimensions.x, 0u);
    g_ForwardShadow[did] = VisibilityFromSurface(origin, normal, tolerance, SunSample(sunRandom.rand2()), 1e4f, ShadowRayTowards(RayTowardsSun));
}
