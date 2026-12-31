// The clouds' shared density (clouds.hlsl draws them, cloud_shadow.hlsl shadows the ground with them): the game's cloud
// constants, the add-on's 3D noise, and the one function that says how dense the layer is at a point of the world.
cbuffer cPSSystem : register(b0)
{
    float4 m_param, m_renderInfo, m_renderBuffer, m_dominantLightDir;
};

cbuffer cPSScene : register(b2)
{
    float4 m_scene[26]; // [20].xyz the eye, [23].z the exposure, [25].y the fog's normalising factor
};

cbuffer cPSMaterial : register(b4)
{
    // The game's cloud material: [0].xyz towards the sun, [0].w the phase's g; [1].xy the first offset,
    // [1].z the density's scale, [1].w the coverage; [2].xyz the ambient, [2].w the sun's scale;
    // [3].x the density's exponent, [3].y and z the cross sections, [3].w the sampling interval;
    // [5].x the depth, [5].zw the second offset; [6].x the density's base.
    float4 m_materials[8];
};

cbuffer cPSObject : register(b5)
{
    float4 m_object[13]; // [10].xyz the sun's light
};

// The menu's quality and tweakables (clouds.cpp, SettingsSlot). Steps the march's budget; the rest scale the model.
cbuffer cCloudSettings : register(b7)
{
    float g_cloudSteps, g_cloudCoverage, g_cloudSize, g_cloudShadow;
    float g_cloudOffsetX, g_cloudOffsetZ, g_cloudFog; // g_cloudFog: 1 the game's fog over the clouds, 0 none
    float g_cloudFrame; // counts the draws (clouds.cpp): the march's dither turns with it
    float g_cloudWeather; // the weather's cloud cover (clouds.cpp, CoverOf), steady through the night
    float g_cloudScale; // the render's pixels across one of the march's: 2 at half size, 1 at full (clouds.cpp, fullResolution)
    float g_cloudSkyOnly; // 1 when drawn at the dome of a sky with no world under it, the ACC's (clouds.cpp, atDome)
    float g_cloudInterleave; // the march's pixels across one of its own target's: 2 when a frame marches one pixel in four, else 1 (clouds.cpp)
};

// Which pixel of each 2 x 2 an interleaved frame marches: diagonal first, so two frames already cover every row and column.
int2 CloudInterleaveOffset(float frame, float interleave)
{
    static const int2 Turns[4] = {int2(0, 0), int2(1, 1), int2(1, 0), int2(0, 1)};
    return interleave > 1.5 ? Turns[(uint)frame % 4] : int2(0, 0);
}

// Where the ACC sees the clouds from. Its cabin is 1.2 km up with only sky around it: the deck is shifted down and the
// eye put inside it so clouds hang below the horizon and fill the windows instead of ending halfway down them.
static const float SkyOnlyEyeHeight = 2500;
// The ACC's least cover (CloudBaseCover), so a fair day still fills most of its windows.
static const float SkyOnlyCover = 0.70;
float3 CloudEye()
{
    float3 eye = m_scene[20].xyz;
    if (g_cloudSkyOnly > 0.5) eye.y = SkyOnlyEyeHeight;
    return eye;
}

// The add-on's own trilinear, wrapping sampler over every mip (clouds.cpp), bound for the draw.
SamplerState NoiseSampler : register(s12);
// The add-on's 64-cube and its mips (clouds.cpp, cloud_noise.hpp bakeShape), bound over the game's texture at t14 for the draw:
// x the gradient-noise fbm, y the Perlin-Worley, z and w Worley at 8 and 16 cells (1 at a cell's point).
Texture3D<float4> CloudNoise : register(t14);

// lod: log2 of how many of the cube's voxels one sample stands for. A far sample reads the mean of what its pixel and its step
// cover, not one speck of it: with the full-detail cube there, neighbouring pixels caught different specks and the deck grained.
float4 Cube(float3 p, float lod)
{
    return CloudNoise.SampleLevel(NoiseSampler, p, max(lod, 0));
}

float Noise3D(float3 p, float lod)
{
    return Cube(p, lod).x;
}

