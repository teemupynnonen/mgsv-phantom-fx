// The view the clouds were last drawn from, kept beside their history so a still camera reprojects exactly.
cbuffer cPSScene : register(b2) { float4 m_scene[26]; };
RWStructuredBuffer<float4> State : register(u0);

[numthreads(1, 1, 1)]
void main()
{
    State[0] = m_scene[4];
    State[1] = m_scene[5];
    State[2] = m_scene[8];
    State[3] = m_scene[9];
    State[4] = m_scene[10];
    State[5] = float4(1, 0, 0, 0);
}
