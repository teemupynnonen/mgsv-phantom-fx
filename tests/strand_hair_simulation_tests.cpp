#include "features/strand_hair/simulation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
using namespace phantom_fx::strand_hair;

void expect(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

Groom makeGroom()
{
    Groom groom;
    groom.strands.push_back({.firstPoint = 0, .pointCount = 6, .mesh = 1, .sourceTriangle = 0, .rootUv = {0.5f, 0.5f}, .tipUv = {0.5f, 0.5f}});
    for (int i = 0; i < 6; ++i) groom.points.push_back({0.5f + 0.02f * static_cast<float>(i), 0.0f, 0.5f});
    groom.rootsTraced = 1;
    return groom;
}

struct ScalpData
{
    std::vector<Vec3> positions{{0, 0, 0}, {1, 0, 0}, {0, 0, 1}, {1, 0, 1}};
    std::vector<std::uint32_t> indices{0, 1, 2, 1, 3, 2};
    std::vector<std::array<SkinWeight, 4>> weights{4, std::array<SkinWeight, 4>{SkinWeight{0, 1.0f}, SkinWeight{}, SkinWeight{}, SkinWeight{}}};

    ScalpMesh mesh() const
    {
        return ScalpMesh{.positions = positions, .indices = indices, .weights = weights, .joints = 1};
    }
};

void fallsUnderGravity()
{
    const auto groom = makeGroom();
    const auto scalp = ScalpData{};
    SimulationSettings settings;
    settings.simulationStrandsFraction = 1.0f;
    settings.rootPose = settings.tipPose = 0.0f;
    settings.bendCompliance = 1e-4f;
    settings.gravityFactor = 1.0f;
    settings.enableCollision = false;
    Simulation simulation(groom, scalp.mesh(), settings);
    for (int i = 0; i < 60; ++i) simulation.update(1.0f / 60.0f);

    const auto& result = simulation.snapshot();
    expect(result.points.size() == groom.points.size() && result.strands.size() == 1, "The Jolt snapshot keeps every point and strand.");
    const auto& root = result.points.front();
    const auto& tip = result.points.back();
    expect(std::abs(root[1]) < 0.05f, "A fixed root stays attached to the scalp.");
    expect(tip[1] < root[1] - 0.005f, "The free strand tip falls under gravity.");
    expect(std::isfinite(tip[0]) && std::isfinite(tip[1]) && std::isfinite(tip[2]), "The simulated tip is finite.");
}

void skinsRootsWithJointMatrices()
{
    const auto groom = makeGroom();
    const auto scalp = ScalpData{};
    SimulationSettings settings;
    settings.simulationStrandsFraction = 1.0f;
    settings.gravity = 0.0f;
    settings.rootPose = settings.tipPose = 0.0f;
    settings.enableCollision = false;
    Simulation simulation(groom, scalp.mesh(), settings);

    Matrix translateUp{1, 0, 0, 0, 0, 1, 0, 0.5f, 0, 0, 1, 0, 0, 0, 0, 1};
    simulation.update(1.0f / 60.0f, std::span<const Matrix>{&translateUp, 1});
    const auto& root = simulation.snapshot().points.front();
    expect(std::abs(root[1] - 0.5f) < 0.05f, "The scalp root follows its joint's skinning matrix.");

    simulation.setWorldTransform({1, 0, 0, 1, 0, 1, 0, 2, 0, 0, 1, 3, 0, 0, 0, 1});
    const Matrix translateWorld{1, 0, 0, 1, 0, 1, 0, 2.5f, 0, 0, 1, 3, 0, 0, 0, 1};
    simulation.update(1.0f / 60.0f, std::span<const Matrix>{&translateWorld, 1});
    const auto& moved = simulation.snapshot().points.front();
    expect(std::abs(moved[0] - 1.5f) < 0.05f && std::abs(moved[1] - 2.5f) < 0.05f && std::abs(moved[2] - 3.5f) < 0.05f,
        "World placement moves the simulated strands with the hair.");
}

// The defaults the game runs with: the strands trail a head that sets off and swing back once it is still.
void swaysWithTheHead()
{
    const auto groom = makeGroom();
    const auto scalp = ScalpData{};
    SimulationSettings settings;
    settings.simulationStrandsFraction = 1.0f;
    Simulation simulation(groom, scalp.mesh(), settings);
    const auto step = [&](float x) {
        const Matrix head{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, x, 0, 0, 0, 1};
        simulation.setWorldTransform(head);
        simulation.update(1.0f / 60.0f, std::span<const Matrix>{&head, 1});
        return simulation.localPoints();
    };
    for (int i = 0; i < 180; ++i) step(0);
    const auto rest = simulation.localPoints().back();

    float x = 0, speed = 0, trailed = 0;
    for (int i = 0; i < 12; ++i)
    {
        speed += 8.0f / 60.0f;
        x += speed / 60.0f;
        const auto points = step(x);
        expect(std::abs(points.front()[2] - groom.points.front()[2]) < 1e-3f, "The root stays on the moving head.");
        trailed = std::min(trailed, points.back()[2] - rest[2]);
    }
    std::cout << "tip trailed " << -trailed * 1000 << " mm\n";
    expect(trailed < -0.005f, "The tip trails a head that sets off.");
    float past = 0;
    for (int i = 0; i < 240; ++i) past = std::max(past, step(x).back()[2] - rest[2]);
    std::cout << "tip swung " << past * 1000 << " mm past its rest\n";
    expect(past < -trailed * 0.35f, "The tip settles instead of wobbling.");
    expect(std::abs(simulation.localPoints().back()[2] - rest[2]) < 0.003f, "The tip comes back to rest.");
}

void collidesWithConvexHull()
{
    const auto groom = makeGroom();
    const auto scalp = ScalpData{};
    SimulationSettings settings;
    settings.simulationStrandsFraction = 1.0f;
    settings.rootPose = settings.tipPose = 0.0f;
    settings.bendCompliance = 1e-4f;
    settings.damping = 3.0f;
    Simulation simulation(groom, scalp.mesh(), settings);
    const std::array<Vec3, 8> box{{{-1, -0.25f, -1}, {1, -0.25f, -1}, {1, -0.25f, 1}, {-1, -0.25f, 1}, {-1, 0.05f, -1}, {1, 0.05f, -1}, {1, 0.05f, 1}, {-1, 0.05f, 1}}};
    Matrix transform{1, 0, 0, 0, 0, 1, 0, -0.25f, 0, 0, 1, 0, 0, 0, 0, 1};
    simulation.addCollider({.points = box, .transform = transform});
    for (int i = 0; i < 60; ++i) simulation.update(1.0f / 60.0f);
    const auto& result = simulation.snapshot();
    expect(result.points.size() == groom.points.size(), "A collider does not change the strand topology.");
    for (const auto& point : result.points)
        expect(std::isfinite(point[0]) && std::isfinite(point[1]) && std::isfinite(point[2]), "Collision keeps the simulated points finite.");
}
}

int main()
{
    try
    {
        fallsUnderGravity();
        skinsRootsWithJointMatrices();
        swaysWithTheHead();
        collidesWithConvexHull();
    }
    catch (const std::exception& error)
    {
        std::cerr << "strand_hair_simulation_tests: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