// The cube, turned about the vertical and scaled. The cube repeats every unit, and seen across a 100 km deck that repeat lines the
// clouds up in rows; two lookups whose lattices are turned and scaled apart never repeat together.
float4 TurnedCube(float3 p, float angle, float scale, float offset, float lod)
{
    float c = cos(angle), s = sin(angle);
    return Cube(float3(c * p.x - s * p.z, p.y, s * p.x + c * p.z) * scale + offset, lod + log2(scale));
}

float Turned(float3 p, float angle, float scale, float offset, float lod)
{
    return TurnedCube(p, angle, scale, offset, lod).x;
}

// The clouds' shape: 0 the gradient fbm's (the field the add-on shipped), 1 skygl's (kotivas/skygl, shaders/clouds_pass.frag: the
// Perlin-Worley, lifted by the Worley fbm, then eroded by Worley). Between them is a blend of both, to judge the two on one frame.
static const float ShapeBlend = 1;
// skygl's base is the Perlin-Worley remapped from [-(1 - low), 1] to [0, 1], which squeezes its spread to about 1 / (2 - low) and
// puts its middle at 0.79 (measured on the baked cube: 10th to 90th 0.62 to 0.88) where the fbm's is 0.5; the thresholds below were
// set for the fbm's, so it is brought back to them.
static const float SkyCentre = 0.79, SkyGain = 1.5;
// The fine erosion's Worley: its middle is 0.47 (measured) and its spread narrower than the fbm's, which the erosion was tuned on.
static const float SkyDetailCentre = 0.47, SkyDetailGain = 1.8;
// skygl's proportions. Its base cube spans 25 km, so a Perlin-Worley cell is about 1.5 km and the Worley fbm's 780 and 390 m; the
// fbm's lookup spans 6.8 km at Size 150%, where the same cells were 850 m and thresholded hard they read as beads. At 0.7 they are
// 1.2 km and 600 m: at 0.5 each 1.7 km cell rounded off into one smooth pillow (Afghanistan, 2026-11-30).
static const float SkyShapeScale = 0.7;
// Its density is a ramp over the whole of the shape above the coverage's mark, times at most 1, at 0.01 per metre: a cloud fades
// over hundreds of metres. Ours reached 1 a hundredth of the shape past the mark and the march takes it four times over, so a
// cloud's edge was a hard shell, about five times as opaque. SkyDensity brings the four times back to about skygl's.
static const float SkyDensity = 0.35;
// Its fine erosion takes at most a tenth off the shape (detailStrength); the fbm's took up to 0.45.
static const float SkyErosion = 0.3;

// How much faster than the true ground speed the clouds travel; 1 is the real wind.
static const float WindSpeed = 1;
// World heights, not the eye's: a mountain or an aircraft can climb into the layer.
static const float LayerBase = 900, LayerTop = 6000;
// The ACC has no ground under it: its layer starts lower, so clouds hang below the eye and fill the windows to their bottom.
static const float SkyOnlyLayerBase = -1500;
float CloudLayerBase() { return g_cloudSkyOnly > 0.5 ? SkyOnlyLayerBase : LayerBase; }
// Extinction per metre at density 1, the same for the view and the sun: one cloud, one opacity.
static const float Extinction = 0.012;

// The ground's cloud shadow (cloud_shadow.hlsl): a square of this many metres around the eye, in texels, indexed by where a
// point's ray to the sun crosses the layer's base.
static const float ShadowExtent = 30000, ShadowSize = 1024;

