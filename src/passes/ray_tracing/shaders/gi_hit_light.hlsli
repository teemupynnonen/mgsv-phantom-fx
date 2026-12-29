// Where a ray meets the scene, lit as the global illumination's rays light their hits (docs/DEVELOPMENT.md,
// "Global illumination"). For the global illumination's light (gi_light.hlsl) and path tracing's reflections
// (reflections.hlsl).
#ifndef GI_HIT_LIGHT_HLSLI
#define GI_HIT_LIGHT_HLSLI

#include "ggx_specular.hlsli"
#include "gi_common.hlsli"
#include "painted_reflections.hlsli"

// The most radiance a self-lit mesh lights others with or shows in a reflection: 1,000 game units (the 1/1024 scale of
// the rays). MostEmission in ray_tracing.cpp is the 20,000-unit upper bound; a 50% share would otherwise let a desk
// lamp's bulb light its room like the sun.
static const float SelfLitCeiling = 1000.0f / 1024.0f;

#define MAX_HIT_DISTANCE 1e9f

// How far global illumination's diffuse rays look for a hit: the light's, their bounces, the light cache's paths and the
// reflections' bounces. Past it a ray takes the sky's light, as one that gets away does (GIFrameConstants::lightRays).
float LightRayReach()
{
    return g_Frame.lightRays.y ? float(g_Frame.lightRays.y) : MAX_HIT_DISTANCE;
}

// Capsaicin's names for this frame's constants.
#define g_BufferDimensions g_Frame.dimensions.xy
#define g_FrameIndex g_Frame.dimensions.z
#define g_Eye g_Frame.eye.xyz
#define g_NearFar g_Frame.nearFar.xy
#define g_ViewProjection g_Frame.viewProjection

// A hit kept for later passes, with the ray's direction, which turns the triangle's normal towards
// where the ray came from.
struct HitVisibility
{
    float3 direction;
    uint instanceIndex;
    uint geometryIndex; // Within the instance's structure
    uint primitiveIndex;
    float2 barycentrics;
};

HitVisibility VisibilityOf(SceneHit hit, float3 direction)
{
    HitVisibility visibility;
    visibility.direction = direction;
    visibility.instanceIndex = hit.instance;
    visibility.geometryIndex = hit.geometry;
    visibility.primitiveIndex = hit.primitive;
    visibility.barycentrics = hit.barycentrics;
    return visibility;
}

float4 PackVisibility(HitVisibility visibility)
{
    return float4(asfloat(visibility.instanceIndex | (visibility.geometryIndex << GI_HIT_INSTANCE_BITS)), asfloat(packNormal(visibility.direction)),
        asfloat(visibility.primitiveIndex),
        asfloat((f32tof16(visibility.barycentrics.x) << 16) | f32tof16(visibility.barycentrics.y)));
}

HitVisibility UnpackVisibility(float4 packed)
{
    HitVisibility visibility;
    visibility.instanceIndex = asuint(packed.x) & ((1u << GI_HIT_INSTANCE_BITS) - 1);
    visibility.geometryIndex = asuint(packed.x) >> GI_HIT_INSTANCE_BITS;
    visibility.direction = unpackNormal(asuint(packed.y));
    visibility.primitiveIndex = asuint(packed.z);
    visibility.barycentrics.x = f16tof32(asuint(packed.w) >> 16);
    visibility.barycentrics.y = f16tof32(asuint(packed.w) & 0xFFFFu);
    return visibility;
}

// ---- Hits ----

// World position and geometric normal (facing where the ray came from) of a stored hit.
void HitSurface(HitVisibility visibility, out float3 world, out float3 normal)
{
    SceneTriangle t = LoadTriangle(visibility.instanceIndex, visibility.geometryIndex, visibility.primitiveIndex);
    world = TrianglePoint(t, visibility.barycentrics);
    normal = FacingNormal(t, visibility.direction);
}

// The level of detail a hit reads a texture at: the ray cone's, `footprint` metres across there; or without one,
// a few texels' mean: the global illumination's light varies over centimetres to metres.
float HitLevel(Texture2D<float4> texture, SceneTriangle t, float2 uv0, float2 uv1, float2 uv2, float footprint)
{
    uint width, height, levels;
    texture.GetDimensions(0, width, height, levels);
    if (footprint <= 0.0f) return max(float(levels) - 6.0f, 0.0f);

    return clamp(TextureLod(t.v0, t.v1, t.v2, uv0, uv1, uv2, float2(width, height), footprint), 0.0f, float(levels) - 1.0f);
}

