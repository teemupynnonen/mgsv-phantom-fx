// The strands' colours alone, several samples a pixel: strands_soften.cs.hlsl lights them by the image's own hair.
#include "strands_common.hlsli"

float4 main(Interpolants input) : SV_Target
{
    Fade(input);
    return float4(input.color <= 0.04045 ? input.color / 12.92 : pow((input.color + 0.055) / 1.055, 2.4), 1);
}
