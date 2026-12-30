// A camera-facing ribbon for each segment of a strand, six vertices each and no vertex buffer. Both passes run this
// one shader, so the motion vectors' depth is the G-buffer's to the bit.
#include "strands_common.hlsli"

cbuffer GameBones : register(b6)
{
    float4 g_Bones[192]; // 32 bones of three rows, then the last frame's
};

cbuffer Strands : register(b8)
{
    uint g_HeadSlot;    // The head's bone among the draw's
    float g_WidestRadius; // Metres, of the points' eight bits
    float g_TipShare;     // Of the root's radius
    float g_LeastShare; // Of the strands, however far the hair is
    float3 g_HeadCentre;
    float g_Padding;
};

struct Position
{
    float3 now, last; // In the head's space
};

struct Point
{
    uint color; // sRGB, 8 bits each; the strand's place in the thinning order in the highest
    uint shape; // Fraction along the strand in the low 16 bits; bit 16: its first point, bit 17: its last; its radius from bit 18, 8 bits;
                // bit 26: head hair, several to a strand; a hash of the strand in the 5 highest
    uint normal; // Out of its lock, in the head's space, 8 bits each; how open it lies in the highest
    uint uv;     // Its place on the cards' textures, 16 bits each; all bits set: none
};

StructuredBuffer<Position> g_Positions : register(t0);
StructuredBuffer<Point> g_Points : register(t1);
StructuredBuffer<uint> g_Segments : register(t2); // Each segment's first point, and in the highest 8 bits which of the hairs along its strand it is of

float3 Posed(float3 p, uint firstRow)
{
    const uint row = firstRow + g_HeadSlot * 3;
    return float3(dot(g_Bones[row], float4(p, 1)), dot(g_Bones[row + 1], float4(p, 1)), dot(g_Bones[row + 2], float4(p, 1)));
}

