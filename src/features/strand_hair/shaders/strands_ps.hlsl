// The strands into the G-buffer, as the game's hair cards write it (fox3ddf_hair).
#include "strands_common.hlsli"

cbuffer GameWork : register(b0)
{
    float4 g_Work[4]; // c3 the light the hair's highlight is worked out for, and its strength
};

cbuffer GameMaterial : register(b4)
{
    float4 g_Material[8]; // c0.x the material table's row; the highlight's c2.y shift, c3.x and c4 its tint at the edge; c5.xy the shift's tiling
};

Texture2D<float4> g_Specular : register(t1);     // The specular rate and the roughness
Texture2D<float4> g_Translucency : register(t2);
Texture2D<float4> g_Shift : register(t3);        // How far the highlight is shifted along the hair
SamplerState g_SpecularSampler : register(s1);
SamplerState g_TranslucencySampler : register(s2);
SamplerState g_ShiftSampler : register(s3);

// A hair shines twice (Marschner et al., 2003): white off its surface, leaning to the root by its scales' tilt, and in its
// own colour, wider and leaning to the tip, from the light that went through it. Leans in the tangent's slope.
static const float SurfaceLean = -0.10, SurfaceSharpness = 70, SurfaceGain = 0.65;
static const float InnerLean = 0.16, InnerSharpness = 18, InnerGain = 0.6;
static const float LeanSpread = 0.10; // No two hairs lie alike; alike, they shine as one spot that slides over the head

// How strongly a hair shines whose highlight leans by `lean`; `halfway` in the hair's own axes (across, along, out).
float Shine(float3 halfway, float lean, float sharpness)
{
    const float cosine = (halfway.y + lean * halfway.z) / sqrt(1 + lean * lean);
    return pow(max(1 - cosine * cosine, 1e-4), sharpness * 0.5);
}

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
    // Out of its lock, and only partly square to the strand: the hair is lit as a volume, not as noise.
    const float3 out_ = normalize(input.normal);
    const float3 normal = normalize(out_ - along * dot(out_, along) + out_ * 0.5);

    // Where the strand lies on its card; one that is on none takes the textures' averages, their last mip.
    const float level = input.uv.z > 0.5 ? 3 : 16;
    const float3 specular = g_Specular.SampleLevel(g_SpecularSampler, input.uv.xy, level).xyz;
    const float translucency = g_Translucency.SampleLevel(g_TranslucencySampler, input.uv.xy, level).y;
    const float shift = g_Shift.SampleLevel(g_ShiftSampler, input.uv.xy * g_Material[5].xy, level).x * 2 - 1;

    const float3 across = normalize(cross(normal, along));
    const float3 square = cross(along, across); // The normal, square to the hair
    const float3 toEye = normalize(input.toEye), toLight = -normalize(g_Work[3].xyz + 1e-9);
    const float3 between = toEye + toLight;
    const float length_ = length(between);
    const float3 halfway = float3(dot(between, across), dot(between, along), dot(between, square)) / max(length_, 1e-4);
    const float lean = shift * g_Material[2].y + input.lean * LeanSpread;
    // Under other hair there is less light to shine with.
    const float light = pow(saturate(length_ * 10), 4) * g_Work[3].w * input.open;
    const float highlight = Shine(halfway, SurfaceLean + lean, SurfaceSharpness) * light * specular.x * SurfaceGain;
    const float inner = Shine(halfway, InnerLean + lean, InnerSharpness) * saturate(light) * InnerGain * (1 + 0.4 * input.lean);
    const float edge = pow(max(saturate(1 - dot(normal, toEye)), 1e-4), g_Material[3].x) * highlight * g_Material[4].w;

    Targets output;
    output.albedo = float4(lerp(input.color * lerp(0.42, 1.0, pow(input.open, 1.2)) * (1 + inner), g_Material[4].xyz, saturate(edge)), 1);
    output.normal = float4(normal.xy * 0.5 + 0.5, sqrt(saturate(normal.z * 0.5 + 0.5)), specular.z);
    output.material = float4(specular.y, saturate(highlight), g_Material[0].x, translucency);
    return output;
}
