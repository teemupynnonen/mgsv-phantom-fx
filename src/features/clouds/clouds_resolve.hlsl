// The clouds' history at half the render size (clouds.cpp): this frame's march blended into what the clouds looked like before.
// The march's dither turns every frame, so one frame alone is noisy and, at half size, flickers in 2 x 2 blocks; the history
// averages it into a steady cloud. Clouds are kilometres away, so the camera's turn alone says where a cloud was on the screen:
// the ray is taken into last frame's view (ViewHistory, copied by clouds.cpp after each frame).
cbuffer cPSSystem : register(b0)
{
    float4 m_param, m_renderInfo, m_renderBuffer, m_dominantLightDir;
};

cbuffer cPSScene : register(b2)
{
    float4 m_scene[26]; // [4].x and [5].y the projection's scale, [8..10] the view's axes in the world
};

SamplerState LinearClamp : register(s11);
Texture2D<float4> Current : register(t19);  // This frame's march
Texture2D<float4> History : register(t21);  // The resolved clouds of the frame before
Texture2D<float> CurrentDistance : register(t20); // This frame's cloud near edge, at the march's size
Texture2D<float> HistoryDistance : register(t23); // The resolved near edge of the frame before
// Last frame's [0] m_scene[4], [1] m_scene[5], [2..4] m_scene[8..10]; [5].x 1 once it holds a frame.
StructuredBuffer<float4> ViewHistory : register(t22);

// cCloudSettings (cloud_density.hlsli), still bound: its frame, its scale (the render's pixels across one of the clouds') and its interleave.
cbuffer cCloudSettings : register(b7)
{
    float4 g_cloudSettings[2];
    float g_cloudSettingsTail;
    float LowScale;
    float g_cloudSkyOnly;
    float Interleave; // The clouds' pixels across one of the march's: 2 when a frame marched one in four (cloud_density.hlsli)
};
// How much of this frame a pixel takes: about the last ten frames make the cloud.
static const float Blend = 0.1;
// The same for a pixel marched every fourth frame: 1 - 0.9^4, so it settles in the same time.
static const float InterleavedBlend = 0.344;

// CloudInterleaveOffset (cloud_density.hlsli): which pixel of each 2 x 2 this frame marched.
int2 MarchedOffset()
{
    static const int2 Turns[4] = {int2(0, 0), int2(1, 1), int2(1, 0), int2(0, 1)};
    return Interleave > 1.5 ? Turns[(uint)g_cloudSettings[1].w % 4] : int2(0, 0);
}

float3 RayOf(float2 pixel)
{
    float2 ndc = float2(pixel.x / m_renderInfo.x * 2 - 1, 1 - pixel.y / m_renderInfo.y * 2);
    return normalize(m_scene[8].xyz * (ndc.x / m_scene[4].x) + m_scene[9].xyz * (ndc.y / m_scene[5].y) + m_scene[10].xyz);
}

struct Resolved
{
    float4 color : SV_Target0;
    float distance : SV_Target1;
};

Resolved main(float4 color : COLOR0, float4 uv : TEXCOORD0, float4 world : TEXCOORD1, float4 position : SV_Position)
{
    int2 pixel = int2(position.xy);
    int2 at = uint2(pixel) / (uint)Interleave;
    const bool isMarched = all(pixel == at * (int)Interleave + MarchedOffset());
    const float4 now = Current.Load(int3(at, 0));
    const float nowDistance = CurrentDistance.Load(int3(at, 0));
    Resolved result;
    result.color = now;
    result.distance = nowDistance;
    if (ViewHistory[5].x < 0.5) return result;

    // The neighbourhood's range: a history outside it is a cloud that moved or a view that changed, and is pulled back into it
    // rather than left to smear.
    float4 low = Current.Load(int3(at, 0)), high = low;
    [unroll] for (int k = 0; k < 9; ++k)
    {
        if (k == 4) continue;
        float4 near = Current.Load(int3(at + int2(k % 3 - 1, k / 3 - 1), 0));
        low = min(low, near);
        high = max(high, near);
    }

    float3 ray = RayOf((floor(position.xy) + 0.5) * LowScale);
    float3 inLast = float3(dot(ray, ViewHistory[2].xyz), dot(ray, ViewHistory[3].xyz), dot(ray, ViewHistory[4].xyz));
    if (inLast.z <= 0) return result;
    float2 ndc = inLast.xy / inLast.z * float2(ViewHistory[0].x, ViewHistory[1].y);
    float2 lastUV = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    if (any(lastUV < 0) || any(lastUV > 1)) return result;

    float4 before = clamp(History.SampleLevel(LinearClamp, lastUV, 0), low, high);
    float beforeDistance = HistoryDistance.SampleLevel(LinearClamp, lastUV, 0);
    if (!isMarched)
    {
        result.color = before;
        result.distance = beforeDistance;
        return result;
    }

    result.color = lerp(before, now, Interleave > 1.5 ? InterleavedBlend : Blend);
    return result;
}
