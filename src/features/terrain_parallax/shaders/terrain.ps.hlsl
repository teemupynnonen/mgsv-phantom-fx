// In NewTerrain_PackedMaterial_ps's place: the terrain, fading to the world texture with distance.
#define WORLD_TEXTURE 1
#include "terrain_material.hlsli"

Output main(float4 virtualUv : TEXCOORD0, float lodParam : TEXCOORD1, float3 physicalUv : TEXCOORD2, float3 tangentToView0 : TEXCOORD5,
    float3 tangentToView1 : TEXCOORD6, float3 tangentToView2 : TEXCOORD7, float4 position : SV_Position)
{
    return TerrainMaterial(virtualUv, lodParam, physicalUv, tangentToView0, tangentToView1, tangentToView2, position);
}
