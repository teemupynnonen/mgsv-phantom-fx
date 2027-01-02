// The game's terrain G-buffer shader (NewTerrain_PackedMaterial_ps, and _Near_ps without WORLD_TEXTURE) as its
// disassembly reads, with parallax occlusion mapping added: before the two materials are fetched, the eye's ray is
// marched through their heights, and every fetch reads where it meets them. Everything else is the game's, step for
// step, so with the parallax faded out the G-buffer is the game's own.
//
// The game's atlas holds 16 tiles of 1024 texels, each a 960-texel repeat inside a 32-texel wrapped gutter; past
// material LOD 5 it reads a mini-atlas in tile 15. The height atlas (terrain_parallax.hpp) has the same layout.
#include "sand_fade.hlsli"
#include "sand_mask.hlsli"

cbuffer cPSScene : register(b2)
{
    float4 m_sceneRows[21]; // c8-c10: world to view, c20: the eye (game_constants.hpp SceneConstants)
    float4 m_projectionParam; // 1 / P00, 1 / P11, B, A
    float4 m_viewportSize;
};

cbuffer cPSMaterial : register(b4)
{
    float4 m_materials[8]; // c0: the page table's converter, c1.xy its texel correction, c2.xy the materials' repeat, c3.xy the tile map's size
};

#if WORLD_TEXTURE
cbuffer cPSObject : register(b5)
{
    float4 m_objectRows[10];
    float4 m_worldScale;  // c10: w the world texture's repeat
    float4 m_worldOffset; // c11: w its scale
};
#endif

cbuffer Parallax : register(b8)
{
    float4 Depth[4]; // Each material's relief, top to bottom, in metres; already times the menu's depth
    float Steps;     // The most steps the march takes, looking straight down a third of them
    float View;      // TerrainView: 0 the ground, 1 its heights, 2 the texture's offset, 3 a repeat's size
    float WorldMetres; // The terrain's size, which its coordinates span from 0 to 1 (cPSObject c10.x)
    // A float3 may not straddle a 16-byte register, so this fills c4 first and the sun starts at c5.
    float WritesDepth; // 1 in the main view's G-buffer: the depth where the eye meets the relief; elsewhere, as a shadow cascade
                       // with its own projection, the mesh's
    float3 SunWorld;   // Towards the sun, in the world, from the game's sun pass; zero before one has run
    float LodBias;     // Added to the material LOD the relief's fades go by: -log2 of the menu's distance
    float4 WorldXz;    // c6: xy the terrain's world scale (x, z), zw its world offset (x, z)
    float4 Trail;      // c7: xy the trail buffer's centre in the world (x, z), z its side in metres, w 1 / side
    float IsTessellated; // c8: 1 where SandDepth holds the trail's shape, so the march leaves it out
};

Texture2D<float4> inAlbedoTexture : register(t0);
Texture2D<float4> inNormalTexture : register(t1);
Texture2D<float4> inSrmTexture : register(t2);
Texture2D<float4> inTileMapTexture : register(t4);
Texture2D<float4> inMaterialWeightMapTexture : register(t6);
Texture2D<float4> inMaterialSelectMapTexture : register(t7);
Texture2D<float4> inMaterialIndicesTexture : register(t8);
#if WORLD_TEXTURE
Texture2D<float4> inWorldTexture : register(t9);
#endif
Texture2D<float> HeightAtlas : register(t3); // 1 the top of a material's relief, 0 its bottom
Texture2D<float> TrailTexture : register(t5); // Deformed sand, in metres below the ground's top: positive down, negative a rim
Texture2D<float> SandDepth : register(t13); // The tessellated sand's depth (sand.ds.hlsl), 0 where none was drawn
Texture2D<float> SandMask : register(t14); // Where the ground is the sand that deforms (sand_mask.cs.hlsl)

SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerLinear_Wrap : register(s10);
SamplerState g_samplerLinear_Clamp : register(s11);
SamplerState g_samplerAnisotropic_Clamp : register(s13);

// Where in the atlas a material's tiles are, at a material LOD (fetchMaterialOnce).
struct Atlas
{
    float offset, size, scale, lod;
};

