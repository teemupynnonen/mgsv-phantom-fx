// The clouds' drift: one thread adds the frame's step to the wind state the march reads, and keeps the game's own cloud coverage.
cbuffer cPSMaterial : register(b4) { float4 m_materials[8]; };
cbuffer cPSObject : register(b5) { float4 m_object[13]; };
cbuffer cCloudSettings : register(b7)
{
    float g_cloudSteps, g_cloudCoverage, g_cloudSize, g_cloudShadow;
    float2 g_cloudStep;
    float g_cloudFog, g_cloudFrame, g_cloudWeather, g_cloudScale, g_cloudSkyOnly;
};
// [0]: xy the distance travelled; z the game's cloud coverage (its material's [1].w), w 1 once z holds one.
// [1] to [3]: the world's cloud light, kept for the ACC, whose dome has no cloud material bound (clouds.cpp, atDome): [1].xyz
// towards the sun, [2] the ambient and the sun's scale, [3].xyz the sun's light and w 1 once they hold one.
RWStructuredBuffer<float4> State : register(u0);

// The game's coverage is steady by day and by night (0.83 to 0.89 sunny, 1 cloudy or rainy, Mother Base 2026-11-29) but dips to
// about 0.1 for the minutes its light, sun or moon ([0].xyz), sits at the horizon: there the last steady value is kept.
static const float SteadyLight = 0.1;

[numthreads(1, 1, 1)]
void main()
{
    State[0].xy += g_cloudStep;
    // At the ACC's dome the game's cloud material is not bound (clouds.cpp, atDome): what is there is not its coverage.
    if (g_cloudSkyOnly < 0.5 && abs(m_materials[0].y) > SteadyLight) State[0].zw = float2(saturate(m_materials[1].w), 1);
    if (g_cloudSkyOnly < 0.5)
    {
        State[1] = m_materials[0];
        State[2] = m_materials[2];
        State[3] = float4(m_object[10].xyz, 1);
    }
}
