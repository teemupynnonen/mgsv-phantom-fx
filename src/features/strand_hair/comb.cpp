#include "features/strand_hair/comb.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numbers>
#include <span>
#include <unordered_map>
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

// Whether a point lies at the side of the head, under the hair of its top: 0 to 1.
float sidenessOf(const Vec3& p, const CombSettings& settings) noexcept
{
    return smooth((std::abs(p[0]) - 0.030f) / 0.02f) * smooth((settings.sideTop - p[1]) / 0.02f) * smooth((p[1] - settings.free - 0.02f) / 0.02f);
}

// The ponytail's own hairs from the tie on, which those that come off the head follow.
std::vector<std::vector<Vec3>> leadsOf(const Groom& hair, const Vec3& tie)
{
    constexpr float Apart = 0.004f, Shortest = 0.06f;
    std::vector<std::vector<Vec3>> leads;
    for (const Strand& strand : hair.strands)
    {
        if (!isInPonytail(hair, strand, tie)) continue;

        const std::span points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        const auto start = std::ranges::min_element(points, {}, [&](const Vec3& p) { return length(minus(p, tie)); }) - points.begin();
        if (length(minus(points[start], tie)) > 0.024f) continue;

        std::vector<Vec3> lead{points[start]};
        for (auto i = static_cast<std::size_t>(start); i + 1 < points.size(); ++i)
        {
            const float far = length(minus(points[i + 1], points[i]));
            const int steps = std::max(1, static_cast<int>(std::lround(far / Apart)));
            for (int k = 1; k <= steps; ++k) lead.push_back(between(points[i], points[i + 1], static_cast<float>(k) / static_cast<float>(steps)));
        }
        if (lead.size() >= static_cast<std::size_t>(Shortest / Apart)) leads.push_back(std::move(lead));
    }

    // Not the strays: one that many follow is a tuft.
    for (const std::size_t place : {std::size_t{5}, std::size_t{12}})
    {
        Vec3 middle{};
        for (const auto& lead : leads) middle = plus(middle, scaled(lead[place], 1 / static_cast<float>(leads.size())));
        std::ranges::sort(leads, {}, [&](const auto& lead) { return length(minus(lead[place], middle)); });
        leads.resize(leads.size() - leads.size() / 8);
    }
    return leads;
}

// Points evenly along `path`.
void spread(std::span<const Vec3> path, std::span<Vec3> points)
{
    std::vector<float> traced(path.size());
    for (std::size_t i = 1; i < path.size(); ++i) traced[i] = traced[i - 1] + length(minus(path[i], path[i - 1]));
    std::size_t step = 1;
    for (std::size_t i = 0; path.size() > 1 && i < points.size(); ++i)
    {
        const float at = traced.back() * static_cast<float>(i) / static_cast<float>(points.size() - 1);
        while (step + 1 < path.size() && traced[step] < at) ++step;
        points[i] = between(path[step - 1], path[step], std::clamp((at - traced[step - 1]) / std::max(traced[step] - traced[step - 1], 1e-9f), 0.0f, 1.0f));
    }
}
}

void addSideLocks(Groom& hair, const Groom& sites, const CombSettings& comb, const SideLocks& settings)
{
    if (sites.strands.empty() || hair.strands.empty()) return;

    const Scalp scalp(sites, comb.middle);
    const auto flat = [](const Vec3& way, const Vec3& normal) { return normalized(minus(way, scaled(normal, dot(way, normal))), way); };
    const auto looks = looksOf(hair);
    Groom locks;
    std::uint64_t random = settings.seed;
    // A lock from `start` along `along`, which turns by `turn` towards `across`, and by `back` of that back again.
    const auto grow = [&](const Strand& like, const Vec3& start, const Vec3& along, const Vec3& across, float turn, float back, float whole, std::uint32_t count) {
        for (std::uint32_t n = 0; n < count; ++n)
        {
            const float aside = unitRandom(random) * 2 - 1, above = unitRandom(random), own = whole * (0.45f + 0.55f * unitRandom(random));
            const float stray = 0.24f * (unitRandom(random) - 0.5f);
            Strand strand = like;
            strand.firstPoint = static_cast<std::uint32_t>(locks.points.size());
            Vec3 at = plus(start, scaled(across, aside * settings.thickness));
            for (std::uint32_t i = 0; i < like.pointCount; ++i)
            {
                const float t = static_cast<float>(i) / static_cast<float>(like.pointCount - 1);
                // Along the rest at first, off it, and part of the way back.
                const float angle = (turn + stray) * (smooth(t / 0.6f) - back * smooth((t - 0.5f) / 0.5f)) - aside * settings.thickness * 0.8f / whole;
                const Vec3 out = scalp.normalAt(at);
                if (i) at = plus(at, scaled(flat(plus(scaled(along, std::cos(angle)), scaled(across, std::sin(angle))), out), own / static_cast<float>(like.pointCount - 1)));
                // Out from under the rest, over it, and down onto it at the tip.
                const float height = 0.001f + (settings.standsOff + above * 0.0015f) * std::sin(std::numbers::pi_v<float> * (0.08f + 0.77f * t));
                at = plus(at, scaled(out, height - scalp.heightOf(at)));
                locks.points.push_back(at);
                locks.looks.push_back(looks[like.firstPoint + i]);
            }
            locks.strands.push_back(strand);
        }
    };
    for (const float side : {-1.0f, 1.0f})
    {
        std::vector<Vec3> starts;
        for (std::uint32_t attempt = 0; attempt < settings.count * 4000 && starts.size() < settings.count; ++attempt)
        {
            const Strand& like = hair.strands[static_cast<std::size_t>(unitRandom(random) * static_cast<float>(hair.strands.size()))];
            if (like.pointCount < 4) continue;

            const std::uint32_t from = 1 + static_cast<std::uint32_t>(unitRandom(random) * static_cast<float>(like.pointCount - 3));
            const Vec3 start = hair.points[like.firstPoint + from];
            // Not at the hairline, nor where the back begins.
            if (start[0] * side <= 0 || start[2] < 0.005f || start[2] > 0.065f || sidenessOf(start, comb) < 0.8f) continue;
            if (std::ranges::any_of(starts, [&](const Vec3& other) { return length(minus(other, start)) < 0.009f; })) continue;

            const Vec3 normal = scalp.normalAt(start);
            const Vec3 along = flat(minus(hair.points[like.firstPoint + from + 1], start), normal);
            if (along[2] > -0.6f) continue; // The temples' short hairs stand up: a lock along them would cross the rest

            starts.push_back(start);
            // Mostly up and off the way of the rest, seldom down.
            Vec3 across = flat(cross(normal, along), normal);
            if ((across[1] < 0) != (unitRandom(random) < 0.25f)) across = scaled(across, -1);
            const float turn = 0.35f + 0.4f * unitRandom(random), back = 0.5f * unitRandom(random);
            const float whole = settings.shortest + (settings.longest - settings.shortest) * unitRandom(random);
            grow(like, start, along, across, turn, back, whole, settings.strands);
        }

        // Before the ear and over its edge, down.
        starts.clear();
        for (std::uint32_t attempt = 0; comb.ears.top > 0 && attempt < settings.wisps * 4000 && starts.size() < settings.wisps; ++attempt)
        {
            const Strand& like = hair.strands[static_cast<std::size_t>(unitRandom(random) * static_cast<float>(hair.strands.size()))];
            if (like.pointCount < 4) continue;

            const Vec3 start = hair.points[like.firstPoint + 1 + static_cast<std::uint32_t>(unitRandom(random) * static_cast<float>(like.pointCount - 3))];
            if (start[0] * side <= 0.03f || start[2] < comb.ears.front || start[2] > comb.ears.front + 0.034f || start[1] < comb.ears.top - 0.004f || start[1] > comb.ears.top + 0.014f) continue;
            if (std::ranges::any_of(starts, [&](const Vec3& other) { return length(minus(other, start)) < 0.004f; })) continue;

            starts.push_back(start);
            const Vec3 normal = scalp.normalAt(start), along = flat({0, -0.1f, -1}, normal);
            Vec3 across = flat(cross(normal, along), normal);
            if (across[1] > 0) across = scaled(across, -1);
            grow(like, start, along, across, 0.85f + 0.65f * unitRandom(random), 0.3f * unitRandom(random), std::min(0.022f + 0.018f * unitRandom(random), 0.006f + 1.3f * (start[2] - comb.ears.front)), settings.hairs);
        }
    }
    append(hair, std::move(locks));
}

