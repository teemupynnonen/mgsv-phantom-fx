// The sun's ray-traced shadows (docs/DEVELOPMENT.md, "Ray-traced shadows"): g_Frame.rayCounts.x (one by
// default) shadow rays from each pixel towards a point on the sun's disc, then NVIDIA's NRD SIGMA
// shadow denoiser (shadow_denoiser.hpp; gi_shadow.hlsli). The trace writes the denoiser's penumbra
// input and guides, and UnpackShadow turns its packed output into what the sun pass reads.
//
// Cut-out geometry with the game's alpha (GI_GEOMETRY_ALPHA_TEXTURE) casts its own shadow, holes and
// all. The game's shadow map keeps the shadows of cut-out geometry without it where it reaches: the
// rays let the sun through it there, and the sun pass takes the darker of the two shadows. Beyond the
// shadow map, where the game has no shadow, the rays take it as letting half the sun through.
#include "gi_shadow_sigma.hlsli"
#include "NRD.hlsli"

// How far a point lies beyond the game's shadow map: 0 inside it, 1 past its fade, as
// SunLight_DL_CS_ES fades its shadow to lit (passes/shaders/sun_light.ps.hlsl). In view space the
// fade runs from the point (0, 0, c8.x); its distance from there follows from the distance to the
// eye and the view depth.
float BeyondShadowMap(float3 position, float depth)
{
    if (g_Frame.shadowRange.w == 0.0f) return 1.0f;

    float centre = g_Frame.shadowRange.x;
    float viewDepth = toLinearDepth(depth, g_Frame.nearFar.xy);
    float toEye = distance(position, g_Frame.eye.xyz);
    float fromCentre = sqrt(max(toEye * toEye - 2.0f * viewDepth * centre + centre * centre, 0.0f));
    float fade = saturate(max(fromCentre - g_Frame.shadowRange.y, 0.0f) * g_Frame.shadowRange.z) * (viewDepth >= centre ? 1.0f : 0.0f);
    return fade * fade;
}

// g_Frame.rayCounts.x rays a pixel (one by default): the denoiser's penumbra input (NRD's IN_PENUMBRA:
// the occluder's distance times the sun's angular radius, >= NRD_FP16_MAX where the rays reached the
// sun, 0 on a backfaced surface) and its guides (view depth, normal and 2.5D motion). For DLSS Ray
// Reconstruction the rays' shadow goes straight to the output.
//
// One ray and several rays are separate entry points: a runtime loop around the traversal makes the
// single-ray default several milliseconds slower on Intel Arc, so the one-ray kernel has none.
void PrepareShadows(uint2 did, float depth, float4 packedNormal, out float3 normal, out float3 position)
{
    normal = DecodeNormal(packedNormal);
    float viewZ = toLinearDepth(depth, g_Frame.nearFar.xy);
    float2 motion;
    float previousViewZ;
    CameraMotionOf(did, depth, motion, previousViewZ);
    float2 moved;
    bool movingMesh = ObjectMotion(int2(did), moved);
    if (movingMesh) motion = JitterUv(g_Frame.jitter.xy) - moved / g_Frame.dimensions.xy;
    float depthChange = previousViewZ - viewZ;
    if (movingMesh)
    {
        float2 lastUv = (did + 0.5f) / g_Frame.dimensions.xy + motion;
        if (all(lastUv > 0.0f) && all(lastUv < 1.0f))
        {
            float lastViewZ = g_Shadow_LastViewZ[min(uint2(lastUv * g_Frame.dimensions.xy), g_Frame.dimensions.xy - 1)];
            if (abs(lastViewZ - viewZ) < 0.1f * viewZ) depthChange = lastViewZ - viewZ;
        }
    }
    g_Shadow_ViewZ[did] = viewZ;
    g_Shadow_NormalRoughness[did] = NRD_FrontEnd_PackNormalAndRoughness(normal, 1.0f, 0.0f);
    g_Shadow_Motion[did] = float4(motion, depthChange, 0.0f);
    position = DepthPosition(did, depth);
}

bool FacesAway(float4 packedNormal, float3 normal)
{
    return g_Frame.reconstruction.y != 0u && packedNormal.w > 5.0f / 6.0f && dot(normal, g_Frame.sunDirection.xyz) < -0.05f;
}