float HitLevel(Texture2D<float4> texture, SceneTriangle t, float footprint)
{
    return HitLevel(texture, t, VertexUV(t.geometry, t.indices.x), VertexUV(t.geometry, t.indices.y), VertexUV(t.geometry, t.indices.z), footprint);
}

// A texture at a hit, from the coordinates at its triangle's corners.
float4 SampleHit(Texture2D<float4> texture, SceneTriangle t, float2 uv0, float2 uv1, float2 uv2, float2 barycentrics, float footprint)
{
    return texture.SampleLevel(g_WrapSampler, InterpolatedUV(uv0, uv1, uv2, barycentrics), HitLevel(texture, t, uv0, uv1, uv2, footprint));
}

// A linear colour as its sRGB encoded values, and back. As HDR's (features/hdr/shaders/), whose shaders are built apart from these.
float3 LinearToSrgb(float3 value)
{
    return lerp(value * 12.92f, 1.055f * pow(max(value, 1e-6f), 1.0f / 2.4f) - 0.055f, step(0.0031308f, value));
}

float3 SrgbToLinear(float3 value)
{
    return lerp(value / 12.92f, pow((value + 0.055f) / 1.055f, 2.4f), step(0.04045f, value));
}

// A layered mesh's colour, as its G-buffer shader lays the layer over the base texture's `base`: where the layer's mask
// and alpha say, it multiplies the base, or with GI_GEOMETRY_LAYER_BLEND takes its place. All on the textures' encoded values, which
// is what those shaders read, but GI_GEOMETRY_LAYER_LINEAR's. The shaders' sheen and dirt are left out.
float3 LayeredAlbedo(float3 base, SceneTriangle t, float2 barycentrics, float footprint)
{
    GIGeometry geometry = t.geometry;
    uint3 corners = t.indices;
    Texture2D<float4> layerTexture = g_SceneTextures[NonUniformResourceIndex(geometry.layerTexture - 1)];
    float4 layer = SampleHit(layerTexture, t, VertexLayerUV(geometry, corners.x), VertexLayerUV(geometry, corners.y), VertexLayerUV(geometry, corners.z),
        barycentrics, footprint);
    float coverage = layer.a;
    if (geometry.layerMaskTexture)
    {
        Texture2D<float4> maskTexture = g_SceneTextures[NonUniformResourceIndex(geometry.layerMaskTexture - 1)];
        float4 mask = SampleHit(maskTexture, t, VertexLayerMaskUV(geometry, corners.x), VertexLayerMaskUV(geometry, corners.y),
            VertexLayerMaskUV(geometry, corners.z), barycentrics, footprint);
        coverage *= (geometry.flags & GI_GEOMETRY_LAYER_MASK_BLUE) != 0 ? mask.b : mask.r;
    }

    if (geometry.flags & GI_GEOMETRY_LAYER_LINEAR) return lerp(base, layer.rgb, coverage);

    float3 encodedBase = LinearToSrgb(base), encodedLayer = LinearToSrgb(layer.rgb);
    float3 laid = (geometry.flags & GI_GEOMETRY_LAYER_BLEND) != 0 ? encodedLayer : encodedBase * encodedLayer;

    return SrgbToLinear(lerp(encodedBase, laid, coverage));
}