void leaveOutCrossing(Groom& hair, const Vec3& tie, float free)
{
    constexpr float BesideNeck = 0.03f; // Nearer the middle, what goes up lies flat under the tie
    std::erase_if(hair.strands, [&](const Strand& strand) {
        const Vec3 &root = hair.points[strand.firstPoint], &tip = hair.points[strand.firstPoint + strand.pointCount - 1];
        const float falls = root[1] - tip[1];
        if (root[1] >= free || tip[2] < tie[2]) return false;

        return falls > 0 ? std::hypot(tip[0] - root[0], tip[2] - root[2]) > 0.9f * falls : std::abs(tip[0]) > BesideNeck;
    });
}

void leaveOutAstray(Groom& hair, const CombSettings& settings)
{
    constexpr float Temple = 0.055f, BelowTop = 0.015f, MostForward = 0.002f, MostRise = 0.008f, Shortest = 0.01f;
    constexpr float TopFront = 0.095f, ShortestOnTop = 0.018f; // Further forward is the hairline, where short hair belongs
    constexpr float EarOut = 0.078f, EarHigh = 0.055f, BehindEar = 0.006f; // Nearer the head or further back hair hangs behind the ear
    const Ears& ears = settings.ears;
    if (ears.top <= 0) return;

    std::erase_if(hair.strands, [&](const Strand& strand) {
        const std::span points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        const Vec3 &root = points.front(), &tip = points.back();
        const bool isAtTemple = std::abs(root[0]) > Temple && root[1] > ears.top - BelowTop && root[1] < settings.sideTop - BelowTop && root[2] > ears.front;
        if (isAtTemple && (tip[2] > root[2] + MostForward || length(minus(tip, root)) < Shortest)) return true;
        if (root[1] > settings.sideTop - 2 * BelowTop && root[2] > 0 && root[2] < TopFront && length(minus(tip, root)) < ShortestOnTop) return true;
        if (isAtTemple && std::ranges::any_of(points, [&](const Vec3& p) { return p[1] - root[1] > std::max(MostRise, root[2] - p[2]); })) return true;

        return std::ranges::any_of(points, [&](const Vec3& p) {
            return std::abs(p[0]) > EarOut && p[1] < ears.top - 0.001f && p[1] > ears.top - EarHigh && p[2] > ears.back + BehindEar && p[2] < ears.front;
        });
    });
}

void rootDown(Groom& hair, const Groom& sites, const Vec3& middle, float low, float over, float most)
{
    if (sites.strands.empty()) return;

    const Scalp scalp(sites, middle);
    for (const Strand& strand : hair.strands)
    {
        const auto points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        const Vec3 root = points.front();
        const float height = scalp.heightOf(root);
        if (root[1] < low || height <= 0 || height > most) continue;

        const Vec3 normal = scalp.normalAt(root);
        float along = 0;
        Vec3 before = root;
        for (Vec3& point : points)
        {
            along += length(minus(point, before));
            if (along >= over) break;

            before = point;
            point = minus(point, scaled(normal, height * (1 - smooth(along / over))));
        }
    }
}

Groom takeTemple(Groom& hair, const Vec3& low, const Vec3& high)
{
    constexpr float LeastFall = 0.01f, Steep = 0.5f; // Metres, and of its way back
    const auto looks = looksOf(hair);
    Groom temple;
    temple.usedTexture = hair.usedTexture;
    std::erase_if(hair.strands, [&](const Strand& strand) {
        const Vec3 &a = hair.points[strand.firstPoint], &b = hair.points[strand.firstPoint + strand.pointCount - 1];
        const Vec3 &upper = a[1] > b[1] ? a : b, &lower = a[1] > b[1] ? b : a;
        for (int axis = 0; axis < 3; ++axis)
            if (upper[axis] < low[axis] || upper[axis] > high[axis]) return false;
        if (upper[1] - lower[1] < std::max(LeastFall, Steep * std::abs(upper[2] - lower[2]))) return false;

        Strand moved = strand;
        moved.firstPoint = static_cast<std::uint32_t>(temple.points.size());
        const auto first = static_cast<std::ptrdiff_t>(strand.firstPoint), last = first + strand.pointCount;
        temple.points.insert(temple.points.end(), hair.points.begin() + first, hair.points.begin() + last);
        temple.looks.insert(temple.looks.end(), looks.begin() + first, looks.begin() + last);
        temple.strands.push_back(moved);
        return true;
    });
    return temple;
}

Groom takeOverlay(const Groom& hair, const Groom& sites, const Vec3& middle, const Overlay& settings)
{
    constexpr float SameHeight = 0.004f; // Ends no further apart off the scalp do not tell which is the root
    Groom over;
    over.usedTexture = hair.usedTexture;
    if (sites.strands.empty()) return over;

    const Scalp scalp(sites, middle);
    const auto looks = looksOf(hair);
    std::uint64_t random = settings.seed;
    std::vector<Vec3> path, cut;
    std::vector<Look> pathLooks;
    for (const Strand& strand : hair.strands)
    {
        const auto first = static_cast<std::ptrdiff_t>(strand.firstPoint), last = first + strand.pointCount;
        path.assign(hair.points.begin() + first, hair.points.begin() + last);
        pathLooks.assign(looks.begin() + first, looks.begin() + last);
        const float front = scalp.heightOf(path.front()), back = scalp.heightOf(path.back());
        const bool isTurned = std::abs(front - back) > SameHeight ? front > back
                                                                  : length(minus(path.front(), settings.tie)) < length(minus(path.back(), settings.tie));
        if (isTurned)
        {
            std::ranges::reverse(path);
            std::ranges::reverse(pathLooks);
        }
        float turned = 0;
        for (std::size_t i = 2; i < path.size(); ++i)
        {
            const Vec3 normal = scalp.normalAt(path[i - 1]), before = minus(path[i - 1], path[i - 2]), after = minus(path[i], path[i - 1]);
            const Vec3 side = cross(normal, before);
            turned += std::atan2(dot(after, side), dot(after, before));
            if (std::abs(turned) < settings.turn) continue;
            path.resize(i);
            break;
        }
        float whole = 0, highest = 0;
        bool isTied = false;
        for (std::size_t i = 0; i < path.size(); ++i)
        {
            if (i) whole += length(minus(path[i], path[i - 1]));
            highest = std::max(highest, scalp.heightOf(path[i]));
            isTied |= path[i][2] < settings.tie[2] || length(minus(path[i], settings.tie)) < 0.012f;
        }
        if (isTied || path.front()[1] < settings.low || whole < settings.shortest || highest < settings.least || highest > settings.most) continue;
        if (path.back()[2] > path.front()[2] + 0.005f) continue; // Combed back, never forward

        std::uint64_t lockRandom = settings.seed;
        for (const float place : path.front())
            lockRandom = (lockRandom ^ static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(place / settings.lock)))) * 0x100000001B3ull;
        const float lockAside = settings.lockAside * (2 * unitRandom(lockRandom) - 1), chanceUp = unitRandom(lockRandom);
        const float lockUp = settings.lockUp * chanceUp * chanceUp * (0.6f + 0.4f * unitRandom(random));

        const float part = unitRandom(random) < settings.strays ? 1 : settings.others;
        const float end = std::max(1 - part * (1 - settings.kept) * unitRandom(random), settings.shortest / whole);
        const float endAt = std::min(end, 1.0f) * static_cast<float>(path.size() - 1);
        const auto lastKept = std::min(static_cast<std::size_t>(endAt), path.size() - 2);
        cut.assign(path.begin(), path.begin() + static_cast<std::ptrdiff_t>(lastKept) + 1);
        cut.push_back(between(path[lastKept], path[lastKept + 1], endAt - static_cast<float>(lastKept)));
        path.resize(strand.pointCount);
        spread(cut, path);
        const float aside = lockAside + part * settings.astray * (2 * unitRandom(random) - 1), raised = part * settings.uneven * (2 * unitRandom(random) - 1);
        cut = path;
        float along = 0;
        for (std::size_t i = 0; i < path.size(); ++i)
        {
            const Vec3 at = cut[i], normal = scalp.normalAt(at);
            if (i) along += length(minus(at, cut[i - 1]));
            const float t = static_cast<float>(i) / static_cast<float>(path.size() - 1);
            const Vec3 way = normalized(minus(cut[std::min(i + 1, cut.size() - 1)], cut[i ? i - 1 : 0]), {0, 0, -1});
            path[i] = plus(at, scaled(cross(normal, way), aside * t * t));
            const float wanted = (std::max(scalp.heightOf(at), 0.0f) * (1 + raised * t) + settings.rise + lockUp * t * t) * smooth(along / settings.over);
            path[i] = plus(path[i], scaled(scalp.normalAt(path[i]), wanted - scalp.heightOf(path[i])));
        }
        Strand moved = strand;
        moved.firstPoint = static_cast<std::uint32_t>(over.points.size());
        if (isTurned) std::swap(moved.rootUv, moved.tipUv);
        over.points.insert(over.points.end(), path.begin(), path.end());
        over.looks.insert(over.looks.end(), pathLooks.begin(), pathLooks.end());
        over.strands.push_back(moved);
    }
    return over;
}

