// Rain puddles, blended into the G-buffer before anything lights it (puddles.hpp): the ground darkens as it soaks, and where
// water stands it turns smooth, level and reflective, so the lights and the traced reflections take it as any surface.
#include "../../../shaders/relief.hlsli"
#include "rain_cover.hlsli"

Texture2D<float> Depth : register(t8);    // The G-buffer's, reversed
Texture2D<float> SeaDepth : register(t9); // Where the add-on's sea drew (sea::surfaceDepth); unbound reads 0
Texture2D<float4> Normal : register(t10); // A copy of the G-buffer's, which this draws into
Texture2D<float4> Material : register(t11); // The same of its specular target: z the material
Texture2D<float4> Moving : register(t12);   // The game's velocity for its moving meshes: x 1 where one drew
Texture2D<float4> Cover : register(t13);    // x the height rain falls to, a cell a texel (rain_cover.hlsl); unbound without ray tracing
Texture2D<float4> Relief : register(t14);   // passes/relief_target.hpp: the ground's stones; unbound without them

// PuddleConstants (puddles.cpp).
cbuffer cPuddles : register(b8)
{
    float4 View[3];    // World to view, rows
    float4 Eye;        // xyz the camera's position
    float4 Projection; // 1 / P00, 1 / P11, B, A
    float4 Screen;     // xy the G-buffer's size, zw the upscaler's jitter in NDC
    float4 Water;      // x how wet the ground is, 0 to 1; y the menu's amount; z a clock in seconds; w how hard drops fall, 0 to 1
};

// Where water collects: a share of the noise below, falling as the ground fills.
static const float DryLevel = 0.85f, FullLevel = 0.68f;
static const float Shore = 0.035f;     // The water's edge, in noise
static const float DampReach = 0.16f;  // The soaked ground around it
static const float NoiseShare = 0.6f; // Of the noise, where the ground has dips
static const float DipGain = 1.3f;    // Noise a metre of dip counts for
static const float StoneGain = 12.0f; // The same for the height of the ground's stones, finer than any dip
static const float CreviceGain = 5.0f; // Less below the stones, or the water ran far out between them
static const float WaterRoughness = 0.08f;

static const float RingSlope = 0.6f; // The steepest a drop's ring tilts the water
static const float RingWave = 0.07f; // From crest to crest, metres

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

// How far the cover tells of a point of the world: 1 around the camera, 0 past its reach and without ray tracing.
float Covered(float3 world)
{
    static const float Reach = RAIN_COVER_CELLS * RAIN_COVER_METRES * 0.5f;
    float width, height;
    Cover.GetDimensions(width, height);
    const float2 aside = abs(world.xz - Eye.xz);
    return width < 2.0f ? 0.0f : 1.0f - smoothstep(Reach - 12.0f, Reach - 2.0f, max(aside.x, aside.y));
}

