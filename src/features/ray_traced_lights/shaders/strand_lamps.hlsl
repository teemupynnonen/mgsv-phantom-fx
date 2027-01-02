// Which lights reach the strand hair (features/strand_hair), a ray to each one's centre. One share over them all, as the other
// surfaces have (light_shadows.hlsl), is no use to hair: it takes light from every side, so a lamp behind the head would shine
// through it by the share of the lamp in front.
#include "gi_shadow.hlsli"

RWTexture2D<uint4> g_StrandLamps : register(u116); // A bit for each light, in the order the light pass gave them

uint4 LampsReaching(uint2 did, float3 position, float3 normal)
{
    Random random = MakeRandom(g_Frame.dimensions.z, did.y * g_Frame.dimensions.x + did.x);
    PixelSurface surface = PixelSurfaceAt(did, position, normal);
    float2 cone = PixelCone(position, 0.0f);
    uint4 reaching = 0u;
    uint place = 0u;
    for (uint i = 0; i < g_Frame.localLightCount.x; ++i)
    {
        // A glow made a lamp is none the light pass draws: direct lighting lights the strands with it.
        if (g_Frame.localLights[i].glow.x != 0u) continue;

        const uint own = place++;
        GILocalLight light = FrameLight(i, true);
        float3 toLight;
        float lightDistance;
        if (luminance(LocalLightAt(light, position, normal, toLight, lightDistance)) <= 0.0f) continue;

        float3 origin, facing;
        float tolerance;
        ShadowRayStart(surface, toLight, origin, facing, tolerance);
        float rayLength = lightDistance - ClearanceTowards(light, toLight);
        float blocker, transmittance;
        if (rayLength > 0.0f && SurfaceRayBlocked(origin, facing, tolerance, toLight, rayLength, cone, true, 0.0f, ShadowRayTowards(RayTowardsLamp),
            random, blocker, transmittance, light.position.xyz))
            continue;

        reaching[own / 32u] |= 1u << (own % 32u);
    }
    return reaching;
}

[numthreads(8, 8, 1)]
void TraceStrandLamps(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_Frame.dimensions.xy)) return;

    float depth = g_Depth.Load(int3(did, 0));
    float4 packedNormal = g_Normal.Load(int3(did, 0));
    g_IsFromStrands = depth > 0.0f && IsStrandPixel(packedNormal);
    if (g_IsFromStrands) g_StrandLamps[did] = LampsReaching(did, DepthPosition(did, depth), DecodeNormal(packedNormal));
}
