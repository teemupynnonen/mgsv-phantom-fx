// What keeps the rain off the ground around the camera (rain_cover.hpp): how high the first thing a drop meets lies, a cell of the
// world's floor a texel. A cell keeps its texel as the camera moves, so a quarter of them a frame is enough.
#include "gi_common.hlsli"
#include "rain_cover.hlsli"

// World height in x, metres, then the world cell it was traced at in y and z.
RWTexture2D<float4> g_RainCover : register(u39);

static const float Above = 60.0f, Below = 100.0f; // Metres from the eye the rays start and end at
static const float Open = -1e6f;

struct Fall
{
    float height;  // Where a drop lands, Open for nowhere
    uint instance; // On what
    bool isPosed;  // Which is one of the game's skinned models: a character, or a tent's cloth
};

Fall FallAt(float2 place, bool meetsPosed = true)
{
    RayDesc ray;
    ray.Origin = float3(place.x, g_Frame.eye.y + Above, place.y);
    ray.Direction = float3(0.0f, -1.0f, 0.0f);
    ray.TMin = 0.0f;
    ray.TMax = Above + Below;

    // Every triangle asked, as a micromap would take a leaf's solid part as opaque. Leaves drip, and a swaying tree's would blink;
    // a tin roof is a cut-out too, so the still ones shelter where their texture is solid.
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_Scene, GI_RAY_FLAGS, GI_MASK_SCENE, ray);
    while (query.Proceed())
    {
        const uint row = query.CandidateInstanceContributionToHitGroupIndex() + query.CandidateGeometryIndex();
        const uint flags = g_Geometries[row].flags;
        const bool isCutOut = (flags & GI_GEOMETRY_CUT_OUT) != 0, isPosed = (query.CandidateInstanceID() & GI_INSTANCE_CHARACTER) != 0;
        const bool isPassed = (flags & (GI_GEOMETRY_LEAF | GI_GEOMETRY_SHADOW_ONLY)) != 0
            || (isPosed && (!meetsPosed || isCutOut))
            || (isCutOut && !CutOutBlocks(row, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(), true, RAIN_COVER_METRES * 0.1f));
        if (!isPassed) query.CommitNonOpaqueTriangleHit();
    }

    Fall fall;
    const bool isMet = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    fall.height = isMet ? ray.Origin.y - query.CommittedRayT() : Open;
    fall.instance = isMet ? query.CommittedInstanceIndex() : ~0u;
    fall.isPosed = isMet && (query.CommittedInstanceID() & GI_INSTANCE_CHARACTER) != 0;
    return fall;
}

// A tent reaches two neighbouring corners around a place under it; a person or a horse, which the water stays under, does not.
bool IsWide(float2 place, uint instance)
{
    static const float Reach = 0.75f; // Metres
    const bool a = FallAt(place + float2(-Reach, -Reach)).instance == instance, b = FallAt(place + float2(Reach, -Reach)).instance == instance,
        c = FallAt(place + float2(Reach, Reach)).instance == instance, d = FallAt(place + float2(-Reach, Reach)).instance == instance;
    return (a && b) || (b && c) || (c && d) || (d && a);
}

[numthreads(8, 8, 1)]
void TraceRainCover(uint2 did : SV_DispatchThreadID)
{
    const int2 first = (int2)floor(g_Frame.eye.xz / RAIN_COVER_METRES) - RAIN_COVER_CELLS / 2;
    // The first frame traces every cell; then a quarter of the world's rows a frame, picked by the frame's phase alone: the
    // camera moving half a metre a frame would otherwise keep refreshing the same rows.
    const bool whole = g_Dispatch.x != 0u;
    const int row = whole ? int(did.y) : int(did.y) * 4 + int((g_Frame.dimensions.z - uint(first.y)) & 3u);
    const int2 cell = first + int2(did.x, row);
    const float2 place = (cell + 0.5f) * RAIN_COVER_METRES;
    Fall fall = FallAt(place);
    if (fall.isPosed && !IsWide(place, fall.instance)) fall = FallAt(place, false);

    // Cloth sways, and a place at its edge would flicker wet and dry: a roof's height sinks slowly to the ground's. A greater
    // drop is another place, whose texel this was; so is another world cell across the wrap.
    static const float Sinking = 0.05f, MostSunk = 5.0f; // Metres
    const int2 texel = cell & (RAIN_COVER_CELLS - 1);
    const float4 before = g_RainCover[texel];
    const bool same = !whole && before.y == float(cell.x) && before.z == float(cell.y);
    g_RainCover[texel] = float4(same && before.x - fall.height < MostSunk ? max(fall.height, before.x - Sinking) : fall.height,
        float(cell.x), float(cell.y), 0.0f);
}
