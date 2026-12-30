// The strands' motion vectors, as the game's GBufferMaskedVelocity writes the cards': from the depth and the sway their G-buffer
// draw left of each pixel, as drawing them all again cost as much as that.
#include "strand_record.hlsli"
#include "strands_motion.hlsli"

cbuffer GameWork : register(b0)
{
    float4 g_Work[4]; // c1.xy the render size
};

Texture2D<uint4> g_Record : register(t0);

struct Targets
{
    float4 velocity : SV_Target;
    float depth : SV_Depth; // The strand's own, which the game's depth test compares
};

Targets main(Motion input)
{
    const uint4 record = g_Record.Load(int3(input.position.xy, 0));
    if (!record.x) discard;

    const float depth = asfloat(record.x), z = input.depth.y / (depth - input.depth.x);
    const float2 current = (input.position.xy / g_Work[1].xy * 2 - 1) * float2(1, -1);
    const float4 view = float4((current - input.projection.zw) * z / input.projection.xy, z, 1);
    const float3 last = float3(dot(input.toHeadX, view), dot(input.toHeadY, view), dot(input.toHeadZ, view)) - StrandSway(record);
    const float3 previous = input.wasX * last.x + input.wasY * last.y + input.wasZ * last.z + input.wasZero;
    float2 velocity = (current - previous.xy / previous.z) * g_Work[1].xy * 0.5 / 64;
    velocity /= max(length(velocity), 1);

    Targets output;
    output.velocity = float4(1, 0, float2(velocity.x, -velocity.y) * 0.5 + 0.5);
    output.depth = depth;
    return output;
}
