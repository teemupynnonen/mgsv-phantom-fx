// What strands_motion_vs.hlsl tells strands_velocity_ps.hlsl, the same at each corner.
struct Motion
{
    float4 position : SV_Position;
    nointerpolation float4 projection : TEXCOORD0; // View to clip: x and y's scale, and their share of the depth
    nointerpolation float2 depth : TEXCOORD1;      // A and B of A + B / z
    nointerpolation float4 toHeadX : TEXCOORD2;    // View to the head's space
    nointerpolation float4 toHeadY : TEXCOORD3;
    nointerpolation float4 toHeadZ : TEXCOORD4;
    nointerpolation float3 wasX : TEXCOORD5;       // The head's space to the last frame's clip x, y and w
    nointerpolation float3 wasY : TEXCOORD6;
    nointerpolation float3 wasZ : TEXCOORD7;
    nointerpolation float3 wasZero : TEXCOORD8;
};