Groom takeEnding(const Groom& hair, const Vec3& low, const Vec3& high, std::size_t most)
{
    Groom ending;
    ending.usedTexture = hair.usedTexture;
    const auto looks = looksOf(hair);
    std::array<std::size_t, 2> taken{};
    for (const Strand& strand : hair.strands)
    {
        const std::span points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        Vec3 end = points.front()[1] < points.back()[1] ? points.front() : points.back();
        std::size_t& count = taken[end[0] < 0];
        end[0] = std::abs(end[0]);
        bool isWithin = count < most;
        for (int axis = 0; axis < 3; ++axis) isWithin &= end[axis] >= low[axis] && end[axis] <= high[axis];
        if (!isWithin) continue;

        ++count;
        Strand moved = strand;
        moved.firstPoint = static_cast<std::uint32_t>(ending.points.size());
        ending.points.insert(ending.points.end(), points.begin(), points.end());
        const auto first = looks.begin() + static_cast<std::ptrdiff_t>(strand.firstPoint);
        ending.looks.insert(ending.looks.end(), first, first + strand.pointCount);
        ending.strands.push_back(moved);
    }
    return ending;
}

Groom takeAcross(const Groom& hair, const Groom& sites, const Vec3& middle, const Crossing& settings)
{
    Groom across;
    across.usedTexture = hair.usedTexture;
    if (sites.strands.empty()) return across;

    const Scalp scalp(sites, middle);
    const auto looks = looksOf(hair);
    std::uint64_t random = 0x510E527FADE682D1ull;
    for (const Strand& strand : hair.strands)
    {
        const std::span points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        const Vec3 before = minus(points.front(), settings.over), after = minus(points.back(), settings.over);
        if (std::min(length(before), length(after)) < 1.5f * settings.about || dot(before, after) > 0) continue;
        if (std::ranges::none_of(points, [&](const Vec3& p) { return length(minus(p, settings.over)) < settings.about; }) || unitRandom(random) > settings.share) continue;

        Strand moved = strand;
        moved.firstPoint = static_cast<std::uint32_t>(across.points.size());
        for (const Vec3& p : points)
        {
            const float away = smooth((length(minus(p, settings.over)) - settings.about) / (1.5f * settings.about));
            const float kept = settings.above + (settings.beside - settings.above) * away;
            across.points.push_back(minus(p, scaled(scalp.normalAt(p), std::max(scalp.heightOf(p), 0.0f) * (1 - kept))));
        }
        const auto first = static_cast<std::ptrdiff_t>(strand.firstPoint);
        across.looks.insert(across.looks.end(), looks.begin() + first, looks.begin() + first + strand.pointCount);
        across.strands.push_back(moved);
    }
    return across;
}

Groom hangingBeside(const Groom& hair, const Vec3& tie, float free)
{
    constexpr float BesideNeck = 0.03f, LeastBelow = 0.02f, MostAbove = 0.02f, BeforeTie = 0.02f;
    const auto looks = looksOf(hair);
    std::uint64_t random = 0x2F6E2B1A5C0D9E37ull;
    Groom hanging;
    hanging.usedTexture = hair.usedTexture;
    for (const Strand& strand : hair.strands)
    {
        const std::span points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        const Vec3 &root = points.front(), &tip = points.back();
        const float from = free + MostAbove * unitRandom(random);
        if (tip[1] > free - LeastBelow || root[1] < tip[1] || std::abs(tip[0]) < BesideNeck || std::min(root[2], tip[2]) < tie[2] + BeforeTie) continue;

        const std::size_t first = static_cast<std::size_t>(std::ranges::find_if(points, [&](const Vec3& p) { return p[1] < from; }) - points.begin());
        if (points.size() - first < 4) continue;
        Strand cut = strand;
        cut.firstPoint = static_cast<std::uint32_t>(hanging.points.size());
        cut.pointCount = static_cast<std::uint32_t>(points.size() - first);
        cut.drawnHairs = 2;
        cut.isClose = true;
        hanging.points.insert(hanging.points.end(), points.begin() + static_cast<std::ptrdiff_t>(first), points.end());
        hanging.looks.insert(hanging.looks.end(), looks.begin() + static_cast<std::ptrdiff_t>(strand.firstPoint + first), looks.begin() + strand.firstPoint + strand.pointCount);
        hanging.strands.push_back(cut);
    }
    return hanging;
}

void addNapeLocks(Groom& hair, const Groom& sites, const CombSettings& comb, const NapeLocks& settings)
{
    std::vector<Vec3> roots;
    for (const Strand& site : sites.strands)
    {
        const Vec3& p = sites.points[site.firstPoint];
        if (std::abs(p[0]) < settings.halfWide && p[2] < comb.middle[2] - 0.04f && p[1] < comb.free - 0.002f && p[1] > comb.free - 0.026f) roots.push_back(p);
    }
    if (roots.empty() || hair.strands.empty()) return;

    const Scalp scalp(sites, comb.middle);
    const auto looks = looksOf(hair);
    std::uint64_t random = settings.seed;
    std::vector<Vec3> starts;
    Groom locks;
    for (std::uint32_t attempt = 0; attempt < settings.count * 200 && starts.size() < settings.count; ++attempt)
    {
        const Vec3 start = roots[std::min(roots.size() - 1, static_cast<std::size_t>(unitRandom(random) * static_cast<float>(roots.size())))];
        if (std::ranges::any_of(starts, [&](const Vec3& other) { return length(minus(other, start)) < 0.006f; })) continue;
        starts.push_back(start);

        const Strand like = *std::ranges::min_element(hair.strands, {}, [&](const Strand& strand) { return strand.pointCount < 4 ? 1.0f : length(minus(hair.points[strand.firstPoint], start)); });
        const Vec3 normal = scalp.normalAt(start), out = normalized({normal[0], 0, normal[2]}, {0, 0, -1}), across = cross(out, {0, 1, 0});
        const Vec3 along = normalized(minus({0, -1, 0}, scaled(normal, -normal[1])), {0, -1, 0}); // Down over the scalp
        const float leans = settings.leastOut + (settings.mostOut - settings.leastOut) * unitRandom(random), sideways = 0.5f * (unitRandom(random) - 0.5f);
        const float whole = settings.shortest + (settings.longest - settings.shortest) * unitRandom(random);
        for (std::uint32_t n = 0; n < settings.strands; ++n)
        {
            const float aside = unitRandom(random) * 2 - 1, above = unitRandom(random), own = whole * (0.6f + 0.4f * unitRandom(random)), stray = 0.15f * (unitRandom(random) - 0.5f);
            Strand strand = like;
            strand.firstPoint = static_cast<std::uint32_t>(locks.points.size());
            // Each from a height of its own: roots in a row look cut.
            Vec3 at = plus(plus(start, scaled(across, aside * settings.thickness)), scaled(along, -0.007f * unitRandom(random)));
            for (std::uint32_t i = 0; i < like.pointCount; ++i)
            {
                const float t = static_cast<float>(i) / static_cast<float>(like.pointCount - 1);
                // Over the scalp at its root, then straight down and out.
                const Vec3 down = between(along, {0, -1, 0}, smooth(t / 0.5f));
                const Vec3 way = plus(plus(down, scaled(out, (leans + stray) * t + 0.12f * above * (1 - t))), scaled(across, (sideways + stray) * t - 0.6f * aside * settings.thickness / whole));
                if (i) at = plus(at, scaled(normalized(way, down), own / static_cast<float>(like.pointCount - 1)));
                locks.points.push_back(at);
                locks.looks.push_back(looks[like.firstPoint + i]);
            }
            locks.strands.push_back(strand);
        }
    }
    append(hair, std::move(locks));
}

