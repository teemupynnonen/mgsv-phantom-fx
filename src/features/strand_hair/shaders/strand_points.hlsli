// The strands' points as render.cpp packs them, and the head they hang from.
#ifndef PHANTOM_FX_STRAND_POINTS_HLSLI
#define PHANTOM_FX_STRAND_POINTS_HLSLI

cbuffer GameBones : register(b6)
{
    float4 g_Bones[192]; // 32 bones of three rows, then the last frame's
};

cbuffer Strands : register(b8)
{
    uint g_HeadSlot;    // The head's bone among the draw's
    float g_WidestRadius; // Metres, of the points' eight bits
    float g_TipShare;     // Of the root's radius
    float g_LeastShare; // Of the strands, however far the hair is
    float3 g_HeadCentre;
    float g_HairsPerStrand; // Of the head hair
    float3 g_VolumeLeast; // The density's box, in the head's space (strands_density.cs.hlsl)
    float g_VolumeCell;   // Metres
    uint3 g_VolumeSize;
    uint g_PointCount;
    float g_Soft;       // How far locks are shaded as one, 0 to 1 (strands_vs.hlsl)
    float g_LeastWidth; // Of a pixel's, as the G-buffer's draw takes it: less where a pixel has several samples
    float g_Wet;        // By the rain, 0 to 1
    float g_StrandsPadding;
};

struct Point
{
    uint color; // sRGB, 8 bits each; the strand's place in the thinning order in the highest
    uint shape; // Fraction along the strand in the low 16 bits; bit 16: its first point, bit 17: its last; its radius from bit 18, 8 bits;
                // bit 26: head hair, several to a strand; a hash of the strand in the 5 highest
    uint normal; // Out of its lock, in the head's space, 8 bits each; how open it lies in the highest
    uint uv;     // Its place on the cards' textures, 16 bits each; all bits set: none
};

StructuredBuffer<float3> g_Positions : register(t0); // In the head's space
StructuredBuffer<Point> g_Points : register(t1);

float3 Posed(float3 p, uint firstRow)
{
    const uint row = firstRow + g_HeadSlot * 3;
    return float3(dot(g_Bones[row], float4(p, 1)), dot(g_Bones[row + 1], float4(p, 1)), dot(g_Bones[row + 2], float4(p, 1)));
}

float3 ToView(float4 p)
{
    return float3(dot(g_Object[0], p), dot(g_Object[1], p), dot(g_Object[2], p));
}

float3 ViewOf(float3 inHead)
{
    return ToView(float4(Posed(inHead, 0), 1));
}

#endif
