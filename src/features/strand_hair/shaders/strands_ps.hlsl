// The strands into the G-buffer, as the game's hair cards write it (fox3ddf_hair).
#include "strands_common.hlsli"

cbuffer GameWork : register(b0)
{
    float4 g_Work[4]; // c3 the light the hair's highlight is worked out for, and its strength
};

cbuffer GameMaterial : register(b4)
{
    float4 g_Material[8]; // c0.x the material table's row; the highlight's c2.x sharpness, c2.y shift, c3.x and c4 its tint at the edge; c5.xy the shift's tiling
};

Texture2D<float4> g_Specular : register(t1);     // The specular rate and the roughness
Texture2D<float4> g_Translucency : register(t2);
Texture2D<float4> g_Shift : register(t3);        // How far the highlight is shifted along the hair
Texture2D<float4> g_MaterialTable : register(t10);
SamplerState g_SpecularSampler : register(s1);
SamplerState g_TranslucencySampler : register(s2);
SamplerState g_ShiftSampler : register(s3);
SamplerState g_Point : register(s8);

// By eye against the cards: strands overlap, so fewer of the glints are seen.
static const float HighlightGain = 1.9;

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

    // Where the strand lies on its card; one that is on none takes the textures' averages, their last mip.
    const float level = input.uv.z > 0.5 ? 1 : 16;
    const float3 specular = g_Specular.SampleLevel(g_SpecularSampler, input.uv.xy, level).xyz;
    const float translucency = g_Translucency.SampleLevel(g_TranslucencySampler, input.uv.xy, level).y;
    const float shift = g_Shift.SampleLevel(g_ShiftSampler, input.uv.xy * g_Material[5].xy, level).x * 2 - 1;

    // The game's highlight across a strand (Kajiya and Kay's), in the card's own axes, the first of them leaning as the shift says.
    const float3 across = normalize(normalize(cross(normal, along)) + along * (shift * g_Material[2].y));
    const float3 toEye = normalize(input.toEye), toLight = -normalize(g_Work[3].xyz + 1e-9);
    const float3 halfway = normalize(float3(dot(toEye, across), dot(toEye, along), dot(toEye, normal)))
        + normalize(float3(dot(toLight, across), dot(toLight, along), dot(toLight, normal)));
    const float length_ = length(halfway);
    const float cosine = halfway.y / max(length_, 1e-4);
    const float row = g_MaterialTable.SampleLevel(g_Point, float2(g_Material[0].x, 0.75), 0).x;
    const float sharpness = g_Material[2].x * exp2(7 - 6 * row);
    // Under other hair there is less light to shine with.
    const float highlight = pow(max(sqrt(saturate(1 - cosine * cosine)), 1e-4), sharpness) * pow(saturate(length_ * 10), 4) * specular.x * g_Work[3].w * input.open * HighlightGain;
    const float edge = pow(max(saturate(1 - dot(normal, toEye)), 1e-4), g_Material[3].x) * highlight * g_Material[4].w;

    Targets output;
    output.albedo = float4(lerp(input.color * lerp(0.32, 1.2, pow(input.open, 1.2)), g_Material[4].xyz, saturate(edge)), 1);
    output.normal = float4(normal.xy * 0.5 + 0.5, sqrt(saturate(normal.z * 0.5 + 0.5)), specular.z);
    output.material = float4(specular.y, saturate(highlight), g_Material[0].x, translucency);
    return output;
}
