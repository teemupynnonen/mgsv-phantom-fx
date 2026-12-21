#pragma once

#include "common.hpp"

#include <string>

// A small analytic world for the sun's shadow rays: the ground, boxes and spheres, ray cast on the CPU the way
// TraceSunShadows traces the game's scene, one ray a pixel towards a point on the sun's disc.
namespace denoiser_compare
{
struct Sphere
{
    Vec3 centre;
    float radius{};
    Vec3 velocity; // World units a frame: moving meshes give the denoisers their own motion
};

struct Box
{
    Vec3 low, high;
};

struct World
{
    bool ground{true};
    std::vector<Sphere> spheres;
    std::vector<Box> boxes;
};

// The view and light a frame renders with.
struct View
{
    Camera camera, previousCamera;
    Vec3 toSun;
    float sunTangent{};
    std::uint32_t index{};
    bool cameraCut{};
};

// Traces the frame: G-buffer, one noisy ray a pixel and the ground truth from `truthSamples` stratified rays a
// pixel over the sun's disc (a square number). `world` is this frame's; its spheres were `velocity` back last frame.
Frame render(const World& world, const View& view, int width, int height, int truthSamples);
}
