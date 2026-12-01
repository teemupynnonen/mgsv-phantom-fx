// The ground's detail patch: every patch tessellated by the same factor, in cells whole enough that the grid's cells line up
// across the patches (fractional odd keeps the edge from popping as the player moves).
cbuffer Tessellate : register(b9)
{
    float4 Rect;
    float4 WorldScale;
    float4 WorldOffset;
    float4 Tess;
    float4 UvConverter;
    float4 UvTexel;
};

struct ControlPoint
{
    float4 virtualUv : TEXCOORD0;
};

struct PatchConstants
{
    float edges[4] : SV_TessFactor;
    float inside[2] : SV_InsideTessFactor;
};

PatchConstants PatchConstant(InputPatch<ControlPoint, 4> patch, uint id : SV_PrimitiveID)
{
    const float factor = max(Tess.x, 1.0f);

    PatchConstants constants;
    constants.edges[0] = constants.edges[1] = constants.edges[2] = constants.edges[3] = factor;
    constants.inside[0] = constants.inside[1] = factor;
    return constants;
}

[domain("quad")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(4)]
[patchconstantfunc("PatchConstant")]
ControlPoint main(InputPatch<ControlPoint, 4> patch, uint id : SV_OutputControlPointID)
{
    return patch[id];
}
