// The global illumination's light in place of the game's probe light in its diffuse light. The
// game's light target keeps the probe light, as its exposure measures that target; the upscale
// draws the probe light aside as well, for this to take it out.
#include "../../../shaders/relief.hlsli"
#include "../../../shaders/visibility_march.hlsli"

Texture2D<float4> Diffuse : register(t0);  // The game's diffuse light, as the resolve reads it
Texture2D<float4> Light : register(t1);    // The traced light, in the same units
Texture2D<float4> Ambient : register(t2);  // The game's probe light, which the upscale drew aside
Texture2D<float4> Specular : register(t3); // The game's specular light, as the resolve reads it
Texture2D<float4> Relief : register(t4);   // passes/relief_target.hpp: y the depth the relief drew, z the sky its stones leave; or none
Texture2D<float> Depth : register(t5);     // The depth the resolve reads
RWTexture2D<float4> OutDiffuse : register(u0);
RWTexture2D<float4> OutSpecular : register(u1);

float Luminance(float3 colour)
{
    return dot(colour, float3(0.2126, 0.7152, 0.0722));
}

[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    if (any(pixel >= Size)) return;

    float4 diffuse = Diffuse[pixel];
    float3 direct = max(diffuse.rgb - Ambient[pixel].rgb, 0.0f);

    // The rays meet the meshes, flat where parallax occlusion mapping draws stones: the sky the stones leave, where the relief is
    // still what the G-buffer holds (its depth this pixel's).
    float sky = 1.0f;
    uint reliefWidth, reliefHeight;
    Relief.GetDimensions(reliefWidth, reliefHeight);
    if (reliefWidth > 0)
    {
        const float4 relief = Relief[pixel];
        if (IsRelief(relief, Depth[pixel])) sky = relief.z;
    }
    float3 lit = direct * DiffuseScale + Light[pixel].rgb * LightStrength * sky;
    OutDiffuse[pixel] = float4(lit, diffuse.a);

    // The game's specular as dark as the traced diffuse light made the pixel, never brighter. The resolve's occlusion is
    // white while the traced light runs, and the sky reflection's shadow floor is 1, so a room the rays leave dark kept
    // the game's full sheen of the sky. Lit by the sun or a lamp, the direct light is in both and the ratio stays near 1.
    // Path tracing leaves it alone: its sun pass has no sky reflection, and its reflections are traced.
    float game = Luminance(diffuse.rgb);
    float occlusion = game > 1e-5 && SpecularOcclusion > 0.5f ? saturate(Luminance(lit) / game) : 1;
    float4 specular = Specular[pixel];
    OutSpecular[pixel] = float4(specular.rgb * occlusion, specular.a);
}
