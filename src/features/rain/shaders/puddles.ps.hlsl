// Rain puddles, blended into the G-buffer before anything lights it (puddles.hpp): the ground darkens as it soaks, and where
// water stands it turns smooth, level and reflective, so the lights and the traced reflections take it as any surface.
Texture2D<float> Depth : register(t8);    // The G-buffer's, reversed
Texture2D<float> SeaDepth : register(t9); // Where the add-on's sea drew (sea::surfaceDepth); unbound reads 0
Texture2D<float4> Normal : register(t10); // A copy of the G-buffer's, which this draws into
Texture2D<float4> Material : register(t11); // The same of its specular target: z the material
Texture2D<float4> Moving : register(t12);   // The game's velocity for its moving meshes: x 1 where one drew
Texture2D<float4> Cover : register(t13);    // The game's rain cover, seen from above: x, z two layers' heights, y, w the rain each lets by

// PuddleConstants (puddles.cpp).
cbuffer cPuddles : register(b8)
{
    float4 View[3];    // World to view, rows
    float4 Eye;        // xyz the camera's position
    float4 Projection; // 1 / P00, 1 / P11, B, A
    float4 Screen;     // xy the G-buffer's size, zw the upscaler's jitter in NDC
    float4 Water;      // x how wet the ground is, 0 to 1; y the menu's amount
};

// The fog pass's cPSMaterial, which places the cover.
cbuffer cCover : register(b9)
{
    float4 Fog[8]; // c4: x, y the cover's middle, w the height of its top
};

// Where water collects: a share of the noise below, falling as the ground fills.
static const float DryLevel = 0.85f, FullLevel = 0.6f;
static const float Shore = 0.035f;     // The water's edge, in noise
static const float DampReach = 0.16f;  // The soaked ground around it
static const float WaterRoughness = 0.08f;

struct Output
{
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 material : SV_Target2; // Roughness, specular intensity
    float4 water : SV_Target3;    // How much of the pixel is water, for the guides (puddles::mask)
};

float Hash(int2 cell)
{
    uint h = (uint)cell.x * 0x8da6b343u ^ (uint)cell.y * 0xd8163841u;
    h = (h ^ (h >> 13)) * 0x5bd1e995u;
    return (h ^ (h >> 15)) * (1.0f / 4294967296.0f);
}

float Noise(float2 at)
{
    const int2 cell = (int2)floor(at);
    const float2 t = frac(at);
    const float2 s = t * t * (3.0f - 2.0f * t);
    return lerp(lerp(Hash(cell), Hash(cell + int2(1, 0)), s.x), lerp(Hash(cell + int2(0, 1)), Hash(cell + int2(1, 1)), s.x), s.y);
}

float3 ViewPosition(int2 pixel, float depth)
{
    const float2 ndc = float2((pixel.x + 0.5f) / Screen.x * 2.0f - 1.0f, 1.0f - (pixel.y + 0.5f) / Screen.y * 2.0f) - Screen.zw;
    const float z = Projection.z / (depth - Projection.w);
    return float3(ndc * Projection.xy * z, z);
}

float3 ToWorld(float3 direction)
{
    return direction.x * View[0].xyz + direction.y * View[1].xyz + direction.z * View[2].xyz;
}

// Grass, bushes and leaves (docs/DEVELOPMENT.md, "GTVBAO") stand in the water and hold none.
bool IsPlant(int2 pixel)
{
    return round(Material.Load(int3(pixel, 0)).z * 255.0f) == 43.0f;
}

// How much rain reaches a texel of the cover from the sky, as the fog pass works it out for the camera (fog_media.cs.hlsl).
float OpenAt(int2 texel, float height)
{
    const float4 layers = Cover.Load(int3(texel, 0)).xzyw;
    const float2 above = saturate((layers.xy + 0.001f - height) / 0.001f);
    const float2 passes = 1.0f - above + layers.zw * above;
    return passes.x * passes.y;
}

// How much of the rain reaches the ground at a point of the world: 0 under a roof. The cover spans some 33 m around the camera;
// beyond it the ground counts as open.
float OpenToRain(float3 world)
{
    static const float Lift = 1.0f; // Metres: the ground, and what lies on it, does not shelter itself
    float width, height;
    Cover.GetDimensions(width, height);
    const float2 aside = float2(Fog[4].x - world.x, world.z + Fog[4].y) * 0.03f * float2(0.5f, -0.5f);
    const float edge = max(abs(aside.x), abs(aside.y));
    if (width < 2.0f || edge >= 0.5f) return 1.0f;

    const float level = 1.0f - saturate((Fog[4].w - world.y - Lift) * 0.02f);
    const float2 at = (aside + 0.5f) * float2(width, height) - 0.5f;
    const int2 low = clamp((int2)floor(at), 0, int2(width, height) - 2);
    const float2 t = saturate(at - low);
    const float open = lerp(lerp(OpenAt(low, level), OpenAt(low + int2(1, 0), level), t.x),
        lerp(OpenAt(low + int2(0, 1), level), OpenAt(low + int2(1, 1), level), t.x), t.y);
    return lerp(open, 1.0f, smoothstep(0.42f, 0.5f, edge));
}

float3 WorldNormal(int2 pixel)
{
    // DecodeViewSpaceNormal, as guides.cs.hlsl.
    const float3 encoded = Normal.Load(int3(pixel, 0)).xyz;
    const float2 xy = encoded.xy * 2.0f - 1.0f;
    const float z = encoded.z * encoded.z * 2.0f - 1.0f;
    const float rest = 1.0f - z * z;
    return ToWorld(float3(rsqrt(dot(xy, xy) * rest + 1e-7f) * (rest * xy), z));
}

