// The strands into the G-buffer, as the game's hair cards write it (fox3ddf_hair).
#include "strands_common.hlsli"

cbuffer GameWork : register(b0)
{
    float4 g_Work[4]; // c3 the light the hair's highlight is worked out for, and its strength
};

cbuffer GameMaterial : register(b4)
{
    float4 g_Material[8]; // c0.x the material table's row, c2.x the highlight's sharpness
};

Texture2D<float4> g_Specular : register(t1);     // The specular rate and the roughness
Texture2D<float4> g_Translucency : register(t2);
Texture2D<float4> g_MaterialTable : register(t10);
SamplerState g_SpecularSampler : register(s1);
SamplerState g_TranslucencySampler : register(s2);
SamplerState g_Point : register(s8);

struct Targets
{
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 material : SV_Target2;
};

Targets main(Interpolants input)
{
    Fade(input);

    const float3 along = normalize(input.along);
    // Square to the strand and as near out of the head as that allows: the hair is lit as a volume, not as noise.
    const float3 out_ = normalize(input.normal);
    const float3 normal = normalize(out_ - along * dot(out_, along) + out_ * 0.05);

    // The strands have no place on the cards' textures: the textures' averages, their last mip.
    const float3 specular = g_Specular.SampleLevel(g_SpecularSampler, 0.5, 16).xyz;
    const float translucency = g_Translucency.SampleLevel(g_TranslucencySampler, 0.5, 16).y;

    // The game's highlight across a strand (Kajiya and Kay's).
    const float3 halfway = normalize(input.toEye) - normalize(g_Work[3].xyz + 1e-9);
    const float length_ = length(halfway);
    const float cosine = dot(halfway / max(length_, 1e-4), along);
    const float row = g_MaterialTable.SampleLevel(g_Point, float2(g_Material[0].x, 0.75), 0).x;
    const float sharpness = g_Material[2].x * exp2(7 - 6 * row);
    const float highlight = pow(max(sqrt(saturate(1 - cosine * cosine)), 1e-4), sharpness) * pow(saturate(length_ * 10), 4);

    Targets output;
    output.albedo = float4(input.color, 1);
    output.normal = float4(normal.xy * 0.5 + 0.5, sqrt(saturate(normal.z * 0.5 + 0.5)), specular.z);
    output.material = float4(specular.y, saturate(highlight * specular.x * g_Work[3].w), g_Material[0].x, translucency);
    return output;
}