Atlas AtlasAt(float lod)
{
    Atlas near = {0.0078125f, 0.25f, 0.234375f, lod};
    Atlas packed = {0.773926f, 0.0625f, 0.0146484f, max(lod - 5.0f, 0.0f)};
    if (lod >= 5.0f) return packed;
    return near;
}

// A material index's tile corner: x its column, y its row.
float2 TileOf(float index, Atlas atlas)
{
    const float row = floor(index / 4.0f);
    return atlas.offset + atlas.size * float2(index - 4.0f * row, row);
}

float3 DecodeNormalTexture(float2 color)
{
    const float2 xy = color * 2.0f - 1.0f;
    const float tmp = saturate(1.0f - xy.x * xy.x - xy.y * xy.y) + 0.0001f;
    return float3(xy, tmp * rsqrt(tmp));
}

static const float HeightBlur = 1.5f;
// How much of the relief stands out of the mesh, the rest sunk into it: what walks on the ground rests near the stones' tops, and
// only their tallest hide a little of a foot. 1 would stand them all out, burying a foot among them.
static const float Proud = 0.5f;
// The most steps the sun's shadow is marched in, and the relief's depth as it sees it: 12 cm of gravel casts shadows only a few
// centimetres long, which read as a faint smudge, so they are cast as if the stones stood half again as proud.
static const int ShadowSteps = 10;
static const float ShadowGain = 1.6f;

float MaterialDepth(float index)
{
    return Depth[(uint)index >> 2][(uint)index & 3];
}

float SmoothSandAt(float2 world)
{
    return SandMask.SampleLevel(g_samplerLinear_Wrap, world / SandMaskMetres, 0);
}

// The trail buffer at a world position: metres below the ground's top, positive down into the sand.
float TrailAt(float2 world, float4 trail)
{
    return TrailTexture.SampleLevel(g_samplerLinear_Wrap, (world - trail.xy) * trail.w + 0.5f, 0);
}

// How far below the top of the two materials' relief the ground lies at `repeat`, in metres: `relief` is each one's
// depth times its weight. `toWorld` turns a material repeat into world xz (xy scale, zw offset); the trail adds the
// deformed sand on top.
float GroundDepth(float2 repeat, float2 tile0, float2 tile1, float2 relief, float2 dx, float2 dy, float scale,
    float4 toWorld, float4 trail, float trailFade)
{
    // Read HeightBlur mips coarser than the colour: a hit that jumps between neighbouring texels flickers with the upscaler's
    // jitter, and DLSS or FSR average that flicker into a blur. Smooth heights hit the same point every frame.
    const float2 within = frac(repeat) * scale;
    const float blur = exp2(HeightBlur);
    const float height0 = HeightAtlas.SampleGrad(g_samplerLinear_Clamp, tile0 + within, dx * blur, dy * blur);
    const float height1 = HeightAtlas.SampleGrad(g_samplerLinear_Clamp, tile1 + within, dx * blur, dy * blur);
    const float reliefDepth = relief.x * (1.0f - height0) + relief.y * (1.0f - height1);
    return reliefDepth + TrailAt(repeat * toWorld.xy + toWorld.zw, trail) * trailFade;
}

// How much of the sun the relief leaves at `hit`, where the eye met it. The heights are depths below their top, so the sun's ray
// leaves the point `own` deep and rises `sunAbove` metres a metre; the ray is blocked where the ground ahead is less deep than it
// has risen. `deepest` is the relief's own depth, in metres.
float ReliefShadow(float2 hit, float2 tile0, float2 tile1, float2 relief, float2 dx, float2 dy, float scale, float2 sunPerRepeat,
    float own, float sunAbove, float deepest, float4 toWorld, float4 trail, float trailFade)
{
    // Past `own / sunAbove` along, the ray is over the deepest the relief goes, so nothing ahead can block it.
    const float reach = own / max(sunAbove, 0.05f);
    if (reach <= 1e-5f) return 1.0f;

    float blocked = 0.0f;
    [loop] for (int i = 1; i <= ShadowSteps; ++i)
    {
        const float along = reach * i / ShadowSteps;
        const float ground = GroundDepth(hit + sunPerRepeat * along, tile0, tile1, relief, dx, dy, scale, toWorld, trail, trailFade);
        blocked = max(blocked, own - along * sunAbove - ground);
    }

    // A soft edge a tenth of the relief wide, so a stone's shadow is a penumbra rather than a cut out shape.
    return saturate(1.0f - blocked / max(deepest * 0.1f, 0.004f));
}

