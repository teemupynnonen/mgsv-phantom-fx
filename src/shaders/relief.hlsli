#ifndef PHANTOM_FX_RELIEF_HLSLI
#define PHANTOM_FX_RELIEF_HLSLI

// passes/relief_target.hpp: whether the relief is still what the depth holds at this pixel, so its shadow and occlusion belong to
// it. The depth holds the relief where it met the eye (y), or, once the ground's relief is drawn, put back at its mesh's (w;
// passes/relief_target.cpp), so what is drawn after it lies on the flat ground. A ground decal draws no depth, and the ground under
// it may lie a little behind it: it writes its own mesh's depth negated in y (features/model_parallax/shaders/decal.ps.hlsl), and is
// its pixel's unless something nearer was drawn over it, such as a plant or a character. A wall's or a road's mesh depth is negated
// in w: its depth is never put back, so it is found at y alone. The target is cleared each frame, so a pixel no relief drew has no
// mesh depth.
bool IsRelief(float4 relief, float depth)
{
    const float tolerance = max(depth * 1e-4f, 2e-7f);
    if (relief.y < 0.0f) return depth <= -relief.y + tolerance; // Reversed depth: nearer is greater
    if (relief.w < 0.0f) return abs(relief.y - depth) <= tolerance;

    return relief.w > 0.0f && (abs(relief.y - depth) <= tolerance || abs(min(relief.y, relief.w) - depth) <= tolerance);
}

// z holds two values: the sky the relief leaves the point, 0 to 1, and, from the ground alone, how high the point stands over the
// mesh, a stone's top above it and a crevice below, in whole millimetres. PackRelief(sky, 0) is not the plain sky: that tells of no height.
static const float ReliefMostHeight = 1024.0f; // Millimetres, either way

float PackRelief(float sky, float metres)
{
    return saturate(sky) + 2.0f * round(clamp(metres * 1000.0f, 1.0f - ReliefMostHeight, ReliefMostHeight) + ReliefMostHeight);
}

float ReliefSky(float4 relief)
{
    return relief.z - 2.0f * floor(relief.z * 0.5f);
}

// Metres over the mesh, 0 where the relief told none.
float ReliefHeight(float4 relief)
{
    const float packed = floor(relief.z * 0.5f);
    return packed > 0.0f ? (packed - ReliefMostHeight) * 0.001f : 0.0f;
}

#endif
