// The part of the screen the hair can be in, for strands_velocity_ps.hlsl: about the density's box, which it hangs in. And the
// head's way since the last frame: the game sets the last frame's matrices for its velocity draws alone, not the G-buffer's.
#include "strands_common.hlsli"
#include "strand_points.hlsli"
#include "strands_motion.hlsli"

Motion main(uint vertex : SV_VertexID)
{
    float2 least = 1, most = -1;
    for (uint corner = 0; corner < 8; ++corner)
    {
        const float3 side = float3(corner & 1, corner >> 1 & 1, corner >> 2);
        const float4 view = float4(ViewOf(g_VolumeLeast + side * g_VolumeSize * g_VolumeCell), 1);
        // A box about the camera covers the whole screen.
        const bool isAhead = view.z > 0.05;
        const float2 at = float2(dot(g_Scene[4], view), dot(g_Scene[5], view)) / max(view.z, 0.05);
        least = min(least, isAhead ? at : -1);
        most = max(most, isAhead ? at : 1);
    }

    Motion output;
    output.position = float4(lerp(max(least, -1), min(most, 1), float2(vertex & 1, vertex >> 1)), 0.5, 1);
    output.projection = float4(g_Scene[4].x, g_Scene[5].y, g_Scene[4].z, g_Scene[5].z);
    output.depth = g_Scene[6].zw;

    // The head's pose turned round; it may scale, evenly.
    const float3 origin = ViewOf(0);
    const float3x3 axes = float3x3(ViewOf(float3(1, 0, 0)) - origin, ViewOf(float3(0, 1, 0)) - origin, ViewOf(float3(0, 0, 1)) - origin);
    float4 rows[3];
    for (uint axis = 0; axis < 3; ++axis)
    {
        const float3 row = axes[axis] / dot(axes[axis], axes[axis]);
        rows[axis] = float4(row, -dot(row, origin));
    }
    output.toHeadX = rows[0];
    output.toHeadY = rows[1];
    output.toHeadZ = rows[2];

    // Where the head's axes and its zero were on the screen, as the game's own velocity shader works it out.
    float3 was[4];
    for (uint i = 0; i < 4; ++i)
    {
        const float4 posed = float4(Posed(float3(i == 0, i == 1, i == 2), 96), 1);
        const float4 world = float4(dot(g_Scene[12], posed), dot(g_Scene[13], posed), dot(g_Scene[14], posed), dot(g_Scene[15], posed));
        was[i] = float3(dot(g_Scene[16], world), dot(g_Scene[17], world), dot(g_Scene[19], world));
    }
    output.wasX = was[0] - was[3];
    output.wasY = was[1] - was[3];
    output.wasZ = was[2] - was[3];
    output.wasZero = was[3];
    return output;
}
