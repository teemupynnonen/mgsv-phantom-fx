// How much hair the light comes through to a strand, from how dense the hair hangs (strands_density.cs.hlsl).
#ifndef PHANTOM_FX_STRAND_DENSITY_HLSLI
#define PHANTOM_FX_STRAND_DENSITY_HLSLI

static const float DensitySteps = 16; // The sums' steps in a unit of density

// How many hairs deep, on average, a point in the view lies towards a light, up to `reach` metres of them.
float HairCrossed(Texture3D<float> density, StructuredBuffer<float4> fromView, SamplerState linearClamp, float3 viewPosition, float3 toLight, float reach)
{
    const float3x4 rows = float3x4(fromView[0], fromView[1], fromView[2]);
    const float3 from = mul(rows, float4(viewPosition, 1)), way = mul(rows, float4(toLight, 0));
    // Each step longer than the last: what lies next to the strand matters most.
    float crossed = 0, at = 0.002, stride = 0.003;
    for (uint i = 0; i < 18 && at < reach; ++i)
    {
        crossed += density.SampleLevel(linearClamp, from + way * (at + stride * 0.5), 0) * stride;
        at += stride;
        stride *= 1.12;
    }
    return crossed;
}

#endif