// How much of the rain reaches the ground at a point of the world: 0 under a roof. Where the cover does not tell, the ground counts
// as open.
float OpenToRain(float3 world, float covered)
{
    static const float Lift = 1.0f; // Metres: the ground, and what lies on it, does not shelter itself
    if (covered <= 0.0f) return 1.0f;

    const float2 at = world.xz / RAIN_COVER_METRES - 0.5f;
    const int2 low = (int2)floor(at);
    const float2 t = at - low;
    float4 open; // As the four cells around it: low, right, up, both
    [unroll] for (int i = 0; i < 4; ++i)
        open[i] = Cover.Load(int3((low + int2(i & 1, i >> 1)) & (RAIN_COVER_CELLS - 1), 0)).x < world.y + Lift ? 1.0f : 0.0f;
    return lerp(lerp(lerp(open.x, open.y, t.x), lerp(open.z, open.w, t.x), t.y), 1.0f, 1.0f - covered);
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

// The same, leaning no further than ground too steep for water does, so that one stone's side does not outweigh the ground's.
float3 GroundNormal(int2 pixel)
{
    static const float Most = 0.45f; // Of the normal along the ground
    const float3 normal = WorldNormal(pixel);
    const float lean = length(normal.xz);
    return lean <= Most ? normal : float3(normal.xz * (Most / lean), sqrt(1.0f - Most * Most)).xzy;
}

// Of the plane that lies best through points of the ground, by their weighted sums. `leaning`, a slope to expect, counts for a little,
// and for all where the points are too few or too close to tell.
float3 PlaneNormal(float weights, float3 places, float3 squares, float2 rises, float2 leaning)
{
    static const float Prior = 0.3f;
    const float3 mean = places / max(weights, 1e-4f);
    const float xx = squares.x - weights * mean.x * mean.x + Prior, zz = squares.y - weights * mean.z * mean.z + Prior;
    const float xz = squares.z - weights * mean.x * mean.z;
    const float2 rise = rises - weights * mean.xz * mean.y + Prior * leaning;
    const float2 tilt = float2(rise.x * zz - rise.y * xz, rise.y * xx - rise.x * xz) / max(xx * zz - xz * xz, 1e-6f);
    return normalize(float3(-tilt.x, 1.0f, -tilt.y));
}

// The ground around a point of the world, by the cover's heights: the same from wherever the camera looks. `normal` and `falls` as
// SeenSurroundings gives them.
void CoverSurroundings(float3 world, out float3 normal, out float falls)
{
    static const float Reach = 1.5f; // Metres
    static const uint Cells = (uint)(2.0f * Reach / RAIN_COVER_METRES);
    float weights = 0.0f, ring = 0.0f;
    float3 places = 0.0f, squares = 0.0f;
    float2 rises = 0.0f;
    falls = 0.0f;
    const int2 first = (int2)floor(world.xz / RAIN_COVER_METRES + 0.5f) - (int)(Cells / 2);
    [loop] for (uint i = 0; i < Cells * Cells; ++i)
    {
        const int2 cell = first + (int2)uint2(i % Cells, i / Cells);
        const float2 aside = (cell + 0.5f) * RAIN_COVER_METRES - world.xz;
        // Nothing at the circle's edge, so a cell comes and goes unseen as the point moves.
        const float inside = saturate(1.0f - dot(aside, aside) / (Reach * Reach));
        const float3 place = float3(aside.x, Cover.Load(int3(cell & (RAIN_COVER_CELLS - 1), 0)).x - world.y, aside.y);
        const float outer = inside * smoothstep(0.5f, 0.9f, length(aside));
        ring += outer;
        falls += outer * saturate((-place.y - 0.25f) * 4.0f);
        // Not a roof's edge, nor the ground beside a crate.
        const float weight = inside * inside * saturate(2.0f - abs(place.y) * 3.0f);
        weights += weight;
        places += place * weight;
        squares += place.xzx * place.xzz * weight;
        rises += place.xz * place.y * weight;
    }
    normal = PlaneNormal(weights, places, squares, rises, 0.0f);
    falls /= max(ring, 1e-4f);
}

// How far a point of the world lies below the ground around it, metres, by the cover's heights: less than 0 on a hump.
// `normal` the ground's there, whose lean is no dip.
float DipAt(float3 world, float3 normal)
{
    static const float Reach = 5.0f, Stride = 2.0f; // Metres
    static const uint Across = (uint)(2.0f * Reach / Stride);
    static const int Step = (int)(Stride / RAIN_COVER_METRES);
    const int2 first = (int2)floor(world.xz / Stride + 0.5f) - (int)(Across / 2);
    float weights = 1e-4f, whole = 1e-4f, rise = 0.0f;
    [loop] for (uint i = 0; i < Across * Across; ++i)
    {
        const int2 cell = (first + (int2)uint2(i % Across, i / Across)) * Step + Step / 2;
        const float2 aside = (cell + 0.5f) * RAIN_COVER_METRES - world.xz;
        const float inside = saturate(1.0f - dot(aside, aside) / (Reach * Reach));
        const float up = Cover.Load(int3(cell & (RAIN_COVER_CELLS - 1), 0)).x - world.y;
        // A roof, a crate or a cliff beside it makes no hollow of the ground.
        const float weight = inside * inside * saturate(3.0f - abs(up) * 1.5f);
        weights += weight;
        whole += up < 0.0f ? inside * inside : weight; // What rises beside it leaves it a dip
        rise += (up + dot(normal.xz, aside) / max(normal.y, 0.5f)) * weight;
    }
    // On a roof most of what lies around is far below, and the little left tells of no dip.
    return rise / weights * smoothstep(0.65f, 0.9f, weights / whole);
}

// The ground around a point, as the view shows it. `normal`: of the plane that lies best through a circle of it. The mean of the normals there alone took
// the leaning sides of the texture's stones for the ground's and broke gentle slopes into wet specks; the depth's own slope is one
// value a triangle of the terrain's mesh and cut the pools along its edges. `falls`: the share of the circle where the ground drops away, all
// of it on a crate's top.
void SeenSurroundings(int2 pixel, float3 here, out float3 normal, out float falls)
{
    static const float2 Circle[20] = {float2(0.25f, 0.0f), float2(-0.125f, 0.217f), float2(-0.125f, -0.217f), float2(0.0f, 0.5f),
        float2(-0.433f, -0.25f), float2(0.433f, -0.25f), float2(0.8f, 0.0f), float2(0.4f, 0.693f), float2(-0.4f, 0.693f), float2(-0.8f, 0.0f),
        float2(-0.4f, -0.693f), float2(0.4f, -0.693f), float2(1.2f, 0.5f), float2(0.5f, 1.2f), float2(-0.5f, 1.2f), float2(-1.2f, 0.5f),
        float2(-1.2f, -0.5f), float2(-0.5f, -1.2f), float2(0.5f, -1.2f), float2(1.2f, -0.5f)}; // Metres
    static const int Near = 12; // The first of the outer ring, which looks for drops alone
    float3 sum = GroundNormal(pixel);
    // Weighted sums of the points' places, x and z along the ground and y up, from `here`: for the plane's least squares.
    float weights = 1.0f;
    float3 places = 0.0f, squares = 0.0f; // squares: xx, zz, xz
    float2 rises = 0.0f;                  // xy, zy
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
        const float3 place = aside + ToWorld(off);
        if (i >= Near) falls += depth <= 0.0f ? 1.0f : saturate((-place.y - 0.25f) * 4.0f);
        if (depth <= 0.0f || IsPlant(at) || Moving.Load(int3(at, 0)).x > 0.5f) continue;

        const float weight = saturate(2.0f - abs(place.y) * 3.0f) * saturate(3.0f - length(place.xz));
        weights += weight;
        places += place * weight;
        squares += place.xzx * place.xzz * weight;
        rises += place.xz * place.y * weight;
        if (i >= Near) continue;

        // What stands in front of the ground there, as Snake, is no part of it.
        sum += GroundNormal(at) * saturate(2.0f - length(off) * 4.0f);
    }
    normal = PlaneNormal(weights, places, squares, rises, -sum.xz / max(sum.y, 0.05f));
    falls /= 20 - Near;
}

