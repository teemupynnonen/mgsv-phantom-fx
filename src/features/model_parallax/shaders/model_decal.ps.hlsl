// The game's model decal shader (fox3ddf_blin_decal_ps: patches modelled over the ground or a wall, one colour, normal and specular
// map, blended into the G-buffer by the colour's alpha) as its disassembly reads, with the walls' parallax occlusion mapping added
// (blin.ps.hlsl). It blends as the ground decals do, so it leaves the relief target and the depth as they do (decal.ps.hlsl).
#include "parallax.hlsli"

cbuffer cPSSystem : register(b0)
{
    float4 m_param; // w the alpha test's threshold
    float4 m_renderInfo;
    float4 m_renderBuffer;
    float4 m_dominantLightDir;
};

Texture2D<float4> g_tex_diffuse : register(t0);
Texture2D<float4> g_tex_normal : register(t1);
Texture2D<float4> g_tex_srm : register(t2);
Texture2D<float4> g_tex_mesh : register(t15);

SamplerState g_sampler_diffuse : register(s0);
SamplerState g_sampler_srm : register(s2);
SamplerState g_samplerPoint_Wrap : register(s8);

struct Output
{
    float4 color0 : SV_Target0;
    float4 color1 : SV_Target1;
    float4 color2 : SV_Target2;
    // passes/relief_target.hpp, as decal.ps.hlsl.
    float4 relief : SV_Target3;
    float depth : SV_DepthGreaterEqual;
};

// Every input in the game's vertex shader's order, so each lands in its register.
Output main(centroid float4 position : SV_Position, float4 color : COLOR0, float2 uv : TEXCOORD0, float3 tangentToView0 : TEXCOORD5,
    float3 tangentToView1 : TEXCOORD6, float3 tangentToView2 : TEXCOORD7)
{
    const float2 uvDx = ddx_fine(uv), uvDy = ddy_fine(uv);
    float reliefDepth, hitDepth, occlusion, shadow;
    const float2 marched = March(position, uv, uvDx, uvDy, reliefDepth, hitDepth, occlusion, shadow);

    // ---- The game's fetches, at the marched point, with the pixel's own gradients so mips do not jump at the relief's edges ----
    const float4 albedo = g_tex_diffuse.SampleGrad(g_sampler_diffuse, marched, uvDx, uvDy);
    float3 normal = DecodeNormalTexture(g_tex_normal.SampleGrad(HeightSampler, marched, uvDx, uvDy).wy);
    const float3 srm = g_tex_srm.SampleGrad(g_sampler_srm, marched, uvDx, uvDy).xyz;

    // ---- alphaTest: the colour's alpha against the threshold, and the vertex's alpha, each through the dither ----
    const float4 mask = g_tex_mesh.Sample(g_samplerPoint_Wrap, (position.xy - 0.5f) * 0.125f);
    if (albedo.w - m_param.w * mask.w < 0.0f || color.w - mask.x < 0.0f) discard;

    // ---- The development views, on a flat normal so the light does not hide them ----
    const float3 outAlbedo = ViewColor(albedo.xyz, marched, uv, reliefDepth);
    if (View > 0.5f) normal = float3(0.0f, 0.0f, 1.0f);

    float3 viewNormal = normalize(tangentToView0) * normal.x + normalize(tangentToView1) * normal.y + normalize(tangentToView2) * normal.z;
    viewNormal = normalize(viewNormal);

    // ---- The G-buffer, every target blended by the colour's alpha ----
    const float alpha = albedo.w;
    Output output;
    output.color0 = float4(outAlbedo, alpha);
    output.color1 = float4(viewNormal.xy * 0.5f + 0.5f, sqrt(viewNormal.z * 0.5f + 0.5f), alpha);
    output.color2 = float4(srm.y, srm.x, srm.z, alpha);
    output.relief = float4(1.0f - shadow, -position.z, occlusion, alpha >= 0.5f ? 1.0f : 0.0f);
    output.depth = lerp(position.z, hitDepth, saturate(alpha * 2.0f));
    return output;
}
