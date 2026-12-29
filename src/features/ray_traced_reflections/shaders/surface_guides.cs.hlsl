// The forward surfaces' guides for the upscalers without Ray Reconstruction: the depth of the surface that
// dominates each pixel, for their motion, and where a ray-traced reflection or animated water normal cannot be
// followed by their history. FSR takes the mask as its transparency-and-composition mask (ray-traced reflections,
// animated textures and glass), DLSS as its bias-current-colour mask. Water always dominates; glass from the same
// cover as reconstruction_guides.cs.hlsl. The sea, which the G-buffer holds, is marked where its depth is the
// G-buffer's.
cbuffer GuideParameters : register(b0)
{
    uint HasSurfaces;
    uint HasSea;
    uint2 Padding;
};

Texture2D<float4> SurfaceNormal : register(t0);
Texture2D<float4> SurfaceWeight : register(t1);
Texture2D<float> SceneDepth : register(t2); // The G-buffer's depth as the kick packed it
Texture2D<float> SeaDepth : register(t3);   // The sea's depth where it drew (sea::surfaceDepth)
RWTexture2D<float> SurfaceDepth : register(u0);
RWTexture2D<float> HistoryMask : register(u1);

static const float DominantCover = 0.1; // As reconstruction_guides.cs.hlsl

[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    const float seaDepth = HasSea ? SeaDepth.Load(int3(pixel, 0)) : 0.0f;
    const bool isSea = HasSea && seaDepth > 0.0f && seaDepth == SceneDepth.Load(int3(pixel, 0));
    float forward = 0.0f;
    if (HasSurfaces)
    {
        const float4 normal = SurfaceNormal.Load(int3(pixel, 0));
        const float4 weight = SurfaceWeight.Load(int3(pixel, 0));
        const bool isWater = normal.w < 0.0f;
        if (isWater || weight.a >= DominantCover)
            forward = isWater ? 1.0f : saturate(weight.a);
        else
            SurfaceDepth[pixel] = 0.0f;
    }
    else
        SurfaceDepth[pixel] = 0.0f;

    HistoryMask[pixel] = max(isSea ? 1.0f : 0.0f, forward);
}
