#include "features/terrain_parallax/trail_stamp.hpp"

#include <algorithm>
#include <cmath>

namespace phantom_fx::terrain_parallax
{
namespace
{
constexpr int Size = static_cast<int>(TrailSize);
constexpr float TexelsPerMetre = static_cast<float>(TrailSize) / TrailMetres;
constexpr float RimWidth = 0.1f; // How far past a contact its rim reaches
constexpr float LeastChange = 0.0005f; // Smaller changes are not worth an upload

int texelOf(float world, float centre) noexcept
{
    return static_cast<int>(std::floor((world - centre) * TexelsPerMetre + 0.5f * static_cast<float>(Size)));
}

float worldOf(int texel, float centre) noexcept
{
    return centre + (static_cast<float>(texel) + 0.5f - 0.5f * static_cast<float>(Size)) / TexelsPerMetre;
}

std::size_t wrapped(int texel) noexcept
{
    return static_cast<std::size_t>(((texel % Size) + Size) % Size);
}

void widen(TrailBounds& bounds, int x, int z) noexcept
{
    if (x < 0 || x >= Size || z < 0 || z >= Size) bounds.full = true;
    if (bounds.full) return;

    if (bounds.left == bounds.right) bounds = {x, z, x + 1, z + 1};
    else
        bounds = {std::min(bounds.left, x), std::min(bounds.top, z), std::max(bounds.right, x + 1), std::max(bounds.bottom, z + 1)};
}

// A limb between two joints: how far its underside is below each, half its width, how deep its weight sinks, and how deep it drags
// whenever he is prone.
struct Limb
{
    Joint a{}, b{};
    float underA{}, underB{};
    float halfWidth{}, sink{}, drag{};
    bool isFoot{};
};
// Measured on Snake's skeleton, standing and prone (2027-01-02). Crawling, the game carries his torso and thighs some 15 cm over the
// ground: they only graze the sand.
constexpr Limb Limbs[]{
    {Joint::Neck, Joint::Hips, 0.23f, 0.18f, 0.21f, 0.05f, 0.02f},
    {Joint::LeftShoulder, Joint::LeftElbow, 0.1f, 0.05f, 0.065f, 0.04f},
    {Joint::RightShoulder, Joint::RightElbow, 0.1f, 0.05f, 0.065f, 0.04f},
    {Joint::LeftElbow, Joint::LeftHand, 0.05f, 0.035f, 0.055f, 0.04f},
    {Joint::RightElbow, Joint::RightHand, 0.05f, 0.035f, 0.055f, 0.04f},
    {Joint::LeftThigh, Joint::LeftKnee, 0.1f, 0.07f, 0.09f, 0.04f, 0.02f},
    {Joint::RightThigh, Joint::RightKnee, 0.1f, 0.07f, 0.09f, 0.04f, 0.02f},
    {Joint::LeftKnee, Joint::LeftAnkle, 0.07f, 0.07f, 0.06f, 0.035f},
    {Joint::RightKnee, Joint::RightAnkle, 0.07f, 0.07f, 0.06f, 0.035f},
    {Joint::LeftAnkle, Joint::LeftToe, 0.11f, 0.02f, 0.06f, 0.07f, 0.0f, true},
    {Joint::RightAnkle, Joint::RightToe, 0.11f, 0.02f, 0.06f, 0.07f, 0.0f, true},
};
constexpr float ProneChest = 0.5f; // With the chest lower than this the feet drag: a crawl keeps it under 0.38 m, a squat over 0.63
// A planted toe moves slower than this share of the body, or this many metres a second; a swinging one passes the body, in slow
// motion too.
constexpr float PlantedShare = 0.35f, PlantedSpeed = 0.15f;
constexpr float Jump = 2.5f; // Further in one frame is a warp or a cut
constexpr float FurthestBelow = 0.3f; // Deeper under the ground than this, the ground is not where it was taken to be
// Measured on the horse, standing and galloping (2027-01-02): a planted hoof's joint is at most 0.28 m up, the origin of a rider's
// model 1.35 to 1.46 m over the horse's and 0.45 m beside it.
// A planted hoof slips up to half the body's way, a swinging one passes 0.8 of it.
constexpr float HoofHeight = 0.3f, HoofHalfWidth = 0.08f, HoofPress = 0.07f, HoofPlantedShare = 0.5f;
constexpr float HoofStep = 0.2f; // A planted hoof this far from its print has shuffled, and leaves another
constexpr float SaddleHeight = 0.8f, SaddleReach = 1.0f;

float distanceOf(const std::array<float, 3>& a, const std::array<float, 3>& b) noexcept
{
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}
}

bool pressTrail(std::vector<float>& depths, float centreX, float centreZ, const TrailContact& contact, TrailBounds& bounds) noexcept
{
    if (depths.size() != static_cast<std::size_t>(TrailSize) * TrailSize || !(contact.halfWidth > 0.0f)) return false;
    if (contact.pressA <= 0.0f && contact.pressB <= 0.0f) return false;

    const float reach = contact.halfWidth + RimWidth;
    const float alongX = contact.bx - contact.ax, alongZ = contact.bz - contact.az;
    const float lengthSquared = alongX * alongX + alongZ * alongZ;
    const int firstX = texelOf(std::min(contact.ax, contact.bx) - reach, centreX), lastX = texelOf(std::max(contact.ax, contact.bx) + reach, centreX);
    const int firstZ = texelOf(std::min(contact.az, contact.bz) - reach, centreZ), lastZ = texelOf(std::max(contact.az, contact.bz) + reach, centreZ);

    bool hasChanged = false;
    for (int tz = firstZ; tz <= lastZ; ++tz)
        for (int tx = firstX; tx <= lastX; ++tx)
        {
            const float x = worldOf(tx, centreX) - contact.ax, z = worldOf(tz, centreZ) - contact.az;
            const float t = lengthSquared > 1e-8f ? std::clamp((x * alongX + z * alongZ) / lengthSquared, 0.0f, 1.0f) : 0.0f;
            const float press = std::min(contact.pressA + (contact.pressB - contact.pressA) * t, TrailSink);
            const float distance = std::hypot(x - alongX * t, z - alongZ * t);
            if (press <= 0.0f || distance >= reach) continue;

            float& texel = depths[wrapped(tz) * TrailSize + wrapped(tx)];
            float value = texel;
            if (distance < contact.halfWidth)
            {
                const float across = distance / contact.halfWidth;
                value = std::max(value, press * std::sqrt(1.0f - across * across));
            }
            else if (value <= 0.0f) // Sand already pressed down keeps its shape
            {
                const float outside = (distance - contact.halfWidth - 0.04f) / 0.03f;
                value = std::min(value, -std::min(0.25f * press * std::exp(-outside * outside), TrailRise));
            }
            if (std::abs(value - texel) < LeastChange) continue;

            texel = value;
            widen(bounds, tx, tz);
            hasChanged = true;
        }

    return hasChanged;
}

void markPressed(const std::vector<float>& depths, const TrailBounds& bounds, std::vector<std::uint8_t>& cells) noexcept
{
    constexpr int CellTexels = TrailSize / PressedSize, Cells = PressedSize;
    if (depths.size() != static_cast<std::size_t>(TrailSize) * TrailSize || cells.size() != static_cast<std::size_t>(PressedSize) * PressedSize) return;

    const int left = bounds.full ? 0 : bounds.left / CellTexels, top = bounds.full ? 0 : bounds.top / CellTexels;
    const int right = bounds.full ? Cells - 1 : (bounds.right - 1) / CellTexels, bottom = bounds.full ? Cells - 1 : (bounds.bottom - 1) / CellTexels;
    for (int row = top; row <= bottom; ++row)
        for (int column = left; column <= right; ++column)
        {
            bool isPressed = false;
            for (int z = row * CellTexels; z < (row + 1) * CellTexels && !isPressed; ++z)
            {
                const auto line = depths.begin() + static_cast<std::ptrdiff_t>(z) * TrailSize + column * CellTexels;
                isPressed = std::any_of(line, line + CellTexels, [](float depth) { return depth != 0.0f; });
            }
            if (!isPressed) continue;

            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) cells[((row + dz + Cells) % Cells) * Cells + (column + dx + Cells) % Cells] = 255;
        }
}

