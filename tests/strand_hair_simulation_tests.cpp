#include "features/strand_hair/simulation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <span>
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
    expect(past > 0.002f && past < -trailed * 0.7f, "The tip swings past its rest, and less far than it trailed.");
    expect(std::abs(simulation.localPoints().back()[2] - rest[2]) < 0.003f, "The tip comes back to rest.");
}

// Once round slowly, about the vertical and about an axis across: no strand flips over, whichever way its root's triangle lies.
void turnsWithTheHead()
{
    Groom groom;
    ScalpData scalp;
    scalp.positions.clear();
    scalp.indices.clear();
    for (std::uint32_t n = 0; n < 16; ++n)
    {
        const float around = 0.3927f * static_cast<float>(n), up = 0.2f * static_cast<float>(n % 5) - 0.4f;
        const Vec3 out{std::cos(around) * std::cos(up), std::sin(up), std::sin(around) * std::cos(up)}, side{-std::sin(around), 0, std::cos(around)};
        const Vec3 above{out[1] * side[2] - out[2] * side[1], out[2] * side[0] - out[0] * side[2], out[0] * side[1] - out[1] * side[0]};
        groom.strands.push_back({.firstPoint = n * 8, .pointCount = 8});
        for (int i = 0; i < 8; ++i)
            groom.points.push_back({out[0] * 0.1f + side[0] * 0.008f * static_cast<float>(i), out[1] * 0.1f, out[2] * 0.1f + side[2] * 0.008f * static_cast<float>(i)});
        for (const Vec2& corner : {Vec2{0.001f, 0.0f}, Vec2{-0.0005f, 0.0009f}, Vec2{-0.0005f, -0.0009f}})
        {
            Vec3 p{};
            for (int axis = 0; axis < 3; ++axis) p[axis] = out[axis] * 0.1f + side[axis] * corner[0] + above[axis] * corner[1];
            scalp.indices.push_back(static_cast<std::uint32_t>(scalp.positions.size()));
            scalp.positions.push_back(p);
        }
    }
    scalp.weights.assign(scalp.positions.size(), {SkinWeight{0, 1.0f}});
    SimulationSettings settings;
    settings.simulationStrandsFraction = 1.0f;
    for (const bool isAcross : {false, true})
    {
        Simulation simulation(groom, scalp.mesh(), settings);
        float furthest = 0;
        for (int frame = 0; frame < 480; ++frame)
        {
            const float angle = 6.2831853f * static_cast<float>(std::min(frame, 360)) / 360.0f, c = std::cos(angle), s = std::sin(angle);
            const Matrix head = isAcross ? Matrix{1, 0, 0, 0, 0, c, -s, 0, 0, s, c, 0, 0, 0, 0, 1} : Matrix{c, 0, s, 0, 0, 1, 0, 0, -s, 0, c, 0, 0, 0, 0, 1};
            simulation.setWorldTransform(head);
            simulation.update(1.0f / 60.0f, std::span<const Matrix>{&head, 1});
            const auto points = simulation.localPoints();
            for (std::size_t i = 0; i < points.size(); ++i)
                furthest = std::max(furthest, std::hypot(points[i][0] - groom.points[i][0], points[i][1] - groom.points[i][1], points[i][2] - groom.points[i][2]));
        }
        std::cout << "tip strayed " << furthest * 1000 << " mm in a slow turn\n";
        expect(furthest < 0.03f, "No strand flips over as the head turns.");
    }
}