// A hit's albedo: the sea's water; none on a self-lit mesh, whose texture is its light; the G-buffer's where the
// camera sees the hit; otherwise its mesh's albedo texture under its layer, or its mesh's mean.
float3 HitAlbedo(float3 world, HitVisibility visibility, float footprint)
{
    GIInstanceDesc instance = g_Instances[visibility.instanceIndex];
    if (InstanceKind(instance) & GI_INSTANCE_SEA) return float3(GI_SEA_ALBEDO);
    if (g_Geometries[FirstGeometry(instance) + visibility.geometryIndex].flags & GI_GEOMETRY_EMISSIVE) return 0.0f;

    float4 clip = mul(g_ViewProjection, float4(world, 1.0f));
    if (clip.w > 0.0f)
    {
        float2 ndc = clip.xy / clip.w;
        if (all(abs(ndc) < 1.0f))
        {
            uint2 pixel = min(uint2((ndc * float2(0.5f, -0.5f) + 0.5f) * g_BufferDimensions), g_BufferDimensions - 1);
            float depth = g_Depth.Load(int3(pixel, 0));
            if (depth > 0.0f && abs(toLinearDepth(depth, g_NearFar) - clip.w) < 0.02f * clip.w) return g_Albedo.Load(int3(pixel, 0)).rgb;
        }
    }

    SceneTriangle t = LoadTriangle(visibility.instanceIndex, visibility.geometryIndex, visibility.primitiveIndex);
    if (t.geometry.texture && (t.geometry.flags & GI_GEOMETRY_MASK) == 0)
    {
        Texture2D<float4> texture = g_SceneTextures[NonUniformResourceIndex(t.geometry.texture - 1)];
        float3 base = texture.SampleLevel(g_WrapSampler, TriangleUV(t.geometry, t.indices, visibility.barycentrics), HitLevel(texture, t, footprint)).rgb;
        return t.geometry.layerTexture ? LayeredAlbedo(base, t, visibility.barycentrics, footprint) : base;
    }

    uint4 learnt = g_GeometryAlbedo[t.row];
    return learnt.w ? float3(learnt.xyz) / (255.0f * learnt.w) : g_Frame.nearFar.z;
}

float3 HitAlbedo(float3 world, HitVisibility visibility)
{
    return HitAlbedo(world, visibility, 0.0f);
}

// A self-lit mesh's light where a ray meets it: its own, times its texture's colour, in the rays' units.
float3 EmissionAt(SceneTriangle t, float2 barycentrics)
{
    float3 light = t.geometry.emission.rgb * g_Frame.emission.x;
    if (t.geometry.texture && (t.geometry.flags & GI_GEOMETRY_UV))
    {
        Texture2D<float4> texture = g_SceneTextures[NonUniformResourceIndex(t.geometry.texture - 1)];
        light *= texture.SampleLevel(g_WrapSampler, TriangleUV(t.geometry, t.indices, barycentrics), 0.0f).rgb;
    }

    return min(light, min(g_Frame.emission.y, SelfLitCeiling));
}

// The surface's normal at a hit, as the G-buffer has it: its vertices' normals and its normal map. On the side the
// ray came from, and the triangle's own where a bent normal would face away from the ray.
float3 ShadingNormal(SceneTriangle t, HitVisibility visibility, float3 geometric, float footprint)
{
    if (!t.geometry.normalOffset) return geometric;

    float2 b = visibility.barycentrics;
    float3 weights = float3(1.0f - b.x - b.y, b.x, b.y);
    float3 n0, n1, n2;
    float4 t0, t1, t2;
    VertexFrame(t.geometry, t.indices.x, n0, t0);
    VertexFrame(t.geometry, t.indices.y, n1, t1);
    VertexFrame(t.geometry, t.indices.z, n2, t2);

    GIInstanceDesc instance = g_Instances[visibility.instanceIndex];
    float3 normal = ToWorldDirection(instance, weights.x * n0 + weights.y * n1 + weights.z * n2);
    float3 tangent = ToWorldDirection(instance, weights.x * t0.xyz + weights.y * t1.xyz + weights.z * t2.xyz);
    if (!(dot(normal, normal) > 0.0f)) return geometric;

    normal = normalize(normal);
    if (t.geometry.normalTexture && (t.geometry.flags & GI_GEOMETRY_UV))
    {
        // fox3ddf_blin's decode: x in alpha, y in green, z what is left; its binormal is cross(normal, tangent) x w.
        Texture2D<float4> map = g_SceneTextures[NonUniformResourceIndex(t.geometry.normalTexture - 1)];
        float2 xy = map.SampleLevel(g_WrapSampler, TriangleUV(t.geometry, t.indices, b), HitLevel(map, t, footprint)).ag * 2.0f - 1.0f;
        tangent = tangent - normal * dot(tangent, normal);
        if (dot(tangent, tangent) > 0.0f)
        {
            tangent = normalize(tangent);
            normal = normalize(xy.x * tangent + xy.y * t0.w * cross(normal, tangent) + sqrt(saturate(1.0f - dot(xy, xy))) * normal);
        }
    }

    if (dot(normal, geometric) < 0.0f) normal = -normal;
    return dot(normal, -visibility.direction) > 0.0f ? normal : geometric;
}

