// Jolt hair simulation; simulation.hpp describes it.
#include "features/strand_hair/simulation.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Compute/CPU/ComputeSystemCPU.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/Memory.h>
#include <Jolt/Core/Result.h>
#include <Jolt/Math/Mat44.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Hair/Hair.h>
#include <Jolt/Physics/Hair/HairSettings.h>
#include <Jolt/Physics/Hair/HairShaders.h>
#include <Jolt/Physics/Hair/RegisterHair.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Shaders/HairWrapper.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <execution>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace phantom_fx::strand_hair
{
namespace
{
namespace J = JPH;

class BroadPhaseLayerMap final : public J::BroadPhaseLayerInterface
{
public:
    J::uint GetNumBroadPhaseLayers() const override { return 1; }
    J::BroadPhaseLayer GetBroadPhaseLayer(J::ObjectLayer) const override { return J::BroadPhaseLayer(0); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(J::BroadPhaseLayer) const override { return "hair"; }
#endif
};

class ObjectVsBroadPhaseLayerFilter final : public J::ObjectVsBroadPhaseLayerFilter
{
public:
    bool ShouldCollide(J::ObjectLayer, J::BroadPhaseLayer) const override { return true; }
};

class ObjectLayerPairFilter final : public J::ObjectLayerPairFilter
{
public:
    bool ShouldCollide(J::ObjectLayer, J::ObjectLayer) const override { return true; }
};

void initializeJolt()
{
    static std::once_flag once;
    std::call_once(once, [] {
        J::RegisterDefaultAllocator();
        J::Factory::sInstance = new J::Factory();
        J::RegisterTypes();
        J::RegisterHair();
    });
}

J::Mat44 toJolt(const Matrix& matrix)
{
    return J::Mat44(
        J::Vec4(matrix[0], matrix[4], matrix[8], 0),
        J::Vec4(matrix[1], matrix[5], matrix[9], 0),
        J::Vec4(matrix[2], matrix[6], matrix[10], 0),
        J::Vec4(matrix[3], matrix[7], matrix[11], 1));
}

J::Quat rotationOf(const J::Mat44& matrix)
{
    const J::Quat rotation = matrix.GetQuaternion();
    return rotation.Normalized();
}
}

constexpr float ColliderBounds = 1000.0f; // Metres
constexpr float EasedPoints = 3.0f;

struct Simulation::Impl
{
    Groom groom;
    SimulationSettings settings;
    J::Ref<J::ComputeSystem> computeSystem;
    J::Ref<J::ComputeQueue> computeQueue;
    J::HairShaders hairShaders;
    J::Ref<J::HairSettings> hairSettings;
    J::Hair* hair{};
    J::PhysicsSystem physicsSystem;
    BroadPhaseLayerMap broadPhaseLayers;
    ObjectVsBroadPhaseLayerFilter objectVsBroadPhaseLayer;
    ObjectLayerPairFilter objectLayerPair;
    // The hair's space stays where the head last teleported to. Jolt applies a moved hair as one jump a frame, which its
    // constraints turn into a kick; the joints' motion it spreads over the substeps, so the head's all goes through them.
    J::Mat44 headWorld = J::Mat44::sIdentity(), hairWorld = J::Mat44::sIdentity();
    std::vector<Vec3> local;
    bool teleport{true};
    struct Placed
    {
        J::BodyID body;
        J::RefConst<J::ConvexHullShape> shape;
        J::Mat44 transform;
        bool isNew{true}; // Not in its place yet
    };
    std::vector<Placed> colliders;

    Impl(const Groom& inputGroom, const ScalpMesh& scalp, const SimulationSettings& inputSettings) : groom(inputGroom), settings(inputSettings)
    {
        initializeJolt();

        const auto computeResult = J::CreateComputeSystemCPU();
        if (computeResult.HasError()) throw std::runtime_error("Jolt CPU compute is unavailable: " + std::string(computeResult.GetError().c_str()));
        computeSystem = computeResult.Get();
        J::HairRegisterShaders(static_cast<J::ComputeSystemCPU*>(computeSystem.GetPtr()));
        hairShaders.Init(computeSystem);
        if (!hairShaders.AllValid()) throw std::runtime_error("Jolt hair compute shaders did not load.");
        const auto queueResult = computeSystem->CreateComputeQueue();
        if (queueResult.HasError()) throw std::runtime_error("Jolt compute queue is unavailable: " + std::string(queueResult.GetError().c_str()));
        computeQueue = queueResult.Get();

        physicsSystem.Init(32, 0, 64, 64, broadPhaseLayers, objectVsBroadPhaseLayer, objectLayerPair);
        physicsSystem.SetGravity(J::Vec3(0, -settings.gravity, 0));

        if (groom.points.empty() || groom.strands.empty()) throw std::runtime_error("Jolt hair needs at least one strand.");

        hairSettings = new J::HairSettings;
        hairSettings->mMaxDeltaTime = settings.maxDeltaTime;
        hairSettings->mMaterials.push_back(makeMaterial());
        hairSettings->mInitialGravity = J::Vec3(0, -settings.gravity, 0);
        buildScalp(scalp);
        buildStrands(groom);
        local = groom.points;

        float maxDistSq = 0;
        hairSettings->Init(maxDistSq);
        // Jolt looks for colliders in these bounds, in the hair's space, which the head leaves.
        hairSettings->mSimulationBounds = J::AABox(J::Vec3::sReplicate(-ColliderBounds), J::Vec3::sReplicate(ColliderBounds));
        hairSettings->InitCompute(computeSystem);
        hair = new J::Hair(hairSettings, J::RVec3(0, 0, 0), J::Quat::sIdentity(), 0);
        hair->Init(computeSystem);
    }

    ~Impl()
    {
        delete hair;
    }

    J::HairSettings::Material makeMaterial() const
    {
        J::HairSettings::Material material;
        material.mEnableCollision = settings.enableCollision;
        material.mEnableLRA = settings.enableLra;
        material.mBendCompliance = settings.bendCompliance;
        material.mStretchCompliance = settings.stretchCompliance;
        material.mGravityFactor = J::HairSettings::Gradient(settings.gravityFactor, settings.gravityFactor);
        material.mGlobalPose = J::HairSettings::Gradient(settings.rootPose, settings.tipPose);
        // The pose turns with the scalp, as the hair's space does not turn with the head.
        material.mSkinGlobalPose = J::HairSettings::Gradient(1.0f, 1.0f);
        // Its velocity grid covers the hair's space alone, which the head leaves.
        material.mGridVelocityFactor = J::HairSettings::Gradient(0.0f, 0.0f);
        material.mLinearDamping = settings.damping;
        material.mAngularDamping = settings.damping;
        material.mHairRadius = J::HairSettings::Gradient(settings.hairRadius, settings.hairRadius);
        material.mSimulationStrandsFraction = std::clamp(settings.simulationStrandsFraction, 0.0f, 1.0f);
        return material;
    }

    void buildScalp(const ScalpMesh& scalp)
    {
        hairSettings->mScalpVertices.resize(static_cast<J::uint>(scalp.positions.size()));
        for (std::size_t i = 0; i < scalp.positions.size(); ++i)
        {
            const Vec3& p = scalp.positions[i];
            hairSettings->mScalpVertices[static_cast<J::uint>(i)] = J::Float3(p[0], p[1], p[2]);
        }

        for (std::size_t i = 0; i + 2 < scalp.indices.size(); i += 3)
        {
            const std::uint32_t a = scalp.indices[i], b = scalp.indices[i + 1], c = scalp.indices[i + 2];
            if (a < scalp.positions.size() && b < scalp.positions.size() && c < scalp.positions.size())
                hairSettings->mScalpTriangles.push_back(J::IndexedTriangleNoMaterial(a, b, c));
        }

        const J::uint jointCount = std::max(1u, scalp.joints);
        hairSettings->mScalpInverseBindPose.resize(jointCount);
        for (J::uint i = 0; i < jointCount; ++i) hairSettings->mScalpInverseBindPose[i] = J::Mat44::sIdentity();

        hairSettings->mScalpNumSkinWeightsPerVertex = 4;
        hairSettings->mScalpSkinWeights.resize(static_cast<J::uint>(scalp.positions.size()) * 4);
        for (std::size_t i = 0; i < scalp.positions.size(); ++i)
        {
            bool hasWeight = false;
            for (std::uint32_t k = 0; k < 4; ++k)
            {
                J::HairSettings::SkinWeight& weight = hairSettings->mScalpSkinWeights[static_cast<J::uint>(i) * 4 + k];
                weight.mJointIdx = 0;
                weight.mWeight = 0;
                if (i < scalp.weights.size())
                {
                    const SkinWeight& source = scalp.weights[i][k];
                    if (source.weight > 0 && source.joint < jointCount)
                    {
                        weight.mJointIdx = source.joint;
                        weight.mWeight = source.weight;
                        hasWeight = true;
                    }
                }
            }
            if (!hasWeight) hairSettings->mScalpSkinWeights[static_cast<J::uint>(i) * 4].mWeight = 1.0f;
        }
    }

    void buildStrands(const Groom& source)
    {
        J::Array<J::HairSettings::SVertex> vertices;
        J::Array<J::HairSettings::SStrand> strands;
        vertices.reserve(static_cast<J::uint>(source.points.size()));
        strands.reserve(static_cast<J::uint>(source.strands.size()));
        for (const Strand& strand : source.strands)
        {
            if (strand.pointCount < 2 || std::size_t{strand.firstPoint} + strand.pointCount > source.points.size()) continue;
            const J::uint32 start = static_cast<J::uint>(vertices.size());
            for (std::uint32_t i = 0; i < strand.pointCount; ++i)
            {
                const Vec3& p = source.points[strand.firstPoint + i];
                vertices.push_back(J::HairSettings::SVertex(J::Float3(p[0], p[1], p[2]), i == 0 ? 0.0f : 1.0f));
            }
            strands.push_back(J::HairSettings::SStrand(start, static_cast<J::uint>(vertices.size()), 0));
        }
        hairSettings->InitRenderAndSimulationStrands(vertices, strands);
    }

    void update(float deltaTime)
    {
        if (!hair) return;
        const float dt = std::clamp(deltaTime, 0.0f, settings.maxDeltaTime);
        if (teleport) hairWorld = headWorld;
        const J::Mat44 jointToHair = hairWorld.InversedRotationTranslation();
        // mScalpInverseBindPose is identity: callers supply skinning matrices (bind pose to posed model space).
        std::vector<J::Mat44> jointMatrices(hairSettings->mScalpInverseBindPose.size(), J::Mat44::sIdentity());
        if (!lastJointMatrices.empty())
        {
            const std::size_t count = std::min(jointMatrices.size(), lastJointMatrices.size());
            for (std::size_t i = 0; i < count; ++i) jointMatrices[i] = toJolt(lastJointMatrices[i]);
        }

        hair->SetPosition(J::RVec3(hairWorld.GetTranslation()));
        hair->SetRotation(rotationOf(hairWorld));
        auto& bodies = physicsSystem.GetBodyInterface();
        for (Placed& collider : colliders)
        {
            const J::RVec3 position(collider.transform.GetTranslation());
            // Jolt takes a collider where it was and moves it by its speed.
            if (teleport || collider.isNew || dt <= 0) bodies.SetPositionAndRotation(collider.body, position, rotationOf(collider.transform), J::EActivation::DontActivate);
            else bodies.MoveKinematic(collider.body, position, rotationOf(collider.transform), dt);
            collider.isNew = false;
        }
        if (teleport)
        {
            for (const Placed& collider : colliders) bodies.SetLinearAndAngularVelocity(collider.body, J::Vec3::sZero(), J::Vec3::sZero());
            hair->OnTeleported();
            teleport = false;
        }
        hair->Update(dt, jointToHair, jointMatrices.data(), physicsSystem, hairShaders, computeSystem, computeQueue);
        computeQueue->ExecuteAndWait();
        for (const Placed& collider : colliders)
            bodies.SetPositionAndRotation(collider.body, J::RVec3(collider.transform.GetTranslation()), rotationOf(collider.transform), J::EActivation::DontActivate);
        hair->ReadBackGPUState(computeQueue);
        hair->LockReadBackBuffers();
        const J::Float3* positions = hair->GetRenderPositions();
        const std::size_t count = std::min(groom.points.size(), hairSettings->mRenderVertices.size());
        const J::Mat44 worldToHead = headWorld.InversedRotationTranslation();
        for (std::size_t i = 0; i < count; ++i)
        {
            const J::Vec3 world = hairWorld * J::Vec3(positions[i]);
            const J::Vec3 inHead = worldToHead * world;
            local[i] = {inHead.GetX(), inHead.GetY(), inHead.GetZ()};
            groom.points[i] = {world.GetX(), world.GetY(), world.GetZ()};
        }
        hair->UnlockReadBackBuffers();
    }

    std::vector<Matrix> lastJointMatrices;

    void setJointMatrices(std::span<const Matrix> matrices)
    {
        lastJointMatrices.assign(matrices.begin(), matrices.end());
    }

    bool addCollider(const Collider& collider)
    {
        if (collider.points.size() < 4) return false;
        J::Array<J::Vec3> points;
        points.reserve(static_cast<J::uint>(collider.points.size()));
        for (const Vec3& p : collider.points) points.push_back(J::Vec3(p[0], p[1], p[2]));
        J::ConvexHullShapeSettings shape(points, 0.0f);
        const J::ShapeSettings::ShapeResult shapeResult = shape.Create();
        if (shapeResult.HasError()) return false;
        const J::Mat44 transform = toJolt(collider.transform);
        J::BodyCreationSettings body(shapeResult.Get().GetPtr(), J::RVec3(transform.GetTranslation()), rotationOf(transform), J::EMotionType::Kinematic, 1);
        body.mCollisionGroup.SetGroupID(0);
        const J::BodyID id = physicsSystem.GetBodyInterface().CreateAndAddBody(body, J::EActivation::DontActivate);
        if (id.IsInvalid()) return false;
        colliders.push_back({id, static_cast<const J::ConvexHullShape*>(shapeResult.Get().GetPtr()), transform});
        return true;
    }

    void clearColliders()
    {
        auto& bodies = physicsSystem.GetBodyInterface();
        for (const Placed& collider : colliders)
        {
            bodies.RemoveBody(collider.body);
            bodies.DestroyBody(collider.body);
        }
        colliders.clear();
    }

    std::size_t pushOut(std::span<Vec3> points, std::span<const Strand> strands) const
    {
        struct Solid
        {
            J::Vec3 middle;
            float reach{};
            std::vector<J::Plane> planes;
        };
        std::vector<Solid> solids;
        const J::Mat44 worldToHead = headWorld.InversedRotationTranslation();
        for (const Placed& collider : colliders)
        {
            const J::Mat44 toHead = worldToHead * J::Mat44::sRotationTranslation(rotationOf(collider.transform), collider.transform.GetTranslation())
                * J::Mat44::sTranslation(collider.shape->GetCenterOfMass());
            const J::AABox bounds = collider.shape->GetLocalBounds();
            Solid solid{toHead * bounds.GetCenter(), bounds.GetExtent().Length(), {}};
            for (const J::Plane& plane : collider.shape->GetPlanes()) solid.planes.push_back(plane.GetTransformed(toHead));
            solids.push_back(std::move(solid));
        }
        if (solids.empty()) return 0;

        std::atomic<std::size_t> moved{};
        const float sinks = -settings.hairRadius;
        std::for_each(std::execution::par, strands.begin(), strands.end(), [&](const Strand& strand) {
            for (std::uint32_t i = 1; i < strand.pointCount; ++i)
            {
                Vec3& point = points[strand.firstPoint + i];
                J::Vec3 p(point[0], point[1], point[2]);
                float deepest = sinks;
                J::Vec3 out = J::Vec3::sZero();
                for (const Solid& solid : solids)
                {
                    if ((p - solid.middle).LengthSq() > solid.reach * solid.reach) continue;
                    float depth = 1e6f;
                    J::Vec3 normal = J::Vec3::sZero();
                    for (const J::Plane& plane : solid.planes)
                    {
                        const float behind = -plane.SignedDistance(p);
                        if (behind >= depth) continue;
                        depth = behind;
                        normal = plane.GetNormal();
                        if (depth <= deepest) break;
                    }
                    if (depth <= deepest) continue;
                    deepest = depth;
                    out = normal;
                }
                if (deepest <= sinks) continue;
                moved.fetch_add(1, std::memory_order_relaxed);
                // Eased in from the root, which stays.
                p += out * ((deepest - sinks) * std::min(1.0f, static_cast<float>(i) / EasedPoints));
                point = {p.GetX(), p.GetY(), p.GetZ()};
            }
        });
        return moved;
    }
};

float takeTime(double& last, double now) noexcept
{
    constexpr double Step = 1.0 / J::HairSettings::cDefaultIterationsPerSecond;
    if (now < last) last = now;
    const double taken = std::floor((now - last) / Step + 1e-6) * Step;
    last += taken;
    return static_cast<float>(taken);
}

namespace
{
// The head's axes, each a metre long, and where the hair's middle is.
Matrix placeOf(const Matrix& head, const Vec3& middle) noexcept
{
    const float scale = std::max(std::hypot(head[0], head[4], head[8]), 1e-6f);
    Matrix place{};
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 3; ++c) place[r * 4 + c] = head[r * 4 + c] / scale;
        place[r * 4 + 3] = head[r * 4] * middle[0] + head[r * 4 + 1] * middle[1] + head[r * 4 + 2] * middle[2] + head[r * 4 + 3];
    }
    place[15] = 1;
    return place;
}

// Its axes square to each other again, after a blend.
void square(Matrix& place) noexcept
{
    J::Vec3 x(place[0], place[4], place[8]), y(place[1], place[5], place[9]);
    x = x.NormalizedOr(J::Vec3::sAxisX());
    y = (y - x * x.Dot(y)).NormalizedOr(x.GetNormalizedPerpendicular());
    const J::Vec3 z = x.Cross(y);
    for (int r = 0; r < 3; ++r)
    {
        place[r * 4] = x[r];
        place[r * 4 + 1] = y[r];
        place[r * 4 + 2] = z[r];
    }
}
}

