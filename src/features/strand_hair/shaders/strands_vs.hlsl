// A camera-facing ribbon along each strand, two corners at each of its stations (stations.hpp) and no vertex buffer.
#include "strands_common.hlsli"
#include "strand_points.hlsli"

StructuredBuffer<float3> g_LastPositions : register(t2);
Texture3D<float> g_Density : register(t3); // strand_density.hlsli
SamplerState g_LinearClamp : register(s0);

float HairAt(float3 inHead)
{
    return g_Density.SampleLevel(g_LinearClamp, (inHead - g_VolumeLeast) / (g_VolumeSize * g_VolumeCell), 0);
}

// Out of the lock a point lies in, where the hair hangs now, and in w how open it lies there. By eye against the game's cards.
float4 InLock(float3 inHead, float3 outward)
{
    const float Reach = 0.006, Stops = 0.10;
    const float3 thinner = float3(HairAt(inHead - float3(Reach, 0, 0)) - HairAt(inHead + float3(Reach, 0, 0)),
        HairAt(inHead - float3(0, Reach, 0)) - HairAt(inHead + float3(0, Reach, 0)), HairAt(inHead - float3(0, 0, Reach)) - HairAt(inHead + float3(0, 0, Reach)));
    const float3 way = normalize(normalize(thinner + outward * 1e-3) + outward);
    const float crossed = HairAt(inHead + way * 0.003) * 0.004 + HairAt(inHead + way * 0.008) * 0.005 + HairAt(inHead + way * 0.014) * 0.007;
    return float4(way, exp(-crossed * Stops));
}

float4 Hashed(uint n)
{
    uint4 v = n * uint4(1664525, 22695477, 134775813, 214013) + uint4(1013904223, 1, 1, 2531011);
    v ^= v >> 16;
    v *= 2246822519u;
    v ^= v >> 13;
    return (v & 0xFFFF) / 65535.0;
}

// Off the strand it grows along: apart from the others at the root, little further at the tip, for hairs that cross look rough, a little wavy, and one in
// eighty a loose hair that stands off the head.
float3 Aside(float3 inHead, float4 random, float4 other, float t)
{
    const float3 outward = normalize(inHead - g_HeadCentre + 1e-6);
    float3 apart = random.xyz * 2 - 1;
    apart -= outward * (dot(apart, outward) * 0.3); // Beside each other rather than on end
    const float3 wave = (other.xyz * 2 - 1) * sin(t * lerp(2, 5, random.w) + random.x * 6.28) * 0.0010 * t;
    const float loose = other.w < 0.012 ? lerp(0.003, 0.009, random.y) : 0;
    return apart * lerp(0.0014, 0.0008, t) + wave + outward * (loose * t * t);
}

// The beard's hairs all lie open, but short and crossing they shine less than a head of hair. By eye against the cards.
static const float BeardOpenness = 0.75;

// As in render.cpp: hairs of these numbers keep close to their strand.
static const uint FirstCloseHair = 6;

// On the curve through a strand's points (Catmull and Rom, 1974), between the second and the third; `way` is how it runs there, a
// segment's length long.
float3 Curve(float3 a, float3 b, float3 c, float3 d, float t, out float3 way)
{
    const float3 first = c - a, second = 2 * a - 5 * b + 4 * c - d, third = 3 * (b - c) + d - a;
    way = 0.5 * (first + t * (2 * second + 3 * t * third));
    return b + 0.5 * t * (first + t * (second + t * third));
}

float3 Bytes(uint packed)
{
    return float3(packed & 0xFF, (packed >> 8) & 0xFF, (packed >> 16) & 0xFF);
}

