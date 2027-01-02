// The sun and the lamps on the strand hair, as hair takes them, in place of the light the game gives every surface.
#ifndef PHANTOM_FX_STRAND_LIGHT_HLSLI
#define PHANTOM_FX_STRAND_LIGHT_HLSLI

#include "strand_density.hlsli"
#include "strand_record.hlsli"

static const float HairPi = 3.14159265;
// By eye in the game, at noon, in low sun and under clouds. The strengths are shares of the fits' own: the surface's shine, white,
// soon turns brown hair grey. A strand stands for several hairs, so what comes through it has passed more colour and spreads wider.
static const float HairRoughness = 0.46;
static const float SurfaceStrength = 0.25, ThroughStrength = 0.4, ReturnedStrength = 1.5, DiffuseStrength = 0.9;
static const float ThroughAbsorption = 0.9; // 0.5 for a single hair
// Water lies over a hair's scales: its shine narrows, and comes back a little stronger. More of it looks like metal.
static const float WetRoughness = 0.31, WetSurfaceStrength = 0.7;
static const float WetSkyShine = 0.8; // Of the clouds overhead in rain, which is all that wet hair has to shine with
static const float HairWrap = 0.4;          // How far round the head the light handed from hair to hair reaches
static const float SkinWrap = 0.25;         // The same of a beard's hairs, round the face
// Of the light, how much each hair it comes through on the way takes, whatever its colour and by its colour; and of the light the
// hairs hand on, which finds its way round them.
static const float HairStops = 0.08, HairTints = 0.05, HandedStops = 0.05, HandedTints = 0.04;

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
float3 HairScattering(float3 along, float3 toEye, float3 toLight, float3 color, float lean, float wet)
{
    const float tilt = 0.035; // Of the hair's scales
    const float sinLight = clamp(dot(along, toLight), -1, 1), sinEye = clamp(dot(along, toEye), -1, 1);
    const float cosDifference = cos(0.5 * abs(asin(sinEye) - asin(sinLight)));
    const float3 lightAcross = toLight - sinLight * along, eyeAcross = toEye - sinEye * along;
    const float cosPhi = dot(lightAcross, eyeAcross) * rsqrt(dot(lightAcross, lightAcross) * dot(eyeAcross, eyeAcross) + 1e-4);
    const float cosHalfPhi = sqrt(saturate(0.5 + 0.5 * cosPhi));
    const float angle = sinLight + sinEye - lean;
    const float roughness = lerp(HairRoughness, WetRoughness, wet), width = roughness * roughness;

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

    return surface * lerp(SurfaceStrength, WetSurfaceStrength, wet) + through * ThroughStrength + returned * ReturnedStrength;
}

// What is left of the light in each colour after `crossed` hairs: thin hair glows warm with the light behind it, thick hair is dark.
float3 HairPassed(float3 color, float crossed)
{
    return exp(-crossed * HairStops) * pow(color / max(color.r, max(color.g, color.b)), crossed * HairTints);
}

// A beard's hairs lie on the face, which keeps the light behind it from them: lit from every side, its edge glowed against a lamp.
float HairOffSkin(Strand strand, float3 normal, float3 toLight)
{
    return strand.isOnSkin ? saturate((dot(normal, toLight) + SkinWrap) / (1 + SkinWrap)) : 1;
}

// The light a strand sends to the eye itself. The game's lights come over pi, as a matte surface sends them on.
float3 HairShine(Strand strand, float3 normal, float3 toEye, float3 toLight, float crossed)
{
    const float lean = strand.lean * 0.05; // Radians
    return HairPi * HairScattering(strand.along, toEye, toLight, strand.color, lean, strand.wet) * HairPassed(strand.color, crossed)
        * HairOffSkin(strand, normal, toLight);
}

// The light handed on from hair to hair, which the albedo then colours: as much by how the hair as a whole faces the sun as by
// each strand's own way.
float3 HairDiffuse(Strand strand, float3 normal, float3 toLight, float crossed)
{
    const float whole = saturate((dot(normal, toLight) + HairWrap) / ((1 + HairWrap) * (1 + HairWrap)));
    const float own = 1 - abs(dot(strand.along, toLight));
    const float3 passed = exp(-crossed * HandedStops) * pow(strand.color / max(strand.color.r, max(strand.color.g, strand.color.b)), crossed * HandedTints);
    return lerp(whole, own, 0.33) * passed * DiffuseStrength * HairOffSkin(strand, normal, toLight);
}

#endif
