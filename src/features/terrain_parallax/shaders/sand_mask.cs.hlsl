// Marks where the terrain's material is the sand that deforms, from the material maps its G-buffer draws read (terrain_material.hlsli).
#include "sand_mask.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 m_sceneRows[21]; // c20: the eye
};

cbuffer cPSMaterial : register(b4)
{
    float4 m_materials[4]; // c0: the page table's converter, c1.xy its texel correction, c3.xy the tile map's size
};

cbuffer cPSObject : register(b5)
{
    float4 m_objectRows[12]; // c10: the world's scale, c11: its offset
};

cbuffer Parallax : register(b8)
{
    float4 p_rows[8];
    float IsTessellated;
    uint SandMaterials; // c8.y: a bit for each of the map's materials that is the sand
};

Texture2D<float4> inTileMapTexture : register(t4);
Texture2D<float4> inMaterialWeightMapTexture : register(t6);
Texture2D<float4> inMaterialSelectMapTexture : register(t7);
SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerLinear_Wrap : register(s10);
RWTexture2D<float> Mask : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    Mask.GetDimensions(width, height);
    // Of the places that share this texel, the one nearest the eye.
    const float2 within = (id.xy + 0.5f) / width * SandMaskMetres;
    const float2 world = within + SandMaskMetres * round((m_sceneRows[20].xz - within) / SandMaskMetres);

    const float2 virtualUv = min((world - m_objectRows[11].xz) / m_objectRows[10].xz, 0.999756f);
    const float2 tileMapUv = (floor(virtualUv * m_materials[3].xy) + 0.5f) / m_materials[3].xy;
    const float3 tile = floor(inTileMapTexture.SampleLevel(g_samplerPoint_Wrap, tileMapUv, 0).xyz * 255.4f);
    const float2 pageUv = (frac(virtualUv * m_materials[0].xy * exp2(-tile.z)) + tile.xy) * m_materials[0].zw + m_materials[1].xy;

    // The two heaviest materials, as the ground is drawn with.
    const float4 materials = floor(inMaterialSelectMapTexture.SampleLevel(g_samplerPoint_Wrap, virtualUv, 0) * 255.4f);
    float4 weights = floor(inMaterialWeightMapTexture.SampleLevel(g_samplerLinear_Wrap, pageUv, 0) * 256.0f) + materials / 256.0f;
    float sand = 0.0f, all = 0.0f;
    [unroll] for (int i = 0; i < 2; ++i)
    {
        const float heaviest = max(max(weights.x, weights.y), max(weights.z, weights.w));
        const float weight = floor(heaviest);
        if (SandMaterials >> (uint)(frac(heaviest) * 256.0f + 0.5f) & 1) sand += weight;
        all += weight;
        weights = weights == heaviest ? 0.0f : weights;
    }

    Mask[id.xy] = smoothstep(0.35f, 0.65f, sand / max(all, 1.0f));
}
