#pragma once

#include "features/strand_hair/groom.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>

// Jolt hair simulation for an extracted groom: the card/head mesh is the scalp proxy, roots attach to
// it by skin weight, and the strands step with gravity and optional convex collision shapes.
namespace phantom_fx::strand_hair
{
using Matrix = std::array<float, 16>; // Row-major; translation at 3, 7, 11.

struct SkinWeight
{
    std::uint32_t joint{};
    float weight{};
};

// The mesh roots attach to, in bind pose, with four joint weights per vertex.
struct ScalpMesh
{
    std::span<const Vec3> positions;
    std::span<const std::uint32_t> indices;
    std::span<const std::array<SkinWeight, 4>> weights;
    std::uint32_t joints{};
};

struct SimulationSettings
{
    float simulationStrandsFraction{0.1f};
    float hairRadius{0.001f};
    float gravity{9.81f};
    float bendCompliance{1e-4f}; // Stiffer (1e-7), a strand does not visibly move
    float stretchCompliance{1e-8f};
    // The pull back to the groomed shape, a 1/360 s step, at the root and the tip: a spring of 360 x its root, in radians a second.
    float rootPose{0.2f};
    float tipPose{0.04f};
    // The groom already hangs as the game's artists shaped it, so little more gravity is wanted.
    float gravityFactor{0.15f};
    // Enough that the tip hardly swings past its rest: at 45 it swings back as far as it trailed, and the hair wobbles.
    float damping{90.0f};
    float maxDeltaTime{1.0f / 30.0f};
    bool enableCollision{true};
    bool enableLra{true};
};

// A convex collision shape; its transform is row-major, translation at 3, 7, 11.
struct Collider
{
    std::span<const Vec3> points;
    Matrix transform{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

class Simulation
{
public:
    Simulation(const Groom& groom, const ScalpMesh& scalp, const SimulationSettings& settings = {});
    ~Simulation();
    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;
    Simulation(Simulation&&) noexcept;
    Simulation& operator=(Simulation&&) noexcept;

    // The head's place in the world, rigid: where the strands start after a teleport and the space of localPoints. The
    // joint matrices are what moves them.
    void setWorldTransform(const Matrix& headToWorld);
    void teleport() noexcept;
    // Everything but the share of simulated strands.
    void setMaterial(const SimulationSettings& settings);
    void addCollider(const Collider& collider);
    // Joint matrices are row-major bind-pose-to-world skinning transforms, one per ScalpMesh::joints; empty means identity.
    void update(float deltaTime, std::span<const Matrix> jointMatrices = {});
    // The strands in the world, and their points in the head's space.
    const Groom& snapshot() const noexcept;
    std::span<const Vec3> localPoints() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
