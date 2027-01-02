// The strands into the G-buffer, as the game's hair cards write it (fox3ddf_hair).
#include "strands_common.hlsli"
#include "strand_record.hlsli"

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

// A hair shines off its surface, leaning to the root by its scales' tilt (Marschner et al., 2003), in the tangent's slope. The
// game takes the shine as how much the pixel reflects, of the sky too: more of it looks like metal. The light that goes through
// a hair is left out: only the albedo could hold it, which would then stay bright in the shade.
static const float SurfaceLean = -0.10, SurfaceSharpness = 40, SurfaceGain = 0.25;
static const float WetSharpness = 70, WetGain = 0.7;
static const float SoftSharpness = 18; // Of a lock
static const float LeanSpread = 0.08; // No two hairs lie alike; alike, they shine as one spot that slides over the head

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
    uint4 strand : SV_Target3; // For the sun and the lamps (strand_light.hlsli)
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
    const float sharpness = lerp(lerp(SurfaceSharpness, SoftSharpness, input.soft), WetSharpness, input.wet);
    const float highlight = Shine(halfway, SurfaceLean + lean, sharpness) * light * specular.x * lerp(SurfaceGain, WetGain, input.wet);
    const float edge = pow(max(saturate(1 - dot(normal, toEye)), 1e-4), g_Material[3].x) * highlight * g_Material[4].w * (1 - input.wet);

    Targets output;
    output.albedo = float4(lerp(input.color * lerp(lerp(0.55, 1.0, pow(input.open, 1.2)), lerp(0.45, 1.3, input.open), input.soft), g_Material[4].xyz, saturate(edge)), 1);
    output.normal = float4(normal.xy * 0.5 + 0.5, sqrt(saturate(normal.z * 0.5 + 0.5)), specular.z);
    output.material = float4(specular.y, saturate(highlight), g_Material[0].x, translucency);
    Strand strand;
    strand.along = along;
    strand.color = input.color <= 0.04045 ? input.color / 12.92 : pow((input.color + 0.055) / 1.055, 2.4);
    strand.lean = input.lean;
    strand.isOnSkin = input.isOnSkin;
    strand.wet = input.wet;
    strand.sway = input.sway;
    output.strand = PackStrand(strand, input.position.z);
    return output;
}