// Limp hair over a box, which then rises, far from where the hair started.
void collidesWithConvexHull()
{
    const auto groom = makeGroom();
    const auto scalp = ScalpData{};
    SimulationSettings settings;
    settings.simulationStrandsFraction = 1.0f;
    settings.rootPose = settings.tipPose = 0.0f;
    settings.bendCompliance = 1e-4f;
    settings.gravityFactor = 1.0f;
    settings.hairRadius = 0.001f;
    const std::array<Vec3, 8> box{{{0.52f, -0.3f, 0.3f}, {0.8f, -0.3f, 0.3f}, {0.8f, -0.3f, 0.7f}, {0.52f, -0.3f, 0.7f}, {0.52f, 0, 0.3f}, {0.8f, 0, 0.3f}, {0.8f, 0, 0.7f}, {0.52f, 0, 0.7f}}};
    const auto lowestPast = [](std::span<const Vec3> points, float x) {
        float lowest = 1;
        for (const Vec3& p : points)
            if (p[0] > x) lowest = std::min(lowest, p[1]);
        return lowest;
    };
    for (const bool hasBox : {false, true})
    {
        Simulation simulation(groom, scalp.mesh(), settings);
        if (hasBox) expect(simulation.addCollider({.points = box}), "A box is a solid.");
        float along = 0, height = -0.003f;
        const auto step = [&] {
            const Matrix head{1, 0, 0, along, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, under{1, 0, 0, along, 0, 1, 0, height, 0, 0, 1, 0, 0, 0, 0, 1};
            simulation.setWorldTransform(head);
            simulation.moveColliders(std::span<const Matrix>{&under, 1});
            simulation.update(1.0f / 60.0f, std::span<const Matrix>{&head, 1});
        };
        for (int i = 0; i < 90; ++i) step();
        const float lay = lowestPast(simulation.localPoints(), 0.53f);
        for (int i = 0; i < 300; ++i)
        {
            along += 0.1f;
            step();
        }
        for (int i = 0; i < 60; ++i) step();
        const float layFar = lowestPast(simulation.localPoints(), 0.53f);
        for (int i = 0; i < 20; ++i)
        {
            height += 0.001f;
            step();
        }
        const float lifted = lowestPast(simulation.localPoints(), 0.53f);
        std::cout << (hasBox ? "over a box" : "free") << ": lowest " << lay * 1000 << ", far off " << layFar * 1000 << ", box risen " << lifted * 1000 << " mm\n";
        if (!hasBox) expect(lay < -0.007f && layFar < -0.007f, "Without the box the hair hangs lower.");
        else expect(lay > -0.005f && layFar > -0.005f && lifted > height - 0.004f, "Hair lies on the box, wherever it is, and rises with it.");
    }

    Simulation simulation(groom, scalp.mesh(), settings);
    simulation.addCollider({.points = box});
    const Matrix still{1, 0, 0, 0.015f, 0, 1, 0, 0.01f, 0, 0, 1, 0, 0, 0, 0, 1};
    simulation.moveColliders(std::span<const Matrix>{&still, 1});
    std::vector<Vec3> points = groom.points;
    expect(simulation.pushOut(points, groom.strands) == 4, "It says how many points it moved.");
    expect(points[0] == groom.points[0] && points[1] == groom.points[1], "What is outside stays, and so does the root.");
    expect(std::abs(points[4][1] - 0.011f) < 1e-3f, "Drawn hair inside the box comes out at its nearest side.");
    simulation.clearColliders();
    points = groom.points;
    simulation.pushOut(points, groom.strands);
    expect(points == groom.points, "Without the box nothing moves it.");
    const std::array<Vec3, 5> flat{{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}, {0.5f, 0, 0.5f}}};
    simulation.addCollider({.points = flat});
    simulation.update(1.0f / 60.0f);
}
}

void feelsTheHeadsWayEvenly()
{
    // A crouch: 0.7 m down in 0.35 s, posed at 30 frames a second and drawn at 60, the head nodding as it goes.
    const Vec3 middle{0, 0.5f, 0};
    const auto headAt = [](float seconds) {
        const float share = std::clamp(std::floor(seconds * 30 + 0.01f) / 30 / 0.35f, 0.0f, 1.0f), nod = 0.5f * share;
        return Matrix{1, 0, 0, 0, 0, std::cos(nod), -std::sin(nod), 1 - 0.7f * share, 0, std::sin(nod), std::cos(nod), 0, 0, 0, 0, 1};
    };
    const auto hairAt = [&](const Matrix& head, const Matrix& moves) {
        const float y = head[5] * middle[1] + head[7], z = head[9] * middle[1] + head[11];
        return moves[4] * 0 + moves[5] * y + moves[6] * z + moves[7];
    };
    FeltHead felt;
    felt.reset(headAt(0), middle);
    float last = hairAt(headAt(0), felt.step(headAt(0), middle, 0)), lastSpeed = 0, fastest = 0, kick = 0;
    expect(std::abs(last - 1.5f) < 1e-4f, "It starts where the head is.");
    for (int i = 1; i < 60; ++i)
    {
        const Matrix head = headAt(static_cast<float>(i) / 60), moves = felt.step(head, middle, 1.0f / 60);
        const float at = hairAt(head, moves), speed = (at - last) * 60;
        expect(std::abs(std::hypot(moves[4], moves[5], moves[6]) - 1) < 1e-4f && std::abs(moves[4 + 1] * moves[8 + 1] + moves[4 + 2] * moves[8 + 2]) < 1e-4f, "It is moved as a whole.");
        fastest = std::max(fastest, std::abs(speed));
        kick = std::max(kick, std::abs(speed - lastSpeed));
        last = at;
        lastSpeed = speed;
    }
    std::cout << "a crouch is felt at " << fastest << " m/s at the most, " << kick << " m/s more from one step to the next\n";
    expect(fastest > 0.4f && fastest < 0.81f && kick < 0.4f, "A crouch in jumps is felt as one even, slower way.");
    expect(std::abs(lastSpeed) < 0.001f, "It comes to rest with the head.");
}

void takesTheGamesTime()
{
    double last = 10;
    expect(takeTime(last, 10) == 0 && last == 10, "No time passes through a pause.");
    expect(std::abs(takeTime(last, 10.0 + 1.0 / 60) - 1.0f / 60) < 1e-6f, "A frame takes its own time.");
    // Slow motion: frames of less than a step each.
    float taken = 0;
    const double from = last;
    for (int i = 1; i <= 100; ++i) taken += takeTime(last, from + 0.001 * i);
    expect(std::abs(taken - 0.1f) < 1.0f / 360 + 1e-4f, "Slow motion loses none of it.");
    expect(takeTime(last, 1) == 0 && last == 1, "A clock that starts again is followed.");
}

int main()
{
    try
    {
        fallsUnderGravity();
        skinsRootsWithJointMatrices();
        swaysWithTheHead();
        turnsWithTheHead();
        collidesWithConvexHull();
        feelsTheHeadsWayEvenly();
        takesTheGamesTime();
    }
    catch (const std::exception& error)
    {
        std::cerr << "strand_hair_simulation_tests: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
