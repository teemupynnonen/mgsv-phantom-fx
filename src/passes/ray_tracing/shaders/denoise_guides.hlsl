// The guides NRD's RELAX denoisers share when DLSS Ray Reconstruction does not denoise the traced light
// (radiance_denoiser.hpp): the frame's motion and view depth, and the G-buffer's normal and roughness.
#include "gi_hit_light.hlsli"
#include "NRD.hlsli"

Texture2D<float4> g_Guide_NormalRoughness : register(t18);
RWTexture2D<float4> g_DenoiseMotion : register(u109);
RWTexture2D<float4> g_DenoiseNormalRoughness : register(u110);
RWTexture2D<float> g_DenoiseViewZ : register(u111);

[numthreads(8, 8, 1)]
void PrepareDenoiseGuides(uint2 did : SV_DispatchThreadID)
{
    if (any(did >= g_BufferDimensions)) return;

    float depth = g_Depth.Load(int3(did, 0));
    float4 guide = g_Guide_NormalRoughness.Load(int3(did, 0));
    if (depth <= 0.0f || dot(guide.xyz, guide.xyz) <= 1e-8f)
    {
        g_DenoiseMotion[did] = 0.0f;
        g_DenoiseNormalRoughness[did] = NRD_FrontEnd_PackNormalAndRoughness(float3(0.0f, 0.0f, 1.0f), 1.0f, 0.0f);
        g_DenoiseViewZ[did] = GI_LIGHT_SKY_VIEW_Z;
        return;
    }

    float viewZ = toLinearDepth(depth, g_Frame.nearFar.xy);
    float2 motion;
    float previousViewZ;
    CameraMotionOf(did, depth, motion, previousViewZ);
    float2 moved;
    if (ObjectMotion(int2(did), moved)) motion = JitterUv(g_Frame.jitter.xy) - moved / g_Frame.dimensions.xy;

    g_DenoiseMotion[did] = float4(motion, previousViewZ - viewZ, 0.0f);
    float material = IsStrandPixel(g_Normal.Load(int3(did, 0))) ? GI_LIGHT_STRAND_MATERIAL : 0.0f;
    g_DenoiseNormalRoughness[did] = NRD_FrontEnd_PackNormalAndRoughness(normalize(guide.xyz), saturate(guide.w), material);
    g_DenoiseViewZ[did] = viewZ;
}
