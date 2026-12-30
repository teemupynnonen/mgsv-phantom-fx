// How dense the hair is where it hangs this frame, in a box about the head, for the lights to tell how much hair they come
// through (strand_density.hlsli): this adds up the strands, strands_density_smooth.cs.hlsl makes of it what they read.
#include "strands_common.hlsli"
#include "strand_points.hlsli"
#include "strand_density.hlsli"

RWTexture3D<uint> g_Sums : register(u0);
RWStructuredBuffer<float4> g_FromView : register(u1); // Three rows: a point of the view to its place in the box, 0 to 1

void Add(float3 inHead, float amount)
{
    const float3 place = (inHead - g_VolumeLeast) / g_VolumeCell - 0.5;
    const int3 cell = int3(floor(place));
    if (any(cell < 1) || any(cell + 2 >= int3(g_VolumeSize))) return; // Its edge stays empty: the lights read on past it

    const float3 part = place - cell;
    for (uint corner = 0; corner < 8; ++corner)
    {
        const uint3 side = uint3(corner & 1, corner >> 1 & 1, corner >> 2);
        const float3 share = side ? part : 1 - part;
        InterlockedAdd(g_Sums[cell + side], uint(amount * share.x * share.y * share.z * DensitySteps + 0.5));
    }
}

[numthreads(64, 1, 1)]
void main(uint index : SV_DispatchThreadID)
{
    if (index == 0)
    {
        // The head's pose turned round; it may scale, evenly.
        const float3 origin = ViewOf(0);
        const float3x3 axes = float3x3(ViewOf(float3(1, 0, 0)) - origin, ViewOf(float3(0, 1, 0)) - origin, ViewOf(float3(0, 0, 1)) - origin);
        for (uint axis = 0; axis < 3; ++axis)
        {
            const float3 row = axes[axis] / dot(axes[axis], axes[axis]);
            g_FromView[axis] = float4(row, -dot(row, origin) - g_VolumeLeast[axis]) / (g_VolumeSize[axis] * g_VolumeCell);
        }
    }
    if (index >= g_PointCount || g_Points[index].shape & 0x20000) return;
    // One strand in four stands for the others: the sums are smoothed over far more than lies between them.
    const uint StandsFor = 4;
    if (g_Points[index].color >> 24 >= 256 / StandsFor) return;

    // The area the piece of strand up to the next point covers, seen from any side, over the volume it is in.
    const uint shape = g_Points[index].shape;
    const float3 from = g_Positions[index], to = g_Positions[index + 1];
    const float width = 2 * (shape >> 18 & 0xFF) / 255.0 * g_WidestRadius * (shape & 1 << 26 ? g_HairsPerStrand : 1);
    const float area = distance(from, to) * width * 0.785 * StandsFor;
    const uint steps = clamp(uint(ceil(distance(from, to) / g_VolumeCell)), 1, 8);
    for (uint i = 0; i < steps; ++i)
        Add(lerp(from, to, (i + 0.5) / steps), area / steps / (g_VolumeCell * g_VolumeCell * g_VolumeCell));
}
