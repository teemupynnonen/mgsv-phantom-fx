// The simulated strands and their followers; guides.hpp describes them.
#include "features/strand_hair/guides.hpp"

#include <algorithm>
#include <cmath>
#include <execution>
#include <functional>
#include <stdexcept>
#include <utility>

namespace phantom_fx::strand_hair
{
namespace
{
constexpr std::uint32_t GuidePoints = 10;
constexpr float LeastLoose = 0.008f; // Metres: what is shorter guides nothing

float distance(const Vec3& a, const Vec3& b) noexcept
{
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

Vec3 between(const Vec3& a, const Vec3& b, float t) noexcept
{
    return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
}

// Metres of loose hair before each of a strand's points, negative where it is held.
std::vector<float> alongOf(const Groom& hair, const Strand& strand, const Loose& loose)
{
    std::vector<float> along(strand.pointCount, -1.0f);
    if (loose.from >= static_cast<float>(strand.pointCount - 1)) return along;

    const auto first = static_cast<std::uint32_t>(loose.from);
    const Vec3* points = hair.points.data() + strand.firstPoint;
    float far = loose.skipped - (loose.from - static_cast<float>(first)) * distance(points[first], points[first + 1]);
    for (std::uint32_t i = first; i < strand.pointCount; ++i)
    {
        if (i > first) far += distance(points[i - 1], points[i]);
        along[i] = far;
    }
    return along;
}

// Where a strand is `far` metres into its loose hair; its ends beyond them.
Vec3 placeAt(const Groom& hair, const Strand& strand, std::span<const float> along, float far)
{
    const Vec3* points = hair.points.data() + strand.firstPoint;
    for (std::uint32_t i = 0; i + 1 < strand.pointCount; ++i)
        if (along[i + 1] > far) return along[i + 1] - along[i] > 1e-9f ? between(points[i], points[i + 1], std::clamp((far - along[i]) / (along[i + 1] - along[i]), 0.0f, 1.0f)) : points[i];
    return points[strand.pointCount - 1];
}
}

void gather(Groom& hair, std::span<const Loose> loose, float apart, float share)
{
    const Groom before = hair;
    struct Lock
    {
        std::uint32_t strand{};
        std::vector<float> along;
        Vec3 tip{};
    };
    std::vector<Lock> locks;
    std::vector<std::vector<float>> alongs;
    for (std::uint32_t s = 0; s < before.strands.size(); ++s)
    {
        const Strand& strand = before.strands[s];
        alongs.push_back(alongOf(before, strand, loose[s]));
        if (alongs.back().back() < LeastLoose || strand.isClose) continue;
        const Vec3& tip = before.points[strand.firstPoint + strand.pointCount - 1];
        if (std::ranges::none_of(locks, [&](const Lock& lock) { return loose[lock.strand].group == loose[s].group && distance(lock.tip, tip) < apart; }))
            locks.push_back({s, alongs.back(), tip});
    }
    for (std::uint32_t s = 0; s < before.strands.size(); ++s)
    {
        const Strand& strand = before.strands[s];
        const auto& along = alongs[s];
        if (along.back() < LeastLoose || strand.isClose) continue;
        const Vec3& tip = before.points[strand.firstPoint + strand.pointCount - 1];
        const Lock* own = nullptr;
        float nearest = std::numeric_limits<float>::max();
        for (const Lock& lock : locks)
            if (const float far = distance(lock.tip, tip); loose[lock.strand].group == loose[s].group && far < nearest)
            {
                nearest = far;
                own = &lock;
            }
        if (!own) continue;
        for (std::uint32_t i = 0; i < strand.pointCount; ++i)
        {
            if (along[i] <= 0) continue;
            const float t = along[i] / along.back();
            Vec3& point = hair.points[strand.firstPoint + i];
            point = between(point, placeAt(before, before.strands[own->strand], own->along, along[i]), share * t * t);
        }
    }
}

Guides::Guides(const Groom& hair, std::vector<Loose> loose, std::vector<Sway> swayOf, const Vec3& middle)
    : rest(hair.points), strands(hair.strands), looses(std::move(loose)), sways(std::move(swayOf))
{
    if (looses.size() != strands.size()) throw std::runtime_error("the hair's strands differ in number from where they come loose");

    for (const Vec3& p : rest)
    {
        const float far = std::max(distance(p, middle), 1e-6f);
        outward.push_back({(p[0] - middle[0]) / far, (p[1] - middle[1]) / far, (p[2] - middle[2]) / far});
    }
    alongs.resize(rest.size(), -1.0f);
    std::vector<std::vector<std::uint32_t>> able(sways.size());
    for (std::uint32_t s = 0; s < strands.size(); ++s)
    {
        const auto along = alongOf(hair, strands[s], looses[s]);
        std::ranges::copy(along, alongs.begin() + strands[s].firstPoint);
        if (along.back() < 0) continue;
        if (looses[s].group >= sways.size()) throw std::runtime_error("a loose strand is of no group");
        if (looses[s].skipped <= 0 && along.back() > LeastLoose) able[looses[s].group].push_back(s);
    }
    const auto alongOfStrand = [&](std::uint32_t s) { return std::span<const float>(alongs).subspan(strands[s].firstPoint, strands[s].pointCount); };

    for (std::size_t group = 0; group < able.size(); ++group)
    {
        auto& candidates = able[group];
        const std::uint32_t count = sways[group].guides;
        // The longer half, as a guide tells nothing of hair beyond its own tip; and of those every so manieth, which spreads them.
        std::ranges::stable_sort(candidates, std::greater{}, [&](std::uint32_t s) { return alongOfStrand(s).back(); });
        if (candidates.size() > count) candidates.resize(std::max<std::size_t>(count, candidates.size() / 2));
        std::ranges::sort(candidates);
        const auto first = static_cast<std::uint32_t>(guides.strands.size());
        const std::size_t taken = std::min<std::size_t>(count, candidates.size());
        for (std::size_t n = 0; n < taken; ++n)
        {
            const std::uint32_t s = candidates[n * candidates.size() / taken];
            Strand guide = strands[s];
            guide.firstPoint = static_cast<std::uint32_t>(guides.points.size());
            guide.pointCount = GuidePoints;
            steps.push_back(alongOfStrand(s).back() / static_cast<float>(GuidePoints - 1));
            for (std::uint32_t i = 0; i < GuidePoints; ++i) guides.points.push_back(placeAt(hair, strands[s], alongOfStrand(s), steps.back() * static_cast<float>(i)));
            guides.strands.push_back(guide);
        }
        ranges.push_back({first, static_cast<std::uint32_t>(guides.strands.size())});
    }
    if (guides.strands.empty()) throw std::runtime_error("no loose strands to guide the hair");

    std::vector<std::pair<float, std::uint32_t>> nearest;
    for (std::uint32_t s = 0; s < strands.size(); ++s)
    {
        Follower follower;
        const auto along = alongOfStrand(s);
        if (along.back() >= 0)
        {
            nearest.clear();
            const Vec3 half = placeAt(hair, strands[s], along, along.back() / 2), &tip = rest[strands[s].firstPoint + strands[s].pointCount - 1];
            const auto [first, last] = ranges[looses[s].group];
            for (std::uint32_t g = first; g < last; ++g)
            {
                const auto at = [&](float far) -> const Vec3& {
                    return guides.points[guides.strands[g].firstPoint + std::min(static_cast<std::uint32_t>(far / steps[g] + 0.5f), GuidePoints - 1)];
                };
                nearest.push_back({distance(half, at(along.back() / 2)) + distance(tip, at(along.back())), g});
            }
            const std::size_t taken = std::min(Followed, nearest.size()), sorted = std::min(taken + 1, nearest.size());
            std::ranges::partial_sort(nearest, nearest.begin() + static_cast<std::ptrdiff_t>(sorted));
            // Down to nothing at the first guide left out, so that strands side by side move alike.
            const float reach = sorted ? std::max(nearest[sorted - 1].first * 1.01f, 1e-6f) : 1;
            float total = 0;
            for (std::size_t i = 0; i < taken; ++i)
            {
                const float near = 1 - nearest[i].first / reach;
                follower.guides[i] = nearest[i].second;
                follower.shares[i] = near * near + 1e-6f;
                total += follower.shares[i];
            }
            for (std::size_t i = 0; i < taken; ++i) follower.shares[i] /= total;
        }
        followers.push_back(follower);
    }
}

void Guides::follow(std::span<const Vec3> simulated, std::span<Vec3> points) const
{
    std::vector<Vec3> swayed(guides.points.size());
    for (std::size_t i = 0; i < swayed.size(); ++i)
        for (int axis = 0; axis < 3; ++axis) swayed[i][axis] = simulated[i][axis] - guides.points[i][axis];
    const auto swayAt = [&](std::uint32_t guide, float along) {
        const float at = std::min(along / steps[guide], static_cast<float>(GuidePoints - 1));
        const std::uint32_t below = std::min(static_cast<std::uint32_t>(at), GuidePoints - 2), first = guides.strands[guide].firstPoint;
        return between(swayed[first + below], swayed[first + below + 1], at - static_cast<float>(below));
    };
    // What a group's guides do on average, by the metres along them.
    constexpr std::size_t Samples = 24;
    std::vector<Vec3> mixed = swayed;
    for (std::size_t group = 0; group < ranges.size(); ++group)
    {
        const auto [first, last] = ranges[group];
        if (sways[group].together <= 0 || first == last) continue;

        const float each = *std::max_element(steps.begin() + first, steps.begin() + last) * static_cast<float>(GuidePoints - 1) / static_cast<float>(Samples - 1);
        std::array<Vec3, Samples> mean{};
        for (std::size_t n = 0; n < Samples; ++n)
            for (std::uint32_t g = first; g < last; ++g)
            {
                const Vec3 by = swayAt(g, each * static_cast<float>(n));
                for (int axis = 0; axis < 3; ++axis) mean[n][axis] += by[axis] / static_cast<float>(last - first);
            }
        for (std::uint32_t g = first; g < last; ++g)
            for (std::uint32_t i = 0; i < GuidePoints; ++i)
            {
                const float at = std::min(steps[g] * static_cast<float>(i) / each, static_cast<float>(Samples - 1));
                const std::size_t below = std::min(static_cast<std::size_t>(at), Samples - 2);
                Vec3& own = mixed[guides.strands[g].firstPoint + i];
                own = between(own, between(mean[below], mean[below + 1], at - static_cast<float>(below)), sways[group].together);
            }
    }
    swayed = std::move(mixed);

    std::for_each(std::execution::par, followers.begin(), followers.end(), [&](const Follower& follower) {
        const auto s = static_cast<std::size_t>(&follower - followers.data());
        if (alongs[strands[s].firstPoint + strands[s].pointCount - 1] <= 0) return;

        for (std::uint32_t i = strands[s].firstPoint; i < strands[s].firstPoint + strands[s].pointCount; ++i)
        {
            points[i] = rest[i];
            if (alongs[i] <= 0) continue;

            const Sway& sway = sways[looses[s].group];
            Vec3 moved{};
            for (std::size_t g = 0; g < Followed; ++g)
            {
                if (follower.shares[g] <= 0) continue;
                const Vec3 by = swayAt(follower.guides[g], alongs[i]);
                for (int axis = 0; axis < 3; ++axis) moved[axis] += by[axis] * follower.shares[g] * sway.share * sway.along[axis];
            }

            const auto eased = [](float value, float most) { return most * (1 - std::exp(-value / most)); };
            const float in = -(moved[0] * outward[i][0] + moved[1] * outward[i][1] + moved[2] * outward[i][2]);
            if (in > 0)
                for (int axis = 0; axis < 3; ++axis) moved[axis] += outward[i][axis] * (in - eased(in, sway.inward));
            const float far = std::hypot(moved[0], moved[1], moved[2]);
            if (far < 1e-9f) continue;
            const float kept = eased(far, sway.most) / far;
            for (int axis = 0; axis < 3; ++axis) points[i][axis] += moved[axis] * kept;
            if (i == strands[s].firstPoint) continue;

            // As long as it was: moved by an average, it would shrink as it swings.
            const float whole = distance(rest[i], rest[i - 1]), now = distance(points[i], points[i - 1]);
            if (now > 1e-6f) points[i] = between(points[i - 1], points[i], whole / now);
        }
    });
}
}