void FeltHead::reset(const Matrix& head, const Vec3& middle) noexcept
{
    eased.fill(placeOf(head, middle));
    unfelt = 0;
}

Matrix FeltHead::step(const Matrix& head, const Vec3& middle, float deltaTime) noexcept
{
    constexpr float EaseSeconds = 0.03f; // Of each of the two; the game's poses are 1/30 s apart
    constexpr float MostRise = 0.8f;     // Metres a second up or down, neared but never passed: a run's bob stays below
    const Matrix now = placeOf(head, middle);
    const float taken = 1 - std::exp(-deltaTime / EaseSeconds), before = eased[0][7];
    const auto ease = [&](Matrix& place, const Matrix& towards) {
        for (int i = 0; i < 12; ++i) place[i] += (towards[i] - place[i]) * taken;
        square(place);
    };
    ease(eased[0], now);
    if (const float risen = eased[0][7] - before, most = MostRise * deltaTime; most > 0) unfelt += risen - risen * most / std::hypot(risen, most);
    Matrix slowed = eased[0];
    slowed[7] -= unfelt;
    ease(eased[1], slowed);

    Matrix moves{};
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k) moves[r * 4 + c] += eased[1][r * 4 + k] * now[c * 4 + k];
        moves[r * 4 + 3] = eased[1][r * 4 + 3];
        for (int k = 0; k < 3; ++k) moves[r * 4 + 3] -= moves[r * 4 + k] * now[k * 4 + 3];
    }
    moves[15] = 1;
    return moves;
}

