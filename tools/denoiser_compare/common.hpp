#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

// What the scene, the two denoiser models and the report share: vectors, images, the camera and a frame's
// inputs as the sun's shadow rays write them (src/features/ray_traced_shadows/shaders/gi_shadow.hlsl).
namespace denoiser_compare
{
struct Vec2
{
    float x{}, y{};
};

struct Vec3
{
    float x{}, y{}, z{};
};

inline Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline Vec2 operator*(Vec2 a, float s) { return {a.x * s, a.y * s}; }
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
inline Vec3 normalize(Vec3 a)
{
    const float l = length(a);
    return l > 0.0f ? a * (1.0f / l) : a;
}

inline float saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
// HLSL's smoothstep(a, b, x), also with a > b as NRD's Math::SmoothStep(1, 0, x).
inline float smoothStep(float a, float b, float x)
{
    const float t = saturate((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

constexpr float Infinity = std::numeric_limits<float>::infinity();
constexpr float Fp16Max = 65504.0f;
// As gi_shared.h: the denoisers take pixels nearer than the range; the sky's view depth lies beyond.
constexpr float DenoisingRange = 1e5f, SkyViewZ = 1e6f;

template<class T> struct Plane
{
    int width{}, height{};
    std::vector<T> data;

    Plane() = default;
    Plane(int w, int h, T fill = T{}) : width(w), height(h), data(static_cast<std::size_t>(w) * h, fill) {}

    bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < width && y < height; }
    T& operator()(int x, int y) { return data[static_cast<std::size_t>(y) * width + x]; }
    const T& operator()(int x, int y) const { return data[static_cast<std::size_t>(y) * width + x]; }
    const T& clamped(int x, int y) const { return (*this)(std::clamp(x, 0, width - 1), std::clamp(y, 0, height - 1)); }
};

// A pinhole camera; view space has x right, y up, z forward, as the denoisers' view-space maths take it.
struct Camera
{
    Vec3 eye, right, up, forward;
    float tanX{}, tanY{};

    static Camera lookAt(Vec3 eye, Vec3 target, float verticalFovDegrees, float aspect)
    {
        Camera c;
        c.eye = eye;
        c.forward = normalize(target - eye);
        c.right = normalize(cross({0.0f, 1.0f, 0.0f}, c.forward));
        c.up = cross(c.forward, c.right);
        c.tanY = std::tan(verticalFovDegrees * 3.14159265f / 360.0f);
        c.tanX = c.tanY * aspect;
        return c;
    }

    Vec3 toView(Vec3 world) const
    {
        const Vec3 d = world - eye;
        return {dot(d, right), dot(d, up), dot(d, forward)};
    }

    Vec3 directionToView(Vec3 d) const { return {dot(d, right), dot(d, up), dot(d, forward)}; }

    Vec2 uvOf(Vec3 world) const
    {
        const Vec3 v = toView(world);
        return {0.5f + 0.5f * v.x / (v.z * tanX), 0.5f - 0.5f * v.y / (v.z * tanY)};
    }

    // The view-space point at `uv` and view depth `viewZ` (NRD's Geometry::ReconstructViewPosition).
    Vec3 viewAt(Vec2 uv, float viewZ) const { return {(2.0f * uv.x - 1.0f) * tanX * viewZ, (1.0f - 2.0f * uv.y) * tanY * viewZ, viewZ}; }

    Vec3 rayThrough(Vec2 uv) const
    {
        const Vec3 v = viewAt(uv, 1.0f);
        return normalize(right * v.x + up * v.y + forward * v.z);
    }
};

// A frame of the sun's shadow rays at the render size, with what the trace writes for either denoiser and the
// ground truth it is judged by.
struct Frame
{
    int width{}, height{};
    std::uint32_t index{};
    bool cameraCut{}; // NRD restarts its history (gi_renderer.cpp, camera::cameraCut); AMD's denoiser never did
    Camera camera, previousCamera;
    Vec3 toSun;
    float sunTangent{};

    Plane<float> viewZ;           // SkyViewZ where the sky is
    Plane<Vec3> position, normal; // World space
    Plane<float> lit;             // The frame's ray: 1 where it reached the sun
    Plane<float> occluder;        // How far along it its blocker lies; Infinity where lit
    Plane<std::uint8_t> moving;   // A moving sphere drew it: the game's velocity would cover it
    Plane<float> truth;           // The share of the sun's disc that reaches the pixel
    Plane<Vec3> motion;           // NRD's IN_MV: the last frame's uv minus this one's, and view z's change
    Plane<float> staticPreviousViewZ; // The pixel's point as the last frame's camera saw it, ignoring its own motion
};

inline bool isReceiver(const Frame& f, int x, int y) { return f.viewZ(x, y) < DenoisingRange; }
}