void WritePenumbra(uint2 did, float3 position, float nearestBlocker, bool anyBlocked, float light, Random random)
{
    bool lit = random.rand() < light;
    // A hit's distance to its first occluder gives the penumbra; a miss is lit, the sentinel
    // NRD takes for no occluder. Clouds with no geometric blocker use their layer's height.
    float occluderDistance = NRD_FP16_MAX;
    if (!lit)
    {
        occluderDistance = nearestBlocker;
        if (!anyBlocked && !(occluderDistance < NRD_FP16_MAX))
        {
            const float toLayer = g_Frame.sunDirection.y > 0.05f && g_Frame.cloudShadow.z > 0.0f
                ? max(g_Frame.cloudShadow.w - position.y, 0.0f) / g_Frame.sunDirection.y
                : 0.0f;
            occluderDistance = min(toLayer, NRD_FP16_MAX * 0.5f);
        }
        // Keep a shadowed pixel out of NRD's backfaced sentinel (0) when the blocker touches it.
        occluderDistance = max(occluderDistance, 1e-3f);
    }
    g_Shadow_Penumbra[did] = SIGMA_FrontEnd_PackPenumbra(occluderDistance, g_Frame.shadowParams.x);
}

[numthreads(8, 4, 1)]
void TraceSunShadows(uint2 gtid : SV_GroupThreadID, uint2 gid : SV_GroupID)
{
    uint2 did = gid * uint2(8, 4) + gtid;
    if (any(did >= g_Frame.dimensions.xy)) return;

    float depth = g_Depth.Load(int3(did, 0));
    float4 packedNormal = g_Normal.Load(int3(did, 0));
    if (depth <= 0.0f || dot(packedNormal.xyz, packedNormal.xyz) == 0.0f)
    {
        g_Shadow_Penumbra[did] = NRD_FP16_MAX;
        g_Shadow_ViewZ[did] = GI_SHADOW_SKY_VIEW_Z;
        g_Shadow_NormalRoughness[did] = NRD_FrontEnd_PackNormalAndRoughness(float3(0.0f, 0.0f, 1.0f), 1.0f, 0.0f);
        g_Shadow_Motion[did] = 0.0f;
        if (g_Frame.reconstruction.x != 0u) g_Shadow_Output[did] = 1.0f;
        return;
    }

    float3 normal, position;
    PrepareShadows(did, depth, packedNormal, normal, position);
    g_IsFromStrands = IsStrandPixel(packedNormal);
    // The sun pass gives no sun at all to a pixel whose G-buffer normal faces away from the sun unless it is
    // translucent: its ray would change nothing there, so it takes the shadow a blocked ray gives, for the denoiser
    // too. Only pixels the pack knows to be opaque (alpha 1), and with a margin for the normals' 10 bits and the sun
    // pass's direction, which is the last frame's. Only with traced reflections: the sun passes without it that have the
    // sky reflection (SKY_REFLECTION 1) light it by this same shadow, so a skipped pixel would lose its reflection.
    float light = 1.0f;
    if (FacesAway(packedNormal, normal))
    {
        // Backfaced, which NRD takes as 0 (IsBackfaced): no penumbra.
        light = 0.0f;
        g_Shadow_Penumbra[did] = 0.0f;
    }
    else
    {
        Random random = MakeRandom(g_Frame.dimensions.z, did.y * g_Frame.dimensions.x + did.x);
        PixelSurface surface = PixelSurfaceAt(did, position, normal);
        float2 cone = PixelCone(position, 0.0f);
        float blocking = BeyondShadowMap(position, depth) * g_Frame.shadowParams.y;
        float cloud = CloudShadowAt(position);
        float3 toSun = SunSample(random.rand2());
        float3 origin, facing;
        float tolerance;
        ShadowRayStart(surface, toSun, origin, facing, tolerance);
        float blocker, transmittance;
        bool blocked = SurfaceRayBlocked(origin, facing, tolerance, toSun, g_Frame.shadowParams.z, cone, true, blocking,
            ShadowRayTowards(RayTowardsSun), random, blocker, transmittance);
        transmittance *= cloud;
        light = blocked ? 0.0f : transmittance;
        WritePenumbra(did, position, blocker, blocked, light, random);
    }

    // DLSS Ray Reconstruction denoises the image: the sun pass reads the ray as it is, with what hair and glass let
    // through as it is too. Drawn as a coin toss, a pane's dirt boiled under it, half its pixels flipping each frame.
    if (g_Frame.reconstruction.x != 0u) g_Shadow_Output[did] = light;
}