// The water's slope where raindrops land: in each cell of a grid one drop at a time, whose ring widens, fades and starts over
// elsewhere in the cell. Slower than real ones: the upscaler blends frames, and wiped out rings that widened in under a second.
// A few grids turned and offset against each other hide the cells.
float2 Rings(float2 ground)
{
    static const int Grids = 3;
    static const float2 Turn[Grids] = {float2(1.0f, 0.0f), float2(0.8f, 0.6f), float2(0.28f, 0.96f)}; // Cosine, sine
    static const float Size[Grids] = {0.62f, 0.5f, 0.78f}, Life[Grids] = {1.9f, 1.6f, 2.3f};         // Metres, seconds
    float2 slope = 0.0f;
    [unroll] for (int i = 0; i < Grids; ++i)
    {
        const float2 turned = float2(dot(ground, Turn[i]), dot(ground, float2(-Turn[i].y, Turn[i].x))) / Size[i];
        const int2 cell = (int2)floor(turned) + i * 1709;
        const float time = Water.z / Life[i] + Hash(cell);
        const int2 drop = cell + (int)floor(time) * int2(131, 47);
        const float age = frac(time);
        // A ring stays in its cell: the further off centre it starts, the less it widens.
        const float2 off = (float2(Hash(drop + 11), Hash(drop + 53)) - 0.5f) * 0.5f;
        const float2 aside = (frac(turned) - 0.5f - off) * Size[i];
        const float reach = (0.5f - max(abs(off.x), abs(off.y))) * Size[i] - RingWave;
        const float away = length(aside), behind = (away - age * reach) / RingWave;
        const float ring = sin(behind * 6.2831853f) * saturate(1.0f - abs(behind)) * (1.0f - age * age) * saturate(age * 8.0f);
        slope += float2(aside.x * Turn[i].x - aside.y * Turn[i].y, aside.x * Turn[i].y + aside.y * Turn[i].x) / max(away, 1e-4f) * ring;
    }
    return slope * RingSlope;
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

    const float3 world = ToWorld(here) + Eye.xyz;
    const float covered = Covered(world);
    float3 normal = 0.0f, seen = 0.0f;
    float falls = 0.0f, seenFalls = 0.0f;
    [branch] if (covered > 0.0f) CoverSurroundings(world, normal, falls);
    [branch] if (covered < 1.0f) SeenSurroundings(pixel, here, seen, seenFalls);
    normal = normalize(lerp(seen, normal, covered));
    falls = lerp(seenFalls, falls, covered);
    // Along a ledge under half the circle falls away: it drains a little; a small top stays dry.
    // A boulder's side or a tin sheet's ridge, finer than the ground around tells, sheds its water too.
    const float level = smoothstep(0.93f, 0.985f, normal.y) * (1.0f - smoothstep(0.35f, 0.75f, falls)) * smoothstep(0.65f, 0.88f, WorldNormal(pixel).y);
    if (level <= 0.0f) discard;

    const float open = OpenToRain(world, covered);
    if (open <= 0.0f) discard;

    // Pools a few metres across with ragged edges, gathered in some places and rare in others.
    const float2 ground = world.xz;
    const float hollows = Noise(ground * 0.29f) * 0.55f + Noise(ground * 0.83f + 37.0f) * 0.25f + Noise(ground * 2.9f + 91.0f) * 0.08f
        + Noise(ground * 0.047f + 13.0f) * 0.12f;
    // The ground's own dips gather the water where they are known; the noise is left the rest.
    float gathered = hollows;
    [branch] if (covered > 0.0f)
    {
        // Even ground, and a tin roof, has no dips to go by and keeps the noise whole.
        const float dip = DipAt(world, normal);
        const float share = lerp(1.0f, NoiseShare, saturate(abs(dip) * 10.0f));
        gathered = lerp(hollows, 0.5f + (hollows - 0.5f) * share + clamp(dip * DipGain, -0.4f, 0.4f), covered);
    }
    const float waterline = DryLevel - (DryLevel - FullLevel) * Water.x * Water.y;
    // Less water stands as the ground leans, so a pool ends before a slope does.
    const float held = gathered - (1.0f - level) * 0.25f;
    // The water finds the crevices between the ground's stones first and leaves their tops out.
    const float4 relief = Relief.Load(int3(pixel, 0));
    const float height = IsRelief(relief, depth) ? clamp(ReliefHeight(relief), -0.06f, 0.06f) : 0.0f;
    const float stones = height * (height > 0.0f ? StoneGain : CreviceGain);
    const float soaking = saturate(Water.x * 5.0f) * nearby * open;
    const float pool = smoothstep(waterline, waterline + Shore, held - stones) * soaking;
    const float damp = smoothstep(waterline - DampReach, waterline, held) * soaking * level;
    if (damp <= 0.0f && pool <= 0.0f) discard;

    // The water's normal: up, but for the rings, which end where a pixel along the ground is too long to show one and at the
    // stones that stand out of the water.
    const float footprint = 2.0f * distance * Projection.y / Screen.y / max(-ToWorld(here).y / distance, 0.05f);
    const float shown = Water.w * open * (1.0f - smoothstep(RingWave * 0.5f, RingWave * 1.5f, footprint))
        * smoothstep(0.7f, 0.92f, WorldNormal(pixel).y);
    float2 slope = 0.0f;
    [branch] if (shown > 0.0f && pool > 0.0f) slope = Rings(ground) * shown;
    // In view space, packed as EncodeViewSpaceNormal does.
    const float3 facing = normalize(float3(-slope.x, 1.0f, -slope.y));
    const float3 up = float3(dot(View[0].xyz, facing), dot(View[1].xyz, facing), dot(View[2].xyz, facing));
    const float2 across = up.xy * rsqrt(max(dot(up.xy, up.xy), 1e-8f));

    Output output;
    // A ring's steep side catches a little light of its own: under an even sky its reflection alone hardly shows.
    const float crest = saturate(length(slope) * 2.0f) * pool;
    output.albedo = float4((crest * 0.6f).xxx, max(max(damp * 0.35f, pool * 0.45f), crest * 0.75f));
    output.normal = float4(across * 0.5f + 0.5f, sqrt(saturate(up.z * 0.5f + 0.5f)), pool);
    // Soaked ground is a little smoother; the target blends towards water by how much of it stands here.
    output.material = float4(WaterRoughness, 1.0f, 0.0f, max(damp * 0.2f, pool));
    output.water = float4(pool, 0.0f, 0.0f, 1.0f);
    return output;
}
