// World-space rain: a camera-facing streak an instance, falling through a box that wraps around the
// view. A drop's place depends on the world alone, so the rain stays put as the camera moves and turns.
#include "rain_constants.hlsli"

struct Output
{
    float4 position : SV_Position;
    float4 shape : TEXCOORD0; // x across [-1, 1], y metres from the tail, z half width (m), w length (m)
    float2 info : TEXCOORD1;  // x view z (m), y strength
};

// Half the drops fill a small box, half a large one: a large one alone leaves the air near the eye empty.
static const float NearBox = 10.0f, FarBox = 24.0f;
static const float BoxAhead = 0.42f; // The box's centre in front of the eye, in box sizes, so few drops fall behind it

uint Hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

float Random(uint id, uint salt)
{
    return (Hash(id * 747796405U + salt * 2891336453U) & 0xFFFFFFU) / 16777216.0f;
}

// `relative` is from the eye, which keeps millimetres exact far from the world's origin.
float3 ToView(float3 relative)
{
    return float3(dot(relative, g_rainView[0].xyz), dot(relative, g_rainView[1].xyz), dot(relative, g_rainView[2].xyz));
}

Output main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    Output output;
    output.position = float4(2, 2, 2, 1); // Off the screen
    output.shape = 0;
    output.info = 0;

    // Two triangles: 0 1 2 and 3 4 5.
    const float2 corner = float2(vertexId == 1 || vertexId == 3 || vertexId == 4 ? 1.0f : -1.0f, vertexId == 2 || vertexId >= 4 ? 1.0f : 0.0f);

    const float box = (instanceId & 1) ? NearBox : FarBox;
    const float3 base = float3(Random(instanceId, 1), Random(instanceId, 2), Random(instanceId, 3)) * box;
    const float speed = g_rainParams.w * (0.75f + 0.5f * Random(instanceId, 5));
    const float3 velocity = float3(g_rainMotion.z * 2.0f, -10.0f, g_rainMotion.w * 2.0f) * speed;

    const float3 centre = g_rainView[2].xyz * (BoxAhead * box);
    float3 fromCentre = base + velocity * g_rainMotion.x - g_rainEye.xyz - centre;
    fromCentre -= floor(fromCentre / box + 0.5f) * box;
    const float3 head = centre + fromCentre;

    const float streakLength = 0.03f * length(velocity) * g_rainParams.z * (0.55f + 0.7f * Random(instanceId, 6));
    const float3 direction = normalize(velocity);
    const float headZ = ToView(head).z, tailZ = ToView(head - direction * streakLength).z;
    if (min(headZ, tailZ) < 0.25f) return output;

    // At least a pixel to each side, so a far streak does not break up; it dims instead.
    const float metresPerPixel = 2.0f * headZ / (abs(g_rainProjection.y) * g_rainScreen.y);
    const float dropHalfWidth = 0.0015f * (0.8f + 0.5f * Random(instanceId, 4));
    const float halfWidth = max(dropHalfWidth, metresPerPixel);
    const float coverage = max(dropHalfWidth / halfWidth, 0.35f);

    const float3 across = cross(direction, normalize(-head));
    const float acrossLength = length(across);
    const float3 side = acrossLength > 1e-4f ? across / acrossLength : g_rainView[0].xyz;

    const float3 edge = abs(fromCentre);
    const float fade = saturate((headZ - 0.4f) / 1.2f) * saturate((box * 0.5f - max(edge.x, max(edge.y, edge.z))) / (box * 0.08f));

    const float3 view = ToView(head - direction * (streakLength * (1.0f - corner.y)) + side * (halfWidth * corner.x));
    output.position = float4(g_rainProjection.x * view.x, g_rainProjection.y * view.y, g_rainProjection.z * view.z + g_rainProjection.w, view.z);
    output.shape = float4(corner.x, streakLength * corner.y, halfWidth, streakLength);
    output.info = float2(view.z, fade * coverage * (0.65f + 0.7f * Random(instanceId, 7)));

    return output;
}
