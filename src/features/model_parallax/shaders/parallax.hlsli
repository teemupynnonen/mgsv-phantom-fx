// The relief's march (model_parallax.hpp), shared by the game shaders it is added to: the eye's ray through the normal map's
// heights, from a pixel's texture coordinate and the scene's projection alone, so it holds for any surface whose texture is laid
// on it smoothly, whatever made the coordinate.
cbuffer cPSScene : register(b2)
{
    float4 m_sceneRows[21];
    float4 m_projectionParam; // 1 / P00, 1 / P11, B, A
    float4 m_viewportSize;
};

cbuffer Parallax : register(b8)
{
    float Relief;     // The relief's depth in repeats, a fraction of the texture's width; already times the menu's depth
    float Steps;      // The most steps the march takes, looking straight at the surface a third of them
    float View;       // ModelView: 0 the surface, 1 its heights, 2 the texture's offset
    float HeightSize; // The height map's width in texels
    float3 SunWorld;  // Towards the sun, in the world, from the game's sun pass; zero before one has run
    float Reach;      // The menu's distance: the relief's shift on screen is counted this many times, so 2 shows it twice as far
    // How much of the relief stands out of the surface, the rest sunk into it (the height file's, 0.5 unless it says): what walks
    // on the surface rests near the stones' tops, as a foot does on a path, and only their tallest hide a little of it. A floor that
    // things lie on takes 0, so none of its relief comes up through a carpet laid a little above it.
    float Proud;
    float3 Unused;
};

// A slot the game's shader leaves free: t3 for most, another where the game binds its own there (model_parallax.cpp's HeightSlots).
#ifndef HEIGHT_REGISTER
#define HEIGHT_REGISTER t3
#endif
Texture2D<float> Height : register(HEIGHT_REGISTER); // 1 the top of the relief, 0 its bottom
SamplerState HeightSampler : register(s1); // The game's normal map's: the heights repeat as it does

// A mip coarser than the colour, as the ground's: a hit that jumps between neighbouring texels flickers with the upscaler's
// jitter. No more: each mip also halves the stones the heights still hold, and a texture that spans metres has few to lose.
static const float HeightBlur = 1.0f;

// The relief's most shift on screen, in pixels, where it is gone, and where it is full: below a pixel the march changes nothing
// the eye sees. Measured on screen rather than in height texels, so big stones keep their relief as far as small bricks keep theirs
// in proportion.
static const float GonePixels = 0.5f, FullPixels = 2.0f;

// Below this, a pixel's footprint has no area, as on a surface seen edge-on: a shift in the texture cannot be carried to another
// coordinate laid by the same triangle (layer.ps.hlsl's Carried), so such a surface is drawn as the game drew it.
static const float NoArea = 1e-12f;

// The most steps the sun's shadow is marched in, as the ground's.
static const int ShadowSteps = 10;

float3 DecodeNormalTexture(float2 color)
{
    const float2 xy = color * 2.0f - 1.0f;
    const float tmp = saturate(1.0f - xy.x * xy.x - xy.y * xy.y) + 0.0001f;
    return float3(xy, tmp * rsqrt(tmp));
}

// How far below the relief's top the surface lies at `uv`, in metres, the relief `deepest` metres deep.
float SurfaceDepth(float2 uv, float2 dx, float2 dy, float deepest)
{
    const float blur = exp2(HeightBlur);
    return deepest * (1.0f - Height.SampleGrad(HeightSampler, uv, dx * blur, dy * blur));
}

// How much of the sky the relief around `at` leaves open, 1 all: the stones' horizon in four directions at two distances, each as
// the sine of its rise, so a crevice between stones darkens where the traced light, blind to the relief, would light it whole.
// `atDepth` is the point's depth below the tops and `deepest` the relief's, in metres; `repeatsPerMetre` turns metres into the
// texture.
float ReliefOcclusion(float2 at, float atDepth, float deepest, float repeatsPerMetre, float2 dx, float2 dy)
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
            const float above = atDepth - SurfaceDepth(at + Directions[i] * (metres * repeatsPerMetre), dx, dy, deepest);
            rise = max(rise, above * rsqrt(above * above + metres * metres));
        }
        hidden += rise;
    }

    return 1.0f - hidden / 4.0f;
}

