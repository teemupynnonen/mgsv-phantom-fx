// The sun on the strand hair (features/strand_hair), as hair takes it, in place of the light the game gives every surface.
#ifndef PHANTOM_FX_SUN_LIGHT_HAIR_HLSLI
#define PHANTOM_FX_SUN_LIGHT_HAIR_HLSLI

#include "../../features/strand_hair/shaders/strand_record.hlsli"

static const float HairPi = 3.14159265;
// By eye in the game, at noon, in low sun and under clouds. The strengths are shares of the fits' own: the surface's shine, white,
// soon turns brown hair grey. A strand stands for several hairs, so what comes through it has passed more colour and spreads wider.
static const float HairRoughness = 0.46;
static const float SurfaceStrength = 0.25, ThroughStrength = 0.4, ReturnedStrength = 1.5, DiffuseStrength = 0.9;
static const float ThroughAbsorption = 0.9; // 0.5 for a single hair
static const float HairWrap = 0.4;          // How far round the head the light handed from hair to hair reaches
static const float DeepTint = 0.8;

float HairLobe(float width, float angle)
{
    return exp(-0.5 * angle * angle / (width * width)) / (sqrt(2 * HairPi) * width);
}

float HairFresnel(float cosine)
{
    const float F0 = 0.0465; // A hair's index of refraction, 1.55
    return F0 + (1 - F0) * pow(1 - saturate(cosine), 5);
}

// What a hair sends to the eye of the light on it, in three ways (Marschner et al., 2003), as Karis fits them to curves ("Physically
// Based Hair Shading in Unreal", 2016): off its surface, white; through it, in its colour, when lit from behind; and off its far
// side, in its colour twice over. `along` points to the tip, `lean` is in radians.
float3 HairScattering(float3 along, float3 toEye, float3 toLight, float3 color, float lean)
{
    const float tilt = 0.035; // Of the hair's scales
    const float sinLight = clamp(dot(along, toLight), -1, 1), sinEye = clamp(dot(along, toEye), -1, 1);
    const float cosDifference = cos(0.5 * abs(asin(sinEye) - asin(sinLight)));
    const float3 lightAcross = toLight - sinLight * along, eyeAcross = toEye - sinEye * along;
    const float cosPhi = dot(lightAcross, eyeAcross) * rsqrt(dot(lightAcross, lightAcross) * dot(eyeAcross, eyeAcross) + 1e-4);
    const float cosHalfPhi = sqrt(saturate(0.5 + 0.5 * cosPhi));
    const float angle = sinLight + sinEye - lean;
    const float width = HairRoughness * HairRoughness;

    const float surfaceShift = 2 * sin(-2 * tilt) * (cos(2 * tilt) * cosHalfPhi * sqrt(1 - sinEye * sinEye) + sin(-2 * tilt) * sinEye);
    const float surface = HairLobe(width * sqrt(2.0) * max(cosHalfPhi, 0.05), angle - surfaceShift) * 0.25 * cosHalfPhi
        * HairFresnel(sqrt(saturate(0.5 + 0.5 * dot(toEye, toLight))));

    const float bent = 1 / (1.19 / cosDifference + 0.36 * cosDifference);
    const float offset = cosHalfPhi * (1 + bent * (0.6 - 0.8 * cosPhi));
    const float entering = 1 - HairFresnel(cosDifference * sqrt(saturate(1 - offset * offset)));
    const float3 through = HairLobe(width, angle - tilt) * entering * entering * exp(-3.65 * cosPhi - 3.98)
        * pow(color, ThroughAbsorption * sqrt(saturate(1 - offset * bent * offset * bent)) / cosDifference);

    const float inside = HairFresnel(cosDifference * 0.5);
    const float3 returned = HairLobe(width * 2, angle - 4 * tilt) * (1 - inside) * (1 - inside) * inside * exp(17 * cosPhi - 16.78)
        * pow(color, 0.8 / cosDifference);

    return surface * SurfaceStrength + through * ThroughStrength + returned * ReturnedStrength;
}

// The light handed on from hair to hair, which the albedo then colours: as much by how the hair as a whole faces the sun as by
// each strand's own way. What gets deep into the hair has passed more of it, and is the more of its colour.
float3 HairDiffuse(float3 along, float3 normal, float3 toLight, float3 color, float shadow)
{
    const float whole = saturate((dot(normal, toLight) + HairWrap) / ((1 + HairWrap) * (1 + HairWrap)));
    const float strand = 1 - abs(dot(along, toLight));
    const float3 tint = pow(color / dot(color, float3(0.2126, 0.7152, 0.0722)), DeepTint * (1 - shadow));
    return lerp(whole, strand, 0.33) * tint * DiffuseStrength;
}

#endif