// A hit as path tracing's reflections shade it (HitOwnLight); `isMatte`, a matte surface of its triangle's normal, all
// the global illumination's diffuse rays need: reading its material for them cost 2.5 ms and showed nothing
// (2026-10-30). `footprint`: the ray's cone there (HitLevel).
struct HitMaterial
{
    float3 world;
    float3 geometric;     // Its triangle's normal, towards where the ray came from
    float3 normal;        // What it is lit with
    float3 albedo;
    float3 specularColor; // At normal incidence, as the game's table and SRM give it
    float roughness;
    float3 painted;       // Painted cube-map reflection at normal incidence, for the reflection lobe and its bounce
    float paintedRoughness; // The roughness of the painted reflection's lobe
    float3 emission;      // A self-lit mesh's light
    bool isSelfLit;
    bool isLeaf;
    bool isMatte;         // No specular light, no normal map: as the diffuse rays take it
};

HitMaterial HitMaterialOf(HitVisibility visibility, float footprint, bool isMatte)
{
    SceneTriangle t = LoadTriangle(visibility.instanceIndex, visibility.geometryIndex, visibility.primitiveIndex);
    HitMaterial material;
    material.world = TrianglePoint(t, visibility.barycentrics);
    material.geometric = FacingNormal(t, visibility.direction);
    material.normal = material.geometric;
    material.albedo = 0.0f;
    material.specularColor = 0.0f;
    material.roughness = 1.0f;
    material.painted = 0.0f;
    material.paintedRoughness = 1.0f;
    material.emission = 0.0f;
    material.isSelfLit = (t.geometry.flags & GI_GEOMETRY_EMISSIVE) != 0;
    material.isLeaf = (t.geometry.flags & GI_GEOMETRY_LEAF) != 0;
    material.isMatte = isMatte;
    if (material.isSelfLit)
    {
        material.emission = EmissionAt(t, visibility.barycentrics);
        return material;
    }

    material.albedo = HitAlbedo(material.world, visibility, footprint);
    if (isMatte || !g_Frame.reconstruction.y) return material;

    // The game's sea has no SRM: water's own reflectance, as the guides give it (ray_tracing.cpp).
    if (InstanceKind(g_Instances[visibility.instanceIndex]) & GI_INSTANCE_SEA)
    {
        material.specularColor = 0.02f;
        material.roughness = 0.1f;
        return material;
    }

    material.normal = ShadingNormal(t, visibility, material.geometric, footprint);
    if (t.geometry.flags & GI_GEOMETRY_GLASS)
    {
        // What reflects of glass, and the rest of a ray goes through (TraceReflectionRay): all of a mirror; of a pane, its
        // cover by its row of the game's material table (fox3dfw_glass*'s alpha, whose F0 of 0.58 to 0.95 leaves the angle out,
        // GlassCover). A ray towards a light keeps the rest (PaneTransmittance).
        material.roughness = 0.0f;
        material.specularColor = 1.0f;
        if (t.geometry.flags & GI_GEOMETRY_MIRROR) return material;

        float cover = 1.0f;
        if (t.geometry.texture && (t.geometry.flags & GI_GEOMETRY_UV))
        {
            Texture2D<float4> texture = g_SceneTextures[NonUniformResourceIndex(t.geometry.texture - 1)];
            float4 texel = texture.SampleLevel(g_WrapSampler, TriangleUV(t.geometry, t.indices, visibility.barycentrics), HitLevel(texture, t, footprint));
            cover = GlassCover(texel);
        }

        material.specularColor = cover * g_MaterialSpecular.Load(int3(t.geometry.materialIndex, 0, 0)).rgb;
        return material;
    }

    if (t.geometry.specularTexture && (t.geometry.flags & GI_GEOMETRY_UV))
    {
        // fox3ddf_blin's G-buffer: r the specular rate, g the roughness, b the painted cube map's sharpness.
        Texture2D<float4> srm = g_SceneTextures[NonUniformResourceIndex(t.geometry.specularTexture - 1)];
        float4 srmSample = srm.SampleLevel(g_WrapSampler, TriangleUV(t.geometry, t.indices, visibility.barycentrics), HitLevel(srm, t, footprint));
        float4 materialSpecular = g_MaterialSpecular.Load(int3(t.geometry.materialIndex, 0, 0));
        material.specularColor = srmSample.r * materialSpecular.rgb;
        material.roughness = srmSample.g;
        if (materialSpecular.a > 0.0f)
        {
            material.painted = material.specularColor * PaintedWeight(materialSpecular.a, srmSample.b);
            material.paintedRoughness = PaintedRoughness(srmSample.b);
        }
    }

    return material;
}

