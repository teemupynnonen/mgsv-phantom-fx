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

#endif
