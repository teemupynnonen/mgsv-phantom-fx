// What the strands leave the light passes of themselves beside the G-buffer (render.hpp's drawn): strands_ps.hlsl writes it.
#ifndef PHANTOM_FX_STRAND_RECORD_HLSLI
#define PHANTOM_FX_STRAND_RECORD_HLSLI

struct Strand
{
    float3 along; // To the tip, in view space
    float3 color; // Linear, without what lies over it
    float lean;   // Of its highlight from its neighbours', -1 to 1
    bool isOnSkin; // A beard's, which lies on the face
    float wet;     // 0 to 1, in sixteenths
    float3 sway;   // From where it hung in the last frame, in the head's space, metres
};

static const float MostSway = 0.06; // Metres in a frame

uint4 PackStrand(Strand strand, float depth)
{
    const float3 along = strand.along / dot(abs(strand.along), 1);
    const float2 folded = along.z >= 0 ? along.xy : (1 - abs(along.yx)) * (along.xy >= 0 ? 1.0 : -1.0);
    const uint2 direction = uint2(round(saturate(folded * 0.5 + 0.5) * 65535));
    const uint3 color = uint3(round(sqrt(saturate(strand.color)) * 1023));
    const uint lean = uint(round(saturate(strand.lean * 0.5 + 0.5) * 255));
    const float3 sway = sign(strand.sway) * sqrt(saturate(abs(strand.sway) / MostSway)); // Finest where it hardly moves
    const uint3 swayed = uint3(round(sway * 63) + 63);
    const uint wet = uint(round(saturate(strand.wet) * 15));
    return uint4(asuint(depth), direction.x | direction.y << 16, color.x | color.y << 10 | color.z << 20 | wet << 30, lean | (strand.isOnSkin ? 256 : 0) | swayed.x << 9 | swayed.y << 16 | swayed.z << 23 | wet >> 2 << 30);
}

float3 StrandSway(uint4 record)
{
    const float3 sway = (float3(uint3(record.w >> 9, record.w >> 16, record.w >> 23) & 127) - 63) / 63;
    return sway * abs(sway) * MostSway;
}

// False where something else has been drawn since, or no strand at all: the depth is another.
bool ReadStrand(uint4 record, float depth, out Strand strand)
{
    const float2 folded = float2(record.y & 0xFFFF, record.y >> 16) / 65535.0 * 2 - 1;
    float3 along = float3(folded, 1 - abs(folded.x) - abs(folded.y));
    if (along.z < 0) along.xy = (1 - abs(along.yx)) * (along.xy >= 0 ? 1.0 : -1.0);
    strand.along = normalize(along);
    const float3 color = float3(record.z & 1023, record.z >> 10 & 1023, record.z >> 20 & 1023) / 1023.0;
    strand.color = max(color * color, 1e-4);
    strand.lean = (record.w & 255) / 255.0 * 2 - 1;
    strand.isOnSkin = record.w & 256;
    strand.wet = (record.z >> 30 | record.w >> 30 << 2) / 15.0;
    strand.sway = StrandSway(record);
    const float drawn = asfloat(record.x);
    return drawn > 0 && abs(drawn - depth) <= max(depth * 1e-4, 2e-7);
}

#endif
