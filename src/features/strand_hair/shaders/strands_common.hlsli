// The strands drawn in the hair cards' place, in the card draw's own state: the game's constants and textures are the
// ones it bound for the card (docs/DEVELOPMENT.md, "Constant buffers").
cbuffer GameScene : register(b2)
{
    float4 g_Scene[30]; // c4-c7 projection, c12-c15 previous object to world, c16-c19 previous projection x view
};

cbuffer GameObject : register(b5)
{
    float4 g_Object[13]; // c0-c3 object to view, c8.w the fade
};

Texture2D<float4> g_FadePattern : register(t15); // 8 x 8, the game's ordered fade

struct Interpolants
{
    float4 position : SV_Position;
    float3 color : COLOR;                       // sRGB
    float3 normal : NORMAL;                     // Out of its lock, in view space
    float3 along : TANGENT;                     // Along the strand, in view space
    float3 toEye : TEXCOORD0;                   // In view space
    float3 uv : TEXCOORD4;                      // Its place on the cards' textures; z: 1 with one, 0 without
    float open : TEXCOORD5;                     // 1 outermost, towards 0 under more hair
    float left : TEXCOORD6;                     // Of the hair before its own end
    float begun : TEXCOORD8;                    // Of the hair since its own start
    nointerpolation float fade : TEXCOORD1;
    nointerpolation float lean : TEXCOORD7;     // How far this hair's highlight lies from its neighbours', -1 to 1
    nointerpolation uint isOnSkin : TEXCOORD9;  // A beard's
    nointerpolation float soft : TEXCOORD11;    // How far locks are shaded as one, 0 to 1
    nointerpolation float wet : TEXCOORD12;     // 0 to 1
    float3 sway : TEXCOORD10;                   // From where it hung in the last frame, in the head's space
};

void Fade(Interpolants input)
{
    clip(min(input.left, input.begun));
    clip(input.fade - g_FadePattern.Load(int3(uint2(input.position.xy) % 8, 0)).x);
}
