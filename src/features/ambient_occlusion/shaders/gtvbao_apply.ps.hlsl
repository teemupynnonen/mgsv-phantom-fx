// Drawn with the game's upscale vertex shader right after it, with a multiplying blend into the
// diffuse light: the input signature is that vertex shader's output.
#include "../../../shaders/relief.hlsli"

Texture2D<float> Visibility : register(t0);
Texture2D<float4> Relief : register(t1); // passes/relief_target.hpp: y the depth the relief drew, z the sky its stones leave; or none
Texture2D<float> Depth : register(t2);   // The upscale's own depth

float4 main(float4 texcoord0 : TEXCOORD0, float4 texcoord1 : TEXCOORD1, float4 position : SV_Position) : SV_Target
{
    const uint2 pixel = uint2(position.xy);

    // The march sees the depth, which parallax occlusion mapping raises at the stones' tops, but not the crevices' sky below them:
    // the sky the stones leave, where the relief is still what the G-buffer holds (its depth this pixel's).
    float sky = 1.0f;
    uint reliefWidth, reliefHeight;
    Relief.GetDimensions(reliefWidth, reliefHeight);
    if (reliefWidth > 0)
    {
        const float4 relief = Relief[pixel];
        if (IsRelief(relief, Depth[pixel])) sky = ReliefSky(relief);
    }

    return Visibility[pixel] * sky;
}