// Whether the rays towards self-lit meshes aim at this one (SampledEmitterLight).
bool IsAimedAt(uint instance, uint geometry)
{
    for (uint i = 0; i < g_Frame.emitterCount.x; ++i)
        if (g_Frame.emitters[i].place.x == instance && g_Frame.emitters[i].place.y == geometry) return true;

    return false;
}

// What a diffuse ray takes of a self-lit mesh it meets: none while self-lit meshes light nothing (g_Frame.emission.z);
// one the rays towards self-lit meshes aim at gives its diffuse light that way, so only the others' light comes
// through the ray. The specular rays always take it: those rays are what brings a self-lit mesh into a reflection.
float3 DiffuseRayEmission(HitVisibility visibility, float3 emission)
{
    if (g_Frame.emission.z <= 0.0f || !any(emission > 0.0f) || IsAimedAt(visibility.instanceIndex, visibility.geometryIndex)) return 0.0f;

    return min(emission, min(g_Frame.emission.y, SelfLitCeiling));
}

// A hit's mesh's flags (GI_GEOMETRY_*).
uint HitFlags(HitVisibility visibility)
{
    return g_Geometries[FirstGeometry(g_Instances[visibility.instanceIndex]) + visibility.geometryIndex].flags;
}

// Leaves (GI_GEOMETRY_LEAF) let light through.
bool HitIsLeaf(HitVisibility visibility)
{
    return (g_Geometries[FirstGeometry(g_Instances[visibility.instanceIndex]) + visibility.geometryIndex].flags & GI_GEOMETRY_LEAF) != 0;
}

// One of the frame's point and spot lights, chosen by its light here without shadows (weighted reservoir sampling, a
// candidate a light that can reach it); no ray is traced. `reaching`: its light before the cosine and the shadow, over the
// chance it was chosen; `rayLength` is 0 when it needs no ray, and `lamp` its centre (SurfaceRayBlocked). Returns the
// weights' total: the light all of them give at the hit, cosine included, 0 if none reaches it.
float ChooseLocalLight(float3 world, float3 normal, inout Random random, bool compensateExposure, out float3 reaching, out float3 towardsLight, out float rayLength,
    out float3 lamp)
{
    reaching = 0.0f;
    towardsLight = normal;
    rayLength = 0.0f;
    lamp = world;
    float total = 0.0f, chosenWeight = 0.0f;
    float3 chosenLight = 0.0f, chosenDirection = 0.0f, chosenLamp = world;
    float chosenDistance = 0.0f, chosenClearance = 0.0f;
    uint4 nearby = LightsNear(world);
    for (uint i = NextLight(nearby, 0u); i < GI_MAX_LOCAL_LIGHTS; i = NextLight(nearby, i + 1u))
    {
        GILocalLight candidate = FrameLight(i, compensateExposure);
        float3 toLight;
        float lightDistance;
        float3 reaching = LocalLightReaching(candidate, world, toLight, lightDistance);
        float weight = luminance(reaching) * dot(normal, toLight);
        if (!(weight > 0.0f)) continue;

        total += weight;
        if (random.rand() * total < weight)
        {
            chosenWeight = weight;
            chosenLight = reaching;
            chosenDirection = toLight;
            chosenDistance = lightDistance;
            chosenClearance = ClearanceTowards(candidate, toLight);
            chosenLamp = candidate.position.xyz;
        }
    }

    if (!(chosenWeight > 0.0f)) return 0.0f;

    towardsLight = chosenDirection;
    rayLength = chosenDistance - chosenClearance;
    lamp = chosenLamp;
    reaching = chosenLight * (total / chosenWeight);
    return total;
}

