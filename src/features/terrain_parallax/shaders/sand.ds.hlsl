// Places each point of the split triangle on the game's own, then moves it down by the trail.
#include "sand_surface.hlsli"
#include "sand_fade.hlsli"
#include "sand_mask.hlsli"

Texture2D<float> TrailTexture : register(t5);
Texture2D<float> SandMask : register(t14);
SamplerState g_samplerLinear_Wrap : register(s10);

[domain("tri")]
float4 main(Factors factors, float3 at : SV_DomainLocation, const OutputPatch<Point, 3> corners) : SV_Position
{
    // Precise: points shared by two triangles must land on the same bits.
    precise const float2 uv = corners[0].virtualUv * at.x + corners[1].virtualUv * at.y + corners[2].virtualUv * at.z;
    precise const float2 world = WorldOf(uv);
    precise const float down = TrailTexture.SampleLevel(g_samplerLinear_Wrap, (world - Trail.xy) * Trail.w + 0.5f, 0)
        * SandFade(world, s_rows[20].xz) * SandMask.SampleLevel(g_samplerLinear_Wrap, world / SandMaskMetres, 0);
    precise const float4 moved = -down * float4(o_rows[0].y, o_rows[1].y, o_rows[2].y, o_rows[3].y); // Object up, in view
    precise const float4 flat = corners[0].position * at.x + corners[1].position * at.y + corners[2].position * at.z;
    precise const float4 position = flat + float4(dot(s_rows[4], moved), dot(s_rows[5], moved), dot(s_rows[6], moved), dot(s_rows[7], moved));
    return position;
}
