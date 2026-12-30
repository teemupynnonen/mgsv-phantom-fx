// In place of LocalReflectionAddBuffer (97a9ad7e0faca7b1594a38c331826a94) while puddles show and no reflections are traced: the
// game's blend of its screen-space reflections, rebuilt from its disassembly, but on the puddles, which that search leaves bare. There
// the scene's own depth is searched along the mirrored ray, and what it meets lies over the water by water's Fresnel. Where it meets
// nothing on screen the water keeps the sky's reflection it was lit with.
cbuffer cPSSystem : register(b0)
{
    float4 m_param;
    float4 m_renderInfo;
    float4 m_renderBuffer;
    float4 m_dominantLightDir;
};

cbuffer cPSScene : register(b2)
{
    float4 m_sceneRows[21];
    float4 m_projectionParam; // 1 / P00, 1 / P11, B, A
    float4 m_sceneRest[6];
    float4 m_cameraCenterOffset; // xy: the upscaler's jitter in NDC
};

cbuffer cPSObject : register(b5)
{
    float4x4 m_viewWorld;
    float4x4 m_world;
    float4 m_useWeightCount;
    float4 m_localParam[4]; // [3]: the blend's strength, the roughness's level-of-detail bias
};

Texture2D<float4> inColorImage : register(t0);
Texture2D<float4> inRefMapImage : register(t1);
Texture2D<float4> inMaterialImage : register(t2);
Texture2D<float> Depth : register(t3);   // The scene's, reversed
Texture2D<float4> Normal : register(t4); // The G-buffer's, with the puddles' rings
Texture2D<float> Puddles : register(t5); // How much of a pixel is water (puddles::mask)
SamplerState g_samplerPoint_Wrap : register(s8);
SamplerState g_samplerLinear_Wrap : register(s10);

static const float Strength = 1.5f;     // Over water's own Fresnel, which hardly shows by day
static const float Reach = 80.0f;       // Metres
static const int Steps = 64;            // Along the ray's way across the screen, closer together at its start
static const float Thickness = 0.15f;   // How deep what stands on screen is taken to be, metres, and more with distance:
static const float ThicknessGain = 0.03f;
static const float RingShare = 0.25f;   // Of a ring's tilt: all of it threw the mirrored picture about the screen

float ViewZ(float depth)
{
    return depth > 0.0f ? m_projectionParam.z / (depth - m_projectionParam.w) : 1e6f;
}

float SceneZ(float2 ndc, float2 size)
{
    // The depth was drawn with the jitter; the search runs without it, or what is mirrored moves by twice as much.
    const int2 pixel = clamp((int2)(((ndc + m_cameraCenterOffset.xy) * float2(0.5f, -0.5f) + 0.5f) * size), 0, (int2)size - 1);
    return ViewZ(Depth.Load(int3(pixel, 0)));
}

// Where the ray from `from` meets the scene on screen: xy in NDC, z how surely.
float3 Search(float3 from, float3 direction, float2 size)
{
    static const float Nearest = 0.1f;
    const float reach = direction.z < 0.0f ? min(Reach, (Nearest - from.z) / direction.z) : Reach;
    const float3 to = from + direction * max(reach, 0.0f);
    // Across the screen a straight line, along which 1 / z is linear.
    const float2 start = from.xy / (m_projectionParam.xy * from.z), end = to.xy / (m_projectionParam.xy * to.z);
    const float nearness = 1.0f / from.z, endNearness = 1.0f / to.z;
    const float2 way = end - start;
    // To the screen's edge and no further.
    const float2 edges = (sign(way) - start) / (abs(way) > 1e-5f ? way : 1e-5f);
    const float last = saturate(min(abs(way.x) > 1e-5f ? edges.x : 1.0f, abs(way.y) > 1e-5f ? edges.y : 1.0f));

    float before = 0.0f;
    [loop] for (int i = 1; i <= Steps; ++i)
    {
        const float share = (float)i / Steps;
        const float at = last * share * sqrt(share);
        if (1.0f / lerp(nearness, endNearness, at) > SceneZ(start + way * at, size))
        {
            float low = before, high = at;
            [unroll] for (int j = 0; j < 5; ++j)
            {
                const float middle = 0.5f * (low + high);
                if (1.0f / lerp(nearness, endNearness, middle) > SceneZ(start + way * middle, size)) high = middle;
                else low = middle;
            }
            const float2 place = start + way * high;
            const float z = SceneZ(place, size);
            // Further behind than that, the ray went on past the back of it, as behind Snake.
            const float behind = (1.0f / lerp(nearness, endNearness, high) - z) / (Thickness + ThicknessGain * z);
            if (behind < 1.0f) return float3(place, 1.0f - smoothstep(0.5f, 1.0f, behind));
        }
        before = at;
    }
    return 0.0f;
}