void GroundSlope::restart(const std::array<float, 3>& root) noexcept
{
    from = root;
    riseX = riseZ = 0.0f;
}

void GroundSlope::walk(const std::array<float, 3>& root) noexcept
{
    const float dx = root[0] - from[0], dz = root[2] - from[2];
    const float walked = std::hypot(dx, dz);
    if (!(walked > 0.25f)) return;

    // Each stretch corrects the slope along its own direction.
    const float headingX = dx / walked, headingZ = dz / walked;
    const float rise = std::clamp((root[1] - from[1]) / walked, -0.8f, 0.8f);
    const float correction = 0.5f * (rise - (riseX * headingX + riseZ * headingZ));
    riseX += correction * headingX;
    riseZ += correction * headingZ;
    from = root;
}

float GroundSlope::heightOf(const std::array<float, 3>& point, const std::array<float, 3>& root) const noexcept
{
    return point[1] - root[1] - riseX * (point[0] - root[0]) - riseZ * (point[2] - root[2]);
}

bool isRiding(const BodyPose& rider, const HorsePose& horse) noexcept
{
    return std::hypot(rider.root[0] - horse.root[0], rider.root[2] - horse.root[2]) < SaddleReach && rider.root[1] - horse.root[1] > SaddleHeight;
}

std::vector<TrailContact> BodyTrail::update(const BodyPose& pose, float seconds)
{
    if (!hasLast || !(distanceOf(pose.root, last.root) <= Jump) || !(seconds > 0.0f))
    {
        hasLast = true;
        last = pose;
        sinceLast = 0.0f;
        slope.restart(pose.root);
        return {};
    }

    sinceLast += seconds;
    if (pose.animation == last.animation) return {};

    const float plantedReach = std::max(PlantedShare * distanceOf(pose.root, last.root), PlantedSpeed * sinceLast);

    slope.walk(pose.root);
    const auto at = [&](Joint joint) -> const std::array<float, 3>& { return pose.joints[static_cast<std::size_t>(joint)]; };
    const auto heightOf = [&](Joint joint) {
        return slope.heightOf(at(joint), pose.root);
    };
    const bool isProne = heightOf(Joint::Chest) < ProneChest;

    std::vector<TrailContact> contacts;
    for (const auto& limb : Limbs)
    {
        if (limb.isFoot && !isProne && distanceOf(at(limb.b), last.joints[static_cast<std::size_t>(limb.b)]) > plantedReach) continue;

        const float heightA = heightOf(limb.a), heightB = heightOf(limb.b);
        float pressA = limb.sink + limb.underA - heightA, pressB = limb.sink + limb.underB - heightB;
        if (isProne && limb.drag > 0.0f)
        {
            pressA = std::max(pressA, limb.drag);
            pressB = std::max(pressB, limb.drag);
        }
        if ((pressA <= 0.0f && pressB <= 0.0f) || std::min(heightA, heightB) < -FurthestBelow) continue;

        contacts.push_back({at(limb.a)[0], at(limb.a)[2], at(limb.b)[0], at(limb.b)[2], pressA, pressB, limb.halfWidth});
    }
    last = pose;
    sinceLast = 0.0f;

    return contacts;
}

