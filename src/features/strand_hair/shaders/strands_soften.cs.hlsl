// The lit image with its strands softened, before the upscaler: each blended with the hair beside it, and with the strands drawn
// again at several samples a pixel (strands_fine_ps.hlsl), thinner and see-through over what lies behind them.
#include "strand_record.hlsli"

cbuffer Soften : register(b0)
{
    uint2 g_Size;
    float g_Blend; // How much of a strand comes from those beside it
    uint g_HasFine;
};

Texture2D<float4> g_Scene : register(t0); // sRGB-encoded
Texture2D<float> g_Depth : register(t1);  // 1 near, 0 far
Texture2D<uint4> g_Record : register(t2);
Texture2DMS<float4> g_FineColor : register(t3); // Linear when read
Texture2DMS<float> g_FineDepth : register(t4);
RWTexture2D<float4> g_Softened : register(u0);
RWTexture2D<unorm float> g_Share : register(u1); // How much of a pixel is hair: the sharpening leaves it out

static const int Radius = 3;
static const float AlongSigma = 2.0, AcrossSigma = 0.9; // Pixels: a strand stays a strand
static const uint Samples = 4;
static const float SameHair = 0.02; // Of the distance

// Near enough to linear light for a blend, and cheap.
float3 Light(float3 encoded) { return encoded * encoded; }

[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    if (any(pixel >= g_Size)) return;

    const float4 scene = g_Scene[pixel];
    const float depth = g_Depth[pixel];
    Strand own;
    const bool isStrand = ReadStrand(g_Record[pixel], depth, own);

    float covered = 0, nearest = depth;
    float3 fine = 0;
    [branch] if (g_HasFine)
    {
        for (uint i = 0; i < Samples; ++i)
        {
            const float at = g_FineDepth.Load(pixel, i);
            if (at <= 0 || at < (isStrand ? depth * (1 - SameHair) : depth)) continue;

            fine += g_FineColor.Load(pixel, i).rgb;
            covered += 1.0 / Samples;
            nearest = max(nearest, at);
        }
        fine /= max(covered * Samples, 1);
    }

    g_Softened[pixel] = scene;
    g_Share[pixel] = isStrand ? 1 : covered;
    if (!isStrand && covered == 0) return;

    const float2 run = own.along.xy * float2(1, -1);
    const float2 way = isStrand && dot(run, run) > 1e-4 ? normalize(run) : float2(1, 0);
    const float2 tightness = isStrand ? 0.5 / float2(AlongSigma * AlongSigma, AcrossSigma * AcrossSigma) : 0.5 / (1.5 * 1.5);
    float3 light = 0, color = 0, behind = 0;
    float hair = 0, open = 0;
    for (int y = -Radius; y <= Radius; ++y)
    {
        for (int x = -Radius; x <= Radius; ++x)
        {
            const int2 at = int2(pixel) + int2(x, y);
            if (any(at < 0) || any(at >= int2(g_Size))) continue;

            const float2 off = float2(dot(float2(x, y), way), dot(float2(x, y), float2(-way.y, way.x)));
            const float weight = exp(-dot(off * off, tightness));
            const float there = g_Depth[at];
            const float3 lit = Light(g_Scene[at].rgb);
            Strand strand;
            if (ReadStrand(g_Record[at], there, strand))
            {
                if (abs(there - nearest) > nearest * SameHair || (isStrand && strand.isOnSkin != own.isOnSkin)) continue;

                light += lit * weight;
                color += strand.color * weight;
                hair += weight;
            }
            else if (there < nearest)
            {
                behind += lit * weight;
                open += weight;
            }
        }
    }
    if (hair < 1e-3) return;

    float3 softened = isStrand ? lerp(Light(scene.rgb), light / hair, g_Blend) : light / hair;
    float share = 1;
    float3 background = Light(scene.rgb);
    if (g_HasFine)
    {
        // The light of the hair about it, by the fine strands' own colours.
        if (covered > 0) softened = lerp(softened, light / max(color, 1e-4) * fine, 0.6);
        share = covered;
        if (isStrand)
        {
            // Within the hair there is more of it behind a strand, not what is beside the head.
            share = lerp(1, covered, saturate(3 * open / (open + hair)));
            background = open > 0 ? behind / open : 0;
        }
    }
    g_Softened[pixel] = float4(sqrt(lerp(background, softened, share)), scene.a);
}
