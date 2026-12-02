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
};

Texture2D<float> Height : register(t3); // 1 the top of the relief, 0 its bottom
SamplerState HeightSampler : register(s1); // The game's normal map's: the heights repeat as it does

// A mip coarser than the colour, as the ground's: a hit that jumps between neighbouring texels flickers with the upscaler's
// jitter. No more: each mip also halves the stones the heights still hold, and a texture that spans metres has few to lose.
static const float HeightBlur = 1.0f;

// The relief's most shift on screen, in pixels, where it is gone, and where it is full: below a pixel the march changes nothing
// the eye sees. Measured on screen rather than in height texels, so big stones keep their relief as far as small bricks keep theirs
// in proportion.
static const float GonePixels = 0.5f, FullPixels = 2.0f;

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

// Where the eye's ray through this pixel meets the relief, as a texture coordinate; `reliefDepth` 0 the top to 1 the bottom, for
// the views.
float2 March(float4 position, float2 uv, float2 uvDx, float2 uvDy, out float reliefDepth)
{
    float2 marched = uv;
    reliefDepth = 0.0f;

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
    const float repeatsPerMetre = sqrt(length(gradientU) * length(gradientV));
    const float facing = dot(normal, toEye);

    if (!(abs(area) > 1e-12f && repeatsPerMetre > 1e-6f && facing > 0.02f)) return marched;

    // Along the surface per metre of depth, in repeats: the ray's slope, steep where it grazes. Held to about 2.7 times the depth
    // (70 degrees from straight on): further, the texture smears across the surface.
    const float2 slope = -float2(dot(gradientU, toEye), dot(gradientV, toEye)) / max(facing, 0.35f);
    const int steps = (int)lerp(Steps, Steps / 3.0f, facing);

    // The whole relief's shift, turned from the texture into pixels through how the texture moves from pixel to pixel.
    const float full = Relief / repeatsPerMetre;
    const float2 shift = slope * full;
    const float determinant = uvDx.x * uvDy.y - uvDx.y * uvDy.x;
    const float2 shiftPixels = float2(uvDy.y * shift.x - uvDy.x * shift.y, uvDx.x * shift.y - uvDx.y * shift.x) / determinant;
    const float fade = abs(determinant) > 1e-20f ? saturate((length(shiftPixels) - GonePixels) / (FullPixels - GonePixels)) : 0.0f;
    const float deepest = full * fade;
    if (deepest <= 1e-5f) return marched;

    // The surface is the relief's bottom, the mortar, so the bricks stand out of it rather than the mortar being cut into it: the
    // eye's ray enters the relief at the bricks' tops, `deepest` in front of the surface, where it was that far back towards the eye.
    const float2 entry = uv - slope * deepest;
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
