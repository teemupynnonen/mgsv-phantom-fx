// The scene's depth after the ground's relief (passes/relief_target.cpp), each pixel the relief raised put back at its mesh's own
// depth. The feet drawn before it are hidden by the stones' tops already; the decals and plants drawn after it lie on the flat mesh,
// and tested against the stones' tops they would vanish wherever a stone rose over them.
Texture2D<float> Depth : register(t0);   // A copy of the scene's depth, as the relief left it
Texture2D<float4> Relief : register(t1); // passes/relief_target.hpp: y the depth the relief drew, w the ground's mesh's

float main(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Depth
{
    const uint2 pixel = uint2(position.xy);
    const float depth = Depth[pixel];
    const float4 relief = Relief[pixel];

    // Only the ground's (w its mesh's depth; a wall's is negated, its bricks keep hiding what is drawn after them), and only where
    // the relief is still what the depth holds: what was drawn over it after stays as it is.
    if (relief.w <= 0.0f || abs(relief.y - depth) > max(depth * 1e-4f, 2e-7f)) discard;

    // Reversed depth, nearer is greater: the farther of the two, so a crevice below the mesh stays as deep.
    return min(depth, relief.w);
}
