// The ground's relief as geometry (TerrainMethod::Tessellation): the game's own terrain draws, each triangle tessellated by how
// large it is on screen and lifted by the materials' heights. Include after terrain_material.hlsli, whose constants it reads.

// What the game's terrain vertex shaders (NewTerrain_PackedMaterial*_vs) write, register for register, which the hull shader
// takes as its control points.
struct ControlPoint
{
    float4 virtualUv : TEXCOORD0;
    float lodParam : TEXCOORD1;
    float3 physicalUv : TEXCOORD2;
    float3 tangentToView0 : TEXCOORD5;
    float3 tangentToView1 : TEXCOORD6;
    float3 tangentToView2 : TEXCOORD7;
    float4 position : SV_Position;
};

// The same, with how much of the relief the geometry carries there, for the pixel shader to march the rest.
struct TessellatedPixel
{
    float4 virtualUv : TEXCOORD0;
    float lodParam : TEXCOORD1;
    float3 physicalUv : TEXCOORD2;
    float3 tangentToView0 : TEXCOORD5;
    float3 tangentToView1 : TEXCOORD6;
    float3 tangentToView2 : TEXCOORD7;
    float reliefCarried : TEXCOORD8;
    float4 position : SV_Position;
};

struct PatchConstants
{
    float edges[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

// A cell about this many pixels across, never finer than the nearest patches' 2 m cell cut 64 times (3.1 cm).
static const float TargetPixels = 6.0f;
static const float FinestCellMetres = 2.0f / 64.0f;
static const float MostFactor = 64.0f;
// The geometry carries the whole relief while a cell spans at most this many of the material's texels (a 960-texel repeat), and
// none of it from the second on; the march carries the rest, so the hand over is a slow fade with distance, not an edge.
static const float CarriedWhole = 12.0f, CarriedNone = 36.0f;

// A cell's size at a depth in view, in metres: TargetPixels on screen.
float CellMetres(float viewDepth)
{
    const float pixelsPerMetre = 0.5f * m_viewportSize.y / (m_projectionParam.y * max(viewDepth, 0.1f));
    return max(TargetPixels / pixelsPerMetre, FinestCellMetres);
}

// The depth before the ground's material pass (the flat ground and the objects the game drew on it), and the flat ground's alone,
// as the depth prepass drew it. Unbound, both read 0 and nothing is over an object.
Texture2D<float> SceneDepth : register(t13);
Texture2D<float> GroundDepthOnly : register(t14);

// Whether an object was drawn over the flat ground at this pixel before the ground's pass: a twig, a track or a stone the game
// laid on it, which the lifted ground must not bury. Reversed-Z: nearer is greater.
bool IsUnderObject(float2 pixel)
{
    const int3 at = int3(pixel, 0);
    const float ground = GroundDepthOnly.Load(at);
    return SceneDepth.Load(at) > ground + ground * 1e-6f;
}

// How much of the relief geometry of that cell carries, 0 to 1.
float Carried(float cellMetres)
{
    const float texels = cellMetres * max(m_materials[2].x, m_materials[2].y) / WorldMetres * 960.0f;
    return saturate((CarriedNone - texels) / (CarriedNone - CarriedWhole));
}
