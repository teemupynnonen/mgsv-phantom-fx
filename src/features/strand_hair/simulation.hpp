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
    float hairRadius{-0.005f}; // Less than none: hair may sink this far into the colliders, which stand off the clothes they are made from
    float gravity{9.81f};
    float bendCompliance{1e-2f}; // Stiffer, the hair's own spring outweighs the pose's
    float stretchCompliance{1e-8f};
    // The pull back to the groomed shape, a 1/360 s step, at the root and the tip: a spring of 360 x its root, in radians a second.
    float rootPose{0.002f};
    float tipPose{0.0004f};
    // The groom already hangs as the game's artists shaped it, so little more gravity is wanted.
    float gravityFactor{0.05f};
    // Loose hair swings past its rest a time or two before it hangs still.
    float damping{6.0f};
    float maxDeltaTime{1.0f / 15.0f}; // Below 15 frames a second it falls behind
    bool enableCollision{true};
    bool enableLra{true};
};

// A convex collision shape; its transform is row-major, translation at 3, 7, 11.
struct Collider
{
    std::span<const Vec3> points;
    Matrix transform{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

// The time from `last` to `now` in whole steps of the simulation, in seconds, and `last` moved on by as much: what is left over
// counts next time, or slow motion would lose it. None while the time stands still, or when it started again.
float takeTime(double& last, double now) noexcept;

// The head's way as the hair feels it. The game poses him less often than it draws, so his head stands still for a step or two and
// then jumps, each a kick to the hair; and a crouch drops it faster than hair should be thrown.
class FeltHead
{
public:
    void reset(const Matrix& head, const Vec3& middle) noexcept;
    // What takes places about the head, `head` among them, to where the hair feels them `deltaTime` seconds on; rigid.
    Matrix step(const Matrix& head, const Vec3& middle, float deltaTime) noexcept;

private:
    std::array<Matrix, 2> eased{}; // One after the other, for its speed to be even too; placed at the hair's middle
    float unfelt{};                // Metres of height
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
    // False when its points span no solid.
    bool addCollider(const Collider& collider);
    void clearColliders();
    // Where the colliders are after the next update, in the order they were added; through it they move there.
    void moveColliders(std::span<const Matrix> transforms);
    // Moves the strands' points, in the head's space, out of the colliders as the last update left them; roots stay.
    // Returns how many it moved.
    std::size_t pushOut(std::span<Vec3> points, std::span<const Strand> strands) const;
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