// The distance the clouds have travelled, in metres (clouds.cpp, cloud-wind): the game's own cloud offset, a change at a time, so
// they move only with game time and its wind, never while the game is paused.
StructuredBuffer<float4> CloudWindState : register(t17);
float2 CloudWindXZ() { return CloudWindState[0].xy * 0.00005; }
float3 CloudWind() { float2 travelled = CloudWindState[0].xy; return float3(travelled.x, 0, travelled.y) * 0.00022; }
// The weather's cover (clouds.cpp, CoverOf) on a fair day, and how far each step above it pulls the sky towards an overcast:
// cloudy (0.85) about two thirds of the way, fog (0.9) three quarters, rain (1) all of it, a sandstorm (0.7) a quarter. Rain
// pulled only two thirds and left the sky overhead mostly clear (measured at Mother Base, 2026-11-29).
static const float FairWeather = 0.6, WeatherPull = 1 / (1 - FairWeather);
// The game's own coverage on a fair day climbs slowly from about 0.18 after loading to a steady 0.83 to 0.89 (Mother Base,
// 2026-11-29: 0.18 to 0.31 in three and a half minutes): from its clearest to its usual, a fair day's cover goes from this few to
// this many times the menu's.
static const float GameCoverClear = 0.15, GameCoverFair = 0.85, FairFewest = 0.45, FairMost = 1.15;
// The menu's coverage sets a fair day's sky, and the weather moves it from there. The weather only scaled the menu's cover, so at
// 40% a cloudy sky moved the mark by a few hundredths and looked exactly like a sunny one.
float CloudBaseCover(float domeAlpha)
{
    // Below 100% the menu thins a fair day's clouds; above, it adds cloud towards an overcast, so a clear day can still have a
    // full sky (a multiplier on a clear day's small coverage could not).
    float fair = pow(FairWeather, 1.5);
    float more = saturate(g_cloudCoverage - 1);
    float chosen = fair * min(g_cloudCoverage, 1) + more * (1 - fair) * 0.6;
    // The game's own coverage (cloud_wind.cs.hlsl) thins a fair day's clouds as the game does: its usual sunny value (about 0.85)
    // keeps them, and it eases in from lower after a change of weather. 1 before the game has given one.
    float4 wind = CloudWindState[0];
    chosen *= wind.w > 0.5 ? lerp(FairFewest, FairMost, saturate((wind.z - GameCoverClear) / (GameCoverFair - GameCoverClear))) : 1;
    // The weather's pull, not the game's coverage alone: that is 1 for both a cloudy and a rainy sky.
    float pull = saturate((g_cloudWeather - FairWeather) * WeatherPull);
    float cover = saturate((chosen + pull * (1 - chosen)) * domeAlpha);
    // The ACC shows only sky: a fair day's few clouds left its windows mostly bare, so there it has at least this much cover.
    if (g_cloudSkyOnly > 0.5) cover = max(cover, SkyOnlyCover);
    return cover;
}

// The density at one point of the world. Everything (the weather's coverage, the column's top, the shape) is looked
// up HERE, at this point, so the outline is a 3D shape and not a picture on the layer's base plane, and the march
// towards the sun sees where a neighbouring cloud begins and ends.
// footprint: how many metres one sample stands for, across its pixel and along its step; 0 reads full detail.
// coarse: the march towards the sun, which sees the cloud's bulk and not its rim; the erosion's two lookups are left at their mean.
// How overcast a cover is, 0 to 1: from a cloudy sky up to rain's full cover the gaps between the groups close and the columns join
// into a deck. Without it a full cover still left half the sky overhead clear (measured at Mother Base in rain, 2026-11-29): the
// groups' clear patches and the thin columns between them held whatever the cover was.
float Overcast(float cover) { return smoothstep(0.55, 1.0, cover); }
// The mark the shape must pass to be cloud: lower with more fill, lifted where the group is thin, less so under an overcast. The
// fill moves it over a narrower range than it did (0.72 to 0.28): a cloud is about as large in any weather, and the cover's share of
// the sky comes from how many of them there are (CloudPresent).
float CloudMark(float fill, float group, float overcast, float sparse)
{
    return lerp(0.62, 0.40 - 0.30 * overcast, fill) + (0.5 - group) * 0.6 * (1 - 0.75 * overcast) + sparse;
}
// Whether a cloud stands here at all, 0 to 1: a cloud-sized pattern of its own, the same up the column, of which the cover lets
// more through. With the cover only moving the mark, a cloudy sky was the fair day's clouds swollen, never more of them.
// With skygl's soft shape the gate's own edge shows: the same at every height and cut over a narrow band, it stood up as a straight
// vertical wall through the cloud. Its edge is widened there and drifts a little with the height, so it leans and frays.
float CloudPresent(float3 p, float cover, float lod, float height)
{
    float presence = Turned(float3(p.x, 0.43 + height * 0.25 * ShapeBlend, p.z), 0.61, 0.6, 0.71, lod);
    float gate = lerp(0.68, 0.25, saturate(cover * 1.25));
    float edge = lerp(0.06, 0.2, ShapeBlend);
    return smoothstep(gate - edge, gate + edge, presence);
}

