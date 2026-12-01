// A tessellated point of the ground: placed as the game's vertex shader placed the triangle's corners, then lifted up out of the
// ground by the relief the ground's pixel shader reads from the materials' heights.
#define TESSELLATION_DOMAIN 1
#include "terrain_material.hlsli"
#include "tessellate.hlsli"

cbuffer cVSObject : register(b5) // The terrain vertex shader's b5
{
    float4 m_viewWorldRows[4];
};

// How far the relief stands out of the ground here, in metres, read as smooth as a cell `cellMetres` wide can show.
float ReliefHeight(float4 virtualUv, float cellMetres)
{
    const Surface surface = SurfaceAt(virtualUv);
    const Atlas atlas = AtlasAt(0.0f);
    const float2 tile0 = TileOf(surface.materialIndex.x, atlas), tile1 = TileOf(surface.materialIndex.y, atlas);
    const float2 repeat = virtualUv.xy * m_materials[2].xy;
    const float2 heights = float2(MaterialDepth(surface.materialIndex.x), MaterialDepth(surface.materialIndex.y));
    // A cell across, in the atlas, less the blur GroundDepth adds for the march: finer heights than the cells would alias.
    const float cell = cellMetres * max(m_materials[2].x, m_materials[2].y) / WorldMetres * atlas.scale / exp2(HeightBlur);
    const float bottom = GroundDepth(repeat, tile0, tile1, surface.materialWeight * heights, float2(cell, 0.0f), float2(0.0f, cell),
        atlas.scale);

    return dot(surface.materialWeight, heights) - bottom;
}

[domain("tri")]
TessellatedPixel main(const OutputPatch<ControlPoint, 3> patch, const PatchConstants constants, float3 at : SV_DomainLocation)
{
#define AT(field) (patch[0].field * at.x + patch[1].field * at.y + patch[2].field * at.z)
    TessellatedPixel output;
    output.virtualUv = AT(virtualUv);
    output.lodParam = AT(lodParam);
    output.physicalUv = AT(physicalUv);
    output.tangentToView0 = AT(tangentToView0);
    output.tangentToView1 = AT(tangentToView1);
    output.tangentToView2 = AT(tangentToView2);
    const float4 position = AT(position);
#undef AT

    const float cell = CellMetres(position.w);
    output.reliefCarried = Carried(cell);
    float lift = 0.0f;
    [branch] if (output.reliefCarried > 0.0f) lift = output.reliefCarried * ReliefHeight(output.virtualUv, cell);

    // A metre up in the terrain's own space, into clip space as its vertex shader turns a position: the view times its world, then
    // the projection. Linear, so the lift adds to the corners' clip positions.
    const float4x4 viewWorld = float4x4(m_viewWorldRows[0], m_viewWorldRows[1], m_viewWorldRows[2], m_viewWorldRows[3]);
    const float4x4 projection = float4x4(m_sceneRows[4], m_sceneRows[5], m_sceneRows[6], m_sceneRows[7]);
    const float4 up = mul(projection, mul(viewWorld, float4(0.0f, 1.0f, 0.0f, 0.0f)));
    output.position = position + up * lift;
    return output;
}
