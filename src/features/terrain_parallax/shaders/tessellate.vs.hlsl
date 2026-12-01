// The ground's detail patch: a grid of quad patches over the player, each tessellated to a cell of a few centimetres, so the
// stones and cracks are real geometry instead of a march through the heights (shaders/tessellate.ds.hlsl displaces it).
cbuffer Tessellate : register(b9)
{
    float4 Rect;        // xy the grid's corner of the virtual heightmap, zw its opposite corner
    float4 WorldScale;  // The terrain draw's c10: the heightmap's metres per unit, y the height's
    float4 WorldOffset; // Its c11: the heightmap's corner in the world
    float4 Tess;        // x the tessellation factor of a patch, y the relief's fade at the grid's edge in metres, z the patches across
    float4 TessPadding0;
    float4 TessPadding1;
};

struct ControlPoint
{
    float4 virtualUv : TEXCOORD0;
};

// One patch's four corners in the virtual heightmap, a quad patch (D3D11_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST).
ControlPoint main(uint id : SV_VertexID)
{
    const float patches = max(Tess.z, 1.0f);
    const uint patch = id >> 2, cornerIndex = id & 3;
    const float2 grid = float2(fmod(patch, patches), floor(patch / patches));
    const float2 corner = float2(cornerIndex & 1, cornerIndex >> 1);
    const float2 within = (grid + corner) / patches;

    ControlPoint control;
    control.virtualUv = float4(lerp(Rect.xy, Rect.zw, within), 0.0f, 0.0f);
    return control;
}