// How much of the sky the relief around `at` leaves open, 1 all: the stones' horizon in four directions at two distances, each as
// the sine of its rise, so a crevice between stones darkens where the traced light, blind to the relief, would light it whole.
// `own` is the point's depth below the tops and `deepest` the relief's, in metres; `repeatsPerMetre` turns metres into repeats.
float ReliefOcclusion(float2 at, float2 tile0, float2 tile1, float2 relief, float2 dx, float2 dy, float scale, float own, float deepest,
    float2 repeatsPerMetre, float4 toWorld, float4 trail, float trailFade)
{
    if (deepest <= 1e-5f) return 1.0f;

    static const float2 Directions[4] = {float2(1, 0), float2(0, 1), float2(-1, 0), float2(0, -1)};
    float hidden = 0.0f;
    [unroll] for (int i = 0; i < 4; ++i)
    {
        float rise = 0.0f;
        [unroll] for (int j = 1; j <= 2; ++j)
        {
            // Out to twice the relief's depth: the stones that shade a crevice stand about as far off as they are tall.
            const float metres = deepest * j;
            const float above = own - GroundDepth(at + Directions[i] * metres * repeatsPerMetre, tile0, tile1, relief, dx, dy, scale,
                toWorld, trail, trailFade);
            rise = max(rise, above * rsqrt(above * above + metres * metres));
        }
        hidden += rise;
    }

    return 1.0f - hidden / 4.0f;
}

struct Output
{
    float4 color0 : SV_Target0;
    float4 color1 : SV_Target1;
    float4 color2 : SV_Target2;
    // passes/relief_target.hpp: x how much of the sun the stones take, y this depth, z the sky they leave, w the mesh's own depth.
    // Only the main view binds it; elsewhere it goes nowhere.
    float4 sunShadow : SV_Target3;
    // Where the eye meets the relief, so a foot among the stones is hidden by the ones in front of it. The depth buffer is
    // reversed, nearer is greater, and never less than the mesh's, so the depth test still runs before the shader.
    float depth : SV_DepthGreaterEqual;
};