// How much of the sun the relief leaves at `at`, where the eye met it `own` metres below the tops, as the ground's: the sun's ray
// rises `sunAbove` metres a metre and moves `sunPerMetre` across the texture, blocked where the surface ahead is less deep than it
// has risen.
float ReliefShadow(float2 at, float own, float2 sunPerMetre, float sunAbove, float deepest, float2 dx, float2 dy)
{
    // Past `own / sunAbove` along, the ray is over the deepest the relief goes, so nothing ahead can block it.
    const float reach = own / max(sunAbove, 0.05f);
    if (reach <= 1e-5f) return 1.0f;

    float blocked = 0.0f;
    [loop] for (int i = 1; i <= ShadowSteps; ++i)
    {
        const float along = reach * i / ShadowSteps;
        blocked = max(blocked, own - along * sunAbove - SurfaceDepth(at + sunPerMetre * along, dx, dy, deepest));
    }

    // A soft edge a tenth of the relief wide, so a stone's shadow is a penumbra rather than a cut out shape.
    return saturate(1.0f - blocked / max(deepest * 0.1f, 0.004f));
}

// Where the eye's ray through this pixel meets the relief, as a texture coordinate; `reliefDepth` 0 the top to 1 the bottom, for
// the views; `hitDepth` that point's depth in the depth buffer, so what stands among the stones is hidden by the ones in front of it;
// `occlusion` the sky the stones leave it (ReliefOcclusion); `shadow` the sun they leave it (ReliefShadow).
float2 March(float4 position, float2 uv, float2 uvDx, float2 uvDy, out float reliefDepth, out float hitDepth, out float occlusion,
    out float shadow)
{
    float2 marched = uv;
    reliefDepth = 0.0f;
    hitDepth = position.z;
    occlusion = 1.0f;
    shadow = 1.0f;

    // The surface in view space (metres), from this pixel, and the texture's gradients along it, in repeats a metre, from how the
    // surface and the texture move from pixel to pixel: so the vertex tangents need not match the normal map's.
    const float2 ndc = (position.xy - 0.5f) / m_viewportSize.xy * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    const float viewZ = m_projectionParam.z / (position.z - m_projectionParam.w);
    const float3 surface = float3(ndc * m_projectionParam.xy * viewZ, viewZ);
    const float3 toEye = normalize(-surface);
    const float3 surfaceDx = ddx_fine(surface), surfaceDy = ddy_fine(surface);
    float3 normal = normalize(cross(surfaceDx, surfaceDy));
    if (dot(normal, toEye) < 0.0f) normal = -normal;

    const float3 acrossX = cross(normal, surfaceDx), acrossY = cross(surfaceDy, normal);
    const float area = dot(normal, cross(surfaceDx, surfaceDy));
    const float3 gradientU = (acrossY * uvDx.x + acrossX * uvDy.x) / area;
    const float3 gradientV = (acrossY * uvDx.y + acrossX * uvDy.y) / area;
    // The texture's repeats a metre as the geometric mean of its two axes': the heights' relief is a fraction of a repeat, and a
    // surface whose u and v repeats differ in length has no one repeat to measure it by.
    const float repeatsPerMetre = sqrt(length(gradientU) * length(gradientV));
    const float determinant = uvDx.x * uvDy.y - uvDx.y * uvDy.x;
    const float facing = dot(normal, toEye);

    if (!(abs(area) > NoArea && abs(determinant) > NoArea && repeatsPerMetre > 1e-6f && facing > 0.02f)) return marched;

    // Along the surface per metre of depth, in repeats: the ray's slope, steep where it grazes. Held to about 2.7 times the depth
    // (70 degrees from straight on): further, the texture smears across the surface.
    const float2 slope = -float2(dot(gradientU, toEye), dot(gradientV, toEye)) / max(facing, 0.35f);
    const int steps = (int)lerp(Steps, Steps / 3.0f, facing);

    // The whole relief's shift, turned from the texture into pixels through how the texture moves from pixel to pixel.
    const float full = Relief / repeatsPerMetre;
    const float2 shift = slope * full;
    const float2 shiftPixels = float2(uvDy.y * shift.x - uvDy.x * shift.y, uvDx.x * shift.y - uvDx.y * shift.x) / determinant;
    const float fade = saturate((length(shiftPixels) * Reach - GonePixels) / (FullPixels - GonePixels));
    const float deepest = full * fade;
    if (deepest <= 1e-5f) return marched;

    // The eye's ray enters the relief at the stones' tops, `Proud` of it in front of the surface, where it was that far back towards
    // the eye; the rest lies below the surface.
    const float2 entry = uv - slope * (deepest * Proud);
    float previousRay = 0.0f;
    float previousDepth = SurfaceDepth(entry, uvDx, uvDy, deepest);
    [loop] for (int i = 1; i <= steps; ++i)
    {
        const float ray = deepest * i / steps;
        const float2 at = entry + slope * ray;
        const float depth = SurfaceDepth(at, uvDx, uvDy, deepest);
        if (depth <= ray)
        {
            // The crossing lies between this step and the last: halved a few times, then the straight line between the two ends,
            // so an edge is sharp rather than stepped.
            float lowRay = previousRay, highRay = ray, lowDepth = previousDepth, highDepth = depth;
            [unroll] for (int j = 0; j < 5; ++j)
            {
                const float middleRay = 0.5f * (lowRay + highRay);
                const float middleDepth = SurfaceDepth(entry + slope * middleRay, uvDx, uvDy, deepest);
                if (middleDepth <= middleRay)
                {
                    highRay = middleRay;
                    highDepth = middleDepth;
                }
                else
                {
                    lowRay = middleRay;
                    lowDepth = middleDepth;
                }
            }
            const float before = lowDepth - lowRay, after = highDepth - highRay;
            reliefDepth = lerp(lowRay, highRay, before / max(before - after, 1e-6f));
            marched = entry + slope * reliefDepth;
            break;
        }
        previousRay = ray;
        previousDepth = depth;
        marched = at;
        reliefDepth = ray;
    }

    // The hit stands `deepest * Proud - reliefDepth` above the surface, back along the eye's ray, which rises `facing` a metre: held
    // as the slope is, so the depth matches the texture drawn. The depth buffer is reversed, nearer is greater, and never less than
    // the surface's: below it, the surface's own depth stands in, and the depth test still runs before the shader.
    const float3 hit = surface + toEye * ((deepest * Proud - reliefDepth) / max(facing, 0.35f));
    hitDepth = max(position.z, m_projectionParam.z / hit.z + m_projectionParam.w);
    occlusion = ReliefOcclusion(marched, reliefDepth, deepest, repeatsPerMetre, uvDx, uvDy);

    // The sun, turned into this view by the scene's own matrix: how far ahead of the hit the relief rises into its way.
    const float3 sunView = float3(dot(m_sceneRows[8].xyz, SunWorld), dot(m_sceneRows[9].xyz, SunWorld), dot(m_sceneRows[10].xyz, SunWorld));
    const float3 toSun = sunView * rsqrt(max(dot(sunView, sunView), 1e-8f));
    const float sunAbove = dot(toSun, normal);
    if (dot(SunWorld, SunWorld) > 0.25f && sunAbove > 0.0f)
        shadow = ReliefShadow(marched, reliefDepth, float2(dot(gradientU, toSun), dot(gradientV, toSun)), sunAbove, deepest, uvDx, uvDy);
    reliefDepth /= deepest;

    return marched;
}

// The development views (ModelView) in place of the colour: white the tops the eye meets, black the bottoms; or how far the relief
// moved the texture, red and green its direction, grey none, full at 8 texels.
float3 ViewColor(float3 color, float2 marched, float2 uv, float reliefDepth)
{
    if (View < 0.5f) return color;
    if (View < 1.5f) return (1.0f - reliefDepth) * 0.8f;
    return float3(saturate(0.4f + 0.4f * (marched - uv) * HeightSize / 8.0f), 0.4f);
}