Groom growAt(const Groom& sites, const Groom& like, std::uint32_t points, std::uint64_t seed, float apart)
{
    constexpr std::size_t Nearest = 12; // One of these, so that neighbours differ as they do on the cards
    Groom grown;
    grown.usedTexture = like.usedTexture;
    const std::size_t taken = std::min(Nearest, like.strands.size());
    if (!taken || points < 2) return grown;

    const auto looks = looksOf(like);
    std::uint64_t random = seed;
    std::vector<std::pair<float, std::size_t>> near(like.strands.size());
    for (const Strand& site : sites.strands)
    {
        Vec3 root = sites.points[site.firstPoint];
        for (std::size_t s = 0; s < near.size(); ++s) near[s] = {length(minus(like.points[like.strands[s].firstPoint], root)), s};
        std::ranges::partial_sort(near, near.begin() + static_cast<std::ptrdiff_t>(taken));
        const Strand& beside = like.strands[near[std::min(taken - 1, static_cast<std::size_t>(unitRandom(random) * static_cast<float>(taken)))].second];
        for (float& value : root) value += apart * (2 * unitRandom(random) - 1);

        Strand strand = beside;
        strand.firstPoint = static_cast<std::uint32_t>(grown.points.size());
        strand.pointCount = points;
        strand.mesh = site.mesh;
        strand.sourceTriangle = site.sourceTriangle;
        for (std::uint32_t i = 0; i < points; ++i)
        {
            grown.points.push_back(plus(root, {0, 0, -0.001f * static_cast<float>(i)}));
            grown.looks.push_back(looks[beside.firstPoint + i * (beside.pointCount - 1) / (points - 1)]);
        }
        grown.strands.push_back(strand);
    }
    return grown;
}

void combBack(Groom& hair, const Groom& sites, const CombSettings& settings)
{
    if (sites.strands.empty()) return;

    const Scalp scalp(sites, settings.middle);
    const auto sideness = [&](const Vec3& p) { return settings.sideReach > 0 ? sidenessOf(p, settings) : 0; };
    const auto backness = [&](const Vec3& p) { return smooth((0.01f + settings.sideReach * sideness(p) - p[2]) / 0.055f); };
    const auto flat = [](const Vec3& way, const Vec3& normal) { return normalized(minus(way, scaled(normal, dot(way, normal))), way); };
    // The way hair of the top goes, `side` of the parting, whose line lies `off` its place for this hair.
    const Parting& parting = settings.parting;
    const auto besideParting = [&](const Vec3& p, float off) {
        const float t = std::clamp((parting.front[2] - p[2]) / std::max(parting.front[2] - parting.back[2], 1e-6f), 0.0f, 1.0f);
        return p[0] - (parting.front[0] + (parting.back[0] - parting.front[0]) * t) - off;
    };
    const auto sweptWay = [&](const Vec3& at, const Vec3& normal, float side, float off) {
        // Over the top first: straight towards the tie leads into the forehead.
        const Vec3 over{0, 0.9f * smooth((0.07f - std::abs(at[0])) / 0.04f), -1};
        const Vec3 back = flat(between(normalized(minus(settings.tie, at), {0, 0, -1}), normalized(over, {0, 0, -1}), smooth((at[2] - 0.02f) / 0.05f)), normal);
        const float away = std::max(0.0f, side * besideParting(at, off)) / (side < 0 ? parting.rightReach : parting.leftReach);
        const float ahead = smooth((at[2] - parting.back[2]) / std::max(parting.front[2] - parting.back[2], 1e-6f));
        Vec3 way = plus(back, scaled(flat({side, 0, 0}, normal), ahead * std::exp(-std::pow(away, 1.5f)) * (side < 0 ? parting.right : parting.left)));
        const float near = smooth((parting.roundReach - length(minus(at, parting.round))) / 0.016f);
        way = normalized(plus(way, scaled(flat({0, 0.2f, -1}, normal), 1.6f * near)), back);
        // Waves that neighbours share: each its own would cross them.
        const float wave = 0.08f * std::sin(at[0] * 95 + at[2] * 40) + 0.06f * std::sin(at[2] * 140 - at[0] * 60 + 2);
        return normalized(plus(way, scaled(cross(normal, way), wave)), way);
    };
    std::uint64_t random = settings.seed;
    const auto leads = leadsOf(hair, settings.tie);
    std::vector<std::pair<float, std::size_t>> near;
    std::vector<Vec3> own, path;
    for (const Strand& strand : hair.strands)
    {
        if (strand.pointCount < 2) continue;

        // The game's cards have a tuft standing off the tie, that falls less than the ponytail: its hairs lie down with the ponytail's.
        const std::span points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        if (!leads.empty() && points.front()[2] < settings.tie[2] && length(minus(points.front(), settings.tie)) < 0.035f
            && points.front()[1] - points.back()[1] < 0.4f * length(minus(points.back(), points.front())))
        {
            spread(leads[std::min(leads.size() - 1, static_cast<std::size_t>(unitRandom(random) * static_cast<float>(leads.size())))], points);
            continue;
        }
        if (isInPonytail(hair, strand, settings.tie) && length(minus(hair.points[strand.firstPoint], settings.tie)) < 0.065f) continue;
        // Rooted out on the ponytail: too short to be told by its tip.
        if (hair.points[strand.firstPoint][2] < settings.tie[2] - 0.004f && hair.points[strand.firstPoint][1] < settings.tie[1] + 0.02f) continue;

        const auto first = hair.points.begin() + strand.firstPoint;
        own.assign(first, first + strand.pointCount);
        const float last = static_cast<float>(own.size() - 1);
        const Vec3 root = own.front(), tip = own.back();
        // Low at either side it hangs beside the neck, untied.
        const bool hangs = tip[1] < settings.free - 0.015f && std::abs(tip[0]) > 0.04f;
        float ownLength = 0;
        for (std::size_t i = 1; i < own.size(); ++i) ownLength += length(minus(own[i], own[i - 1]));

        // Most of it runs through the tie; the rest ends on the way there, under what lies over it.
        const float tied = length(minus(settings.tie, root));
        const bool isSwept = parting.low > 0 && !hangs && root[1] > parting.low;
        const bool isShort = unitRandom(random) > (isSwept ? 0.35f : 0.7f) && tied > 0.04f;
        const float wanted = isSwept ? tied * (isShort ? 0.5f + 0.8f * unitRandom(random) : 1.7f) : std::min(0.24f, tied * (isShort ? 0.4f + 0.4f * unitRandom(random) : 1.4f));
        const float off = parting.ragged * (std::sin(root[2] * 260) + 2 * (unitRandom(random) + unitRandom(random) - 1)), stray = 0.2f * (unitRandom(random) + unitRandom(random) - 1);
        const float side = besideParting(root, off) < 0 ? -1.0f : 1.0f;
        // The lowest hair before an ear mostly ends there, each hair somewhere else, drooping; the rest goes over the ear.
        const bool hasEar = settings.ears.top > 0 && !hangs && (root[2] > settings.ears.front || root[1] > settings.ears.top); // Not what grows behind it
        const float overEar = settings.ears.top + 0.001f + 0.012f * unitRandom(random), droop = 0.3f + 0.9f * unitRandom(random);
        const bool isBeforeEar = hasEar && sideness(root) > 0.3f && root[2] > settings.ears.front && unitRandom(random) < 0.75f * smooth((settings.ears.top + 0.016f - root[1]) / 0.012f);
        const float beforeEar = std::max(0.008f, (root[2] - settings.ears.front) * (0.45f + 0.65f * unitRandom(random)));
        // Neighbours lie as one lock: each lock at its own height, and leaning its own way.
        std::uint64_t lock = settings.seed;
        for (const float value : root) lock = mixed(lock ^ static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(value / 0.011f))));
        const float lockHeight = unitRandom(lock) - 0.3f, lockLean = unitRandom(lock) - 0.5f, lockWave = unitRandom(lock) * 6;
        const float longer = settings.hangLonger + (settings.hangLongest - settings.hangLonger) * (0.7f * unitRandom(lock) + 0.3f * unitRandom(random));
        const float whole = isBeforeEar ? beforeEar : hangs ? std::min(ownLength + std::min(longer, 0.5f * ownLength), std::max(1.05f * (root[1] - settings.hangLowest), 0.01f) * (0.85f + 0.15f * unitRandom(random))) : ownLength + (wanted - ownLength) * (isSwept ? 1 : std::max(backness(root), sideness(root)));
        const float hangOut = settings.hangOut * (0.3f + 0.9f * unitRandom(lock) + 0.3f * unitRandom(random));
        const float layer = settings.thinnest + settings.thickness * (unitRandom(random) + 0.5f * lockHeight);
        const bool isLoose = unitRandom(random) < settings.loose;
        const float standsOff = isLoose ? settings.looseLeast + (settings.looseMost - settings.looseLeast) * unitRandom(random) : 0;
        const float stop = 0.003f + 0.007f * unitRandom(random);

        path.assign(1, root);
        bool isTied = false;
        Vec3 direction = isSwept ? sweptWay(root, scalp.normalAt(root), side, off) : normalized(minus(own[1], own[0]), {0, -1, 0});
        for (int count = 1; count <= Steps; ++count)
        {
            const Vec3 at = path.back();
            const float share = static_cast<float>(count) / Steps;
            const float wants = share * last * whole / std::max(ownLength, 1e-4f), place = std::min(last, wants);
            const auto segment = std::min(static_cast<std::size_t>(place), own.size() - 2);
            const Vec3 ownWay = normalized(minus(own[segment + 1], own[segment]), direction);
            Vec3 there = between(own[segment], own[segment + 1], place - static_cast<float>(segment));
            if (hangs) there = plus(there, scaled(ownWay, (wants - place) * ownLength / last)); // On past its own tip

            const Vec3 normal = scalp.normalAt(at);
            const float back = isSwept ? 1 : backness(at);
            const Vec3 toTie = minus(settings.tie, at);
            const float left = length(toTie);
            // Level with the tie counts too: what passes beside it would circle it, and stand up over it.
            const bool isPast = at[2] < settings.tie[2];
            isTied = !hangs && !isShort && !leads.empty() && back > 0.5f && (left < 0.026f || isPast);
            if (isTied || (!hangs && back > 0.5f && (left < stop || isPast))) break;

            Vec3 aim = flat(toTie, normal);
            const float isFree = hangs ? smooth((settings.free + 0.005f - at[1]) / 0.03f) : 0;
            if (hangs) aim = normalized(plus(plus(scaled(ownWay, 0.55f), scaled(flat({0, -1, -0.15f}, normal), 0.45f)), scaled(normal, hangOut * isFree)), ownWay);
            else
            {
                const float lean = 0.7f * lockLean + 0.25f * std::sin(at[1] * 90 + lockWave);
                bool goesOverEar = false;
                if (isBeforeEar) aim = flat({0, -droop * share, -1}, normal);
                else if (hasEar && at[2] > settings.ears.back && sideness(at) > 0)
                {
                    // Over the ear where the straight way to the tie goes through it.
                    const float passing = at[1] + (settings.tie[1] - at[1]) * (at[2] - settings.ears.back) / std::max(at[2] - settings.tie[2], 1e-4f);
                    goesOverEar = passing < overEar;
                    if (goesOverEar) aim = flat({0, overEar - at[1], std::min(settings.ears.back - at[2], -0.012f)}, normal);
                }
                aim = normalized(plus(aim, scaled(cross(normal, aim), lean * std::min(1.0f, left / 0.05f))), aim);
                if (isSwept && !isBeforeEar && !goesOverEar)
                {
                    const Vec3 way = sweptWay(at, normal, side, off);
                    aim = normalized(plus(way, scaled(cross(normal, way), stray * std::exp(-share * whole / 0.05f))), way);
                }
            }
            direction = normalized(plus(scaled(direction, 0.45f), scaled(between(ownWay, aim, back), 0.55f)), direction);
            Vec3 next = plus(at, scaled(direction, whole / Steps));

            // In front the cards' own height, but no more of it behind the hairline than the back can take up.
            const float ownHeight = scalp.heightOf(there), most = settings.sideHeight;
            const float eased = ownHeight > 0 ? most * (1 - std::exp(-ownHeight / most)) : ownHeight;
            const float over = smooth((there[1] - settings.free - 0.02f) / 0.03f) * smooth((settings.flatFrom - there[2]) / settings.flatWithin);
            there = minus(there, scaled(scalp.normalAt(there), (ownHeight - eased) * over));

            // Drawn in at the tie, where all of it meets.
            const float drawn = hangs ? 1 : 0.25f + 0.75f * smooth(left / 0.04f);
            const float layered = (layer * std::min(1.0f, share * whole / 0.018f) + standsOff * share * share) * drawn;
            const float height = ownHeight * (1 - back) + layered * back;
            next = plus(next, scaled(normal, (height - scalp.heightOf(next)) * back * (1 - isFree) * 0.6f));
            path.push_back(between(there, next, back));
        }
        if (isTied)
        {
            // Out along one of the nearest of the ponytail's hairs, each to an end of its own: ending together they make a rim.
            near.clear();
            for (std::size_t i = 0; i < leads.size(); ++i) near.push_back({length(minus(leads[i][0], path.back())), i});
            const auto taken = std::min<std::size_t>(12, near.size());
            std::ranges::partial_sort(near, near.begin() + static_cast<std::ptrdiff_t>(taken));
            const auto& lead = leads[near[std::min(taken - 1, static_cast<std::size_t>(unitRandom(random) * static_cast<float>(taken)))].second];
            const std::size_t joint = path.size(), end = std::min(lead.size(), static_cast<std::size_t>(6 + unitRandom(random) * 11));
            for (std::size_t i = 3; i < end; ++i) path.push_back(lead[i]);
            for (int pass = 0; pass < 12; ++pass)
                for (std::size_t i = joint > 6 ? joint - 6 : 1; i < std::min(joint + 6, path.size() - 1); ++i)
                    path[i] = plus(scaled(path[i], 0.5f), scaled(plus(path[i - 1], path[i + 1]), 0.25f));
        }
        spread(path, std::span(hair.points).subspan(strand.firstPoint, strand.pointCount));
    }
}