// One of the self-lit meshes the frame aims at (GIFrameConstants::emitters), chosen by its light here (weighted
// reservoir sampling); no ray is traced. `chances`: those of what is chosen so far, for EmitterLightTowards. Returns the
// weights' total: about the light they all give at the hit, cosine included, in the lamps' units; 0 if none reaches it.
float ChooseEmitter(float3 world, float3 normal, inout Random random, out uint chosen, out float chances)
{
    float total = 0.0f, chosenWeight = 0.0f;
    chosen = 0u;
    chances = 0.0f;
    for (uint i = 0; i < g_Frame.emitterCount.x; ++i)
    {
        float3 towardsCentre = g_Frame.emitters[i].sphere.xyz - world;
        float centreSquared = dot(towardsCentre, towardsCentre);
        float reach = g_Frame.emitters[i].light.w;
        if (centreSquared >= reach * reach) continue;

        // Above the surface's horizon, for as much of its sphere as may rise over it.
        float radius = g_Frame.emitters[i].sphere.w;
        float centreDistance = max(sqrt(centreSquared), 1e-3f);
        float above = dot(normal, towardsCentre) / centreDistance + saturate(radius / centreDistance);
        if (!(above > 0.0f)) continue;

        float weight = luminance(g_Frame.emitters[i].light.rgb) * saturate(above) / max(centreSquared, radius * radius);
        total += weight;
        if (random.rand() * total < weight)
        {
            chosen = i;
            chosenWeight = weight;
        }
    }

    if (!(chosenWeight > 0.0f)) return 0.0f;

    chances = g_Frame.emitters[chosen].place.z * total / chosenWeight;
    return total;
}

// A triangle of the emitter `ChooseEmitter` chose and a point on that: its radiance at the point, times the cosines at
// both ends and the triangle's area over the squared distance, in the game's diffuse light units (over pi), over the
// chances of what was chosen, before the shadow; 0 if the point does not light the surface. `rayLength`: the shadow ray's.
float3 EmitterLightTowards(float3 world, float3 normal, uint chosen, float chances, inout Random random, out float3 direction, out float rayLength)
{
    direction = normal;
    rayLength = 0.0f;
    GIEmitter emitter = g_Frame.emitters[chosen];
    SceneTriangle t = LoadTriangle(emitter.place.x, emitter.place.y, random.randInt(emitter.place.z));
    float2 u = random.rand2();
    float root = sqrt(u.x);
    float2 barycentrics = float2(root * (1.0f - u.y), root * u.y);
    float3 offset = TrianglePoint(t, barycentrics) - world;
    float pointSquared = dot(offset, offset);
    float pointDistance = sqrt(pointSquared);
    direction = offset / max(pointDistance, 1e-4f);
    float cosine = dot(normal, direction);
    float3 edges = cross(t.v1 - t.v0, t.v2 - t.v0);
    float twiceArea = length(edges);
    if (!(cosine > 0.0f) || !(twiceArea > 0.0f)) return 0.0f;

    // The side it shines from: its vertices' normal, which knows it; both of a mesh without.
    float cosineThere = abs(dot(edges, direction)) / twiceArea;
    if (t.geometry.normalOffset)
    {
        float3 n0, n1, n2;
        float4 unusedTangent;
        VertexFrame(t.geometry, t.indices.x, n0, unusedTangent);
        VertexFrame(t.geometry, t.indices.y, n1, unusedTangent);
        VertexFrame(t.geometry, t.indices.z, n2, unusedTangent);
        float3 facing = ToWorldDirection(g_Instances[emitter.place.x], (1.0f - barycentrics.x - barycentrics.y) * n0 + barycentrics.x * n1 + barycentrics.y * n2);
        if (dot(facing, direction) > 0.0f) return 0.0f;
    }

    float3 radiance = min(EmissionAt(t, barycentrics), min(g_Frame.emission.y, SelfLitCeiling));
    if (!any(radiance > 0.0f)) return 0.0f;

    rayLength = max(pointDistance - 0.01f, 0.0f);
    return radiance * (cosine * cosineThere * twiceArea * chances / (TWO_PI * max(pointSquared, 1e-3f)));
}

