// The tessellated sand (sand.hs.hlsl, sand.ds.hlsl), drawn behind the game's own terrain vertex shader into a depth of its own: the
// ground's pixel shader reads where the eye meets the sand there, so its costly shading never runs on the small triangles.

// NewTerrain_PackedMaterial_vs's output, in its order, so each lands in its register.
struct Corner
{
    float4 virtualUv : TEXCOORD0;
    float lodParam : TEXCOORD1;
    float3 physicalUv : TEXCOORD2;
    float3 tangentToView0 : TEXCOORD5;
    float3 tangentToView1 : TEXCOORD6;
    float3 tangentToView2 : TEXCOORD7;
    float4 position : SV_Position;
};

struct Point
{
    float2 virtualUv : TEXCOORD0;
    float4 position : SV_Position;
};

struct Factors
{
    float edges[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

cbuffer cVSScene : register(b2)
{
    float4 s_rows[23]; // c4-c7: view to clip, c20: the eye, c22.xy: the render size
};

cbuffer cVSObject : register(b5)
{
    float4 o_rows[13]; // c0-c3: object to view, c10: the world's scale, c11: its offset
};

cbuffer Parallax : register(b8)
{
    float4 p_rows[7];
    float4 Trail; // c7, as terrain_material.hlsli's
};

float2 WorldOf(float2 virtualUv)
{
    return virtualUv * o_rows[10].xz + o_rows[11].xz;
}
