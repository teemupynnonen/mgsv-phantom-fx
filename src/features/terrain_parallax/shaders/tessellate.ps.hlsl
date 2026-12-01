// In NewTerrain_PackedMaterial_ps's place on tessellated ground: the ground's own shading, marching only the relief the geometry
// does not carry.
#define WORLD_TEXTURE 1
#include "terrain_material.hlsli"
#include "tessellate.hlsli"

Output main(TessellatedPixel input)
{
    PatchMarch = 1.0f - input.reliefCarried;
    return TerrainMaterial(input.virtualUv, input.lodParam, input.physicalUv, input.tangentToView0, input.tangentToView1,
        input.tangentToView2, input.position);
}
