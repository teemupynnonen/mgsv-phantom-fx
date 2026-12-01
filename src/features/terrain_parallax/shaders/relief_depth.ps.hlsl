// The ground relief's depth, written into the depth buffer after the G-buffer and before the game's velocity, so the upscaler's
// motion, the ambient occlusion and the contact shadows all see the stones and the cracks between them. The terrain cannot write
// it itself: the game draws the ground testing equal against its depth prepass. Its shader keeps the depth the eye meets the
// relief at (y) and the mesh's (z) in its fourth target; where the buffer still holds the mesh's depth, nothing was drawn over the
// ground since, and the relief's goes in its place.
Texture2D<float> Depth : register(t0);   // A copy of the G-buffer's depth, reversed-Z
Texture2D<float4> Relief : register(t1); // terrain_material.hlsli's fourth target

float main(float4 position : SV_Position) : SV_Depth
{
    const int2 pixel = int2(position.xy);
    const float depth = Depth[pixel];
    const float4 relief = Relief[pixel];
    if (depth <= 0.0f || relief.z != depth || relief.y >= depth) discard;

    return relief.y;
}
