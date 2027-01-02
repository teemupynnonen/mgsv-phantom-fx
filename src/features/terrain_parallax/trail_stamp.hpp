#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace phantom_fx::terrain_parallax
{
// The sand's trail heightfield (trail_stamp.cpp): a wrapped square of the world around a centre, in metres below the
// ground's top: positive pushed down into the sand, negative a raised rim, zero untouched. The shader reads it as an
// R32_FLOAT texture.
inline constexpr std::uint32_t TrailSize = 2048;
inline constexpr float TrailMetres = 64.0f;
inline constexpr float TrailSink = 0.12f; // Most a contact pushes the ground down
inline constexpr float TrailRise = 0.05f; // Most a rim stands above it

// A limb lying in the sand: from a to b, `pressA` and `pressB` metres deep at its ends (negative: above the sand).
struct TrailContact
{
    float ax{}, az{}, bx{}, bz{};
    float pressA{}, pressB{};
    float halfWidth{};
};

// The texels a contact changed, `right` and `bottom` exclusive; `full` when it crossed the buffer's wrapped edge, so some texels on
// both sides changed.
struct TrailBounds
{
    int left{}, top{}, right{}, bottom{};
    bool full{};
};

// Presses `contact` into the field, wrapping around its edges, and widens `bounds` to the texels it changed. The sand keeps the
// deepest press, so a body lying still digs no further. False when nothing changed.
bool pressTrail(std::vector<float>& depths, float centreX, float centreZ, const TrailContact& contact, TrailBounds& bounds) noexcept;

// Where the sand holds tracks: a texel each 25 cm of the trail's square, wrapped as it is.
inline constexpr std::uint32_t PressedSize = 256;
// Marks (255) each cell of `bounds` that holds a track, and its neighbours, so a track is never nearer than 25 cm to an unmarked
// cell. Cells are only ever added.
void markPressed(const std::vector<float>& depths, const TrailBounds& bounds, std::vector<std::uint8_t>& cells) noexcept;

// The joints of a human skeleton that reach the ground, in the world.
enum class Joint : std::uint8_t
{
    Hips,
    Chest,
    LeftElbow,
    LeftHand,
    RightElbow,
    RightHand,
    LeftThigh,
    LeftKnee,
    LeftAnkle,
    LeftToe,
    RightThigh,
    RightKnee,
    RightAnkle,
    RightToe,
    Neck,
    LeftShoulder,
    RightShoulder,
    Count,
};
inline constexpr std::size_t JointCount = static_cast<std::size_t>(Joint::Count);

struct BodyPose
{
    std::array<float, 3> root{}; // The model's origin, on the ground
    std::array<std::array<float, 3>, JointCount> joints{};
    std::uint32_t animation{}; // Changes with the pose: between poses the game only slides the model along, feet and all
};

struct HorsePose
{
    std::array<float, 3> root{}; // The model's origin, on the ground
    std::array<std::array<float, 3>, 4> hooves{};
    std::uint32_t animation{}; // As BodyPose's
};

// Whether `rider` sits on `horse`: his model's origin is then at the saddle, not on the ground.
bool isRiding(const BodyPose& rider, const HorsePose& horse) noexcept;

// The slope of the ground a model's origin walks on, learnt from its path.
class GroundSlope
{
public:
    void restart(const std::array<float, 3>& root) noexcept;
    void walk(const std::array<float, 3>& root) noexcept;
    // How high `point` is over the ground through `root`.
    float heightOf(const std::array<float, 3>& point, const std::array<float, 3>& root) const noexcept;

private:
    std::array<float, 3> from{};
    float riseX{}, riseZ{}; // A metre
};

// Turns a body's pose each frame into the limbs that press the sand.
class BodyTrail
{
public:
    // `seconds` since the last call.
    std::vector<TrailContact> update(const BodyPose& pose, float seconds);

private:
    bool hasLast{};
    BodyPose last{};
    float sinceLast{}; // Seconds since the animation last moved
    GroundSlope slope;
};

// Turns a horse's pose each frame into the hooves that press the sand.
class HorseTrail
{
public:
    // `seconds` since the last call.
    std::vector<TrailContact> update(const HorsePose& pose, float seconds);

private:
    bool hasLast{};
    HorsePose last{};
    std::array<std::optional<std::array<float, 3>>, 4> prints{}; // Where each planted hoof came down
    float sinceLast{}; // Seconds since the animation last moved
    GroundSlope slope;
};
}