// Every input in the game's vertex shader's order, so each lands in its register. The position centroid, as a depth written
// nearer-or-equal needs; without multisampling, the pixel's centre as before.
Output main(float4 virtualUv : TEXCOORD0, float lodParam : TEXCOORD1, float3 physicalUv : TEXCOORD2, float3 tangentToView0 : TEXCOORD5,
    float3 tangentToView1 : TEXCOORD6, float3 tangentToView2 : TEXCOORD7, centroid float4 position : SV_Position)
{
    // ---- selectMaterials: the two heaviest of the four materials listed here ----
    const float2 tileMapUv = floor(virtualUv.zw * m_materials[3].xy) / m_materials[3].xy;
    const float3 tile = floor(inTileMapTexture.Sample(g_samplerPoint_Wrap, tileMapUv).xyz * 255.4f);
    const float2 tileUv = virtualUv.xy * m_materials[0].xy * exp2(-tile.z);
    const float2 pageUv = (frac(tileUv) + tile.xy) * m_materials[0].zw + m_materials[1].xy;

    const float4 lists = floor(inMaterialSelectMapTexture.Sample(g_samplerPoint_Wrap, virtualUv.xy) * 255.4f);
    const float4 weights = inMaterialWeightMapTexture.Sample(g_samplerLinear_Wrap, pageUv);
    const float4 materialAndWeight = floor(weights * 256.0f) + lists / 256.0f;

    const float2 first = materialAndWeight.y < materialAndWeight.x ? materialAndWeight.xy : materialAndWeight.yx;
    const float2 second = materialAndWeight.w < materialAndWeight.z ? materialAndWeight.zw : materialAndWeight.wz;
    const float2 top = second.x < first.x ? float2(first.x, second.x) : float2(second.x, first.x);
    const float runnerUp = max(top.y, second.y < first.y ? first.y : second.y);
    const float2 chosen = float2(top.x, runnerUp);

    const float2 materialIndex = frac(chosen) * 256.0f;
    float2 materialWeight = floor(chosen) / 256.0f;
    const float topMaterialIndex = inMaterialIndicesTexture.Sample(g_samplerPoint_Wrap, float2(materialIndex.x * 0.0625f + 0.03125f, 0.0f)).x;
    materialWeight.x += 0.001f;
    materialWeight /= materialWeight.x + materialWeight.y;

    // ---- fetchMaterialOnce's coordinates ----
    const float2 repeat = virtualUv.xy * m_materials[2].xy;
    const float2 repeatDx = ddx_coarse(repeat), repeatDy = ddy_coarse(repeat);
    const float maxDifferential = max(dot(repeatDx, repeatDx), dot(repeatDy, repeatDy));
    // The material LOD: the fades go by it, not by atlas.lod, which past LOD 5 restarts from 0 in the packed mini-atlas.
    const float materialLod = max(0.5f * log2(maxDifferential * 960.0f * 960.0f), 0.0f);
    const Atlas atlas = AtlasAt(materialLod);
    const float2 tile0 = TileOf(materialIndex.x, atlas), tile1 = TileOf(materialIndex.y, atlas);
    const float2 dx = repeatDx * atlas.scale, dy = repeatDy * atlas.scale;
    // A material repeat to world xz (world scale over the materials' repeat, then the world offset).
    const float4 toWorld = float4(WorldXz.xy / max(m_materials[2].xy, 1e-6f), WorldXz.zw);

    // ---- The parallax: where the eye's ray meets the materials' relief ----
    float2 marched = repeat;
    float2 trailSlope = float2(0.0f, 0.0f); // The sand's slope at the hit, world x and z, for the normal
    float repeatMetres = 0.0f, reliefDepth = 0.0f; // For the views
    float shadow = 1.0f; // What the sun's light reaches of the relief here
    float hitDepth = position.z;
    float occlusion = 1.0f; // The sky the relief leaves the point (ReliefOcclusion)
    {
        // The surface in view space (metres), from this pixel, and the repeat's gradients along it, in repeats a metre. The
        // gradients come from the game's tangent frame (its tangent along +u, its bitangent along -v, measured in free roam)
        // and the materials' repeat over the terrain's size, never from ddx and ddy of the repeat: the terrain's coordinates
        // span the whole map, so up close at 4K a pixel moves them by a float's last bit or two, and gradients made from that
        // are noise that scatters every pixel's march, which the upscaler then averages into a blur.
        const float2 ndc = (position.xy - 0.5f) / m_viewportSize.xy * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
        const float viewZ = m_projectionParam.z / (position.z - m_projectionParam.w);
        const float3 surface = float3(ndc * m_projectionParam.xy * viewZ, viewZ);
        float3 normal = normalize(tangentToView2);
        const float3 toEye = normalize(-surface);
        // The ground's side is the up one. Flipped to face the eye instead, the normal turns from pixel to pixel where the ground is
        // seen edge on, and the sun's shadow turns with it.
        const float3 upView = float3(m_sceneRows[8].y, m_sceneRows[9].y, m_sceneRows[10].y); // The world's up, in this view
        if (dot(normal, upView) < 0.0f) normal = -normal;

        const float3 alongU = normalize(tangentToView0 - normal * dot(tangentToView0, normal));
        const float3 alongV = -normalize(tangentToView1 - normal * dot(tangentToView1, normal));
        const float2 repeatsPerMetre = m_materials[2].xy / WorldMetres;
        const float3 gradientU = alongU * repeatsPerMetre.x, gradientV = alongV * repeatsPerMetre.y;
        const float facing = dot(normal, toEye);
        repeatMetres = 1.0f / max(repeatsPerMetre.x, 1e-6f);
        // Full to material LOD 2.5 (about 6 texels a pixel), gone by LOD 4 (16), under the game's own fade to the world
        // texture, and on ground seen edge on.
        const float fade = saturate((4.0f - (materialLod + LodBias)) / 1.5f) * (1.0f - saturate(lodParam))
            * (facing > 0.02f ? 1.0f : 0.0f);
        const float depth0 = MaterialDepth(materialIndex.x), depth1 = MaterialDepth(materialIndex.y);
        const float baseDeepest = (materialWeight.x * depth0 + materialWeight.y * depth1) * fade;
        // Where the eye meets the tessellated sand, seen through the flat mesh, as the distance from there and in repeats.
        const bool isTessellated = IsTessellated > 0.5f;
        float3 sunk = float3(0.0f, 0.0f, 0.0f);
        const float sandDepth = isTessellated ? SandDepth.Load(int3(position.xy, 0)) : 0.0f;
        if (sandDepth > 0.0f) sunk = surface * (m_projectionParam.z / (sandDepth - m_projectionParam.w) / viewZ - 1.0f);
        if (dot(sunk, sunk) > 4.0f) sunk = 0.0f; // A rim before far ground: another place altogether
        const float2 seen = repeat + float2(dot(gradientU, sunk), dot(gradientV, sunk));
        marched = seen;

        // The sand the trail pushes down near this pixel, so the ray reaches its bottom; zero on untouched ground.
        const float2 repeatWorld = seen * toWorld.xy + toWorld.zw;
        float trailNear = TrailAt(repeatWorld, Trail);
        trailNear = max(trailNear, TrailAt(repeatWorld + float2(0.3f, 0.0f), Trail));
        trailNear = max(trailNear, TrailAt(repeatWorld - float2(0.3f, 0.0f), Trail));
        trailNear = max(trailNear, TrailAt(repeatWorld + float2(0.0f, 0.3f), Trail));
        trailNear = max(trailNear, TrailAt(repeatWorld - float2(0.0f, 0.3f), Trail));
        const float sand = SmoothSandAt(repeatWorld);
        const float trailFade = isTessellated ? SandFade(repeatWorld, m_sceneRows[20].xz) * sand : fade * sand;
        const float marchFade = isTessellated ? 0.0f : fade * sand;
        const float deepest = baseDeepest + max(trailNear, 0.0f) * trailFade;
        const float marchDeepest = baseDeepest + max(trailNear, 0.0f) * marchFade;
        if (deepest > 1e-5f)
        {
            // Along the surface per metre of depth, in repeats: the ray's slope, steep where it grazes. Held to about 2.7
            // times the depth (70 degrees from straight down): further, the texture smears across the ground.
            const float2 slope = -float2(dot(gradientU, toEye), dot(gradientV, toEye)) / max(facing, 0.35f);
            const int steps = (int)lerp(Steps, Steps / 3.0f, facing);
            // Where the ray enters the relief: `Proud` of its depth back towards the eye, so that much stands out of the mesh and
            // the rest is sunk into it.
            const float2 start = seen - slope * (marchDeepest * Proud);

            // How far below the top of the two materials' relief the ground lies at a point, in metres.
            const float2 relief = materialWeight * float2(depth0, depth1) * fade;
            float2 previous = start;
            float previousRay = 0.0f;
            float previousGround = GroundDepth(start, tile0, tile1, relief, dx, dy, atlas.scale, toWorld, Trail, marchFade);
            [loop] for (int i = 1; i <= steps; ++i)
            {
                const float ray = marchDeepest * i / steps;
                const float2 at = start + slope * ray;
                const float ground = GroundDepth(at, tile0, tile1, relief, dx, dy, atlas.scale, toWorld, Trail, marchFade);
                if (ground <= ray)
                {
                    // The crossing lies between this step and the last: halved a few times, then the straight line
                    // between the two ends, so a stone's edge is sharp rather than stepped.
                    float lowRay = previousRay, highRay = ray, lowGround = previousGround, highGround = ground;
                    [unroll] for (int j = 0; j < 5; ++j)
                    {
                        const float middleRay = 0.5f * (lowRay + highRay);
                        const float middleGround = GroundDepth(start + slope * middleRay, tile0, tile1, relief, dx, dy, atlas.scale,
                            toWorld, Trail, marchFade);
                        if (middleGround <= middleRay)
                        {
                            highRay = middleRay;
                            highGround = middleGround;
                        }
                        else
                        {
                            lowRay = middleRay;
                            lowGround = middleGround;
                        }
                    }
                    const float before = lowGround - lowRay, after = highGround - highRay;
                    reliefDepth = lerp(lowRay, highRay, before / max(before - after, 1e-6f));
                    marched = start + slope * reliefDepth;
                    break;
                }
                previous = at;
                previousRay = ray;
                previousGround = ground;
                marched = at;
                reliefDepth = ray;
            }
            // The hit stands `marchDeepest * Proud - reliefDepth` above the mesh, back along the eye's ray, which rises `facing` a metre:
            // held as the slope is, so the depth matches the ground drawn. Below the mesh, its own depth stands in.
            const float3 hit = surface + sunk + toEye * ((marchDeepest * Proud - reliefDepth) / max(facing, 0.35f));
            if (WritesDepth > 0.5f) hitDepth = max(position.z, m_projectionParam.z / hit.z + m_projectionParam.w);
            const float own = isTessellated ? reliefDepth + TrailAt(marched * toWorld.xy + toWorld.zw, Trail) * trailFade : reliefDepth;
            occlusion = ReliefOcclusion(marched, tile0, tile1, relief, dx, dy, atlas.scale, own, deepest, repeatsPerMetre,
                toWorld, Trail, trailFade);
            reliefDepth /= max(marchDeepest, 1e-5f);

            // The sand's slope at the hit, for the normal: the trail is a heightfield, so its gradient tilts the surface.
            const float2 worldHit = marched * toWorld.xy + toWorld.zw;
            const float trailEps = 0.04f;
            trailSlope = float2(TrailAt(worldHit + float2(trailEps, 0.0f), Trail) - TrailAt(worldHit - float2(trailEps, 0.0f), Trail),
                TrailAt(worldHit + float2(0.0f, trailEps), Trail) - TrailAt(worldHit - float2(0.0f, trailEps), Trail))
                / (2.0f * trailEps) * trailFade;
        }

        // ---- The sun: how far ahead of the point the relief rises into its way ----
        // Further than the relief itself: past a few metres the eye no longer sees the texture move, but a dune's ripples still
        // cast shadows the length of a ripple. Gone by material LOD 4.5, about 22 texels a pixel.
        const float shadowFade = saturate((4.5f - (materialLod + LodBias)) / 1.5f) * (1.0f - saturate(lodParam))
            * (facing > 0.02f ? 1.0f : 0.0f);
        const float shadowScale = shadowFade * ShadowGain;
        const float shadowDeepest = (materialWeight.x * depth0 + materialWeight.y * depth1) * shadowScale + max(trailNear, 0.0f) * shadowScale * sand;
        // Turned into this view by its own matrix: the shadow cascades and the main camera each draw the terrain.
        const float3 sunView = float3(dot(m_sceneRows[8].xyz, SunWorld), dot(m_sceneRows[9].xyz, SunWorld), dot(m_sceneRows[10].xyz, SunWorld));
        const float3 toSun = sunView * rsqrt(max(dot(sunView, sunView), 1e-8f));
        const float sunAbove = dot(toSun, normal);
        if (shadowDeepest > 1e-5f && dot(SunWorld, SunWorld) > 0.25f && sunAbove > 0.0f)
        {
            const float2 shadowRelief = materialWeight * float2(depth0, depth1) * shadowScale;
            const float2 sunPerRepeat = float2(dot(gradientU, toSun), dot(gradientV, toSun));
            const float own = GroundDepth(marched, tile0, tile1, shadowRelief, dx, dy, atlas.scale, toWorld, Trail, shadowScale * sand);
            shadow = ReliefShadow(marched, tile0, tile1, shadowRelief, dx, dy, atlas.scale, sunPerRepeat, own, sunAbove, shadowDeepest,
                toWorld, Trail, shadowScale * sand);
        }
    }

    // ---- fetchMaterialOnce, at the marched point ----
    const float2 within = frac(marched) * atlas.scale;
    const float2 texcoord0 = tile0 + within, texcoord1 = tile1 + within;

    float3 albedo = inAlbedoTexture.SampleGrad(g_samplerAnisotropic_Clamp, texcoord0, dx, dy).xyz * materialWeight.x;
    float3 normal = DecodeNormalTexture(inNormalTexture.SampleGrad(g_samplerAnisotropic_Clamp, texcoord0, dx, dy).wy) * materialWeight.x;
    float2 srm = inSrmTexture.SampleLevel(g_samplerLinear_Wrap, texcoord0, atlas.lod).yx * materialWeight.x;

    albedo += inAlbedoTexture.SampleGrad(g_samplerAnisotropic_Clamp, texcoord1, dx, dy).xyz * materialWeight.y;
    normal += DecodeNormalTexture(inNormalTexture.SampleGrad(g_samplerAnisotropic_Clamp, texcoord1, dx, dy).wy) * materialWeight.y;
    srm += inSrmTexture.SampleLevel(g_samplerLinear_Clamp, texcoord1, atlas.lod).yx * materialWeight.y;


#if WORLD_TEXTURE
    // ---- worldTextureBlend: far away, the world's own colour and a flat normal ----
    const float2 world = virtualUv.xy / m_worldScale.w;
    const float2 wrapped = world >= -world ? frac(world) : -frac(-world);
    const float3 worldColor = inWorldTexture.Sample(g_samplerAnisotropic_Clamp, wrapped * m_worldScale.w * m_worldOffset.w).xyz;
    albedo = lerp(albedo, worldColor, lodParam);
    normal = lerp(normal, float3(0.0f, 0.0f, 1.0f), lodParam);
#endif

    // ---- The development views (TerrainView), on a flat normal so the light does not hide them ----
    if (View > 0.5f)
    {
        normal = float3(0.0f, 0.0f, 1.0f);
        if (View < 1.5f) albedo = (1.0f - reliefDepth) * 0.8f; // White the tops the eye meets, black the bottoms
        else if (View < 2.5f)
        {
            // Red and green the direction the texture moved, how bright how far: full at a centimetre.
            const float2 moved = (marched - repeat) * repeatMetres * 100.0f;
            albedo = float3(saturate(0.4f + 0.4f * moved), 0.4f);
        }
        else
        {
            // A repeat's size: red under 1.5 m, yellow under 3, green under 5, blue beyond.
            albedo = repeatMetres < 1.5f ? float3(0.8f, 0.1f, 0.1f) : repeatMetres < 3.0f ? float3(0.8f, 0.8f, 0.1f)
                : repeatMetres < 5.0f ? float3(0.1f, 0.8f, 0.1f) : float3(0.1f, 0.1f, 0.8f);
        }
    }

    // ---- makeGBufferColor ----
    float3 viewNormal = normalize(tangentToView0) * normal.x + normalize(tangentToView1) * normal.y + normalize(tangentToView2) * normal.z;
    // The sand's tilt, world xz, into this view (down into the sand is the normal's +x/+z: normal = (dD/dx, 1, dD/dz)).
    const float3 slopeWorld = float3(trailSlope.x, 0.0f, trailSlope.y);
    const float3 slopeView = float3(dot(m_sceneRows[8].xyz, slopeWorld), dot(m_sceneRows[9].xyz, slopeWorld), dot(m_sceneRows[10].xyz, slopeWorld));
    viewNormal = normalize(viewNormal + slopeView);

    Output output;
    output.color0 = float4(albedo, 1.0f);
    output.color1 = float4(viewNormal.xy * 0.5f + 0.5f, sqrt(viewNormal.z * 0.5f + 0.5f), 0.0f);
    output.color2 = float4(srm, topMaterialIndex, 0.0f);
    // y the depth drawn, the relief's: the sun pass finds the terrain's own pixels by it; z the sky the stones leave, for the traced
    // light.
    output.sunShadow = float4(1.0f - shadow, hitDepth, occlusion, position.z);
    output.depth = hitDepth;
    return output;
}