void scruff(Groom& hair, const Groom& sites, const CombSettings& comb, const Scruff& settings)
{
    if (sites.strands.empty()) return;

    struct Lock
    {
        std::vector<Vec3> path;
        Vec3 root{};
        float length{}, share{1}, wander{}, phase{}, wave{}, lift{}, tip{};
    };
    const auto measured = [](std::span<const Vec3> path) {
        float far = 0;
        for (std::size_t i = 1; i < path.size(); ++i) far += length(minus(path[i], path[i - 1]));
        return far;
    };
    const Scalp scalp(sites, comb.middle);
    std::uint64_t random = settings.seed;
    std::vector<std::uint32_t> order;
    for (std::uint32_t s = 0; s < hair.strands.size(); ++s)
        if (hair.strands[s].pointCount > 2 && !hair.strands[s].isClose && hair.points[hair.strands[s].firstPoint][1] > settings.low) order.push_back(s);
    for (std::size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[std::min(i - 1, static_cast<std::size_t>(unitRandom(random) * static_cast<float>(i)))]);

    std::vector<Lock> locks;
    for (const std::uint32_t s : order)
    {
        const Strand& strand = hair.strands[s];
        const auto points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        if (std::ranges::any_of(locks, [&](const Lock& lock) { return length(minus(lock.root, points.front())) < settings.apart; })) continue;

        Lock lock{.path = {points.begin(), points.end()}, .root = points.front(), .length = measured(points)};
        if (unitRandom(random) < settings.ending) lock.share = settings.shortest + (settings.longest - settings.shortest) * unitRandom(random);
        lock.wander = settings.wander * (2 * unitRandom(random) - 1);
        lock.phase = 6.28f * unitRandom(random);
        lock.wave = 60 + 50 * unitRandom(random);
        const float chance = unitRandom(random);
        lock.lift = settings.lift * chance * chance;
        lock.tip = lock.share < 1 ? settings.tips * unitRandom(random) : 0;
        locks.push_back(std::move(lock));
    }

    std::vector<Vec3> path;
    for (const std::uint32_t s : order)
    {
        const Strand& strand = hair.strands[s];
        const auto points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        const Lock& lock = *std::ranges::min_element(locks, {}, [&](const Lock& other) { return length(minus(other.root, points.front())); });

        // Cut first: what ends on the head comes to its point there.
        const float whole = measured(points), last = static_cast<float>(points.size() - 1);
        const float share = lock.share < 1 ? lock.share * (0.82f + 0.3f * unitRandom(random)) : 1;
        if (share < 1)
        {
            const float end = share * last;
            const auto before = static_cast<std::size_t>(end);
            path.assign(points.begin(), points.begin() + static_cast<std::ptrdiff_t>(before) + 1);
            path.push_back(between(points[before], points[before + 1], end - static_cast<float>(before)));
            spread(path, points);
        }
        const bool isAlone = unitRandom(random) < settings.alone;
        const float gathered = isAlone ? 0 : settings.gathered * (0.6f + 0.4f * unitRandom(random));
        const float wander = isAlone ? settings.wander * (2 * unitRandom(random) - 1) : lock.wander * (0.8f + 0.4f * unitRandom(random));
        const float lift = isAlone ? settings.lift * unitRandom(random) : lock.lift;
        const float tip = lock.tip * (0.5f + 0.5f * unitRandom(random));
        const float phase = isAlone ? 6.28f * unitRandom(random) : lock.phase;
        path.assign(points.begin(), points.end());
        for (std::size_t i = 1; i < points.size(); ++i)
        {
            const Vec3 at = path[i];
            if (at[2] < comb.tie[2]) break;

            const float t = static_cast<float>(i) / last, along = t * share * whole;
            const float held = smooth(length(minus(at, comb.tie)) / 0.06f), freed = smooth(along / 0.05f) * held;
            const float place = std::min(along / std::max(lock.length, 1e-6f), 1.0f) * static_cast<float>(lock.path.size() - 1);
            const auto segment = std::min(static_cast<std::size_t>(place), lock.path.size() - 2);
            const Vec3 middle = between(lock.path[segment], lock.path[segment + 1], place - static_cast<float>(segment));
            // Ways part where the hair does: a lock does not reach across.
            const Vec3 apart = minus(middle, at);
            const float draws = gathered * t * (2 - t) * held * smooth((3 * settings.apart - length(apart)) / settings.apart);

            const Vec3 normal = scalp.normalAt(at), way = normalized(minus(path[std::min(i + 1, path.size() - 1)], path[i - 1]), {0, 0, -1});
            const float front = 0.35f + 0.65f * smooth((settings.flatFrom + settings.flatWithin - at[2]) / settings.flatWithin);
            Vec3 point = plus(at, scaled(apart, draws));
            point = plus(point, scaled(cross(normal, way), wander * freed * (0.45f * std::sin(along * lock.wave + phase) + t * t)));
            point = plus(point, scaled(normal, lift * front * freed * t));
            const float height = scalp.heightOf(point), least = std::min(scalp.heightOf(at), comb.thinnest);
            const float most = (settings.mostInFront + (settings.most - settings.mostInFront) * (front - 0.35f) / 0.65f) * (isAlone ? 1.5f : 1.0f);
            const float wanted = height < least ? least : height > 0 ? most * (1 - std::exp(-height / most)) : height;
            const float risen = tip * front * held * smooth((t - 0.5f) / 0.5f);
            points[i] = plus(point, scaled(normal, wanted + risen - height));
        }
    }
}

