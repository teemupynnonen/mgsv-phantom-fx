// The game's plain model G-buffer shader (fox3ddf_blin_ps: one colour, normal and specular map, the dither's alpha test) as its
// disassembly reads, with parallax occlusion mapping added: the eye's ray is marched through the normal map's heights first,
// and every fetch reads where it meets them. Everything else is the game's, step for step, so with the parallax faded out the
// G-buffer is the game's own.
#include "parallax.hlsli"

cbuffer cPSSystem : register(b0)
{
    float4 m_param; // w the alpha test's threshold
    float4 m_renderInfo;
    float4 m_renderBuffer;
    float4 m_dominantLightDir;
};

cbuffer cPSMaterial : register(b4)
{
    float4 m_materials[8]; // c0.x the material's index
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
    // passes/relief_target.hpp, in the main view alone: x the sun the bricks take, y this depth, z the sky they leave,
    // w the mesh's own depth negated: a wall's depth is not put back as the ground's is (shaders/relief.hlsli).
    float4 relief : SV_Target3;
    float depth : SV_DepthGreaterEqual; // Where the eye meets the relief, so a foot among the bricks is hidden behind them
};

// Every input in the game's vertex shader's order, so each lands in its register. The position centroid, as a depth written
// nearer-or-equal needs; without multisampling, the pixel's centre as before.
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

    // ---- makeGBufferColor ----
    float3 viewNormal = normalize(tangentToView0) * normal.x + normalize(tangentToView1) * normal.y + normalize(tangentToView2) * normal.z;
    viewNormal = normalize(viewNormal);

    Output output;
    output.color0 = float4(outAlbedo, 1.0f);
    output.color1 = float4(viewNormal.xy * 0.5f + 0.5f, sqrt(viewNormal.z * 0.5f + 0.5f), srm.z);
    output.color2 = float4(srm.y, srm.x, m_materials[0].x, 0.0f);
    output.relief = float4(1.0f - shadow, hitDepth, occlusion, -position.z);
    output.depth = hitDepth;
    return output;
}