// What the water at a pixel mirrors: rgb the light, a how much of it lies over the water.
float4 Mirrored(int2 pixel)
{
    float2 size;
    Depth.GetDimensions(size.x, size.y);
    const float depth = Depth.Load(int3(pixel, 0));
    if (depth <= 0.0f) return 0.0f;

    const float z = ViewZ(depth);
    const float2 ndc = (pixel + 0.5f) / size * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f) - m_cameraCenterOffset.xy;
    const float3 here = float3(ndc * m_projectionParam.xy * z, z);
    // DecodeViewSpaceNormal, as guides.cs.hlsl.
    const float3 encoded = Normal.Load(int3(pixel, 0)).xyz;
    const float2 xy = encoded.xy * 2.0f - 1.0f;
    const float up = encoded.z * encoded.z * 2.0f - 1.0f;
    const float rest = 1.0f - up * up;
    const float3 ringed = float3(rsqrt(dot(xy, xy) * rest + 1e-7f) * (rest * xy), up);
    const float3 still = float3(m_sceneRows[8].y, m_sceneRows[9].y, m_sceneRows[10].y); // The world's up, in view space
    const float3 normal = normalize(lerp(still, ringed, RingShare));

    const float3 toHere = normalize(here);
    const float3 direction = reflect(toHere, normal);
    // Towards the eye the screen shows only the other side of things.
    const float away = saturate(1.0f + 2.0f * min(direction.z, 0.0f));
    if (away <= 0.0f) return 0.0f;

    const float3 met = Search(here, direction, size);
    if (met.z <= 0.0f) return 0.0f;

    const float fresnel = 0.02f + 0.98f * pow(1.0f - saturate(-dot(toHere, normal)), 5.0f);
    const float edge = 1.0f - smoothstep(0.85f, 1.0f, max(abs(met.x), abs(met.y)));
    const float3 light = inColorImage.SampleLevel(g_samplerLinear_Wrap, (met.xy + m_cameraCenterOffset.xy) * float2(0.5f, -0.5f) + 0.5f, 0).rgb;
    return float4(light, saturate(fresnel * Strength) * edge * away * met.z);
}

float4 main(float4 position : SV_Position) : SV_Target
{
    const float2 uv = (position.xy - 0.5f + 0.496094f) * m_renderBuffer.zw;
    const float2 material = inMaterialImage.Sample(g_samplerPoint_Wrap, uv).xy; // Roughness, specular intensity
    const float3 color = inColorImage.Sample(g_samplerLinear_Wrap, uv).rgb;
    const float4 reflected = inRefMapImage.SampleLevel(g_samplerLinear_Wrap, uv, saturate(material.x + m_localParam[3].y) * 5.0f);

    const float water = Puddles.Load(int3(position.xy, 0));
    const float strength = material.y * m_localParam[3].x * (1.0f - water);
    const float weight = reflected.a * strength;
    float3 blended = color * (1.0f - weight) + weight * reflected.rgb * material.y * m_localParam[3].x;
    [branch] if (water > 0.0f)
    {
        const float4 mirrored = Mirrored((int2)position.xy);
        blended = lerp(blended, mirrored.rgb, mirrored.a * water);
    }

    const float3 encoded = blended <= 0.0031308f ? blended * 12.92f : 1.055f * pow(max(blended, 0.00001f), 1.0f / 2.4f) - 0.055f;
    return float4(encoded, 1.0f);
}