void tieUp(Groom& hair, const Vec3& tie, const Band& band)
{
    constexpr int CurveSteps = 8;
    const Vec3 up = normalized(cross(band.axis, {1, 0, 0}), {0, 1, 0});
    const auto past = [&](const Vec3& p) { return dot(minus(p, band.middle), band.axis); };
    // Down under the band's edge near it, less so further off.
    const auto pressed = [&](const Vec3& p) {
        constexpr float Under = 0.0008f, Slope = 0.25f, Softness = 0.0005f;
        const Vec3 off = minus(p, band.middle);
        const float height = dot(off, band.axis), out = length(minus(off, scaled(band.axis, height)));
        const float most = Slope * std::max(0.0f, out - 1.6f * band.wide) - Under, room = (most - height) / Softness;
        // Hair at several heights stays so, only closer.
        return room > 8 ? p : plus(p, scaled(band.axis, most - Softness * std::log1p(std::exp(room)) - height));
    };
    const auto isNear = [&](const Vec3& p) { return length(minus(p, band.middle)) < 0.05f; };
    // From the last of `path` to `to`, leaving along `leaving` and arriving along `arriving`.
    const auto curve = [](std::vector<Vec3>& path, const Vec3& to, const Vec3& leaving, const Vec3& arriving) {
        const Vec3 from = path.back();
        const float far = length(minus(to, from));
        for (int i = 1; i <= CurveSteps; ++i)
        {
            const float t = static_cast<float>(i) / CurveSteps, t2 = t * t, t3 = t2 * t;
            path.push_back(plus(plus(scaled(from, 2 * t3 - 3 * t2 + 1), scaled(to, 3 * t2 - 2 * t3)),
                plus(scaled(leaving, (t3 - 2 * t2 + t) * far), scaled(arriving, (t3 - t2) * far))));
        }
    };

    const auto looks = looksOf(hair);
    std::uint64_t random = band.seed;
    std::vector<Vec3> points, before, after;
    std::vector<Look> tiedLooks;
    for (Strand& strand : hair.strands)
    {
        const std::span own = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        const std::span ownLooks = std::span(looks).subspan(strand.firstPoint, strand.pointCount);
        const bool isTied = own.size() > 1
            && (isInPonytail(hair, strand, tie) || std::ranges::any_of(own, [&](const Vec3& p) { return length(minus(p, band.middle)) < 0.9f * band.before; }));
        const auto first = static_cast<std::uint32_t>(points.size());
        if (!isTied)
        {
            std::ranges::transform(own, std::back_inserter(points), [&](const Vec3& p) { return isNear(p) ? pressed(p) : p; });
            tiedLooks.insert(tiedLooks.end(), ownLooks.begin(), ownLooks.end());
            strand.firstPoint = first;
            continue;
        }

        // What it has on the head, and what it has of the ponytail; between them the band decides.
        std::size_t held = 0;
        const bool isOfHead = past(own[0]) < 0.002f;
        while (isOfHead && held < own.size() && past(own[held]) < 0.012f && length(minus(own[held], band.middle)) > band.before) ++held;
        if (held == 0 && past(own[0]) < -0.004f) held = 1;
        std::size_t out = held;
        while (out < own.size() && past(own[out]) < band.after) ++out;

        // Its place in the band is on the side it comes from.
        const Vec3 side = minus(held ? own[held - 1] : out < own.size() ? own[out] : own.back(), band.middle);
        const float angle = std::atan2(dot(side, up), side[0]), chance = unitRandom(random), share = held ? 0.7f + 0.3f * chance : std::sqrt(chance);
        const Vec3 slot = plus(band.middle, plus(Vec3{std::cos(angle) * share * band.wide, 0, 0}, scaled(up, std::sin(angle) * share * band.high)));
        const Vec3 in = minus(slot, scaled(band.axis, band.bare)), through = plus(slot, scaled(band.axis, band.bare));

        before.assign(own.begin(), own.begin() + static_cast<std::ptrdiff_t>(held));
        if (held == 0) before.assign({minus(in, scaled(band.axis, 0.002f)), in});
        else curve(before, in, held > 1 ? normalized(minus(own[held - 1], own[held - 2]), band.axis) : normalized(minus(in, own[0]), band.axis), band.axis);
        after.assign(1, through);
        if (out == own.size()) after.push_back(plus(through, scaled(band.axis, 0.004f)));
        else
        {
            curve(after, own[out], band.axis, out + 1 < own.size() ? normalized(minus(own[out + 1], own[out]), band.axis) : normalized(minus(own[out], through), band.axis));
            after.insert(after.end(), own.begin() + static_cast<std::ptrdiff_t>(out) + 1, own.end());
        }

        for (Vec3& p : before)
            if (held && isNear(p)) p = pressed(p);

        const auto measured = [](std::span<const Vec3> path) {
            float far = 0;
            for (std::size_t i = 1; i < path.size(); ++i) far += length(minus(path[i], path[i - 1]));
            return far;
        };
        // One point at either side of the band: a segment elsewhere would cut the corner and come out through it.
        const float there = measured(before), whole = there + measured(after);
        const std::uint32_t last = band.pointsPerStrand - 1;
        const std::uint32_t pinned = std::clamp(static_cast<std::uint32_t>(std::lround(there / whole * static_cast<float>(last))), 1u, last - 2);
        points.resize(points.size() + band.pointsPerStrand);
        const std::span made = std::span(points).subspan(first);
        spread(before, made.first(pinned + 1));
        spread(after, made.subspan(pinned + 1));
        for (std::uint32_t i = 0; i <= last; ++i)
        {
            const float at = static_cast<float>(i) / static_cast<float>(last) * static_cast<float>(own.size() - 1);
            const auto below = std::min(static_cast<std::size_t>(at), own.size() - 2);
            const float t = at - static_cast<float>(below);
            const Look &a = ownLooks[below], &b = ownLooks[below + 1];
            tiedLooks.push_back({between(a.color, b.color, t), {a.uv[0] + (b.uv[0] - a.uv[0]) * t, a.uv[1] + (b.uv[1] - a.uv[1]) * t}, between(a.normal, b.normal, t)});
        }
        strand.firstPoint = first;
        strand.pointCount = band.pointsPerStrand;
    }
    hair.points = std::move(points);
    hair.looks = std::move(tiedLooks);
}

