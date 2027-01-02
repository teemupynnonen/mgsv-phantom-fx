// Where the ground is the sand that deforms: a wrapped square of the world around the eye (sand_mask.cs.hlsl).
static const float SandMaskMetres = 128.0f;

// How much of the ground is that sand.
float SandMaskAt(Texture2D<float> mask, float2 world)
{
    uint width, height;
    mask.GetDimensions(width, height);
    const int2 texel = (int2)floor(world / SandMaskMetres * width);
    return mask.Load(int3(texel & (int)(width - 1), 0));
}
