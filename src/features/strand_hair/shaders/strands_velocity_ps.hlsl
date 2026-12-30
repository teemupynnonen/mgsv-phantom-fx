// The strands' motion vectors, as the game's GBufferMaskedVelocity writes the cards'.
#include "strands_common.hlsli"

cbuffer GameWork : register(b0)
{
    float4 g_Work[4]; // c1.xy the render size
};

float4 main(Interpolants input) : SV_Target
{
    Fade(input);

    const float2 moved = input.current.xy / input.current.z - input.previous.xy / input.previous.z;
    float2 velocity = moved * g_Work[1].xy * 0.5 / 64;
    velocity /= max(length(velocity), 1);
    return float4(1, 0, float2(velocity.x, -velocity.y) * 0.5 + 0.5);
}
