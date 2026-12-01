// The ground's detail patch: the ground's own material fetch, shaded on the displaced geometry.
#define TESSELLATED_PATCH 1
#include "terrain_material.hlsli"

Texture2D<float4> HeightPages : register(t14);
Texture2D<float> HeightTexels : register(t15);

struct PixelInput
{
    float4 virtualUv : TEXCOORD0;
    float lodParam : TEXCOORD1;
    float3 physicalUv : TEXCOORD2;
    float3 tangentToView0 : TEXCOORD5;
    float3 tangentToView1 : TEXCOORD6;
    float3 tangentToView2 : TEXCOORD7;
    float4 position : SV_Position;
};

Output main(PixelInput input)
{
    return TerrainMaterial(input.virtualUv, input.lodParam, input.physicalUv, input.tangentToView0, input.tangentToView1,
        input.tangentToView2, input.position);
}
