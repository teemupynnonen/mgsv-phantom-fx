#ifndef PHANTOM_FX_RELIEF_HLSLI
#define PHANTOM_FX_RELIEF_HLSLI

// passes/relief_target.hpp: whether the relief is still what the depth holds at this pixel, so its shadow and occlusion belong to
// it. The depth holds the relief where it met the eye (y), or, once the ground's relief is drawn, put back at its mesh's (w;
// passes/relief_target.cpp), so what is drawn after it lies on the flat ground. A ground decal draws no depth: it marks its own
// pixels with y below zero (features/model_parallax/shaders/decal.ps.hlsl). The target is cleared each frame, so a pixel no relief
// drew has no mesh depth.
bool IsRelief(float4 relief, float depth)
{
    if (relief.y < 0.0f) return true;

    const float tolerance = max(depth * 1e-4f, 2e-7f);
    return relief.w > 0.0f && (abs(relief.y - depth) <= tolerance || abs(min(relief.y, relief.w) - depth) <= tolerance);
}

#endif
