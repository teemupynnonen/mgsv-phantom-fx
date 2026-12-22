// The game's ground decal shader (NewTerrain_Decal_ps: paths and patches laid over the terrain along a curve, blended into the
// G-buffer by their alpha) as its disassembly reads, with parallax occlusion mapping added as on the walls (blin.ps.hlsl). Its
// texture coordinate is made per pixel from the world position along the curve rather than read from the vertices; the march needs
// only that it is smooth. Everything else is the game's, step for step.
//
// With ORTHOGONAL defined (decal_orthogonal.ps.hlsl), the game's NewTerrain_DecalOrthogonal_ps: patches laid straight down onto
// the terrain (mud pools), whose coordinate the vertices carry, swapped, and is only scaled; the rest is the same shader.
#include "parallax.hlsli"

cbuffer cPSLight : register(b3)
{
    float4 m_lightParams[11]; // c2.x the alpha test's vertex alpha; c6 the fade along the curve, scale xy and offset zw
};

cbuffer cPSMaterial : register(b4)
{
    float4 m_materials[8]; // c2, c3 the curve's two edges' points along it, xy and zw; c4 the texture's scale xy and offset zw;
                           // c5.x the material's index, c5.y the normal's weight
};

Texture2D<float4> inAlbedoTexture : register(t0);
Texture2D<float4> inNormalTexture : register(t1);
Texture2D<float4> inSrmTexture : register(t2);
Texture2D<float4> g_tex_mesh : register(t15);

SamplerState inAlbedoSampler : register(s0);
SamplerState inSrmSampler : register(s2);
SamplerState g_samplerPoint_Wrap : register(s8);

struct Output
{
    float4 color0 : SV_Target0;
    float4 color1 : SV_Target1;
    float4 color2 : SV_Target2;
    // passes/relief_target.hpp, in the main view alone: x the sun the stones take, y its mesh's depth negated (it draws no depth to
    // be found by; shaders/relief.hlsli), z the sky they leave; in place of the ground's where the decal shows, w 1 there and 0
    // elsewhere.
    float4 relief : SV_Target3;
    float depth : SV_DepthGreaterEqual; // Where the eye meets the relief, so a foot among the stones is hidden behind them
};

// Every input in the game's vertex shader's order, so each lands in its register: TEXCOORD0 and 1 share one. The position
// centroid, as a depth written nearer-or-equal needs; without multisampling, the pixel's centre as before.
Output main(centroid float4 position : SV_Position, float4 color : COLOR0, float2 unused : TEXCOORD0, float2 along : TEXCOORD1,
    float3 world : TEXCOORD2, float3 tangentToView0 : TEXCOORD5, float3 tangentToView1 : TEXCOORD6, float3 tangentToView2 : TEXCOORD7,
    float4 clip : TEXCOORD3)
{
#ifdef ORTHOGONAL
    const float2 uv = along.yx * m_materials[4].xy + m_materials[4].zw;
#else
    // ---- The texture coordinate along the curve ----
    const float v = along.x / along.y;
    const float4 base = v * m_materials[2] + m_materials[3];
    const float u = dot(base.zw - base.xy, world.xz - base.xy);
    const float2 uv = float2(u, v) * m_materials[4].xy + m_materials[4].zw;
#endif

    const float2 uvDx = ddx_fine(uv), uvDy = ddy_fine(uv);
    float reliefDepth, hitDepth, occlusion, shadow;
    const float2 marched = March(position, uv, uvDx, uvDy, reliefDepth, hitDepth, occlusion, shadow);

    // ---- alphaTest: the vertex's alpha through the dither; then the clip planes ----
    const float mask = g_tex_mesh.Sample(g_samplerPoint_Wrap, (position.xy - 0.5f) * 0.125f).x;
    if (m_lightParams[2].x - mask < 0.0f) discard;
    if (min(min(clip.x, clip.y), min(clip.z, clip.w)) < 0.0f) discard;

    // ---- The game's fetches, at the marched point, with the pixel's own gradients so mips do not jump at the relief's edges ----
    const float4 albedo = inAlbedoTexture.SampleGrad(inAlbedoSampler, marched, uvDx, uvDy);
    const float2 srm = inSrmTexture.SampleGrad(inSrmSampler, marched, uvDx, uvDy).yx;
    float3 normal = DecodeNormalTexture(inNormalTexture.SampleGrad(HeightSampler, marched, uvDx, uvDy).wy);

    // ---- The development views, on a flat normal so the light does not hide them ----
    if (View > 0.5f) normal = float3(0.0f, 0.0f, 1.0f);
    float3 viewNormal = normalize(tangentToView0) * normal.x + normalize(tangentToView1) * normal.y + normalize(tangentToView2) * normal.z;
    viewNormal = normalize(viewNormal);

    // ---- The colour, faded out at the curve's ends by where the pixel lies along it, not where the relief moved it ----
    const float4 albedoColor = color * albedo;
    const float2 fade = saturate(uv.y * m_lightParams[6].xy + m_lightParams[6].zw);
    const float alpha = min(fade.x, fade.y) * albedoColor.w;

    Output output;
    output.color0 = float4(ViewColor(albedoColor.xyz, marched, uv, reliefDepth), alpha);
    output.color1 = float4(viewNormal.xy * 0.5f + 0.5f, sqrt(viewNormal.z * 0.5f + 0.5f), m_materials[5].y * alpha);
    output.color2 = float4(srm, m_materials[5].x, alpha >= 0.5f ? 1.0f : 0.0f);
    // Whole or not at all: its depth in y cannot be blended. Where the decal shows its stones, they are what the eye sees.
    output.relief = float4(1.0f - shadow, -position.z, occlusion, alpha >= 0.5f ? 1.0f : 0.0f);
    // Raised as far as the decal shows: its faded edges, nearly see-through, would otherwise hide a foot behind stones not drawn.
    output.depth = lerp(position.z, hitDepth, saturate(alpha * 2.0f));
    return output;
}