std::vector<std::vector<Vec3>> strapLinesOf(std::span<const Vec3> positions, std::span<const std::uint16_t> indices)
{
    constexpr float Shortest = 0.05f, Same = 1e-5f;
    // Corners in one place are one, whatever their normals and texture.
    std::vector<std::uint32_t> welded(positions.size());
    for (std::uint32_t i = 0; i < positions.size(); ++i)
    {
        welded[i] = i;
        for (std::uint32_t j = 0; j < i; ++j)
            if (length(minus(positions[i], positions[j])) < Same)
            {
                welded[i] = welded[j];
                break;
            }
    }
    struct Neighbour
    {
        std::size_t triangle{};
        Vec3 through{}; // The middle of the edge they share
    };
    const std::size_t count = indices.size() / 3;
    std::vector<std::vector<Neighbour>> beside(count);
    std::unordered_map<std::uint64_t, std::size_t> edges;
    for (std::size_t t = 0; t < count; ++t)
        for (std::size_t i = 0; i < 3; ++i)
        {
            const std::uint16_t from = indices[3 * t + i], to = indices[3 * t + (i + 1) % 3];
            if (std::max(from, to) >= positions.size()) return {};
            const auto [low, high] = std::minmax(welded[from], welded[to]);
            const auto [other, isNew] = edges.try_emplace(std::uint64_t{high} << 32 | low, t);
            if (isNew) continue;
            const Vec3 through = between(positions[from], positions[to], 0.5f);
            beside[t].push_back({other->second, through});
            beside[other->second].push_back({t, through});
        }

    // The longest way from one triangle to another, through the middles of the edges between.
    std::vector<std::vector<Vec3>> lines;
    std::vector<bool> isDone(count);
    const auto walk = [&](std::size_t from, std::vector<std::size_t>& reached, std::vector<Neighbour>& back) {
        std::vector<bool> isSeen(count);
        reached.assign(1, from);
        back.assign(count, {});
        isSeen[from] = true;
        for (std::size_t i = 0; i < reached.size(); ++i)
            for (const Neighbour& next : beside[reached[i]])
                if (!isSeen[next.triangle])
                {
                    isSeen[next.triangle] = true;
                    back[next.triangle] = {reached[i], next.through};
                    reached.push_back(next.triangle);
                }
    };
    std::vector<std::size_t> piece, again;
    std::vector<Neighbour> back;
    for (std::size_t t = 0; t < count; ++t)
    {
        if (isDone[t]) continue;
        walk(t, piece, back);
        std::size_t inner = 0;
        for (const std::size_t i : piece)
        {
            isDone[i] = true;
            inner += beside[i].size() > 2;
        }
        if (inner * 4 > piece.size()) continue; // Wider than a strap

        const std::size_t end = piece.back();
        walk(end, again, back);
        std::vector<Vec3> line;
        float far = 0;
        for (std::size_t i = again.back(); i != end; i = back[i].triangle)
        {
            if (!line.empty()) far += length(minus(back[i].through, line.back()));
            line.push_back(back[i].through);
        }
        if (far > Shortest) lines.push_back(std::move(line));
    }
    return lines;
}