// The diffuse light at a surface from the self-lit meshes the frame aims at: one chosen (ChooseEmitter), a point on it,
// through a shadow ray: an unbiased estimate of their diffuse light. Their specular light comes by the reflections' own
// rays meeting them.
float3 SampledEmitterLight(float3 world, float3 normal, float3 origin, float tolerance, inout Random random)
{
    uint chosen;
    float chances;
    if (!(ChooseEmitter(world, normal, random, chosen, chances) > 0.0f)) return 0.0f;

    float3 direction;
    float rayLength;
    float3 light = EmitterLightTowards(world, normal, chosen, chances, random, direction, rayLength);
    if (!any(light > 0.0f)) return 0.0f;

    return light * VisibilityFromSurface(origin, normal, tolerance, direction, rayLength, ShadowRayTowards(RayTowardsLamp));
}

// The share of the light on a leaf's far side it lets through to the near side, over the share it reflects
// (its albedo): a leaf is a thin surface that reflects and lets through light diffusely, as pbrt's
// DiffuseTransmissionMaterial. Green leaves let through a half to two thirds as much light as they reflect
// across the visible range (leaf optics measurements, PROSPECT). Without it a bush lit only by what its
// leaves reflected was black inside: the rays from inside it all met leaves within a metre (the shadow
// probe, 2026-10-24), each lit on its outer side alone. The sun's shadow rays still stop at a leaf: the
// light it lets through is scattered, which its glow here carries to what is around it.
static const float LeafTransmittance = 0.5f;

// Below this much light after the exposure, a sun or moon ray from a matte hit is traced only some of the time. Most hits at night
// spend a ray on moonlight too faint to show. Higher limits fade the picture, though the estimate stays unbiased: 2 took 2% off
// the jungle at night, where the moon is all the light there is (2026-11-02).
static const float DimSunRayLight = 0.5f;

// The chance a matte hit traces its ray to the sun, whose cosine there is `cosine`: 1 but for dim light under Ray Reconstruction, the
// only denoiser that has been tried with the noise this adds.
float SunRayChance(float cosine)
{
    if (g_Frame.reconstruction.x == 0u) return 1.0f;

    return saturate(luminance(g_Frame.sunColor.rgb) * cosine * g_Frame.nearFar.w / DimSunRayLight);
}

// The sun as a disc of its angular size at a hit: a shadow ray to a point on it from the side it lights,
// a leaf's far side too. Its light before the cosine and the albedo. A matte hit may leave the ray out (SunRayChance) and count the
// ones it traces for those: the cosine it is lit by cancels the chance's, so a counted ray stays near DimSunRayLight. The chance goes
// by the disc's brightest cosine, as a point near its edge lights a grazing hit more than its centre does. A reflection's hit keeps
// every ray: its specular and its normal map's cosine do not cancel, and what reflections clamp (BrightestHit) would keep less than a
// counted ray stands for.
float3 SunReaching(float3 world, float3 normal, float3 origin, float tolerance, bool leaf, bool isMatte, inout Random random, out float3 direction)
{
    direction = g_Frame.sunDirection.xyz;
    float3 towardsSun = g_Frame.sunDirection.xyz;
    bool sunFar = leaf && dot(normal, towardsSun) < 0.0f;
    float3 sunSide = sunFar ? -normal : normal;
    float cosine = dot(sunSide, towardsSun);
    if (!(cosine > 0.0f) || dot(g_Frame.sunColor.rgb, 1.0f) <= 0.0f) return 0.0f;

    float chance = isMatte ? SunRayChance(cosine + g_Frame.shadowParams.x) : 1.0f;
    if (chance < 1.0f && random.rand() >= chance) return 0.0f;

    direction = SunSample(random.rand2());
    float3 sunOrigin = sunFar ? LiftOffTriangle(world, sunSide) : origin;
    float visibility = VisibilityFromSurface(sunOrigin, sunSide, tolerance, direction, GI_SUN_SHADOW_DISTANCE, ShadowRayTowards(RayTowardsSun));
    if (visibility <= 0.0f) return 0.0f;

    visibility *= CloudShadowAt(world);
    return g_Frame.sunColor.rgb * (visibility * (sunFar ? LeafTransmittance : 1.0f) / chance);
}

// With the cosine, its light before the albedo.
float3 SunLight(float3 world, float3 normal, float3 origin, float tolerance, bool leaf, inout Random random)
{
    float3 direction;
    return SunReaching(world, normal, origin, tolerance, leaf, true, random, direction) * abs(dot(normal, g_Frame.sunDirection.xyz));
}