[numthreads(8, 4, 1)]
void TraceSunShadowsMulti(uint2 gtid : SV_GroupThreadID, uint2 gid : SV_GroupID)
{
    uint2 did = gid * uint2(8, 4) + gtid;
    if (any(did >= g_Frame.dimensions.xy)) return;

    float depth = g_Depth.Load(int3(did, 0));
    float4 packedNormal = g_Normal.Load(int3(did, 0));
    if (depth <= 0.0f || dot(packedNormal.xyz, packedNormal.xyz) == 0.0f)
    {
        g_Shadow_Penumbra[did] = NRD_FP16_MAX;
        g_Shadow_ViewZ[did] = GI_SHADOW_SKY_VIEW_Z;
        g_Shadow_NormalRoughness[did] = NRD_FrontEnd_PackNormalAndRoughness(float3(0.0f, 0.0f, 1.0f), 1.0f, 0.0f);
        g_Shadow_Motion[did] = 0.0f;
        if (g_Frame.reconstruction.x != 0u) g_Shadow_Output[did] = 1.0f;
        return;
    }

    float3 normal, position;
    PrepareShadows(did, depth, packedNormal, normal, position);
    g_IsFromStrands = IsStrandPixel(packedNormal);
    float light = 1.0f;
    if (FacesAway(packedNormal, normal))
    {
        light = 0.0f;
        g_Shadow_Penumbra[did] = 0.0f;
    }
    else
    {
        Random random = MakeRandom(g_Frame.dimensions.z, did.y * g_Frame.dimensions.x + did.x);
        uint rays = clamp(g_Frame.rayCounts.x, 1u, 4u);
        PixelSurface surface = PixelSurfaceAt(did, position, normal);
        float2 cone = PixelCone(position, 0.0f);
        float blocking = BeyondShadowMap(position, depth) * g_Frame.shadowParams.y;
        float cloud = CloudShadowAt(position);
        float visible = 0.0f;
        float nearestBlocker = NRD_FP16_MAX;
        bool anyBlocked = false;
        for (uint ray = 0; ray < rays; ++ray)
        {
            float3 toSun = SunSample(random.rand2());
            float3 origin, facing;
            float tolerance;
            ShadowRayStart(surface, toSun, origin, facing, tolerance);
            // Rays to the sun run parallel: each keeps its pixel's footprint. The sun's size comes from
            // spreading the rays over its disc; a cone widened by it as well took cut-out alpha from
            // coarse levels of detail, where a pylon's thin bars fell under the threshold.
            float blocker, transmittance;
            bool blocked = SurfaceRayBlocked(origin, facing, tolerance, toSun, g_Frame.shadowParams.z, cone, true, blocking,
                ShadowRayTowards(RayTowardsSun), random, blocker, transmittance);
            // The clouds above shade the sun as well, softly: what they let through is a chance of light, as hair and glass are.
            transmittance *= cloud;
            visible += blocked ? 0.0f : transmittance;
            nearestBlocker = min(nearestBlocker, blocker);
            anyBlocked = anyBlocked || blocked;
        }
        light = visible / float(rays);
        WritePenumbra(did, position, nearestBlocker, anyBlocked, light, random);
    }

    if (g_Frame.reconstruction.x != 0u) g_Shadow_Output[did] = light;
}

// NRD's SIGMA shadow output is packed for precision (SIGMA_BackEnd_UnpackShadow squares it); the sun
// pass reads the shadow itself.
[numthreads(8, 8, 1)]
void UnpackShadow(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_Frame.dimensions.xy)) return;

    g_Shadow_Output[did] = SIGMA_BackEnd_UnpackShadow(g_Shadow_Denoised[did]);
}

// ---- Diagnostics: the shadow debug view and probe ----
// The sun ray from a pixel as the shadow rays trace it, but towards the sun's centre, without chance and
// stopping at hair, so the view shows it; and the whole ray past copies of the surface, cut-outs without
// their texture letting it through.

RWStructuredBuffer<GIShadowProbe> g_ShadowProbe : register(u77);
RWTexture2D<float4> g_ShadowDebug : register(u78); // The debug view, blended over the image