std::vector<TrailContact> HorseTrail::update(const HorsePose& pose, float seconds)
{
    if (!hasLast || !(distanceOf(pose.root, last.root) <= Jump) || !(seconds > 0.0f))
    {
        hasLast = true;
        last = pose;
        sinceLast = 0.0f;
        prints = {};
        slope.restart(pose.root);
        return {};
    }

    sinceLast += seconds;
    if (pose.animation == last.animation) return {};

    const float plantedReach = std::max(HoofPlantedShare * distanceOf(pose.root, last.root), PlantedSpeed * sinceLast);
    slope.walk(pose.root);

    std::vector<TrailContact> contacts;
    for (std::size_t i = 0; i < pose.hooves.size(); ++i)
    {
        const auto& hoof = pose.hooves[i];
        if (distanceOf(hoof, last.hooves[i]) > plantedReach || std::abs(slope.heightOf(hoof, pose.root)) > HoofHeight)
        {
            prints[i].reset();
            continue;
        }
        if (prints[i] && distanceOf(*prints[i], hoof) < HoofStep) continue;

        prints[i] = hoof;
        contacts.push_back({hoof[0], hoof[2], hoof[0], hoof[2], HoofPress, HoofPress, HoofHalfWidth});
    }
    last = pose;
    sinceLast = 0.0f;

    return contacts;
}
}
