// The game's plain model G-buffer shader (fox3ddf_blin_ps: one colour, normal and specular map, the dither's alpha test) as its
// disassembly reads, with parallax occlusion mapping added: the eye's ray is marched through the normal map's heights first,
// and every fetch reads where it meets them. Everything else is the game's, step for step, so with the parallax faded out the
// G-buffer is the game's own.
cbuffer cPSSystem : register(b0)
{
    float4 m_param; // w the alpha test's threshold
    float4 m_renderInfo;
    float4 m_renderBuffer;
    float4 m_dominantLightDir;
};

cbuffer cPSScene : register(b2)
{
    float4 m_sceneRows[21];
    float4 m_projectionParam; // 1 / P00, 1 / P11, B, A
    float4 m_viewportSize;
};

cbuffer cPSMaterial : register(b4)
{
    float4 m_materials[8]; // c0.x the material's index
};

cbuffer Parallax : register(b8)
{
    float Relief;     // The relief's depth in repeats, a fraction of the texture's width; already times the menu's depth
    float Steps;      // The most steps the march takes, looking straight at the surface a third of them
    float View;       // ModelView: 0 the surface, 1 its heights, 2 the texture's offset
    float HeightSize; // The height map's width in texels
};

Texture2D<float4> g_tex_diffuse : register(t0);
Texture2D<float4> g_tex_normal : register(t1);
Texture2D<float4> g_tex_srm : register(t2);
Texture2D<float> Height : register(t3); // 1 the top of the relief, 0 its bottom
Texture2D<float4> g_tex_mesh : register(t15);

SamplerState g_sampler_diffuse : register(s0);
SamplerState g_sampler_normal : register(s1);
SamplerState g_sampler_srm : register(s2);
SamplerState g_samplerPoint_Wrap : register(s8);

// Mips coarser than the colour, as the ground's: a hit that jumps between neighbouring texels flickers with the upscaler's jitter.
static const float HeightBlur = 1.5f;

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
    return deepest * (1.0f - Height.SampleGrad(g_sampler_normal, uv, dx * blur, dy * blur));
}

struct Output
{
    float4 color0 : SV_Target0;
    float4 color1 : SV_Target1;
    float4 color2 : SV_Target2;
};

// Every input in the game's vertex shader's order, so each lands in its register.
Output main(float4 position : SV_Position, float4 color : COLOR0, float2 uv : TEXCOORD0, float3 tangentToView0 : TEXCOORD5,
    float3 tangentToView1 : TEXCOORD6, float3 tangentToView2 : TEXCOORD7)
{
    const float2 uvDx = ddx_fine(uv), uvDy = ddy_fine(uv);

    // ---- The parallax: where the eye's ray meets the relief ----
    float2 marched = uv;
    float reliefDepth = 0.0f; // For the views, 0 the top to 1 the bottom
    {
        // The surface in view space (metres), from this pixel, and the texture's gradients along it, in repeats a metre, from how
        // the surface and the texture move from pixel to pixel: a model's own texture coordinates are small, so these hold, and the
        // vertex tangents need not match the normal map's.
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

        // Full to about 6 texels a pixel, gone by 16, and on a surface seen edge on.
        const float lod = max(0.5f * log2(max(dot(uvDx, uvDx), dot(uvDy, uvDy)) * HeightSize * HeightSize), 0.0f);
        const float fade = saturate((4.0f - lod) / 1.5f) * (facing > 0.02f ? 1.0f : 0.0f);
        const float deepest = abs(area) > 1e-12f && repeatsPerMetre > 1e-6f ? Relief / repeatsPerMetre * fade : 0.0f;
        if (deepest > 1e-5f)
        {
            // Along the surface per metre of depth, in repeats: the ray's slope, steep where it grazes. Held to about 2.7 times the
            // depth (70 degrees from straight on): further, the texture smears across the surface.
            const float2 slope = -float2(dot(gradientU, toEye), dot(gradientV, toEye)) / max(facing, 0.35f);
            const int steps = (int)lerp(Steps, Steps / 3.0f, facing);

            // The model's surface is the relief's bottom, the mortar, so the bricks stand out of the wall rather than the mortar
            // being cut into it: the eye's ray enters the relief at the bricks' tops, `deepest` in front of the surface, where it
            // was that far back towards the eye.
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
                    // The crossing lies between this step and the last: halved a few times, then the straight line between the two
                    // ends, so an edge is sharp rather than stepped.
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
        }
    }

    // ---- The game's fetches, at the marched point, with the pixel's own gradients so mips do not jump at the relief's edges ----
    const float4 albedo = g_tex_diffuse.SampleGrad(g_sampler_diffuse, marched, uvDx, uvDy);
    float3 normal = DecodeNormalTexture(g_tex_normal.SampleGrad(g_sampler_normal, marched, uvDx, uvDy).wy);
    const float3 srm = g_tex_srm.SampleGrad(g_sampler_srm, marched, uvDx, uvDy).xyz;

    // ---- alphaTest: the colour's alpha against the threshold, and the vertex's alpha, each through the dither ----
    const float4 mask = g_tex_mesh.Sample(g_samplerPoint_Wrap, (position.xy - 0.5f) * 0.125f);
    if (albedo.w - m_param.w * mask.w < 0.0f || color.w - mask.x < 0.0f) discard;

    float3 outAlbedo = albedo.xyz;
    // ---- The development views (ModelView), on a flat normal so the light does not hide them ----
    if (View > 0.5f)
    {
        normal = float3(0.0f, 0.0f, 1.0f);
        if (View < 1.5f) outAlbedo = (1.0f - reliefDepth) * 0.8f; // White the tops the eye meets, black the bottoms
        else outAlbedo = float3(saturate(0.4f + 0.4f * (marched - uv) * HeightSize / 8.0f), 0.4f); // Full at 8 texels moved
    }

    // ---- makeGBufferColor ----
    float3 viewNormal = normalize(tangentToView0) * normal.x + normalize(tangentToView1) * normal.y + normalize(tangentToView2) * normal.z;
    viewNormal = normalize(viewNormal);

    Output output;
    output.color0 = float4(outAlbedo, 1.0f);
    output.color1 = float4(viewNormal.xy * 0.5f + 0.5f, sqrt(viewNormal.z * 0.5f + 0.5f), srm.z);
    output.color2 = float4(srm.y, srm.x, m_materials[0].x, 0.0f);
    return output;
}