// The light at a hit from one of the frame's point and spot lights (ChooseLocalLight), through a shadow ray to it: its
// light before the cosine, over the chance it was chosen. A lamp and a self-lit mesh each keep their own ray: one ray
// shared between them, chosen by their light without the shadow (2026-11-27), made the global illumination boil on a
// still frame under Ray Reconstruction from Mother Base's stairwells to the prologue's hospital (bisected, 2026-12-03).
float3 SampledLocalLightReaching(float3 world, float3 normal, float3 origin, float tolerance, inout Random random, out float3 towardsLight,
    bool compensateExposure)
{
    float3 reaching, lamp;
    float rayLength;
    if (!(ChooseLocalLight(world, normal, random, compensateExposure, reaching, towardsLight, rayLength, lamp) > 0.0f)) return 0.0f;

    float visibility = rayLength > 0.0f ? VisibilityFromSurface(origin, normal, tolerance, towardsLight, rayLength, ShadowRayTowards(RayTowardsLamp), lamp) : 1.0f;
    return reaching * visibility;
}

// The light a hit sends towards `toEye` from the sun, a point or spot light and a self-lit mesh: their diffuse light
// by its albedo, and with path tracing the sun's and the light's specular light by GGX, as the sun pass and the lamps
// shade what the camera sees; a self-lit mesh's specular light is the specular ray that meets it. `origin` and
// `tolerance` as LiftOffTriangle and CopyTolerance give them for its triangle.
float3 HitOwnLight(HitMaterial material, float3 toEye, float3 origin, float tolerance, inout Random random, bool compensateExposure)
{
    float3 toSun, toLight;
    float3 sun = SunReaching(material.world, material.geometric, origin, tolerance, material.isLeaf, material.isMatte, random, toSun);
    float3 lamp = SampledLocalLightReaching(material.world, material.geometric, origin, tolerance, random, toLight, compensateExposure);
    float sunCosine = dot(material.normal, toSun);
    float3 light = material.albedo * (sun * (material.isLeaf ? abs(sunCosine) : saturate(sunCosine)) + lamp * saturate(dot(material.normal, toLight)));
    light += material.albedo * SampledEmitterLight(material.world, material.geometric, origin, tolerance, random);
    if (!any(material.specularColor > 0.0f)) return light;

    float3 specular = GgxSpecular(sun, material.normal, toEye, toSun, material.roughness, material.specularColor);
    return light + specular + GgxSpecular(lamp, material.normal, toEye, toLight, material.roughness, material.specularColor);
}

// The side a hit's cosine-weighted ray leaves from, and what its light counts: a leaf's ray goes to its
// far side in proportion to what that side gives, so either side's ray counts the same.
float3 BounceSide(float3 normal, bool leaf, inout Random random, out float weight)
{
    weight = leaf ? 1.0f + LeafTransmittance : 1.0f;
    return leaf && random.rand() * weight >= 1.0f ? -normal : normal;
}

// The light a bounce's hit the cache has nothing for reflects from the sun, the sky, the frame's point and spot lights and self-lit meshes, in the
// game's diffuse light units times albedo; a leaf adds what it lets through from its far side.
float3 HitDirectLight(float3 world, float3 normal, float3 albedo, bool leaf, inout Random random)
{
    float3 origin = LiftOffTriangle(world, normal);
    float tolerance = CopyTolerance(world);
    float3 light = SunLight(world, normal, origin, tolerance, leaf, random);
    float3 toLight;
    // The cache stores pre-exposure radiance and applies the current exposure when read, so glow lights here use raw strength.
    light += SampledLocalLightReaching(world, normal, origin, tolerance, random, toLight, false) * saturate(dot(normal, toLight));
    light += SampledEmitterLight(world, normal, origin, tolerance, random);

    // The sky through a cosine-weighted ray: its radiance is irradiance over pi for that sample.
    float skyWeight;
    float3 skySide = BounceSide(normal, leaf, random, skyWeight);
    float3 skyDirection = mapToCosineHemisphere(random.rand2(), skySide);
    float3 skyOrigin = all(skySide == normal) ? origin : LiftOffTriangle(world, skySide);
    light += SkyRadiance(skyDirection) * (skyWeight * VisibilityFromSurface(skyOrigin, skySide, tolerance, skyDirection, 1e4f, RayTowardsSurface));
    return albedo * light;
}

#endif