struct DebugRay
{
    PixelSurface surface; // The surface it leaves
    float3 origin, normal, direction;
    float tolerance, nearEnd, beyond;
    uint copies;      // Copies of the surface skipped in the near segment
    SceneHit nearHit; // The shadow rays' near segment, past copies
    SceneHit farHit;  // The shadow rays' far segment; beyond the shadow map, cut-out geometry without the game's alpha as opaque
    SceneHit anyHit;  // The whole ray, past copies near the surface; cut-outs without their texture let it through
};

DebugRay TraceDebugRay(uint2 pixel, float3 position, float3 normal, float depth)
{
    DebugRay r;
    r.direction = g_Frame.sunDirection.xyz;
    r.surface = PixelSurfaceAt(pixel, position, normal);
    ShadowRayStart(r.surface, r.direction, r.origin, r.normal, r.tolerance);
    r.beyond = BeyondShadowMap(position, depth);
    float rayLength = g_Frame.shadowParams.z;
    r.nearEnd = NearEnd(r.normal, r.tolerance, r.direction, rayLength);
    r.nearHit = TraceFromSurface(r.origin, r.normal, r.tolerance, r.direction, r.nearEnd, GI_MASK_SCENE, true, PixelCone(position, 0.0f), ShadowRayTowards(RayTowardsSun), r.copies);

    // Beyond the shadow map the shadow rays take cut-out geometry without the game's alpha as blocking
    // with chance: here always. Inside, they let the sun through it.
    r.farHit = TraceClosest(r.origin, r.direction, r.nearEnd, rayLength, GI_MASK_SCENE, true, r.beyond > 0.0f, PixelCone(position, 0.0f));
    uint wholeRayCopies;
    r.anyHit = TraceFromSurface(r.origin, r.normal, r.tolerance, r.direction, rayLength, GI_MASK_SCENE, true, PixelCone(position, 0.0f), ShadowRayTowards(RayTowardsSun),
        wholeRayCopies);
    return r;
}

// The debug view of where a pixel's shadow rays leave (PixelSurfaceAt), against the depth's point and
// the G-buffer's normal. Grey: from the depth's point, the scene having no surface near it. Blue: the
// scene's surface there faces over 60 degrees away from the game's normal. Otherwise red where it lies
// nearer the eye than the depth's point, cyan where farther, clear up to 5 mm apart and full from 3 cm.
float4 ShadowStartColor(uint2 pixel, float3 position, float3 normal)
{
    PixelSurface surface = PixelSurfaceAt(pixel, position, normal);
    if (!surface.isExact) return float4(0.5f, 0.5f, 0.5f, 0.6f);
    if (dot(surface.normal, normal) < 0.5f) return float4(0.2f, 0.3f, 1.0f, 0.75f);

    float apart = distance(surface.position, g_Frame.eye.xyz) - distance(position, g_Frame.eye.xyz);
    float strength = saturate((abs(apart) - 0.005f) / 0.025f);
    return float4(apart < 0.0f ? float3(1.0f, 0.1f, 0.1f) : float3(0.0f, 1.0f, 1.0f), 0.75f * strength);
}

// The debug view: what blocks each pixel's sun ray. Lavender: one of the game's models or characters;
// brown: the terrain; yellow: cut-out geometry; olive: cut-out geometry without its texture, which the
// rays let the sun through inside the shadow map; magenta: anything else only the whole ray finds.
// Clear where the sun reaches. With shadowDiagnostics.y, where the shadow rays leave instead
// (ShadowStartColor). The upscaler's composite marks the probe's pixel with a cross.
[numthreads(8, 8, 1)]
void DebugShadows(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_Frame.dimensions.xy)) return;

    float depth = g_Depth.Load(int3(did, 0));
    float4 color = 0.0f;
    if (depth > 0.0f)
    {
        float3 position = DepthPosition(did, depth);
        float3 normal = DecodeNormal(g_Normal.Load(int3(did, 0)));
        if (g_Frame.shadowDiagnostics.y)
        {
            g_ShadowDebug[did] = ShadowStartColor(did, position, normal);
            return;
        }

        DebugRay r = TraceDebugRay(did, position, normal, depth);
        SceneHit real = r.farHit;
        if (r.nearHit.hit) real = r.nearHit;
        if (real.hit)
        {
            uint kind = InstanceKind(g_Instances[real.instance]);
            SceneTriangle t = LoadTriangle(real.instance, real.geometry, real.primitive);
            if (t.geometry.flags & GI_GEOMETRY_CUT_OUT) color = float4(1.0f, 0.9f, 0.0f, 0.6f);
            else if (kind & GI_INSTANCE_TERRAIN) color = float4(0.75f, 0.5f, 0.25f, 0.6f);
            else color = float4(0.55f, 0.45f, 1.0f, 0.6f);
        }
        else if (r.anyHit.hit)
        {
            SceneTriangle t = LoadTriangle(r.anyHit.instance, r.anyHit.geometry, r.anyHit.primitive);
            color = (t.geometry.flags & GI_GEOMETRY_CUT_OUT) ? float4(0.5f, 0.45f, 0.0f, 0.6f) : float4(1.0f, 0.0f, 1.0f, 0.75f);
        }
    }

    g_ShadowDebug[did] = color;
}

