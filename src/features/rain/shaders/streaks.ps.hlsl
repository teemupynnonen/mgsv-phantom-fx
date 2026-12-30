// A rain streak over the graded scene: a bright leading droplet with a tapering trail, hidden where the
// scene is nearer.
#include "rain_constants.hlsli"

Texture2D<float> SceneDepth : register(t8);

float4 main(float4 position : SV_Position, float4 shape : TEXCOORD0, float2 info : TEXCOORD1) : SV_Target
{
    const int2 depthSize = int2(g_rainScreen.zw);
    const int2 depthAt = clamp(int2(position.xy / g_rainScreen.xy * g_rainScreen.zw), int2(0, 0), depthSize - 1);
    const float depth = SceneDepth.Load(int3(depthAt, 0));
    const float sceneZ = depth > 0.0f ? g_rainProjection.w / (depth - g_rainProjection.z) : 1e9f;
    const float occlusion = saturate((sceneZ - info.x) * 4.0f);

    const float along = saturate(shape.y / max(shape.w, 1e-4f)); // 0 tail, 1 head
    const float sideMetres = shape.x * shape.z;
    const float fromHead = shape.w - shape.y;

    const float profile = saturate(1.0f - shape.x * shape.x);
    const float body = profile * profile * along * sqrt(along);
    const float bead = exp(-2.0f * (sideMetres * sideMetres + fromHead * fromHead) / (shape.z * shape.z));

    const float intensity = g_rainParams.x * g_rainMotion.y * info.y * occlusion;
    return float4(float3(0.62f, 0.70f, 0.82f) * (body * 0.6f + bead * 0.5f) * intensity, 1.0f);
}