float3 ToView(float4 p)
{
    return float3(dot(g_Object[0], p), dot(g_Object[1], p), dot(g_Object[2], p));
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

float3 ViewOf(float3 inHead)
{
    return ToView(float4(Posed(inHead, 0), 1));
}

// The beard's hairs all lie open, but short and crossing they shine less than a head of hair. By eye against the cards.
static const float BeardOpenness = 0.75;

Interpolants main(uint vertex : SV_VertexID)
{
    static const uint2 Corners[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)}; // End, side
    const uint2 corner = Corners[vertex % 6];
    const uint segment = g_Segments[vertex / 6];
    const uint hairNumber = segment >> 24;
    const uint index = (segment & 0xFFFFFF) + corner.x;
    const Point found = g_Points[index];
    const bool isFirst = found.shape & 0x10000, isLast = found.shape & 0x20000;
    const float fraction = (found.shape & 0xFFFF) / 65535.0;

    const bool isHeadHair = found.shape & (1 << 26);
    const uint hair = ((found.color >> 24) | (found.shape >> 27 << 8)) * 8 + hairNumber;
    const float4 random = Hashed(hair), other = Hashed(hair + 131071);
    const uint before = index - (isFirst ? 0 : 1), after = index + (isLast ? 0 : 1);
    const float3 offset = isHeadHair ? Aside(g_Positions[index].now, random, other, fraction) : 0;
    const float3 inHead = g_Positions[index].now + offset;
    float3 view = ViewOf(inHead);
    float3 ahead = g_Positions[after].now, behind = g_Positions[before].now;
    if (isHeadHair)
    {
        ahead += Aside(ahead, random, other, (g_Points[after].shape & 0xFFFF) / 65535.0);
        behind += Aside(behind, random, other, (g_Points[before].shape & 0xFFFF) / 65535.0);
    }
    const float3 along = normalize(ViewOf(ahead) - ViewOf(behind) + 1e-9);
    const float3 across = normalize(cross(along, view) + 1e-9);

    // A strand is drawn no thinner than that, and fewer of them as that widens them, so the hair stays as dense.
    // Somewhat under a pixel: the frame's jitter and the antialiasing over frames make a finer line of it.
    // The beard's few hairs finer: they do not lie over each other.
    const float radiusPerDepth = (isHeadHair ? 0.85 : 0.75) / (abs(g_Scene[5].y) * g_Scene[22].y);
    const float leastRadius = view.z * radiusPerDepth;
    const float rootRadius = ((found.shape >> 18) & 0xFF) / 255.0 * g_WidestRadius;
    const float radius = rootRadius * lerp(1, g_TipShare, fraction * fraction);
    // By the head's depth: by its own, a strand could lose one end only, and stretch across the screen.
    const float headRadius = max(ViewOf(g_HeadCentre).z, 0.01) * radiusPerDepth;
    // Of the several hairs to a strand the same number is left as of one.
    const float place = isHeadHair ? random.w : (found.color >> 24) / 255.0;
    const bool isKept = place <= max(rootRadius / headRadius, isHeadHair ? g_LeastShare : 0.4);
    const float3 aside = across * (max(radius, leastRadius) * (corner.y ? 1.0 : -1.0));
    view += aside;

    Interpolants output = (Interpolants)0;
    const float4 at = float4(view, 1);
    output.position = float4(dot(g_Scene[4], at), dot(g_Scene[5], at), dot(g_Scene[6], at), dot(g_Scene[7], at));
    if (!isKept) output.position = float4(2, 2, 2, 1); // Outside the view: the triangle is dropped
    output.color = float3(found.color & 0xFF, (found.color >> 8) & 0xFF, (found.color >> 16) & 0xFF) / 255.0;
    // No two hairs alike, and those that lie deeper get less light.
    if (isHeadHair) output.color *= lerp(0.85, 1.1, other.y) * lerp(0.93, 1.04, smoothstep(-0.003, 0.003, dot(offset, normalize(inHead - g_HeadCentre))));
    else output.color *= lerp(1.0, 1.4, other.y); // Lone hairs over skin: much darker than the cards they look black, much lighter grey
    // Hairs on a strand's one side face that way a little; much, and each glints apart like wire.
    const float3 facing = float3(found.normal & 0xFF, (found.normal >> 8) & 0xFF, (found.normal >> 16) & 0xFF) / 127.5 - 1 + offset * (isHeadHair ? 60 : 80);
    output.normal = ToView(float4(Posed(facing, 0) - Posed(0, 0), 0));
    output.uv = found.uv == 0xFFFFFFFF ? 0 : float3((found.uv & 0xFFFF) / 65535.0, (found.uv >> 16) / 65535.0, 1);
    output.open = isHeadHair ? (found.normal >> 24) / 255.0 : BeardOpenness;
    // By the strand's own way, not the hair's, whose waves would each glint apart.
    output.along = normalize(ViewOf(g_Positions[after].now) - ViewOf(g_Positions[before].now) + 1e-9);
    // Each hair to a length of its own: ends in a row look cut with scissors.
    output.left = isHeadHair ? lerp(0.62, 1.001, sqrt(other.x)) - fraction : 1;
    // And from a start of its own: roots in a row look like the edge of a wig.
    output.begun = isHeadHair ? fraction - 0.10 * other.z : 1;
    output.toEye = -view;
    output.fade = g_Object[8].w;
    output.lean = random.y + other.z - 1;

    // The last frame's place, as the game's own velocity shader works it out.
    output.current = output.position.xyw;
    const float4 lastPosed = float4(Posed(g_Positions[index].last + offset, 96), 1);
    const float4 lastWorld = float4(dot(g_Scene[12], lastPosed), dot(g_Scene[13], lastPosed), dot(g_Scene[14], lastPosed), dot(g_Scene[15], lastPosed));
    output.previous = float3(dot(g_Scene[16], lastWorld), dot(g_Scene[17], lastWorld), dot(g_Scene[19], lastWorld));
    // The ribbon's width, taken as unchanged.
    const float4 center = float4(view - aside, 1);
    output.previous.xy += (output.current.xy - float2(dot(g_Scene[4], center), dot(g_Scene[5], center)));
    return output;
}
