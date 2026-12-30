// The strands' sums (strands_density.cs.hlsl), smoothed: between them a light would fade in steps.
#include "strand_density.hlsli"

Texture3D<uint> g_Sums : register(t0);
RWTexture3D<float> g_Density : register(u0);

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    float sum = 0;
    for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
                sum += g_Sums[int3(cell) + int3(x, y, z)] / float((1 + abs(x)) * (1 + abs(y)) * (1 + abs(z)));
    g_Density[cell] = sum / (8 * DensitySteps);
}