// `corner` is an index of render.cpp's: the point in the highest bits, then 2 bits of thirds of the way to the next one, 3 of which of
// the hairs along its strand it is, and the ribbon's side.
Interpolants main(uint corner : SV_VertexID)
{
    const float side = corner & 1 ? 1 : -1;
    const uint hairNumber = corner >> 1 & 7;
    const uint at_ = corner >> 6;
    const bool isEnd = g_Points[at_].shape & 0x20000;
    const uint index = isEnd ? at_ - 1 : at_;
    const float t = isEnd ? 1 : (corner >> 4 & 3) / 3.0;
    const Point found = g_Points[index], following = g_Points[index + 1];
    const float from = (found.shape & 0xFFFF) / 65535.0, stride = (following.shape & 0xFFFF) / 65535.0 - from;
    const float fraction = from + stride * t;

    const bool isHeadHair = found.shape & (1 << 26);
    const uint hair = ((found.color >> 24) | (found.shape >> 27 << 8)) * 8 + hairNumber;
    const float4 random = Hashed(hair), other = Hashed(hair + 131071);
    const uint4 about = uint4(index - (found.shape & 0x10000 ? 0 : 1), index, index + 1, index + (following.shape & 0x20000 ? 1 : 2));
    float3 way, lastWay;
    const float3 now = Curve(g_Positions[about.x], g_Positions[about.y], g_Positions[about.z], g_Positions[about.w], t, way);
    const float3 last = Curve(g_LastPositions[about.x], g_LastPositions[about.y], g_LastPositions[about.z], g_LastPositions[about.w], t, lastWay);
    const float stray = hairNumber < FirstCloseHair ? 1 : 0.12;
    const float3 offset = isHeadHair ? Aside(now, random, other, fraction) * stray : 0;
    const float3 inHead = now + offset;
    float3 view = ViewOf(inHead);
    const float Near = 0.25; // Of the segment
    float3 ahead = now + way * Near, behind = now - way * Near;
    if (isHeadHair)
    {
        ahead += Aside(ahead, random, other, fraction + stride * Near) * stray;
        behind += Aside(behind, random, other, fraction - stride * Near) * stray;
    }
    const float3 along = normalize(ViewOf(ahead) - ViewOf(behind) + 1e-9);
    const float3 across = normalize(cross(along, view) + 1e-9);

    // A strand is drawn no thinner than that, and fewer of them as that widens them, so the hair stays as dense.
    // Somewhat under a pixel: the frame's jitter and the antialiasing over frames make a finer line of it.
    // The beard's few hairs finer: they do not lie over each other.
    const float radiusPerDepth = (isHeadHair ? 0.85 : 0.75) * g_LeastWidth / (abs(g_Scene[5].y) * g_Scene[22].y);
    const float leastRadius = view.z * radiusPerDepth;
    const float rootRadius = ((found.shape >> 18) & 0xFF) / 255.0 * g_WidestRadius;
    const float radius = rootRadius * lerp(1, g_TipShare, fraction * fraction);
    // By the head's depth: by its own, a strand could lose one end only, and stretch across the screen.
    const float headRadius = max(ViewOf(g_HeadCentre).z, 0.01) * radiusPerDepth;
    // Of the several hairs to a strand the same number is left as of one.
    const float place = isHeadHair ? random.w : (found.color >> 24) / 255.0;
    const bool isKept = place <= max(rootRadius / headRadius, isHeadHair ? g_LeastShare : 0.4);
    const float3 aside = across * (max(radius, leastRadius) * side);
    view += aside;

    Interpolants output = (Interpolants)0;
    const float4 at = float4(view, 1);
    output.position = float4(dot(g_Scene[4], at), dot(g_Scene[5], at), dot(g_Scene[6], at), dot(g_Scene[7], at));
    if (!isKept) output.position = float4(2, 2, 2, 1); // Outside the view: the triangle is dropped
    output.color = lerp(Bytes(found.color), Bytes(following.color), t) / 255.0;
    // No two hairs alike, and those that lie deeper get less light.
    if (isHeadHair) output.color *= lerp(lerp(0.85, 1.1, other.y), lerp(0.95, 1.0, other.y), g_Soft) * lerp(0.93, 1.04, smoothstep(-0.003, 0.003, dot(offset, normalize(inHead - g_HeadCentre))));
    else output.color *= lerp(1.0, 1.4, other.y); // Lone hairs over skin: much darker than the cards they look black, much lighter grey
    output.wet = smoothstep(0, 1, saturate(g_Wet * 1.5 - 0.5 * other.z)); // Each hair soaks and dries at a time of its own
    // Hairs on a strand's one side face that way a little; much, and each glints apart like wire.
    const float3 facing = lerp(Bytes(found.normal), Bytes(following.normal), t) / 127.5 - 1 + offset * (isHeadHair ? lerp(60, 15, g_Soft) : 80);
    const float4 inLock = g_Soft && isHeadHair ? InLock(now, normalize(facing)) : float4(facing, 1);
    output.normal = ToView(float4(Posed(lerp(facing, inLock.xyz, isHeadHair ? g_Soft : 0), 0) - Posed(0, 0), 0));
    const uint uv = t < 0.5 ? found.uv : following.uv; // Not between them: they may lie on two cards
    output.uv = uv == 0xFFFFFFFF ? 0 : float3((uv & 0xFFFF) / 65535.0, (uv >> 16) / 65535.0, 1);
    output.open = isHeadHair ? lerp(found.normal >> 24, following.normal >> 24, t) / 255.0 : BeardOpenness;
    if (g_Soft && isHeadHair) output.open = lerp(output.open, inLock.w, g_Soft);
    // Water lets light in and keeps it: darker, and deeper in colour. Less so under other hair, which the game's grading would turn green.
    output.color = pow(output.color, 1 + 0.15 * output.wet) * (1 - (isHeadHair ? 0.22 * output.open : 0.05) * output.wet);
    output.soft = isHeadHair ? g_Soft : 0;
    // By the strand's own way, not the hair's, whose waves would each glint apart.
    output.along = normalize(ViewOf(now + way) - ViewOf(now) + 1e-9);
    // Each hair to a length of its own: ends in a row look cut with scissors.
    output.left = isHeadHair ? lerp(0.62, 1.001, sqrt(other.x)) - fraction : 1;
    // And from a start of its own: roots in a row look like the edge of a wig.
    output.begun = isHeadHair ? fraction - 0.10 * other.z : 1;
    output.toEye = -view;
    output.fade = g_Object[8].w;
    output.isOnSkin = !isHeadHair;
    output.lean = (random.y + other.z - 1) * lerp(1, 0.3, output.soft);
    output.sway = now - last;
    return output;
}