// The ground around a point. `normal`: without its stones, the mean over a circle; never the depth's own slope, which is one value a
// triangle of the terrain's mesh and cut the pools along its edges. `falls`: the share of the circle where the ground drops away, all
// of it on a crate's top.
void Surroundings(int2 pixel, float3 here, out float3 normal, out float falls)
{
    static const float2 Circle[20] = {float2(0.25f, 0.0f), float2(-0.125f, 0.217f), float2(-0.125f, -0.217f), float2(0.0f, 0.5f),
        float2(-0.433f, -0.25f), float2(0.433f, -0.25f), float2(0.8f, 0.0f), float2(0.4f, 0.693f), float2(-0.4f, 0.693f), float2(-0.8f, 0.0f),
        float2(-0.4f, -0.693f), float2(0.4f, -0.693f), float2(1.2f, 0.5f), float2(0.5f, 1.2f), float2(-0.5f, 1.2f), float2(-1.2f, 0.5f),
        float2(-1.2f, -0.5f), float2(-0.5f, -1.2f), float2(0.5f, -1.2f), float2(1.2f, -0.5f)}; // Metres
    static const int Near = 12; // The first of the outer ring, which looks for drops alone
    float3 sum = WorldNormal(pixel);
    falls = 0.0f;
    [loop] for (int i = 0; i < 20; ++i)
    {
        const float3 aside = float3(Circle[i].x, 0.0f, Circle[i].y);
        const float3 there = here + float3(dot(View[0].xyz, aside), dot(View[1].xyz, aside), dot(View[2].xyz, aside));
        if (there.z <= 0.05f) continue;

        const float2 ndc = there.xy / (Projection.xy * there.z) + Screen.zw;
        const int2 at = (int2)floor(float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f) * Screen.xy);
        if (any(at < 0) || any(at >= (int2)Screen.xy)) continue;

        const float depth = Depth.Load(int3(at, 0));
        const float3 off = ViewPosition(at, max(depth, 1e-6f)) - there;
        if (i >= Near)
        {
            falls += depth <= 0.0f ? 1.0f : saturate((-ToWorld(off).y - 0.25f) * 4.0f);
            continue;
        }
        if (depth <= 0.0f || IsPlant(at)) continue;

        // What stands in front of the ground there, as Snake, is no part of it.
        sum += WorldNormal(at) * saturate(2.0f - length(off) * 4.0f);
    }
    normal = normalize(sum);
    falls /= 20 - Near;
}

Output main(float4 position : SV_Position)
{
    const int2 pixel = (int2)position.xy;
    const float depth = Depth.Load(int3(pixel, 0));
    if (depth <= 0.0f || SeaDepth.Load(int3(pixel, 0)) == depth || IsPlant(pixel)) discard;
    // Characters, vehicles and what else moves.
    if (Moving.Load(int3(pixel, 0)).x > 0.5f) discard;

    const float3 here = ViewPosition(pixel, depth);
    const float distance = length(here);
    const float nearby = 1.0f - smoothstep(120.0f, 220.0f, distance);
    if (nearby <= 0.0f) discard;

    float3 normal;
    float falls;
    Surroundings(pixel, here, normal, falls);
    // Along a ledge under half the circle falls away: it drains a little; a small top stays dry.
    const float level = smoothstep(0.93f, 0.985f, normal.y) * (1.0f - smoothstep(0.35f, 0.75f, falls));
    if (level <= 0.0f) discard;

    const float3 world = ToWorld(here) + Eye.xyz;
    const float open = OpenToRain(world);
    if (open <= 0.0f) discard;

    // Pools a few metres across with ragged edges, gathered in some places and rare in others.
    const float2 ground = world.xz;
    const float hollows = Noise(ground * 0.29f) * 0.55f + Noise(ground * 0.83f + 37.0f) * 0.25f + Noise(ground * 2.9f + 91.0f) * 0.08f
        + Noise(ground * 0.047f + 13.0f) * 0.12f;
    const float waterline = DryLevel - (DryLevel - FullLevel) * Water.x * Water.y;
    // Less water stands as the ground leans, so a pool ends before a slope does.
    const float held = hollows - (1.0f - level) * 0.4f;
    const float soaking = saturate(Water.x * 5.0f) * nearby * open;
    const float pool = smoothstep(waterline, waterline + Shore, held) * soaking;
    const float damp = smoothstep(waterline - DampReach, waterline, held) * soaking * level;
    if (damp <= 0.0f && pool <= 0.0f) discard;

    // The world's up in view space, packed as EncodeViewSpaceNormal does.
    const float3 up = float3(View[0].y, View[1].y, View[2].y);
    const float2 across = up.xy * rsqrt(max(dot(up.xy, up.xy), 1e-8f));

    Output output;
    output.albedo = float4(0.0f, 0.0f, 0.0f, max(damp * 0.35f, pool * 0.45f));
    output.normal = float4(across * 0.5f + 0.5f, sqrt(saturate(up.z * 0.5f + 0.5f)), pool);
    // Soaked ground is a little smoother; the target blends towards water by how much of it stands here.
    output.material = float4(WaterRoughness, 1.0f, 0.0f, max(damp * 0.2f, pool));
    output.water = float4(pool, 0.0f, 0.0f, 1.0f);
    return output;
}
