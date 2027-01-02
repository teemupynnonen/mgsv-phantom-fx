// Card-to-strand groom extraction; groom.hpp describes it.
#include "features/strand_hair/groom.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

namespace phantom_fx::strand_hair
{
namespace
{
struct PathPoint
{
    Vec3 position{};
    Vec3 normal{0, 0, 1};
    Vec2 uv{};
};

// A connected mesh piece: its triangle vertex indices and the model's triangle numbers.
struct Component
{
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> triangles;
};

Vec3 sub(const Vec3& a, const Vec3& b) noexcept
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

Vec3 add(const Vec3& a, const Vec3& b) noexcept
{
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

Vec3 mul(const Vec3& a, float s) noexcept
{
    return {a[0] * s, a[1] * s, a[2] * s};
}

Vec3 cross(const Vec3& a, const Vec3& b) noexcept
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

float length(const Vec3& a) noexcept
{
    return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
}

Vec3 normalize(const Vec3& a, const Vec3& fallback = {0, 0, 1}) noexcept
{
    const float l = length(a);
    return l > 1e-12f ? mul(a, 1.0f / l) : fallback;
}

// Deterministic random in [0, 1).
float unitRandom(std::uint64_t& state) noexcept
{
    state += 0x9E3779B97F4A7C15ull;
    std::uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return static_cast<float>((z >> 40) & 0xFFFFFFu) / 16777216.0f;
}

// The point of the piece at `uv`, looked for in triangle `hint` first, which a traced strand seldom leaves.
bool pointOnPiece(const CardMesh& card, const Component& piece, const Vec2& uv, std::size_t& hint, PathPoint& out) noexcept
{
    const std::size_t count = piece.indices.size() / 3;
    for (std::size_t tried = 0; tried <= count; ++tried)
    {
        const std::size_t t = tried ? tried - 1 : hint;
        if (t >= count) continue;
        const std::uint32_t i0 = piece.indices[3 * t], i1 = piece.indices[3 * t + 1], i2 = piece.indices[3 * t + 2];
        const Vec2 &uv0 = card.uvs[i0], &uv1 = card.uvs[i1], &uv2 = card.uvs[i2];
        const float e1u = uv1[0] - uv0[0], e1v = uv1[1] - uv0[1];
        const float e2u = uv2[0] - uv0[0], e2v = uv2[1] - uv0[1];
        const float den = e1u * e2v - e2u * e1v;
        if (std::abs(den) < 1e-12f) continue;

        const float du = uv[0] - uv0[0], dv = uv[1] - uv0[1];
        const float b1 = (du * e2v - e2u * dv) / den;
        const float b2 = (e1u * dv - du * e1v) / den;
        const float b0 = 1.0f - b1 - b2;
        constexpr float Tolerance = -1e-3f;
        if (b0 < Tolerance || b1 < Tolerance || b2 < Tolerance) continue;

        const Vec3 &p0 = card.positions[i0], &p1 = card.positions[i1], &p2 = card.positions[i2];
        out.position = add(add(mul(p0, b0), mul(p1, b1)), mul(p2, b2));
        out.normal = normalize(cross(sub(p1, p0), sub(p2, p0)));
        out.uv = uv;
        hint = t;
        return true;
    }

    return false;
}

// Which way the hair is painted, everywhere on a texture: the structure tensor of its brightness times its alpha, summed
// over cells of texels.
class PaintedFlow
{
public:
    explicit PaintedFlow(const AlphaImage& image, std::uint32_t size = 4) : cell(size), columns((image.width + cell - 1) / cell), rows((image.height + cell - 1) / cell)
    {
        const auto brightness = [&](std::uint32_t x, std::uint32_t y) {
            const auto* texel = &image.rgba[(static_cast<std::size_t>(y % image.height) * image.width + x % image.width) * 4];
            // The alpha alone too, for hair of one colour.
            return (static_cast<float>(texel[0]) + texel[1] + texel[2] + 128.0f) * texel[3] / (255.0f * 255.0f);
        };
        cells.resize(static_cast<std::size_t>(columns) * rows);
        for (std::uint32_t y = 0; y < image.height; ++y)
            for (std::uint32_t x = 0; x < image.width; ++x)
            {
                const float gx = brightness(x + 1, y) - brightness(x + image.width - 1, y);
                const float gy = brightness(x, y + 1) - brightness(x, y + image.height - 1);
                auto& sum = cells[static_cast<std::size_t>(y / cell) * columns + x / cell];
                sum[0] += gx * gx;
                sum[1] += gx * gy;
                sum[2] += gy * gy;
            }
    }

    // A unit direction in texels, either way along the hair; `otherwise` where nothing is painted.
    Vec2 at(float x, float y, const Vec2& otherwise) const noexcept
    {
        const int cx = static_cast<int>(std::floor(x / static_cast<float>(cell))), cy = static_cast<int>(std::floor(y / static_cast<float>(cell)));
        Vec3 sum{};
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
            {
                const int c = cx + dx, r = cy + dy;
                if (c < 0 || r < 0 || c >= static_cast<int>(columns) || r >= static_cast<int>(rows)) continue;
                sum = add(sum, cells[static_cast<std::size_t>(r) * columns + static_cast<std::size_t>(c)]);
            }
        if (sum[0] + sum[2] < 1e-3f) return otherwise;
        const float angle = 0.5f * std::atan2(2.0f * sum[1], sum[0] - sum[2]);
        return {-std::sin(angle), std::cos(angle)};
    }

private:
    std::uint32_t cell, columns, rows; // A cell in texels; a direction is found over three
    std::vector<Vec3> cells; // xx, xy, yy
};

std::vector<PathPoint> resample(const std::vector<PathPoint>& path, std::uint32_t count)
{
    std::vector<PathPoint> out;
    if (path.size() < 2 || count < 2) return out;

    std::vector<float> lengths(path.size());
    for (std::size_t i = 1; i < path.size(); ++i)
        lengths[i] = lengths[i - 1] + length(sub(path[i].position, path[i - 1].position));
    const float total = lengths.back();
    if (total < 1e-5f) return out;

    out.resize(count);
    std::size_t segment = 1;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const float target = total * static_cast<float>(i) / static_cast<float>(count - 1);
        while (segment + 1 < path.size() && lengths[segment] < target) ++segment;
        const float start = lengths[segment - 1];
        const float span = lengths[segment] - start;
        const float t = span > 1e-12f ? std::clamp((target - start) / span, 0.0f, 1.0f) : 0.0f;
        const PathPoint& a = path[segment - 1];
        const PathPoint& b = path[segment];
        out[i].position = {
            a.position[0] + (b.position[0] - a.position[0]) * t,
            a.position[1] + (b.position[1] - a.position[1]) * t,
            a.position[2] + (b.position[2] - a.position[2]) * t};
        out[i].normal = normalize({
            a.normal[0] + (b.normal[0] - a.normal[0]) * t,
            a.normal[1] + (b.normal[1] - a.normal[1]) * t,
            a.normal[2] + (b.normal[2] - a.normal[2]) * t});
        out[i].uv = {
            a.uv[0] + (b.uv[0] - a.uv[0]) * t,
            a.uv[1] + (b.uv[1] - a.uv[1]) * t};
    }

    return out;
}

std::vector<Component> componentsOf(const CardMesh& card)
{
    const std::size_t triangleCount = card.indices.size() / 3;
    if (!triangleCount) return {};

    std::vector<std::uint32_t> parent(triangleCount);
    for (std::size_t i = 0; i < triangleCount; ++i) parent[i] = static_cast<std::uint32_t>(i);
    const auto rootOf = [&](std::uint32_t i) {
        while (parent[i] != i)
        {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };
    const auto merge = [&](std::uint32_t a, std::uint32_t b) {
        a = rootOf(a);
        b = rootOf(b);
        if (a != b) parent[std::max(a, b)] = std::min(a, b);
    };

    std::vector<std::uint32_t> firstTriangle(card.positions.size(), ~0u);
    for (std::uint32_t t = 0; t < triangleCount; ++t)
    {
        const std::uint32_t vertices[3]{card.indices[3 * t], card.indices[3 * t + 1], card.indices[3 * t + 2]};
        for (const std::uint32_t vertex : vertices)
        {
            if (vertex >= firstTriangle.size()) continue;
            if (firstTriangle[vertex] == ~0u) firstTriangle[vertex] = t;
            else merge(firstTriangle[vertex], t);
        }
    }

    std::vector<std::int32_t> componentOf(triangleCount, -1);
    std::vector<Component> components;
    for (std::uint32_t t = 0; t < triangleCount; ++t)
    {
        const std::uint32_t root = rootOf(t);
        if (componentOf[root] < 0)
        {
            componentOf[root] = static_cast<std::int32_t>(components.size());
            components.emplace_back();
        }
        auto& component = components[static_cast<std::size_t>(componentOf[root])];
        component.triangles.push_back(t);
        component.indices.push_back(card.indices[3 * t]);
        component.indices.push_back(card.indices[3 * t + 1]);
        component.indices.push_back(card.indices[3 * t + 2]);
    }
    return components;
}

bool isIn(const UvBox& box, const Vec2& at) noexcept
{
    return at[0] >= box.from[0] && at[0] < box.to[0] && at[1] >= box.from[1] && at[1] < box.to[1];
}

// A triangle a strand can be found on.
struct Seat
{
    const CardMesh* card;
    const Component* piece;
    std::size_t triangle; // The piece's
    float areaBefore;
};

// Every triangle of the pieces `isWanted` takes by the middle of their texture.
struct Seats
{
    std::vector<std::vector<Component>> pieces;
    std::vector<Seat> all;
    float area{};
    std::uint32_t pieceCount{};

    template<class Wanted>
    Seats(std::span<const CardMesh> cards, const Wanted& isWanted)
    {
        pieces.reserve(cards.size());
        for (const CardMesh& card : cards)
        {
            if (card.positions.size() != card.uvs.size()
                || std::ranges::any_of(card.indices, [&](std::uint32_t index) { return index >= card.positions.size(); }))
                continue;
            for (const Component& piece : pieces.emplace_back(componentsOf(card)))
            {
                Vec2 middle{};
                for (const std::uint32_t index : piece.indices)
                    for (int axis = 0; axis < 2; ++axis) middle[axis] += card.uvs[index][axis] / static_cast<float>(piece.indices.size());
                if (!isWanted({middle[0] - std::floor(middle[0]), middle[1] - std::floor(middle[1])})) continue;

                ++pieceCount;
                for (std::size_t t = 0; t < piece.triangles.size(); ++t)
                {
                    const Vec3& p = card.positions[piece.indices[3 * t]];
                    const float covered = 0.5f * length(cross(sub(card.positions[piece.indices[3 * t + 1]], p), sub(card.positions[piece.indices[3 * t + 2]], p)));
                    if (!(covered > 1e-12f)) continue;
                    all.push_back({&card, &piece, t, area});
                    area += covered;
                }
            }
        }
    }

    // A place anywhere on them, as likely on each patch as it is large.
    std::pair<const Seat*, Vec2> pick(std::uint64_t& random) const
    {
        const float target = unitRandom(random) * area;
        const Seat& seat = *std::prev(std::ranges::upper_bound(all, target, {}, &Seat::areaBefore));
        float b1 = unitRandom(random), b2 = unitRandom(random);
        if (b1 + b2 > 1)
        {
            b1 = 1 - b1;
            b2 = 1 - b2;
        }
        const auto uvOf = [&](std::size_t corner) { return seat.card->uvs[seat.piece->indices[3 * seat.triangle + corner]]; };
        const Vec2 uv0 = uvOf(0), uv1 = uvOf(1), uv2 = uvOf(2);
        return {&seat, {uv0[0] * (1 - b1 - b2) + uv1[0] * b1 + uv2[0] * b2, uv0[1] * (1 - b1 - b2) + uv1[1] * b1 + uv2[1] * b2}};
    }
};

float nearestSquared(const Vec3& p, std::span<const Vec3> points) noexcept
{
    float nearest = std::numeric_limits<float>::max();
    for (const Vec3& q : points)
    {
        const Vec3 d = sub(p, q);
        nearest = std::min(nearest, d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    }
    return nearest;
}
}

bool AlphaImage::valid() const noexcept
{
    return width && height && rgba.size() >= static_cast<std::size_t>(width) * height * 4;
}

std::array<float, 4> AlphaImage::sample(float u, float v) const noexcept
{
    if (!valid()) return {1, 1, 1, 1};

    u -= std::floor(u);
    v -= std::floor(v);
    const float x = u * static_cast<float>(width) - 0.5f;
    const float y = v * static_cast<float>(height) - 0.5f;
    const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
    const auto index = [&](int px, int py, std::uint32_t channel) {
        const int w = static_cast<int>(width), h = static_cast<int>(height);
        const int wx = ((px % w) + w) % w, wy = ((py % h) + h) % h;
        return static_cast<float>(rgba[(static_cast<std::size_t>(wy) * width + static_cast<std::size_t>(wx)) * 4 + channel]) / 255.0f;
    };
    std::array<float, 4> out{};
    for (std::uint32_t c = 0; c < 4; ++c)
    {
        const float top = index(x0, y0, c) * (1.0f - fx) + index(x0 + 1, y0, c) * fx;
        const float bottom = index(x0, y0 + 1, c) * (1.0f - fx) + index(x0 + 1, y0 + 1, c) * fx;
        out[c] = top * (1.0f - fy) + bottom * fy;
    }
    return out;
}

Groom extract(std::span<const CardMesh> cards, const AlphaImage& image, std::span<const Vec3> scalp, const Settings& settings)
{
    Groom groom;
    groom.usedTexture = image.valid();
    if (!image.valid() || settings.pointsPerStrand < 2) return groom;

    const Seats seats(cards, [&](const Vec2& at) { return !isIn(settings.leftOut, at); });
    groom.cards = seats.pieceCount;
    if (seats.all.empty()) return groom;

    const PaintedFlow flow(image, settings.flowCell);
    const float width = static_cast<float>(image.width), height = static_cast<float>(image.height);
    std::uint64_t random = settings.seed;
    for (std::uint32_t attempt = 0; attempt < settings.strands * 40 && groom.strands.size() < settings.strands; ++attempt)
    {
        const auto [found, start] = seats.pick(random);
        const Seat& seat = *found;
        const CardMesh& card = *seat.card;
        const float kept = unitRandom(random);
        const float opacity = image.sample(start[0], start[1])[3];
        if (opacity < settings.alphaThreshold || opacity < kept) continue;

        std::size_t foundIn = seat.triangle;
        PathPoint place;
        if (!pointOnPiece(card, *seat.piece, start, foundIn, place) || place.position[1] < settings.beyond[1] || place.position[2] < settings.beyond[2]) continue;

        // Both ways from there: back first, then turned round.
        std::vector<PathPoint> path;
        float traced = 0;
        for (const float sign : {-1.0f, 1.0f})
        {
            std::size_t hint = seat.triangle;
            PathPoint point;
            if (!pointOnPiece(card, *seat.piece, start, hint, point)) break;
            if (path.empty()) path.push_back(point);
            const auto wrapped = [](float value, float size) { return (value - std::floor(value)) * size; };
            Vec2 uv = start;
            Vec2 along = flow.at(wrapped(uv[0], width), wrapped(uv[1], height), {0, 1});
            along = {along[0] * sign, along[1] * sign};
            Vec3 last = point.position;
            std::uint32_t gap = 0;
            while (traced < settings.longest)
            {
                Vec2 next = flow.at(wrapped(uv[0], width), wrapped(uv[1], height), along);
                if (next[0] * along[0] + next[1] * along[1] < 0) next = {-next[0], -next[1]};
                along = next;
                uv = {uv[0] + along[0] * settings.stepTexels / width, uv[1] + along[1] * settings.stepTexels / height};
                if (settings.pull > 0)
                {
                    const Vec2 aside{-along[1] / width, along[0] / height};
                    const float towards = image.sample(uv[0] + aside[0], uv[1] + aside[1])[3] - image.sample(uv[0] - aside[0], uv[1] - aside[1])[3];
                    uv = {uv[0] + aside[0] * towards * settings.pull, uv[1] + aside[1] * towards * settings.pull};
                }
                if (!pointOnPiece(card, *seat.piece, uv, hint, point)) break;
                if (image.sample(uv[0], uv[1])[3] < settings.alphaThreshold)
                {
                    if (++gap > settings.maxGapSteps) break;
                    continue;
                }
                gap = 0;
                traced += length(sub(point.position, last));
                last = point.position;
                path.push_back(point);
            }
            if (sign < 0) std::ranges::reverse(path);
        }
        if (path.size() < 3 || traced < settings.shortest) continue;
        const Vec3 &front = path.front().position, &back = path.back().position;
        const bool hangs = std::max(front[1], back[1]) < settings.hangsBelow;
        if (hangs ? back[1] > front[1] : nearestSquared(back, scalp) < nearestSquared(front, scalp)) std::ranges::reverse(path);

        const auto sampled = resample(path, settings.pointsPerStrand);
        if (sampled.empty()) continue;

        const float off = (unitRandom(random) * 2 - 1) * settings.spread, aside = (unitRandom(random) * 2 - 1) * settings.spread;
        const auto colorAt = [&](std::size_t i) {
            // Of the hair painted about it, not of the one line there: neighbours that differ glitter.
            Vec3 sum{};
            float weights = 0;
            for (int y = -2; y <= 2; ++y)
                for (int x = -2; x <= 2; ++x)
                {
                    const auto color = image.sample(sampled[i].uv[0] + static_cast<float>(3 * x) / width, sampled[i].uv[1] + static_cast<float>(3 * y) / height);
                    const float weight = color[3] + 1e-3f;
                    sum = add(sum, mul({color[0], color[1], color[2]}, weight));
                    weights += weight;
                }
            return mul(sum, 1 / weights);
        };
        Strand strand;
        strand.firstPoint = static_cast<std::uint32_t>(groom.points.size());
        strand.pointCount = settings.pointsPerStrand;
        strand.mesh = card.mesh;
        strand.radius = settings.radius;
        strand.drawnHairs = settings.drawnHairs;
        strand.sourceTriangle = seat.piece->triangles[seat.triangle];
        strand.rootUv = sampled.front().uv;
        strand.tipUv = sampled.back().uv;
        strand.solidUv = std::ranges::max_element(path, {}, [&](const PathPoint& point) { return image.sample(point.uv[0], point.uv[1])[3]; })->uv;
        strand.color = colorAt(sampled.size() / 8);
        strand.tipColor = colorAt(sampled.size() - 1 - sampled.size() / 8);
        for (std::size_t i = 0; i < sampled.size(); ++i)
        {
            const float share = 0.3f + 0.7f * static_cast<float>(i) / static_cast<float>(sampled.size() - 1);
            const Vec3 ahead = sub(sampled[std::min(i + 1, sampled.size() - 1)].position, sampled[i ? i - 1 : 0].position);
            const Vec3 side = normalize(cross(sampled[i].normal, ahead), {1, 0, 0});
            groom.looks.push_back({colorAt(i), sampled[i].uv});
            groom.points.push_back(add(sampled[i].position, add(mul(sampled[i].normal, off * share), mul(side, aside * share))));
        }
        groom.strands.push_back(strand);
        ++groom.rootsTraced;
    }

    return groom;
}

Groom extractBeard(std::span<const CardMesh> cards, const AlphaImage& image, const UvBox& box, std::span<const Vec3> scalp, const BeardSettings& settings)
{
    Groom groom;
    groom.usedTexture = image.valid();
    if (!image.valid() || settings.pointsPerStrand < 2) return groom;

    const bool isSkin = settings.skinLuma > 0;
    const Seats seats(cards, [&](const Vec2& at) { return isSkin || isIn(box, at); });
    groom.cards = seats.pieceCount;
    if (seats.all.empty()) return groom;

    Vec3 middle{};
    for (const Vec3& p : scalp) middle = add(middle, mul(p, 1.0f / static_cast<float>(scalp.size())));

    const PaintedFlow flow(image);
    const float width = static_cast<float>(image.width), height = static_cast<float>(image.height);
    std::uint64_t random = settings.seed;
    for (std::uint32_t attempt = 0; attempt < settings.strands * 80 && groom.strands.size() < settings.strands; ++attempt)
    {
        const auto [seat, start] = seats.pick(random);
        const auto color = image.sample(start[0], start[1]);
        const float kept = unitRandom(random);
        if (isSkin)
        {
            // Fully dense a fifth darker than the skin.
            const float luma = 0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2];
            if (!isIn(box, start) || (settings.skinLuma - luma) * 5 < kept) continue;
        }
        else if (color[3] < settings.alphaThreshold || color[3] < kept) continue;

        // Hairs that cross and lie as thick as these blur the painted direction, so half of it is simply down.
        Vec2 painted = flow.at((start[0] - std::floor(start[0])) * width, (start[1] - std::floor(start[1])) * height, {0, 1});
        if (painted[1] < 0) painted = {-painted[0], -painted[1]};
        const float angle = std::atan2(painted[0], painted[1] + 1) + (unitRandom(random) * 2 - 1) * settings.tilt;
        const float curl = (unitRandom(random) * 2 - 1) * settings.curl;
        const float chance = unitRandom(random);
        std::size_t place = seat->triangle;
        PathPoint here;
        if (!pointOnPiece(*seat->card, *seat->piece, start, place, here)) continue;
        // Waves some two centimetres long that cross: patches of 0 to 1.
        const Vec3& at = here.position;
        const float patch = 0.5f + 0.25f * (std::sin(at[0] * 290 + at[1] * 170) + std::sin(at[1] * 330 - at[2] * 210 + 1.7f));
        const float wanted = settings.shortest + (settings.longest - settings.shortest) * chance * (0.25f + 0.75f * patch * patch);
        const float above = wanted * unitRandom(random);

        // Up to the root first, then down to the tip.
        std::vector<PathPoint> path;
        for (const float sign : {-1.0f, 1.0f})
        {
            std::size_t hint = seat->triangle;
            PathPoint point;
            if (!pointOnPiece(*seat->card, *seat->piece, start, hint, point)) break;
            if (path.empty()) path.push_back(point);
            Vec2 uv = start;
            Vec3 last = point.position;
            float traced = 0;
            while (traced < (sign < 0 ? above : wanted - above))
            {
                const float turned = angle + curl * sign * traced / wanted;
                uv = {uv[0] + std::sin(turned) * settings.stepTexels / width * sign, uv[1] + std::cos(turned) * settings.stepTexels / height * sign};
                if (!pointOnPiece(*seat->card, *seat->piece, uv, hint, point) || (!isSkin && image.sample(uv[0], uv[1])[3] < settings.alphaThreshold * 0.5f)) break;
                traced += length(sub(point.position, last));
                last = point.position;
                path.push_back(point);
            }
            if (sign < 0) std::ranges::reverse(path);
        }
        const auto sampled = resample(path, settings.pointsPerStrand);
        if (sampled.empty() || length(sub(sampled.back().position, sampled.front().position)) < settings.shortest * 0.5f) continue;

        const float lift = settings.lift * unitRandom(random);
        Strand strand;
        strand.firstPoint = static_cast<std::uint32_t>(groom.points.size());
        strand.pointCount = settings.pointsPerStrand;
        strand.mesh = seat->card->mesh;
        strand.sourceTriangle = seat->piece->triangles[seat->triangle];
        strand.rootUv = sampled.front().uv;
        strand.tipUv = sampled.back().uv;
        strand.radius = settings.radius;
        strand.color = strand.tipColor = {color[0], color[1], color[2]};
        for (std::size_t i = 0; i < sampled.size(); ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(sampled.size() - 1);
            // A card can face either way: off it is away from the head.
            const Vec3 &normal = sampled[i].normal, outward = sub(sampled[i].position, middle);
            const float side = normal[0] * outward[0] + normal[1] * outward[1] + normal[2] * outward[2] < 0 ? -1.0f : 1.0f;
            groom.points.push_back(add(sampled[i].position, mul(normal, side * lift * t)));
            groom.looks.push_back({strand.color, isSkin ? Vec2{-1, -1} : sampled[i].uv, mul(normal, side)});
        }
        groom.strands.push_back(strand);
        ++groom.rootsTraced;
    }

    return groom;
}

Groom hangOver(const Groom& hairs, const Overhang& settings)
{
    Groom out;
    out.usedTexture = hairs.usedTexture;
    out.cards = hairs.cards;
    const auto looks = looksOf(hairs);
    std::uint64_t random = settings.seed;
    for (Strand strand : hairs.strands)
    {
        const std::uint32_t first = strand.firstPoint, count = strand.pointCount;
        const bool isLonger = unitRandom(random) < settings.share;
        const float further = settings.shortest + (settings.longest - settings.shortest) * unitRandom(random);
        std::vector<PathPoint> path;
        for (std::uint32_t i = 0; i < count; ++i) path.push_back({.position = hairs.points[first + i]});
        if (isLonger && count > 1)
        {
            constexpr int Steps = 8;
            const Vec3 down = normalize({0, -1, settings.forward});
            const Vec3 along = normalize(sub(path[count - 1].position, path[count - 2].position), down);
            for (int step = 1; step <= Steps; ++step)
            {
                const float bent = static_cast<float>(step) / Steps;
                const Vec3 way = normalize(add(mul(along, 1 - bent), mul(down, bent)), down);
                const Vec3 next = add(path.back().position, mul(way, further / Steps));
                if (next[1] < settings.lowest) break;
                path.push_back({.position = next});
            }
        }
        const auto sampled = resample(path, count);
        if (sampled.empty()) continue;

        strand.firstPoint = static_cast<std::uint32_t>(out.points.size());
        for (std::uint32_t i = 0; i < count; ++i)
        {
            out.points.push_back(sampled[i].position);
            out.looks.push_back(looks[first + i]);
        }
        out.strands.push_back(strand);
    }
    out.rootsTraced = static_cast<std::uint32_t>(out.strands.size());
    return out;
}

void colourLike(Groom& hairs, const Groom& beard)
{
    constexpr std::size_t About = 12;
    if (beard.strands.empty() || hairs.looks.size() != hairs.points.size()) return;

    const auto looks = looksOf(beard);
    std::uint64_t random = 0x3F84D5B5B5470917ull;
    std::vector<std::pair<float, std::uint32_t>> near(beard.strands.size());
    const std::size_t taken = std::min(About, near.size());
    for (const Strand& strand : hairs.strands)
    {
        for (std::uint32_t s = 0; s < near.size(); ++s) near[s] = {length(sub(beard.points[beard.strands[s].firstPoint], hairs.points[strand.firstPoint])), s};
        std::ranges::partial_sort(near, near.begin() + static_cast<std::ptrdiff_t>(taken));
        const Strand& like = beard.strands[near[std::min(taken - 1, static_cast<std::size_t>(unitRandom(random) * static_cast<float>(taken)))].second];
        for (std::uint32_t i = 0; i < strand.pointCount; ++i)
        {
            const Look& look = looks[like.firstPoint + std::min(i, like.pointCount - 1)];
            Look& own = hairs.looks[strand.firstPoint + i];
            own.color = look.color;
            own.uv = look.uv;
        }
    }
}

Groom regrow(const Groom& groom, const Vec3& middle, const RegrowSettings& settings)
{
    if (groom.points.empty()) return groom;

    // The strands' directions, summed in cells over their extent.
    const float cell = settings.reach * 0.6f;
    Vec3 least = groom.points.front(), most = least;
    for (const Vec3& p : groom.points)
        for (int axis = 0; axis < 3; ++axis)
        {
            least[axis] = std::min(least[axis], p[axis]);
            most[axis] = std::max(most[axis], p[axis]);
        }
    std::array<int, 3> size{};
    for (int axis = 0; axis < 3; ++axis) size[axis] = static_cast<int>((most[axis] - least[axis]) / cell) + 1;
    const auto indexOf = [&](int x, int y, int z) { return (static_cast<std::size_t>(z) * size[1] + y) * size[0] + x; };
    const auto cellOf = [&](const Vec3& p, int axis) { return static_cast<int>(std::floor((p[axis] - least[axis]) / cell)); };
    std::vector<Vec3> sums(static_cast<std::size_t>(size[0]) * size[1] * size[2]);
    for (const Strand& strand : groom.strands)
        for (std::uint32_t i = 0; i + 1 < strand.pointCount; ++i)
        {
            const Vec3 &a = groom.points[strand.firstPoint + i], &b = groom.points[strand.firstPoint + i + 1];
            const Vec3 between = mul(add(a, b), 0.5f);
            Vec3& sum = sums[indexOf(cellOf(between, 0), cellOf(between, 1), cellOf(between, 2))];
            sum = add(sum, sub(b, a));
        }
    // The way hair runs about a place; `otherwise` where there is none, or none that agrees.
    const auto flowAt = [&](const Vec3& p, const Vec3& otherwise) {
        Vec3 flow{};
        float weights = 0;
        const int x = cellOf(p, 0), y = cellOf(p, 1), z = cellOf(p, 2);
        for (int cz = std::max(0, z - 2); cz <= std::min(size[2] - 1, z + 2); ++cz)
            for (int cy = std::max(0, y - 2); cy <= std::min(size[1] - 1, y + 2); ++cy)
                for (int cx = std::max(0, x - 2); cx <= std::min(size[0] - 1, x + 2); ++cx)
                {
                    const Vec3& sum = sums[indexOf(cx, cy, cz)];
                    const float amount = length(sum);
                    if (amount < 1e-9f) continue;
                    const Vec3 away = sub({least[0] + (cx + 0.5f) * cell, least[1] + (cy + 0.5f) * cell, least[2] + (cz + 0.5f) * cell}, p);
                    const float far = length(away) / settings.reach, weight = std::exp(-2 * far * far);
                    flow = add(flow, mul(sum, weight));
                    weights += amount * weight;
                }
        return length(flow) > 0.4f * weights ? normalize(flow, otherwise) : otherwise;
    };

    Groom grown = groom;
    grown.looks = looksOf(groom);
    std::uint64_t random = settings.seed;
    std::vector<Vec3> own;
    for (const Strand& strand : groom.strands)
    {
        const auto first = groom.points.begin() + strand.firstPoint;
        own.assign(first, first + strand.pointCount);
        float total = 0;
        for (std::size_t i = 1; i < own.size(); ++i) total += length(sub(own[i], own[i - 1]));
        const Vec3 across = normalize(sub(own.back(), own.front()));
        // One rooted at its wrong end runs against the others.
        const Vec3 around = flowAt(own[own.size() / 2], across);
        if (around[0] * across[0] + around[1] * across[1] + around[2] * across[2] < -0.3f)
        {
            std::ranges::reverse(own);
            const auto look = grown.looks.begin() + strand.firstPoint;
            std::reverse(look, look + strand.pointCount);
        }

        const float share = settings.shortest + (settings.longest - settings.shortest) * unitRandom(random);
        const float last = static_cast<float>(own.size() - 1), step = total * share / last;
        const Vec3 outward = normalize(sub(own.front(), middle)), heading = normalize(sub(own[1], own[0]));
        const Vec3 side = normalize(cross(outward, heading), {1, 0, 0});
        const Vec3 offset = add(add(mul(side, (unitRandom(random) * 2 - 1) * settings.rootJitter), mul(heading, (unitRandom(random) * 2 - 1) * settings.rootJitter)),
            mul(outward, (unitRandom(random) - 0.6f) * settings.height));
        Vec3 at = own.front(), direction = heading;
        for (std::size_t i = 0; i < own.size(); ++i)
        {
            grown.points[strand.firstPoint + i] = add(at, offset);
            // Its own path there, straight on past its end.
            const float along = static_cast<float>(i + 1) * share;
            const auto segment = std::min(static_cast<std::size_t>(along), own.size() - 2);
            const Vec3 there = add(own[segment], mul(sub(own[segment + 1], own[segment]), along - static_cast<float>(segment)));
            direction = normalize(add(mul(direction, 0.35f), mul(flowAt(at, direction), 0.65f)), direction);
            at = add(mul(add(at, mul(direction, step)), 1 - settings.ownPath), mul(there, settings.ownPath));
        }
    }
    return grown;
}

bool isInPonytail(const Groom& hair, const Strand& strand, const Vec3& tie)
{
    const Vec3& tip = hair.points[strand.firstPoint + strand.pointCount - 1];
    return tip[2] < tie[2] - 0.012f && tip[1] < tie[1] + 0.011f && std::abs(tip[0] - tie[0]) < 0.06f;
}

void trim(Groom& groom, const Ponytail& ponytail)
{
    constexpr float Blend = 0.015f; // Metres behind the tie over which it takes hold
    std::uint64_t random = 0xBE5466CF34E90C6Cull;
    for (const Strand& strand : groom.strands)
    {
        if (!isInPonytail(groom, strand, ponytail.tie)) continue;

        // Squared, so that most are nearly full length and a few much shorter.
        const float chance = unitRandom(random), length = ponytail.length * (1 - ponytail.ragged * chance * chance);
        for (std::uint32_t i = strand.firstPoint; i < strand.firstPoint + strand.pointCount; ++i)
        {
            Vec3 off = sub(groom.points[i], ponytail.tie);
            if (off[2] >= 0) continue;

            const float t = std::min(1.0f, -off[2] / Blend), held = t * t * (3 - 2 * t);
            const float along = 1 + (length - 1) * held;
            const float down = std::min(1.0f, std::hypot(off[1], off[2]) / 0.1f);
            off = {off[0] * (1 + (ponytail.thickness * (1 + (ponytail.taper - 1) * down * down) - 1) * held), off[1] * along, off[2] * along};
            groom.points[i] = add(ponytail.tie, off);
        }
    }
}

void addWisps(Groom& groom, const Vec3& tie, const WispSettings& settings)
{
    constexpr float Kept = 0.4f; // Of the way from the tie to the tip, that stays as it is

    const auto tipOf = [&](std::uint32_t s) { return groom.strands[s].firstPoint + groom.strands[s].pointCount - 1; };
    const auto reach = [&](std::uint32_t s) { return length(sub(groom.points[tipOf(s)], tie)); };
    std::vector<std::uint32_t> ends;
    for (std::uint32_t s = 0; s < groom.strands.size(); ++s)
        if (groom.strands[s].pointCount > 2 && isInPonytail(groom, groom.strands[s], tie) && length(sub(groom.points[groom.strands[s].firstPoint], tie)) < 0.065f) ends.push_back(s);
    // The further half: a wisp leaves the end, not the side.
    std::ranges::sort(ends, std::ranges::greater{}, reach);
    ends.resize(ends.size() / 2);

    std::uint64_t random = settings.seed;
    std::vector<Vec3> tips;
    const auto before = groom.points;
    for (std::uint32_t attempt = 0; attempt < settings.count * 20 && tips.size() < settings.count && !ends.empty(); ++attempt)
    {
        const auto pick = std::min(ends.size() - 1, static_cast<std::size_t>(unitRandom(random) * static_cast<float>(ends.size())));
        const Vec3 tip = before[tipOf(ends[pick])];
        if (std::ranges::any_of(tips, [&](const Vec3& other) { return length(sub(other, tip)) < settings.apart; })) continue;
        tips.push_back(tip);

        const auto taken = static_cast<std::ptrdiff_t>(std::min<std::size_t>(settings.strands, ends.size()));
        std::ranges::partial_sort(ends, ends.begin() + taken, {}, [&](std::uint32_t s) { return length(sub(before[tipOf(s)], tip)); });
        const float grown = settings.shortest + (settings.longest - settings.shortest) * unitRandom(random);
        const Vec3 aside{(unitRandom(random) - 0.5f) * 0.5f, -1, (unitRandom(random) - 0.5f) * 0.5f};
        for (auto s = ends.begin(); s != ends.begin() + taken; ++s)
        {
            const Strand& strand = groom.strands[*s];
            const Vec3 ahead = normalize(sub(before[tipOf(*s)], before[tipOf(*s) - 1]));
            const Vec3 way = mul(normalize(add(ahead, aside)), grown * (0.75f + 0.25f * unitRandom(random)));
            const float far = std::max(reach(*s), 1e-6f);
            for (std::uint32_t i = strand.firstPoint; i <= tipOf(*s); ++i)
            {
                if (before[i][2] >= tie[2]) continue;
                const float past = std::clamp((length(sub(before[i], tie)) / far - Kept) / (1 - Kept), 0.0f, 1.0f);
                groom.points[i] = add(before[i], mul(way, past * past));
            }
        }
        ends.erase(ends.begin(), ends.begin() + taken);
    }
}

std::vector<Look> looksOf(const Groom& groom)
{
    if (groom.looks.size() == groom.points.size()) return groom.looks;

    std::vector<Look> looks(groom.points.size());
    for (const Strand& strand : groom.strands)
        for (std::uint32_t i = 0; i < strand.pointCount; ++i)
        {
            const float t = strand.pointCount > 1 ? static_cast<float>(i) / static_cast<float>(strand.pointCount - 1) : 0;
            looks[strand.firstPoint + i] = {add(mul(strand.color, 1 - t), mul(strand.tipColor, t)),
                {strand.rootUv[0] + (strand.tipUv[0] - strand.rootUv[0]) * t, strand.rootUv[1] + (strand.tipUv[1] - strand.rootUv[1]) * t}};
        }
    return looks;
}

std::vector<Ribbons> ribbonsOf(const Groom& groom, std::uint32_t every, float width)
{
    constexpr std::size_t MostVertices = 65535;
    std::vector<Ribbons> meshes;
    std::uint64_t random = 0xC0AC29B7C97C50DDull;
    for (std::size_t s = 0; s < groom.strands.size(); s += std::max(1u, every))
    {
        const Strand& strand = groom.strands[s];
        if (strand.pointCount < 2) continue;

        // Every other point, fewer of a long strand's, and the last.
        std::vector<Vec3> line;
        for (std::uint32_t i = 0, step = std::max(2u, (strand.pointCount + 7) / 8); i + 1 < strand.pointCount; i += step) line.push_back(groom.points[strand.firstPoint + i]);
        line.push_back(groom.points[strand.firstPoint + strand.pointCount - 1]);
        if (meshes.empty() || meshes.back().positions.size() + line.size() * 2 > MostVertices) meshes.emplace_back();
        Ribbons& mesh = meshes.back();

        // Turned any way about itself, as light comes from anywhere.
        const Vec3 facing = normalize({unitRandom(random) - 0.5f, unitRandom(random) - 0.5f, unitRandom(random) - 0.5f});
        for (std::size_t i = 0; i < line.size(); ++i)
        {
            const Vec3 ahead = sub(line[std::min(i + 1, line.size() - 1)], line[i ? i - 1 : 0]);
            const Vec3 aside = mul(normalize(cross(facing, ahead), {1, 0, 0}), width / 2);
            const auto vertex = static_cast<std::uint16_t>(mesh.positions.size());
            mesh.positions.push_back(add(line[i], aside));
            mesh.positions.push_back(sub(line[i], aside));
            mesh.uvs.insert(mesh.uvs.end(), 2, strand.solidUv);
            if (i + 1 == line.size()) continue;

            for (const int corner : {0, 1, 2, 2, 1, 3}) mesh.indices.push_back(static_cast<std::uint16_t>(vertex + corner));
        }
    }
    return meshes;
}

std::vector<float> placesAlong(std::span<const Vec3> points, float longest)
{
    constexpr float AtRoot = 0.3f, AtTip = 0.4f; // Of the places, those that keep to `longest`
    std::vector<float> places(points.size());
    for (std::size_t i = 1; i < points.size(); ++i) places[i] = places[i - 1] + length(sub(points[i], points[i - 1]));
    const float whole = points.empty() ? 0 : places.back();
    if (whole <= 0) return places;

    for (float& place : places)
    {
        if (whole <= longest) place /= whole;
        else if (place < AtRoot * longest) place /= longest;
        else if (whole - place < AtTip * longest) place = 1 - (whole - place) / longest;
        else place = AtRoot + (1 - AtRoot - AtTip) * (place - AtRoot * longest) / (whole - (AtRoot + AtTip) * longest);
    }
    return places;
}

void append(Groom& into, Groom&& from)
{
    into.looks = looksOf(into);
    const auto looks = looksOf(from);
    into.looks.insert(into.looks.end(), looks.begin(), looks.end());
    const auto offset = static_cast<std::uint32_t>(into.points.size());
    for (auto& strand : from.strands)
    {
        strand.firstPoint += offset;
        into.strands.push_back(strand);
    }
    into.points.insert(into.points.end(), from.points.begin(), from.points.end());
    into.rootsTraced += from.rootsTraced;
    into.cards += from.cards;
    into.usedTexture |= from.usedTexture;
}
}
