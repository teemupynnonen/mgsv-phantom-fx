// In NewTerrain_PackedMaterial_Near_ps's place on tessellated ground: as tessellate.ps.hlsl, without the world texture.
#define WORLD_TEXTURE 0
#include "terrain_material.hlsli"
#include "tessellate.hlsli"

// Depth tested before shading even with the discard below: otherwise every hidden fragment of the ground, stones behind stones,
// runs the whole material. A discarded pixel keeps the ground's depth, a few centimetres off the pebble left showing there.
[earlydepthstencil]
Output main(TessellatedPixel input)
{
    // Where the game drew an object on the ground, the object stays: the lifted ground would bury it.
    if (IsUnderObject(input.position.xy)) discard;
    PatchMarch = 1.0f - input.reliefCarried;
    return TerrainMaterial(input.virtualUv, input.lodParam, input.physicalUv, input.tangentToView0, input.tangentToView1,
        input.tangentToView2, input.position);
}
