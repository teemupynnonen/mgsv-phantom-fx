// Splits the terrain's triangles finely where the sand holds tracks near the eye, and leaves the rest whole.
#include "sand_surface.hlsli"
#include "sand_fade.hlsli"
#include "sand_mask.hlsli"

Texture2D<float> Pressed : register(t6); // A texel each 25 cm (trail_stamp.hpp, markPressed): above 0 within 25 cm of a track
Texture2D<float> SandMask : register(t14);

static const float FinestMetres = 0.03f; // The trail's own texel
static const float EdgePixels = 6.0f;    // Each pixel has the trail's own normal, so only a hollow's outline shows the triangles
static const int Samples = 8;            // Along a 2 m edge, one each 25 cm

bool IsPressed(float2 world)
{
    uint width, height;
    Pressed.GetDimensions(width, height);
    const int2 cell = (int2)floor(((world - Trail.xy) * Trail.w + 0.5f) * width);
    return Pressed.Load(int3(cell & (int)(width - 1), 0)) > 0.0f && SandMaskAt(SandMask, world) > 0.0f;
}

// The split of a side `size` metres long and `away` from the eye, where it holds a track.
float SplitOf(float size, float away)
{
    const float metresPerPixel = away * 2.0f / (abs(s_rows[5].y) * s_rows[22].y);
    return clamp(size / max(FinestMetres, EdgePixels * metresPerPixel), 1.0f, 64.0f);
}

// From the edge's two ends alone, taken in a fixed order, so both triangles on it split it alike and no crack opens.
float EdgeFactor(float2 a, float2 b)
{
    const bool swapped = a.x > b.x || (a.x == b.x && a.y > b.y);
    const float2 from = swapped ? b : a, to = swapped ? a : b;
    const float away = distance((from + to) * 0.5f, s_rows[20].xz);
    if (away >= SandReach) return 1.0f; // So a patch wholly past it, drawn by the game's shaders alone (reachesSand), meets this one

    bool isPressed = false;
    [loop] for (int i = 0; i <= Samples; ++i) isPressed = isPressed || IsPressed(lerp(from, to, i / (float)Samples));
    return isPressed ? SplitOf(distance(from, to), away) : 1.0f;
}

// A track can lie within the triangle and cross none of its edges.
float InsideFactor(float2 a, float2 b, float2 c)
{
    const float away = distance((a + b + c) / 3.0f, s_rows[20].xz);
    if (away >= SandReach) return 1.0f;

    bool isPressed = false;
    [loop] for (int i = 0; i <= Samples; ++i)
        [loop] for (int j = 0; j <= Samples - i; ++j) isPressed = isPressed || IsPressed(a + ((b - a) * i + (c - a) * j) / Samples);
    return isPressed ? SplitOf(min(distance(a, b), min(distance(b, c), distance(c, a))), away) : 1.0f;
}

// Whether the triangle lies wholly outside one side of the view, with room for what the trail moves it.
bool IsOutside(float4 a, float4 b, float4 c)
{
    static const float Room = 0.5f;
    const float3 w = float3(a.w, b.w, c.w) + Room;
    const float3 x = float3(a.x, b.x, c.x), y = float3(a.y, b.y, c.y);
    return all(x > w) || all(x < -w) || all(y > w) || all(y < -w);
}

Factors PatchFactors(InputPatch<Corner, 3> corners)
{
    Factors factors;
    if (IsOutside(corners[0].position, corners[1].position, corners[2].position))
    {
        factors.edges[0] = factors.edges[1] = factors.edges[2] = factors.inside = 0.0f;
        return factors;
    }

    const float2 a = WorldOf(corners[0].virtualUv.xy), b = WorldOf(corners[1].virtualUv.xy), c = WorldOf(corners[2].virtualUv.xy);
    factors.edges[0] = EdgeFactor(b, c); // Each edge is the one across from its corner
    factors.edges[1] = EdgeFactor(c, a);
    factors.edges[2] = EdgeFactor(a, b);
    factors.inside = InsideFactor(a, b, c);
    return factors;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("PatchFactors")]
Point main(InputPatch<Corner, 3> corners, uint id : SV_OutputControlPointID)
{
    Point made;
    made.virtualUv = corners[id].virtualUv.xy;
    made.position = corners[id].position;
    return made;
}