// Where a cloud group is and how high its column ends: the same at every height, so samples up one column share it.
float CloudGroup(float3 where, float2 windXZ)
{
    float frequency = 1.0 / clamp(g_cloudSize, 0.25, 4.0);
    float3 g = float3(where.x * 0.00005 * frequency + windXZ.x, 0.5, where.z * 0.00005 * frequency + windXZ.y);
    // Two lookups summed have a narrower spread than one: 0.7 (about 1/sqrt 2) gives it back, so the thresholds below still hold.
    return 0.5 + (Noise3D(g, 0) + Turned(float3(g.x, 0.31, g.z), 1.21, 0.73, 0.17, 0) - 1) * 0.7;
}

float CloudDensityIn(float group, float3 where, float3 wind, float baseCover, float footprint, bool coarse = false)
{
    float height = saturate((where.y - CloudLayerBase()) / (LayerTop - CloudLayerBase()));
    // Larger clouds from the same volume: a smaller frequency, so a cell spans more of the sky. Anchored on the world, so a cloud
    // stays where it is as the camera moves.
    float frequency = 1.0 / clamp(g_cloudSize, 0.25, 4.0);
    // The region lifts the cloud or sinks it, never empties it: the coverage itself is the share of the sky that has cloud.
    float cover = baseCover;
    if (cover <= 0) return 0;

    // Larger cells than before: one cloud is kilometres across, as a cumulus is.
    float3 p = where * (0.00022 * frequency) + wind;
    p.y *= 1.6;
    // The mip the footprint covers at the cube's own scale; each finer lookup adds its scale's log2 (Turned).
    float lod = log2(max(footprint * 64 * 0.00022 * frequency, 1e-6));
    float broad = 0.5;
    if (ShapeBlend < 1) broad = 0.5 + (Noise3D(p, lod) + Turned(p, 0.83, 0.87, 0.29, lod) - 1) * 0.7;
    // skygl's base: the Perlin-Worley (two lookups, as the fbm's, so the deck's rows do not line up) remapped from [-(1 - low), 1]
    // to [0, 1], low being the Worley fbm that hollows it between the cells. At skygl's scale, not the fbm's.
    float3 shapeAt = p * SkyShapeScale;
    float shapeLod = lod + log2(SkyShapeScale);
    float4 cubeA = Cube(shapeAt, shapeLod), cubeB = TurnedCube(shapeAt, 0.83, 0.87, 0.29, shapeLod);
    float perlinWorley = 0.5 + (cubeA.y + cubeB.y - 1) * 0.7;
    float low = dot((cubeA.zw + cubeB.zw) * 0.5, float2(0.625, 0.25) / 0.875);
    float skyBase = 0.5 + ((perlinWorley + 1 - low) / (2 - low) - SkyCentre) * SkyGain;
    // Clear air, known before the finer lookup: the shape is at most broad * 0.65 + 0.35 (or skyBase), and the mark it must pass is
    // never below the one at full cover. Most samples of a fair sky stop here.
    float overcast = Overcast(cover);
    // Only at the slider's very low end: how few clouds a low cover has comes from CloudPresent, and a mark lifted below a quarter
    // emptied the clearest fair days.
    float sparse = (1 - saturate(cover * 10)) * 0.3;
    float lowestMark = CloudMark(cover, group, overcast, sparse);
    if (lerp(broad * 0.65 + 0.35, skyBase, ShapeBlend) <= lowestMark) return 0;
    float base = skyBase;
    if (ShapeBlend < 1) base = lerp(broad * 0.65 + Turned(p, 2.07, 2.3, 0.37, lod) * 0.35, skyBase, ShapeBlend);
    // One base for the whole layer reads as a shelf across the sky and one top as a lid: both take their height from the column's own
    // shape and its group, over a third of the layer or more, so a far deck ends at many heights instead of two planes.
    float baseShift = saturate(0.02 + 0.35 * (1 - group) + 0.45 * (base - 0.5));
    // Short of the layer's ceiling: a top that clamps to it puts every high cloud on one plane, which is exactly the flat lid this
    // is here to break.
    float columnTop = max(saturate(0.22 + 0.5 * base + 0.15 * (group - 0.5)), baseShift + 0.15);
    // A cloud is tallest at its core and low at its rim, like a cauliflower. A flat slab seen from below squashes into rows parallel to
    // the horizon; towers with depth break them up.
    // The group's clumps lift the mark by up to 0.18 on their own; at the slider's very low end the mark rises out of reach instead.
    float core = saturate((base - lowestMark) / 0.3);
    // Under an overcast even a weak column is a slab of deck, not a thin wisp of one.
    float lowTop = baseShift + lerp(0.15, 0.35, overcast);
    columnTop = lerp(lowTop, max(columnTop, lowTop), sqrt(core)) * lerp(1.0, 1.35, core);
    columnTop = min(columnTop, 1);
    float profile = smoothstep(baseShift, baseShift + 0.1, height) * (1 - smoothstep(columnTop * 0.7, columnTop, height));
    if (profile <= 0) return 0;
    // The coverage is the share of the sky that has cloud: the shape's own 10th and 90th are the ends the fill walks between, so
    // 100% is not a case apart from the rest, and the group lifts or sinks the mark. A cumulus narrows as it rises, so the fill
    // tightens with height and the top is a dome over a broad base.
    float fill = cover * lerp(1.0, 0.55, saturate(height / max(columnTop, 0.05)));
    // An absent cloud's shape is lifted out of reach; under an overcast every cell has its cloud.
    float threshold = CloudMark(fill, group, overcast, sparse) + (1 - CloudPresent(p, cover, lod, height)) * 0.35 * (1 - overcast);
    // A rain deck has no cumulus outline: its edges spread over a wider band of the shape and fade instead of cutting off.
    // skygl's ramp runs from the mark to the top of the shape (remap(base, 1 - coverage, 1, 0, 1)), not a fixed band past it.
    float width = lerp(lerp(0.12, 0.35, overcast), max(1 - threshold, 0.35), ShapeBlend);
    float mass = saturate((base - threshold) / width) * profile;
    if (mass <= 0) return 0;
    float erosion = lerp(lerp(0.45, 0.2, overcast), SkyErosion, ShapeBlend);
    float density = lerp(1, SkyDensity, ShapeBlend);
    // Erosion only at the rim: ragged wisps low down, rounded billows higher up. Two octaves, the second three times finer, so a
    // near cloud's edge has small curls on its billows and not one smooth brush-stroke outline.
    if (coarse) return saturate((mass - 0.5 * erosion) / (1 - 0.5 * erosion)) * density;
    float3 churn = p + wind * 0.33;
    float detail = 0;
    if (ShapeBlend < 1) detail = Turned(churn, 1.39, 6.0, 0.11, lod) * 0.65 + Turned(churn, 2.71, 17.0, 0.53, lod) * 0.35;
    if (ShapeBlend > 0)
    {
        // skygl's detail is Worley at three rising frequencies (summed 0.625, 0.25, 0.125); two here, the cube's 8 and 16 cells
        // scaled up as the fbm's lookups are.
        float skyDetail = TurnedCube(churn, 1.39, 6.0, 0.11, lod).z * 0.65 + TurnedCube(churn, 2.71, 17.0, 0.53, lod).w * 0.35;
        detail = lerp(detail, saturate(0.5 + (skyDetail - SkyDetailCentre) * SkyDetailGain), ShapeBlend);
    }
    float erode = lerp(detail, 1 - detail, saturate(height * 3));
    return saturate((mass - erode * erosion) / (1 - erode * erosion)) * density;
}

float CloudDensity(float3 where, float2 windXZ, float3 wind, float baseCover, float footprint, bool coarse = false)
{
    return CloudDensityIn(CloudGroup(where, windXZ), where, wind, baseCover, footprint, coarse);
}

// The shadow map's centre: the eye, snapped to a texel so the map does not shimmer as the camera moves.
float2 CloudShadowCentre(float3 eye)
{
    float texel = ShadowExtent / ShadowSize;
    return floor(eye.xz / texel) * texel;
}

// Where in the map a world point's cloud shadow is: along its ray to the sun up to the layer's base.
float2 CloudShadowUV(float3 world, float3 towardsSun, float2 centre)
{
    float3 entry = world + towardsSun * ((CloudLayerBase() - world.y) / max(towardsSun.y, 0.05));
    return (entry.xz - centre) / ShadowExtent + 0.5;
}