groupshared float3 g_ProbeGBufferNormal, g_ProbeSurfaceNormal, g_ProbeOrigin;
groupshared float g_ProbeTolerance;
groupshared uint g_ProbeValid;
groupshared uint4 g_ProbeLightHits[GI_PROBE_LIGHT_RAYS];

// The probe, one group: its pixel's sun ray (the screen's centre, or the one a debug case asks for), then
// its global illumination rays. Needs this frame's shadow passes done.
[numthreads(64, 1, 1)]
void ProbeShadows(uint index : SV_GroupIndex)
{
    if (index == 0)
    {
        g_ProbeValid = 0;

        GIShadowProbe probe = (GIShadowProbe)0;
        probe.terrain.w = float(g_Frame.dimensions.z);
        uint2 centre = g_Frame.shadowDiagnostics.zw;
        float depth = g_Depth.Load(int3(centre, 0));
        probe.receiver.w = depth;
        if (depth > 0.0f)
        {
            float3 position = DepthPosition(centre, depth);
            float3 normal = DecodeNormal(g_Normal.Load(int3(centre, 0)));
            DebugRay r = TraceDebugRay(centre, position, normal, depth);
            probe.receiver.xyz = position;
            probe.normal = float4(normal, distance(position, g_Frame.eye.xyz));
            probe.ray = float4(r.direction, r.beyond);
            probe.segments = float4(r.nearEnd, r.tolerance, r.nearHit.hit ? r.nearHit.distance : -1.0f, r.farHit.hit ? r.farHit.distance : -1.0f);
            probe.hits = uint4(r.copies, r.nearHit.hit ? r.nearHit.instance + 1 : 0, r.farHit.hit ? r.farHit.instance + 1 : 0,
                r.anyHit.hit ? r.anyHit.instance + 1 : 0);
            if (r.anyHit.hit)
            {
                SceneTriangle t = LoadTriangle(r.anyHit.instance, r.anyHit.geometry, r.anyHit.primitive);
                uint kind = InstanceKind(g_Instances[r.anyHit.instance]);
                probe.hitGeometry = uint4(t.row, kind | (t.geometry.flags << 16), r.anyHit.geometry | (r.anyHit.frontFace ? 1u << 31 : 0u),
                    asuint(r.anyHit.distance));
                if (kind & GI_INSTANCE_TERRAIN)
                {
                    float3 corner = t.v0.y >= t.v1.y && t.v0.y >= t.v2.y ? t.v0 : t.v1.y >= t.v2.y ? t.v1 : t.v2;
                    probe.terrain.xyz = float3(corner.y, TerrainPoint(corner.xz).y, TerrainTile(TerrainUv(corner.xz)).z);
                }
            }

            // Where the rays start: the surface they leave, which side, and whatever the lift off it passes
            // through on the way (back from the start, stopping short of the surface itself).
            float3 lift = r.origin - r.surface.position;
            float liftLength = length(lift);
            probe.start = float4(r.surface.normal, r.surface.isExact ? 1.0f : 0.0f);
            probe.lift = float4(lift, dot(r.normal, r.surface.normal) < 0.0f ? 1.0f : 0.0f);
            if (r.surface.isExact)
                probe.startHit = uint4(r.surface.hit.instance + 1, r.surface.hit.geometry, r.surface.hit.primitive, r.anyHit.primitive);
            if (liftLength > 0.0f)
                probe.crossed = ProbeHit(TraceClosest(r.origin, -lift / liftLength, 0.0f, 0.95f * liftLength, GI_MASK_SCENE, true, false,
                    PixelCone(position, 0.0f)));

            // The pane the sun's ray crosses, and what it lets through: the first glass along it, as a ray towards a light
            // meets it (PaneTransmittance).
            {
                float footprint = LightCone(r.origin).x;
                for (uint step = 0; step < 4; ++step)
                {
                    SceneHit pane = TraceClosest(r.origin, r.direction, step == 0 ? 0.0f : 0.0001f, g_Frame.shadowParams.z, GI_MASK_SCENE, true, false,
                        PixelCone(position, 0.0f), true);
                    if (!pane.hit) break;
                    uint row = FirstGeometry(g_Instances[pane.instance]) + pane.geometry;
                    if ((g_Geometries[row].flags & GI_GEOMETRY_GLASS) == 0) break;

                    float3x4 toWorld = (float3x4)0;
                    const uint geometry = pane.geometry;
                    GIGeometry paneGeometry = g_Geometries[row];
                    float cover = 0.0f;
                    if (paneGeometry.texture && (paneGeometry.flags & GI_GEOMETRY_UV))
                    {
                        uint3 i = TriangleIndices(paneGeometry, pane.primitive);
                        float2 uv0 = VertexUV(paneGeometry, i.x), uv1 = VertexUV(paneGeometry, i.y), uv2 = VertexUV(paneGeometry, i.z);
                        float2 uv = (1.0f - pane.barycentrics.x - pane.barycentrics.y) * uv0 + pane.barycentrics.x * uv1 + pane.barycentrics.y * uv2;
                        Texture2D<float4> mask = g_SceneTextures[NonUniformResourceIndex(paneGeometry.texture - 1)];
                        cover = GlassCover(mask.SampleLevel(g_WrapSampler, uv, 0.0f));
                    }

                    // At the mask's sharpest level (footprint 0), so the probe says what the mask holds there.
                    probe.glass = float4(cover, PaneTransmittance(row, pane.primitive, pane.barycentrics, 0.0f, toWorld), float(row),
                        pane.frontFace ? 1.0f : 0.0f);
                    probe.glassHit = uint4(pane.instance + 1, geometry, pane.primitive, paneGeometry.texture);
                    break;
                }
            }

            bool rayLit = g_Shadow_Penumbra[centre] >= NRD_FP16_MAX;
            probe.shadow = float4(g_Shadow_Output[centre], rayLit ? 1.0f : 0.0f, 0.0f, 0.0f);
            // The camera's ray through the centre pixel, as the scene view traces it.
            float3 farPoint = DepthPosition(centre, 1e-6f);
            probe.view = ProbeHit(TraceClosest(g_Frame.eye.xyz, normalize(farPoint - g_Frame.eye.xyz), 1e5f));
            g_ProbeGBufferNormal = normal;
            g_ProbeSurfaceNormal = r.surface.normal;
            PixelRayStart(r.surface, r.surface.normal, g_ProbeOrigin, g_ProbeTolerance);
            g_ProbeValid = 1;
        }

        g_ShadowProbe[0] = probe;
    }

    GroupMemoryBarrierWithGroupSync();

    // The centre pixel's global illumination rays, as the probes trace theirs, spread evenly.
    if (index < GI_PROBE_LIGHT_RAYS)
    {
        uint4 lightHit = 0u;
        if (g_ProbeValid)
        {
            float2 spread = float2((index + 0.5f) / GI_PROBE_LIGHT_RAYS, frac(index * 0.618034f));
            float3 direction = MirrorAboveSurface(mapToCosineHemisphere(spread, g_ProbeGBufferNormal), g_ProbeSurfaceNormal);
            lightHit = ProbeHit(TraceFromSurface(g_ProbeOrigin, g_ProbeSurfaceNormal, g_ProbeTolerance, direction, 1e9f));
        }

        g_ProbeLightHits[index] = lightHit;
    }

    GroupMemoryBarrierWithGroupSync();
    if (index == 0)
    {
        uint4 lightRays = 0u, nearest = 0u;
        for (uint ray = 0; ray < GI_PROBE_LIGHT_RAYS; ++ray)
        {
            uint4 hit = g_ProbeLightHits[ray];
            if (!hit.x)
            {
                ++lightRays.z;
                continue;
            }

            float hitDistance = asfloat(hit.w);
            lightRays += uint4(hitDistance < 1.0f, hitDistance < 10.0f, 0, (hit.y >> 31) == 0);
            if (!nearest.x || hitDistance < asfloat(nearest.w)) nearest = hit;
        }

        g_ShadowProbe[0].lightRays = lightRays;
        g_ShadowProbe[0].lightNearest = nearest;
    }
}
