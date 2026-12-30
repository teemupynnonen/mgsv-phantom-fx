// A point or spot light on the strand hair, as hair takes it (features/strand_hair), before the game's shader lights the rest: the
// blend keeps it within the light's volume by the targets' alpha as it does the game's, and leaves none there for the game's to
// light the strands with again. The light's own terms are the game's (game_lights.hpp).
#include "../../strand_hair/shaders/strand_light.hlsli"

cbuffer LightPass : register(b0)
{
    float4 ViewToUv;
    uint4 Shadow; // x: 1 for a spot with a mask, y: 1 with a traced shadow, z: 1 for a spot, w: 1 for the falloff to the 16th power
    uint4 Volume; // w: the light's place among the traced ones, from 1; 0 when it is not
};

cbuffer Scene : register(b2)
{
    float4 g_Scene[30]; // c16, c17 and c19 a mask's projection; c21 the projection's terms; c23.z the exposure; c28.xy the jitter
};

cbuffer Light : register(b3)
{
    float4 g_Light[11]; // game_constants::LampLightConstants
};

cbuffer Material : register(b4)
{
    float4 g_Material[8]; // c7: x a point's least distance, w the most a spot's falloff gives
};

SamplerState g_LinearWrap : register(s10);
SamplerState g_LinearClamp : register(s11);

Texture2D<float4> g_Normal : register(t0);
Texture2D<float> g_Depth : register(t2);
Texture2D<float4> g_Mask : register(t4);
Texture2D<uint4> g_Strands : register(t11);
Texture3D<float> g_Density : register(t12);
StructuredBuffer<float4> g_DensityFromView : register(t13);
Texture2D<uint4> g_Reaching : register(t14); // A bit for each traced light that reaches the strand (light_shadows.hlsl)

// What of the light reaches `position`, before the hair and the traced shadow.
float3 Reaching(float3 position, float3 toLight, float lightDistance)
{
    const float4 terms = g_Light[6];
    const float d = Shadow.z ? lightDistance : max(lightDistance, g_Material[7].x) + terms.x;
    const float squared = d * d;
    float falloff = Shadow.w ? (1 - pow(squared, 8) * terms.z) / squared : 1 / squared - squared * terms.w;
    falloff = max(falloff, 0);
    float3 color = g_Light[4].xyz;
    if (Shadow.z)
    {
        falloff = min(falloff, g_Material[7].w);
        falloff *= pow(saturate((dot(g_Light[5].xyz, -toLight) - g_Light[7].x) * g_Light[7].y), g_Light[7].z);
    }
    if (Shadow.x)
    {
        const float4 at = float4(position, 1);
        const float2 projected = float2(dot(g_Scene[16], at), dot(g_Scene[17], at)) / dot(g_Scene[19], at);
        color *= g_Mask.SampleLevel(g_LinearWrap, projected * float2(0.5, -0.5) + 0.5, 0).rgb;
    }
    return color * (falloff * g_Scene[23].z);
}

void main(float4 position : SV_Position, float4 clipPosition : TEXCOORD0, out float4 diffuse : SV_Target0, out float4 specular : SV_Target1)
{
    const int3 pixel = int3(position.xy, 0);
    const float depth = g_Depth.Load(pixel);
    Strand strand;
    if (!ReadStrand(g_Strands.Load(pixel), depth, strand)) discard;

    const uint place = Volume.w - 1;
    if (Volume.w && Shadow.y && !(g_Reaching.Load(pixel)[place / 32] >> (place % 32) & 1))
    {
        diffuse = specular = 0;
        return;
    }

    const float viewZ = g_Scene[21].z / (depth - g_Scene[21].w);
    const float3 at = float3((clipPosition.xy / clipPosition.w - g_Scene[28].xy) * g_Scene[21].xy * viewZ, viewZ);
    const float3 encoded = g_Normal.Load(pixel).xyz;
    const float normalZ = encoded.z * encoded.z * 2 - 1;
    const float2 normalXY = encoded.xy * 2 - 1;
    const float3 normal = float3(normalXY * sqrt(max(1 - normalZ * normalZ, 0) / max(dot(normalXY, normalXY), 1e-7)), normalZ);

    const float3 offset = g_Light[3].xyz - at;
    const float lightDistance = length(offset);
    const float3 toLight = offset / max(lightDistance, 1e-4);
    const float crossed = HairCrossed(g_Density, g_DensityFromView, g_LinearClamp, at, toLight, lightDistance);
    const float3 reaching = Reaching(at, toLight, lightDistance);
    diffuse = float4(reaching * g_Light[8].y * HairDiffuse(strand.along, normal, toLight, strand.color, crossed), 0);
    specular = float4(reaching * g_Light[8].x * HairShine(strand, normalize(-at), toLight, crossed), 0);
}
