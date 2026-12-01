// In NewTerrain_PackedMaterial_Near_ps's place on tessellated ground: as tessellate.ps.hlsl, without the world texture.
#define WORLD_TEXTURE 0
#include "terrain_material.hlsli"
#include "tessellate.hlsli"

Output main(TessellatedPixel input)
{
    PatchMarch = 1.0f - input.reliefCarried;
    return TerrainMaterial(input.virtualUv, input.lodParam, input.physicalUv, input.tangentToView0, input.tangentToView1,
        input.tangentToView2, input.position);
}
