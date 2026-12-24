// The game's painted cube-map reflections on its *_vr materials (docs/DEVELOPMENT.md, "The painted reflections"), shared
// by the primary guides and the materials of the rays' hits.
#ifndef PAINTED_REFLECTIONS_HLSLI
#define PAINTED_REFLECTIONS_HLSLI

// The painted share the material table gives (row 0.75 z, `shown`) with the SRM's blue sharpness: how much of the
// cube map the game paints, fox3ddf_blin_vr_ps' disassembly (2026-12-23).
float PaintedWeight(float shown, float sharpness)
{
    float strength = lerp(sharpness, 1.0f, shown);
    return shown * strength * strength;
}

float3 PaintedReflectance(float3 specularColor, float F0, float shown, float sharpness)
{
    return specularColor * (F0 * PaintedWeight(shown, sharpness));
}

// The roughness whose lobe is as wide as a texel of the mip the painted cube map samples, 5 * (1 - sharpness), of a face of 256.
float PaintedRoughness(float sharpness)
{
    return sqrt(0.7854 / 256 * exp2(5 * (1 - sharpness)));
}

#endif
