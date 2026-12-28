// RainConstants (rain.cpp), bound to both stages.
cbuffer cRain : register(b8)
{
    float4 g_rainParams;     // x amount, y density, z length, w speed
    float4 g_rainScreen;     // xy target size, zw depth texture size
    float4 g_rainMotion;     // x time, y brightness, zw the wind's direction in the world (x, z)
    float4 g_rainProjection; // P00, P11, A, B: depth = A + B / view z
    float4 g_rainView[3];    // xyz the view's axes in the world
    float4 g_rainEye;        // xyz the camera's position
};