Groom layStrap(Groom& hair, const Groom& sites, const Vec3& middle, const Strap& strap)
{
    Groom threads;
    threads.usedTexture = hair.usedTexture;
    if (strap.lines.empty() || sites.strands.empty()) return threads;

    constexpr float Step = 0.0025f, HairNear = 0.01f, MostHair = 0.03f, ThreadHigher = 0.0004f, CoverReach = 0.011f;
    constexpr float FewestSites = 4, EnoughSites = 30; // Within HairNear: no hair to lie on, and hair all about
    const Scalp scalp(sites, middle);
    const float reach = strap.beside + 0.012f; // Hair stands off it too
    struct Place
    {
        Vec3 at{};
        float height{}, raised{}; // `raised`: how much of the way from the game's own place onto the hair
    };
    const auto cellOf = [&](float value) { return static_cast<std::int64_t>(std::floor(value / reach)); };
    const auto keyOf = [](std::int64_t x, std::int64_t y, std::int64_t z) { return (x & 0x1FFFFF) << 42 | (y & 0x1FFFFF) << 21 | (z & 0x1FFFFF); };
    std::unordered_map<std::int64_t, std::vector<Place>> cells;
    std::uint64_t random = strap.seed;
    for (const auto& line : strap.lines)
    {
        float whole = 0;
        for (std::size_t i = 1; i < line.size(); ++i) whole += length(minus(line[i], line[i - 1]));
        std::vector<Vec3> path(static_cast<std::size_t>(whole / Step) + 2);
        spread(line, path);
        const std::size_t count = path.size();
        // The game's corners are centimetres apart.
        for (int pass = 0; pass < 12; ++pass)
            for (std::size_t i = 1; i + 1 < count; ++i) path[i] = plus(scaled(path[i], 0.5f), scaled(plus(path[i - 1], path[i + 1]), 0.25f));

        std::vector<float> raised(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto grown = std::ranges::count_if(sites.strands, [&](const Strand& site) { return length(minus(sites.points[site.firstPoint], path[i])) < HairNear; });
            raised[i] = smooth((static_cast<float>(grown) - FewestSites) / (EnoughSites - FewestSites)) * smooth((path[i][1] - strap.low) / 0.02f)
                * smooth((strap.shownWithin - length(minus(path[i], strap.shown))) / 0.01f);
        }
        for (int pass = 0; pass < 20; ++pass)
            for (std::size_t i = 1; i + 1 < count; ++i) raised[i] = 0.5f * raised[i] + 0.25f * (raised[i - 1] + raised[i + 1]);

        // On a level of its own it would lie in a ditch where the hair is thick.
        std::vector<float> levels(count, strap.high);
        std::vector<std::vector<float>> about(count);
        for (const Strand& strand : hair.strands)
            for (const Vec3& p : std::span(std::as_const(hair.points)).subspan(strand.firstPoint, strand.pointCount))
            {
                const float height = scalp.heightOf(p);
                if (height <= 0 || height > MostHair) continue;
                const Vec3 below = minus(p, scaled(scalp.normalAt(p), height));
                for (std::size_t i = 0; i < count; ++i)
                    if (length(minus(below, path[i])) < HairNear) about[i].push_back(height);
            }
        for (std::size_t i = 0; i < count; ++i)
        {
            if (about[i].empty()) continue;
            const auto half = about[i].begin() + static_cast<std::ptrdiff_t>(about[i].size() / 2);
            std::ranges::nth_element(about[i], half);
            levels[i] = std::clamp(*half, strap.high, strap.highest);
        }
        for (int pass = 0; pass < 40; ++pass)
            for (std::size_t i = 1; i + 1 < count; ++i) levels[i] = 0.5f * levels[i] + 0.25f * (levels[i - 1] + levels[i + 1]);

        std::vector<Vec3> across(count), normals(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            normals[i] = scalp.normalAt(path[i]);
            const float own = scalp.heightOf(path[i]);
            path[i] = plus(path[i], scaled(normals[i], (levels[i] - own) * raised[i] + ThreadHigher));
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            across[i] = normalized(cross(normals[i], minus(path[std::min(i + 1, count - 1)], path[i ? i - 1 : 0])), {1, 0, 0});
            if (raised[i] < 0.02f) continue;
            for (const float aside : {-0.5f, 0.0f, 0.5f})
            {
                const Vec3 at = plus(path[i], scaled(across[i], aside * strap.wide));
                cells[keyOf(cellOf(at[0]), cellOf(at[1]), cellOf(at[2]))].push_back({at, scalp.heightOf(at), raised[i]});
            }
        }

        // Two threads at each place of each row, so that one covers where the other ends.
        const auto piece = static_cast<std::size_t>(strap.threadLength / Step);
        for (std::uint32_t row = 0; row < strap.rows; ++row)
        {
            const float aside = ((static_cast<float>(row) + 0.5f) / static_cast<float>(strap.rows) - 0.5f) * strap.wide, shade = row % 2 ? 0.85f : 1.15f;
            const auto start = static_cast<std::ptrdiff_t>(unitRandom(random) * static_cast<float>(piece));
            for (std::ptrdiff_t from = -start; from < static_cast<std::ptrdiff_t>(count); from += static_cast<std::ptrdiff_t>(piece / 2))
            {
                auto first = static_cast<std::size_t>(std::max<std::ptrdiff_t>(from, 0)), last = std::min(static_cast<std::size_t>(from + static_cast<std::ptrdiff_t>(piece)), count - 1);
                while (first < last && raised[first] < 0.02f) ++first;
                while (last > first && raised[last] < 0.02f) --last;
                if (last < first + 2) continue;

                Strand thread{.firstPoint = static_cast<std::uint32_t>(threads.points.size()), .pointCount = static_cast<std::uint32_t>(last - first + 1), .radius = 0.6f * strap.wide / static_cast<float>(strap.rows) * 1.2f};
                thread.color = thread.tipColor = scaled(strap.color, shade);
                for (std::size_t i = first; i <= last; ++i)
                {
                    threads.points.push_back(plus(path[i], scaled(across[i], aside)));
                    threads.looks.push_back({.color = thread.color, .normal = normals[i]});
                }
                threads.strands.push_back(thread);
            }
        }
    }

    const auto nearest = [&](const Vec3& p) {
        const Place* found = nullptr;
        float best = reach;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (const auto cell = cells.find(keyOf(cellOf(p[0]) + dx, cellOf(p[1]) + dy, cellOf(p[2]) + dz)); cell != cells.end())
                        for (const Place& place : cell->second)
                            if (const float far = length(minus(place.at, p)); far < best)
                            {
                                best = far;
                                found = &place;
                            }
        return found;
    };

    const auto looks = looksOf(hair);
    std::vector<Vec3> points;
    std::vector<Look> newLooks;
    points.reserve(hair.points.size());
    newLooks.reserve(hair.points.size());
    std::vector<bool> isNear;
    for (Strand& strand : hair.strands)
    {
        const std::span own = std::span(std::as_const(hair.points)).subspan(strand.firstPoint, strand.pointCount);
        const std::span ownLooks = std::span(looks).subspan(strand.firstPoint, strand.pointCount);
        const float chance = 0.25f * (unitRandom(random) - 0.5f);
        const auto first = static_cast<std::uint32_t>(points.size());
        isNear.clear();
        for (const Vec3& p : own) isNear.push_back(nearest(p) != nullptr);

        const auto add = [&](Vec3 p, const Look& look) {
            if (const Place* place = nearest(p))
            {
                const Vec3 normal = scalp.normalAt(p);
                const float height = scalp.heightOf(p);
                const float far = std::max(0.0f, length(minus(plus(p, scaled(normal, place->height - height)), place->at)) - 0.5f * Step);
                if (height > 0 && far < strap.beside)
                {
                    // Even waves along the strap say where locks lie across; each hair's own chance frays their edges.
                    const float wave = 0.5f + 0.25f * (std::sin(place->at[0] * 150 + place->at[1] * 45 + 3.06f) + std::sin(place->at[2] * 180 - place->at[1] * 80 - 1.28f));
                    const float covers = smooth((wave + chance - (1 - strap.over) + 0.06f) / 0.12f) * smooth((height - 0.5f * place->height) / 0.001f);
                    const float near = 1 - smooth(2 * far / strap.beside - 1), room = std::max(place->height - strap.clear, 0.0005f) + strap.slope * far;
                    const float pressed = height + (room * (1 - std::exp(-height / room)) - height) * near;
                    // Just over it, however high it stood: beside the pressed hair it would stand up like a wall.
                    const float across = pressed + std::max(place->height + strap.clear - pressed, 0.0f) * (1 - smooth(far / CoverReach));
                    p = plus(p, scaled(normal, (pressed + (across - pressed) * covers - height) * place->raised));
                }
            }
            points.push_back(p);
            newLooks.push_back(look);
        };
        for (std::size_t i = 0; i < own.size(); ++i)
        {
            add(own[i], ownLooks[i]);
            if (i + 1 == own.size() || (!isNear[i] && !isNear[i + 1])) continue;

            // On the curve the renderer draws through its points.
            const Vec3 &a = own[i ? i - 1 : 0], &b = own[i], &c = own[i + 1], &d = own[std::min(i + 2, own.size() - 1)];
            const int parts = std::max(1, static_cast<int>(std::ceil(length(minus(c, b)) / strap.apart)));
            for (int k = 1; k < parts; ++k)
            {
                const float t = static_cast<float>(k) / static_cast<float>(parts), t2 = t * t, t3 = t2 * t;
                const Vec3 p = scaled(plus(plus(scaled(a, -t3 + 2 * t2 - t), scaled(b, 3 * t3 - 5 * t2 + 2)), plus(scaled(c, -3 * t3 + 4 * t2 + t), scaled(d, t3 - t2))), 0.5f);
                const Look &from = ownLooks[i], &to = ownLooks[i + 1];
                add(p, {between(from.color, to.color, t), {from.uv[0] + (to.uv[0] - from.uv[0]) * t, from.uv[1] + (to.uv[1] - from.uv[1]) * t}, between(from.normal, to.normal, t)});
            }
        }
        strand.firstPoint = first;
        strand.pointCount = static_cast<std::uint32_t>(points.size()) - first;
    }
    hair.points = std::move(points);
    hair.looks = std::move(newLooks);
    return threads;
}

void roundOff(Groom& hair, const Rounding& settings)
{
    constexpr int Passes = 60;
    const float straightest = std::cos(settings.sharpest);
    std::vector<Vec3> next;
    for (const Strand& strand : hair.strands)
    {
        const std::span points = std::span(hair.points).subspan(strand.firstPoint, strand.pointCount);
        if (strand.isClose)
        {
            // Its tip curls as the cards' does: that is no hook. Only the steps of its tracing go.
            for (int pass = 0; pass < 3; ++pass)
            {
                next.assign(points.begin(), points.end());
                for (std::size_t i = 1; i + 1 < points.size(); ++i) next[i] = between(points[i], between(points[i - 1], points[i + 1], 0.5f), 0.5f);
                std::ranges::copy(next, points.begin());
            }
            continue;
        }
        const bool isTied = std::ranges::any_of(points, [&](const Vec3& p) { return length(minus(p, settings.band.middle)) < 0.03f; });
        for (int pass = 0; pass < (isTied ? Passes : 5 * Passes); ++pass)
        {
            float turned = 0;
            for (std::size_t i = 1; !isTied && i + 1 < points.size(); ++i)
                turned += std::acos(std::clamp(dot(normalized(minus(points[i], points[i - 1]), {}), normalized(minus(points[i + 1], points[i]), {})), -1.0f, 1.0f));
            const bool isHook = turned > settings.most;
            next.assign(points.begin(), points.end());
            bool isRound = true;
            for (std::size_t i = 1; i + 1 < points.size(); ++i)
            {
                const Vec3 before = normalized(minus(points[i], points[i - 1]), {}), after = normalized(minus(points[i + 1], points[i]), {});
                if ((!isHook && dot(before, after) >= straightest) || length(minus(points[i], settings.band.middle)) < settings.band.wide) continue;

                isRound = false;
                next[i] = between(points[i], between(points[i - 1], points[i + 1], 0.5f), 0.5f);
                // As far from the head's middle as it was: across a turn the short way leads through the head. The ponytail hangs free.
                if (points[i][2] < settings.band.middle[2]) continue;
                const Vec3 out = minus(next[i], settings.middle);
                const float far = length(out), least = length(minus(points[i], settings.middle));
                if (far > 1e-6f && far < least) next[i] = plus(settings.middle, scaled(out, least / far));
            }
            std::ranges::copy(next, points.begin());
            if (isRound) break;
        }
    }
}
}
