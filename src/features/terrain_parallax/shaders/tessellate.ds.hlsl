// The ground's detail patch, placed and displaced: each tessellated vertex sits where the game's own terrain vertex shader
// would put that point of the heightmap, lifted by the relief the ground's shader reads from the materials' heights. It is
// drawn before the game's ground, at a depth nearer wherever it rises, so the ground's own pass finds its pixel taken.
#define TESSELLATION_DOMAIN 1
#include "terrain_material.hlsli"

cbuffer Tessellate : register(b9)
{
    float4 Rect;        // xy the grid's corner of the virtual heightmap, zw its opposite corner
    float4 WorldScale;  // The terrain draw's c10: the heightmap's metres per unit, y the height's
    float4 WorldOffset; // Its c11: the heightmap's corner in the world
    float4 Tess;        // x the tessellation factor of a patch, y the relief's fade at the grid's edge in metres, z the patches across
    float4 TessPadding0;
    float4 TessPadding1;
};

cbuffer HeightMap : register(b10)
{
    float4 HeightConverter; // The heightmap's page converter
    float4 HeightTexel;     // Its texel correction
};

Texture2D<float4> HeightPages : register(t14); // The heightmap's page table, the terrain vertex shader's t0
Texture2D<float> HeightTexels : register(t15); // And its heights, its t1

struct ControlPoint
{
    float4 virtualUv : TEXCOORD0;
};

struct PatchConstants
{
    float edges[4] : SV_TessFactor;
    float inside[2] : SV_InsideTessFactor;
};

struct PixelInput
{
    float4 virtualUv : TEXCOORD0;
    float lodParam : TEXCOORD1;
    float3 physicalUv : TEXCOORD2;
    float3 tangentToView0 : TEXCOORD5;
    float3 tangentToView1 : TEXCOORD6;
    float3 tangentToView2 : TEXCOORD7;
    float reliefCarried : TEXCOORD8; // How much of the relief the geometry carries here, 0 at the grid's edge, 1 inside
    float4 position : SV_Position;
};

// The game's height at virtual heightmap coordinates, before its scale: the resident tile's texel in the height atlas.
float GroundHeight(float2 virtualUv)
{
    const float3 tile = floor(HeightPages.SampleLevel(g_samplerPoint_Wrap, virtualUv, 0.0f).xyz * 255.4f);
    const float2 tileUv = frac(virtualUv * HeightConverter.xy * exp2(-tile.z)) + tile.xy;
    const float2 physical = tileUv * HeightConverter.zw + HeightTexel.xy;
    return HeightTexels.SampleLevel(g_samplerLinear_Wrap, physical, 0.0f);
}

// How far the relief stands out of the ground here, in metres: the same height the ground's own shader marches through.
float ReliefHeight(float4 virtualUv)
{
    const Surface surface = SurfaceAt(virtualUv);
    const Atlas atlas = AtlasAt(0.0f);
    const float2 tile0 = TileOf(surface.materialIndex.x, atlas), tile1 = TileOf(surface.materialIndex.y, atlas);
    const float2 repeat = virtualUv.xy * m_materials[2].xy;
    const float2 heights = float2(MaterialDepth(surface.materialIndex.x), MaterialDepth(surface.materialIndex.y));
    const float bottom = GroundDepth(repeat, tile0, tile1, surface.materialWeight * heights, 0.0f, 0.0f, atlas.scale);

    return dot(surface.materialWeight, heights) - bottom;
}

[domain("quad")]
PixelInput main(OutputPatch<ControlPoint, 4> patch, const PatchConstants constants, float2 at : SV_DomainLocation)
{
    const float4 virtualUv = lerp(lerp(patch[0].virtualUv, patch[1].virtualUv, at.x), lerp(patch[2].virtualUv, patch[3].virtualUv, at.x), at.y);
    float3 world = float3(virtualUv.x, GroundHeight(virtualUv.xy), virtualUv.y) * WorldScale.xyz + WorldOffset.xyz;

    // The relief fades to nothing at the grid's edge, where it meets the ground the game draws.
    const float2 edge = min(virtualUv.xy - Rect.xy, Rect.zw - virtualUv.xy) * abs(WorldScale.xz);
    const float fade = saturate(min(edge.x, edge.y) / max(Tess.y, 1e-4f));
    world.y += ReliefHeight(virtualUv) * fade;

    // The game's own projection times view, straight from its scene constants, so the patch lands where its ground does.
    const float4x4 projectionView = float4x4(m_sceneRows[0], m_sceneRows[1], m_sceneRows[2], m_sceneRows[3]);
    const float3x3 toView = float3x3(m_sceneRows[8].xyz, m_sceneRows[9].xyz, m_sceneRows[10].xyz);

    PixelInput output;
    output.virtualUv = virtualUv;
    output.lodParam = 0.0f;
    output.physicalUv = 0.0f;
    output.reliefCarried = fade;
    // The patch's own frame as the game's ground has it: its tangent along +u, its bitangent along -v, up out of the ground.
    output.tangentToView0 = normalize(mul(toView, float3(1.0f, 0.0f, 0.0f)));
    output.tangentToView1 = normalize(mul(toView, float3(0.0f, 0.0f, -1.0f)));
    output.tangentToView2 = normalize(mul(toView, float3(0.0f, 1.0f, 0.0f)));
    output.position = mul(projectionView, float4(world, 1.0f));
    return output;
}
