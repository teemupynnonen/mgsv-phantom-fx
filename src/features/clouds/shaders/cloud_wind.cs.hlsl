// The clouds' drift: one thread adds the frame's step to the wind state the march reads.
cbuffer cPSMaterial : register(b4) { float4 m_materials[8]; };
cbuffer cCloudSettings : register(b7) { float g_cloudSteps, g_cloudCoverage, g_cloudSize, g_cloudShadow; float2 g_cloudStep; };
RWStructuredBuffer<float4> State : register(u0);

[numthreads(1, 1, 1)]
void main()
{
    State[0].xy += g_cloudStep;
}
