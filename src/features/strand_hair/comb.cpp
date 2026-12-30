#include "features/strand_hair/comb.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace phantom_fx::strand_hair
{
namespace
{
constexpr int Steps = 48;

Vec3 plus(const Vec3& a, const Vec3& b) noexcept { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec3 minus(const Vec3& a, const Vec3& b) noexcept { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3 scaled(const Vec3& a, float by) noexcept { return {a[0] * by, a[1] * by, a[2] * by}; }
Vec3 between(const Vec3& a, const Vec3& b, float t) noexcept { return plus(scaled(a, 1 - t), scaled(b, t)); }
float dot(const Vec3& a, const Vec3& b) noexcept { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float length(const Vec3& a) noexcept { return std::sqrt(dot(a, a)); }
Vec3 cross(const Vec3& a, const Vec3& b) noexcept { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }

Vec3 normalized(const Vec3& a, const Vec3& otherwise) noexcept
{
    const float far = length(a);
    return far > 1e-9f ? scaled(a, 1 / far) : otherwise;
}

float smooth(float t) noexcept
{
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

std::uint64_t mixed(std::uint64_t value) noexcept
{
    value += 0x9E3779B97F4A7C15ull;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
}

float unitRandom(std::uint64_t& state) noexcept
{
    state = mixed(state);
    return static_cast<float>(state >> 40) / 16777216.0f;
}

// How far out the scalp lies in each direction from the middle, smoothed: by longitude about the vertical, and by latitude.
class Scalp
{
public:
    Scalp(const Groom& sites, const Vec3& from) : middle(from)
    {
        std::vector<float> sums(Cells), counts(Cells);
        for (const Strand& site : sites.strands)
        {
            const Vec3 out = minus(sites.points[site.firstPoint], middle);
            const auto [across, down] = placeOf(out);
            const auto cell = static_cast<std::size_t>(std::min(static_cast<int>(down), Tall - 1)) * Wide + static_cast<std::size_t>(across) % Wide;
            sums[cell] += length(out);
            ++counts[cell];
        }
        // Where no hair grows it goes on as what is nearest.
        auto farSums = sums, farCounts = counts;
        blur(sums, 3);
        blur(counts, 3);
        blur(farSums, 120);
        blur(farCounts, 120);
        for (std::size_t i = 0; i < Cells; ++i) reaches[i] = (sums[i] + 1e-4f * farSums[i] + 1e-12f) / (counts[i] + 1e-4f * farCounts[i] + 1e-11f);
    }

    float heightOf(const Vec3& p) const noexcept
    {
        const Vec3 out = minus(p, middle);
        auto [across, down] = placeOf(out);
        across += Wide - 0.5f;
        down = std::clamp(down - 0.5f, 0.0f, Tall - 1.001f);
        const int x = static_cast<int>(across), y = static_cast<int>(down);
        const float u = across - static_cast<float>(x), v = down - static_cast<float>(y);
        const auto at = [&](int cx, int cy) { return reaches[static_cast<std::size_t>(cy) * Wide + static_cast<std::size_t>(cx % Wide)]; };
        return length(out) - ((at(x, y) * (1 - u) + at(x + 1, y) * u) * (1 - v) + (at(x, y + 1) * (1 - u) + at(x + 1, y + 1) * u) * v);
    }

    Vec3 normalAt(const Vec3& p) const noexcept
    {
        constexpr float Apart = 0.004f;
        Vec3 slope{};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            Vec3 ahead = p, behind = p;
            ahead[axis] += Apart;
            behind[axis] -= Apart;
            slope[axis] = heightOf(ahead) - heightOf(behind);
        }
        return normalized(slope, {0, 1, 0});
    }

private:
    static constexpr int Wide = 96, Tall = 48;
    static constexpr std::size_t Cells = static_cast<std::size_t>(Wide) * Tall;

    static std::pair<float, float> placeOf(const Vec3& out) noexcept
    {
        const Vec3 way = normalized(out, {0, 1, 0});
        const float turn = std::atan2(way[0], way[2]) / (2 * std::numbers::pi_v<float>);
        return {(turn < 0 ? turn + 1 : turn) * Wide, std::acos(std::clamp(way[1], -1.0f, 1.0f)) / std::numbers::pi_v<float> * Tall};
    }

    static void blur(std::vector<float>& values, int passes)
    {
        std::vector<float> from;
        for (int pass = 0; pass < passes; ++pass)
        {
            from = values;
            const auto at = [&](int x, int y) { return from[static_cast<std::size_t>(std::clamp(y, 0, Tall - 1)) * Wide + static_cast<std::size_t>((x + Wide) % Wide)]; };
            for (int y = 0; y < Tall; ++y)
                for (int x = 0; x < Wide; ++x)
                    values[static_cast<std::size_t>(y) * Wide + x] = 0.25f * at(x, y)
                        + 0.125f * (at(x - 1, y) + at(x + 1, y) + at(x, y - 1) + at(x, y + 1))
                        + 0.0625f * (at(x - 1, y - 1) + at(x + 1, y - 1) + at(x - 1, y + 1) + at(x + 1, y + 1));
        }
    }

    Vec3 middle{};
    std::array<float, Cells> reaches{};
};
}

void combBack(Groom& hair, const Groom& sites, const CombSettings& settings)
{
    if (sites.strands.empty()) return;

    const Scalp scalp(sites, settings.middle);
    const auto backness = [](const Vec3& p) { return smooth((0.01f - p[2]) / 0.055f); };
    const auto flat = [](const Vec3& way, const Vec3& normal) { return normalized(minus(way, scaled(normal, dot(way, normal))), way); };
    std::uint64_t random = settings.seed;
    std::array<Vec3, Steps + 1> path;
    std::array<float, Steps + 1> traced;
    std::vector<Vec3> own;
    for (const Strand& strand : hair.strands)
    {
        if (strand.pointCount < 2 || isInPonytail(hair, strand, settings.tie)) continue;

        const auto first = hair.points.begin() + strand.firstPoint;
        own.assign(first, first + strand.pointCount);
        const float last = static_cast<float>(own.size() - 1);
        const Vec3 root = own.front(), tip = own.back();
        // Low at either side it hangs beside the neck, untied.
        const bool hangs = tip[1] < settings.free - 0.015f && std::abs(tip[0]) > 0.04f;
        float ownLength = 0;
        for (std::size_t i = 1; i < own.size(); ++i) ownLength += length(minus(own[i], own[i - 1]));

        // Most of it reaches the tie; the rest ends on the way there, under what lies over it.
        const float tied = length(minus(settings.tie, root));
        const bool isShort = unitRandom(random) > 0.7f;
        const float wanted = std::min(0.19f, tied * (isShort ? 0.45f + 0.5f * unitRandom(random) : 1.15f));
        const float whole = ownLength + (hangs ? 0 : (wanted - ownLength) * backness(root));
        // Neighbours lie as one lock: each lock at its own height, and leaning its own way.
        std::uint64_t lock = settings.seed;
        for (const float value : root) lock = mixed(lock ^ static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(value / 0.011f))));
        const float lockHeight = unitRandom(lock) - 0.3f, lockLean = unitRandom(lock) - 0.5f, lockWave = unitRandom(lock) * 6;
        const float layer = settings.thinnest + settings.thickness * (unitRandom(random) + 0.5f * lockHeight);
        const bool isLoose = unitRandom(random) < settings.loose;
        const float standsOff = isLoose ? settings.looseLeast + (settings.looseMost - settings.looseLeast) * unitRandom(random) : 0;
        const float stop = 0.003f + 0.007f * unitRandom(random);

        path[0] = root;
        traced[0] = 0;
        Vec3 direction = normalized(minus(own[1], own[0]), {0, -1, 0});
        int count = 1;
        for (; count <= Steps; ++count)
        {
            const Vec3& at = path[count - 1];
            const float share = static_cast<float>(count) / Steps;
            const float place = std::min(last, share * last * whole / std::max(ownLength, 1e-4f));
            const auto segment = std::min(static_cast<std::size_t>(place), own.size() - 2);
            const Vec3 ownWay = normalized(minus(own[segment + 1], own[segment]), direction);
            Vec3 there = between(own[segment], own[segment + 1], place - static_cast<float>(segment));

            const Vec3 normal = scalp.normalAt(at);
            const float back = backness(at);
            const Vec3 toTie = minus(settings.tie, at);
            const float left = length(toTie);
            if (!hangs && back > 0.5f && left < stop) break;

            Vec3 aim = flat(toTie, normal);
            if (hangs) aim = normalized(plus(scaled(ownWay, 0.55f), scaled(flat({0, -1, -0.15f}, normal), 0.45f)), ownWay);
            else
            {
                const float lean = 0.7f * lockLean + 0.25f * std::sin(at[1] * 90 + lockWave);
                aim = normalized(plus(aim, scaled(cross(normal, aim), lean * std::min(1.0f, left / 0.05f))), aim);
            }
            direction = normalized(plus(scaled(direction, 0.45f), scaled(between(ownWay, aim, back), 0.55f)), direction);
            Vec3 next = plus(at, scaled(direction, whole / Steps));

            // In front the cards' own height, but no more of it over the ears than the back can take up.
            const float ownHeight = scalp.heightOf(there), most = settings.sideHeight;
            const float eased = ownHeight > 0 ? most * (1 - std::exp(-ownHeight / most)) : ownHeight;
            const float over = smooth((there[1] - settings.free - 0.02f) / 0.03f) * smooth((0.06f - there[2]) / 0.08f);
            there = minus(there, scaled(scalp.normalAt(there), (ownHeight - eased) * over));

            // Drawn in at the tie, where all of it meets.
            const float drawn = hangs ? 1 : 0.25f + 0.75f * smooth(left / 0.04f);
            const float layered = (layer * std::min(1.0f, share * whole / 0.018f) + standsOff * share * share) * drawn;
            const float height = ownHeight * (1 - back) + layered * back;
            const float isFree = hangs ? smooth((settings.free + 0.005f - next[1]) / 0.03f) : 0;
            next = plus(next, scaled(normal, (height - scalp.heightOf(next)) * back * (1 - 0.75f * isFree) * 0.6f));
            path[count] = between(there, next, back);
            traced[count] = traced[count - 1] + length(minus(path[count], path[count - 1]));
        }

        // Its points evenly along that.
        const float total = traced[count - 1];
        int step = 1;
        for (std::uint32_t i = 0; count > 1 && i < strand.pointCount; ++i)
        {
            const float at = total * static_cast<float>(i) / last;
            while (step + 1 < count && traced[step] < at) ++step;
            const float part = std::clamp((at - traced[step - 1]) / std::max(traced[step] - traced[step - 1], 1e-9f), 0.0f, 1.0f);
            hair.points[strand.firstPoint + i] = between(path[step - 1], path[step], part);
        }
    }
}
}