Simulation::Simulation(const Groom& groom, const ScalpMesh& scalp, const SimulationSettings& settings) : impl(std::make_unique<Impl>(groom, scalp, settings)) {}
Simulation::~Simulation() = default;
Simulation::Simulation(Simulation&&) noexcept = default;
Simulation& Simulation::operator=(Simulation&&) noexcept = default;

void Simulation::setWorldTransform(const Matrix& headToWorld)
{
    const J::Mat44 matrix = toJolt(headToWorld);
    impl->headWorld = J::Mat44::sRotationTranslation(rotationOf(matrix), matrix.GetTranslation());
}

void Simulation::teleport() noexcept
{
    impl->teleport = true;
}

void Simulation::setMaterial(const SimulationSettings& settings)
{
    impl->settings = settings;
    impl->hairSettings->mMaterials[0] = impl->makeMaterial();
}

bool Simulation::addCollider(const Collider& collider)
{
    return impl->addCollider(collider);
}

void Simulation::clearColliders()
{
    impl->clearColliders();
}

void Simulation::moveColliders(std::span<const Matrix> transforms)
{
    for (std::size_t i = 0; i < std::min(transforms.size(), impl->colliders.size()); ++i) impl->colliders[i].transform = toJolt(transforms[i]);
}

std::size_t Simulation::pushOut(std::span<Vec3> points, std::span<const Strand> strands) const
{
    return impl->pushOut(points, strands);
}

void Simulation::update(float deltaTime, std::span<const Matrix> jointMatrices)
{
    if (!jointMatrices.empty()) impl->setJointMatrices(jointMatrices);
    impl->update(deltaTime);
}

const Groom& Simulation::snapshot() const noexcept
{
    return impl->groom;
}

std::span<const Vec3> Simulation::localPoints() const noexcept
{
    return impl->local;
}
}
