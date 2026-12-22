// The game's layered model G-buffer shader (fox3ddf_blin_layer_bl_mu_ps: the plain model's colour, normal and specular map, with
// a second colour laid over it by a mask, each on its own coordinate; roads, among others) as its disassembly reads, with the
// walls' parallax occlusion mapping added (blin.ps.hlsl). The layer's t3 is the walls' height slot, so the heights are in t5.
#define HEIGHT_REGISTER t5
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
Texture2D<float4> g_tex_layer : register(t3);
Texture2D<float4> g_tex_layerMask : register(t4);
Texture2D<float4> g_tex_mesh : register(t15);

SamplerState g_sampler_diffuse : register(s0);
SamplerState g_sampler_srm : register(s2);
SamplerState g_sampler_layer : register(s3);
SamplerState g_sampler_layerMask : register(s4);
SamplerState g_samplerPoint_Wrap : register(s8);

struct Output
{
    float4 color0 : SV_Target0;
    float4 color1 : SV_Target1;
    float4 color2 : SV_Target2;
    // passes/relief_target.hpp, as blin.ps.hlsl.
    float4 relief : SV_Target3;
    float depth : SV_DepthGreaterEqual;
};

float3 GammaDecode(float3 color)
{
    const float3 low = color <= 0.03928f ? 1.0f : 0.0f;
    return low * (color / 12.92f) + (1.0f - low) * exp2(log2(max((color + 0.055f) / 1.055f, 0.00001f)) * 2.4f);
}

float3 GammaCorrection(float3 color)
{
    const float3 low = color <= 0.003131f ? 1.0f : 0.0f;
    return low * (color * 12.92f) + (1.0f - low) * (exp2(log2(max(color, 0.00001f)) * 0.416667f) * 1.055f - 0.055f);
}

// The march's shift of the first coordinate carried to another: through the screen, where both are laid by the same triangle.
float2 Carried(float2 shift, float2 uvDx, float2 uvDy, float2 otherDx, float2 otherDy)
{
    const float determinant = uvDx.x * uvDy.y - uvDx.y * uvDy.x;
    if (abs(determinant) <= NoArea) return 0.0f;
    const float2 screen = float2(uvDy.y * shift.x - uvDy.x * shift.y, -uvDx.y * shift.x + uvDx.x * shift.y) / determinant;
    return otherDx * screen.x + otherDy * screen.y;
}

// Every input in the game's vertex shader's order, so each lands in its register.
Output main(centroid float4 position : SV_Position, float4 color : COLOR0, float2 uv : TEXCOORD0, float4 layerUv : TEXCOORD1,
    float3 tangentToView0 : TEXCOORD5, float3 tangentToView1 : TEXCOORD6, float3 tangentToView2 : TEXCOORD7)
{
    const float2 uvDx = ddx_fine(uv), uvDy = ddy_fine(uv);
    float reliefDepth, hitDepth, occlusion, shadow;
    const float2 marched = March(position, uv, uvDx, uvDy, reliefDepth, hitDepth, occlusion, shadow);

    // ---- The game's fetches, at the marched point; the layer and its mask moved with it on their own coordinates ----
    const float4 albedo = g_tex_diffuse.SampleGrad(g_sampler_diffuse, marched, uvDx, uvDy);
    float3 normal = DecodeNormalTexture(g_tex_normal.SampleGrad(HeightSampler, marched, uvDx, uvDy).wy);
    const float3 srm = g_tex_srm.SampleGrad(g_sampler_srm, marched, uvDx, uvDy).xyz;
    const float4 layerDx = ddx_fine(layerUv), layerDy = ddy_fine(layerUv);
    const float2 layerAt = layerUv.xy + Carried(marched - uv, uvDx, uvDy, layerDx.xy, layerDy.xy);
    const float2 maskAt = layerUv.zw + Carried(marched - uv, uvDx, uvDy, layerDx.zw, layerDy.zw);
    const float4 layer = g_tex_layer.SampleGrad(g_sampler_layer, layerAt, layerDx.xy, layerDy.xy);
    const float layerMask = g_tex_layerMask.SampleGrad(g_sampler_layerMask, maskAt, layerDx.zw, layerDy.zw).x;

    // ---- BlendLayerTexture_MaskWithSampler: in linear light, by the mask times the layer's alpha ----
    const float3 base = GammaDecode(albedo.xyz);
    const float3 blended = GammaCorrection(base + (GammaDecode(layer.xyz) - base) * (layerMask * layer.w));

    // ---- alphaTest ----
    const float4 mask = g_tex_mesh.Sample(g_samplerPoint_Wrap, (position.xy - 0.5f) * 0.125f);
    if (albedo.w - m_param.w * mask.w < 0.0f || color.w - mask.x < 0.0f) discard;

    // ---- The development views, on a flat normal so the light does not hide them ----
    const float3 outAlbedo = ViewColor(blended, marched, uv, reliefDepth);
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
