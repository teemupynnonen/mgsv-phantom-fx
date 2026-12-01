// The ground's triangles, each edge cut by how long it is on screen. An edge's factor comes from its two ends alone, the same
// whichever triangle asks, so neighbours cut their shared edge alike and no crack opens between them.
#define TESSELLATION_DOMAIN 1
#include "terrain_material.hlsli"
#include "tessellate.hlsli"

float EdgeFactor(ControlPoint a, ControlPoint b)
{
    // Uncut where the geometry would carry no relief even at the nearer end.
    if (Carried(CellMetres(min(a.position.w, b.position.w))) <= 0.0f) return 1.0f;

    const float metres = length((a.virtualUv.xy - b.virtualUv.xy) * WorldMetres);
    return clamp(metres / CellMetres(0.5f * (a.position.w + b.position.w)), 1.0f, MostFactor);
}

// Wholly off one side of the view, with a metre of clip space spare for the relief's lift.
bool IsOutside(InputPatch<ControlPoint, 3> patch)
{
    bool4 outside = true;
    bool behind = true;
    [unroll] for (int i = 0; i < 3; ++i)
    {
        const float4 p = patch[i].position;
        outside = outside && bool4(p.x > p.w + 1.0f, p.x < -p.w - 1.0f, p.y > p.w + 1.0f, p.y < -p.w - 1.0f);
        behind = behind && p.w < -1.0f;
    }
    return any(outside) || behind;
}

PatchConstants PatchConstant(InputPatch<ControlPoint, 3> patch)
{
    PatchConstants constants;
    if (IsOutside(patch))
    {
        constants.edges[0] = constants.edges[1] = constants.edges[2] = constants.inside = 0.0f;
        return constants;
    }

    // Edge i lies across from control point i.
    constants.edges[0] = EdgeFactor(patch[1], patch[2]);
    constants.edges[1] = EdgeFactor(patch[2], patch[0]);
    constants.edges[2] = EdgeFactor(patch[0], patch[1]);
    constants.inside = max(constants.edges[0], max(constants.edges[1], constants.edges[2]));
    return constants;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("PatchConstant")]
[maxtessfactor(64.0)]
ControlPoint main(InputPatch<ControlPoint, 3> patch, uint id : SV_OutputControlPointID)
{
    return patch[id];
}
