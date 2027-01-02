// How much of the trail displaces the ground at `world`: gone well before the trail's 64 m square repeats.
// The domain and pixel shaders must agree.
static const float SandReach = 26.0f, SandFadeWidth = 6.0f;

float SandFade(float2 world, float2 eye)
{
    return saturate((SandReach - distance(world, eye)) / SandFadeWidth);
}
