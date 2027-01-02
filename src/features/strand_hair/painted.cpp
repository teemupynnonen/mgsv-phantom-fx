// Painted-hair strand extraction; painted.hpp describes it.
#include "features/strand_hair/painted.hpp"

#include <algorithm>
#include <numbers>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace phantom_fx::strand_hair
{
namespace
{
struct Triangle
{
    const PaintedMesh* mesh{};
    std::uint32_t a{}, b{}, c{};
    float cumulativeArea{};
};

float randomUnit(std::uint64_t& state) noexcept
{
    state += 0x9E3779B97F4A7C15ull;
    std::uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return static_cast<float>(z >> 40) / 16777216.0f;
}

Vec3 minus(const Vec3& a, const Vec3& b) noexcept
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

Vec3 plus(const Vec3& a, const Vec3& b) noexcept
{
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

Vec3 scaled(const Vec3& a, float s) noexcept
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

Vec3 normalized(const Vec3& a, const Vec3& fallback = {0, -1, 0}) noexcept
{
    const float l = length(a);
    return l > 1e-12f ? scaled(a, 1.0f / l) : fallback;
}

float dot(const Vec3& a, const Vec3& b) noexcept
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

float texelLuma(const AlphaImage& texture, const std::vector<float>& luma, int x, int y) noexcept
{
    const int w = static_cast<int>(texture.width), h = static_cast<int>(texture.height);
    const int wx = ((x % w) + w) % w, wy = ((y % h) + h) % h;
    return luma[static_cast<std::size_t>(wy) * texture.width + static_cast<std::size_t>(wx)];
}

float sampleLuma(const AlphaImage& texture, const std::vector<float>& luma, const Vec2& uv) noexcept
{
    const int w = static_cast<int>(texture.width), h = static_cast<int>(texture.height);
    const float x = (uv[0] - std::floor(uv[0])) * static_cast<float>(w) - 0.5f;
    const float y = (uv[1] - std::floor(uv[1])) * static_cast<float>(h) - 0.5f;
    const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
    const float top = texelLuma(texture, luma, x0, y0) * (1.0f - fx) + texelLuma(texture, luma, x0 + 1, y0) * fx;
    const float bottom = texelLuma(texture, luma, x0, y0 + 1) * (1.0f - fx) + texelLuma(texture, luma, x0 + 1, y0 + 1) * fx;
    return top * (1.0f - fy) + bottom * fy;
}

Vec2 textureFlow(const AlphaImage& texture, const std::vector<float>& luma, const Vec2& uv) noexcept
{
    const int w = static_cast<int>(texture.width), h = static_cast<int>(texture.height);
    const int cx = static_cast<int>(std::floor((uv[0] - std::floor(uv[0])) * static_cast<float>(w)));
    const int cy = static_cast<int>(std::floor((uv[1] - std::floor(uv[1])) * static_cast<float>(h)));
    float jxx = 0, jxy = 0, jyy = 0;
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx)
        {
            const int x = cx + dx, y = cy + dy;
            const float gx = texelLuma(texture, luma, x + 1, y) - texelLuma(texture, luma, x - 1, y);
            const float gy = texelLuma(texture, luma, x, y + 1) - texelLuma(texture, luma, x, y - 1);
            jxx += gx * gx;
            jxy += gx * gy;
            jyy += gy * gy;
        }
    if (jxx + jyy < 1e-8f) return {0, 1};
    const float angle = 0.5f * std::atan2(2.0f * jxy, jxx - jyy);
    return {-std::sin(angle), std::cos(angle)};
}
}

Groom extractPainted(std::span<const PaintedMesh> meshes, const AlphaImage& texture, const PaintedSettings& settings)
{
    Groom groom;
    groom.usedTexture = texture.valid();
    if (!texture.valid() || settings.roots == 0 || settings.pointsPerStrand < 2) return groom;

    std::vector<float> luma(static_cast<std::size_t>(texture.width) * texture.height);
    for (std::size_t i = 0; i < luma.size(); ++i)
        luma[i] = (0.2126f * texture.rgba[4 * i] + 0.7152f * texture.rgba[4 * i + 1] + 0.0722f * texture.rgba[4 * i + 2]) / 255.0f;

    std::vector<Triangle> triangles;
    float totalArea = 0;
    for (const PaintedMesh& mesh : meshes)
    {
        if (mesh.positions.empty() || mesh.positions.size() != mesh.uvs.size() || mesh.indices.size() < 3) continue;
        for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
        {
            const std::uint32_t a = mesh.indices[t], b = mesh.indices[t + 1], c = mesh.indices[t + 2];
            if (a >= mesh.positions.size() || b >= mesh.positions.size() || c >= mesh.positions.size()) continue;
            const Vec3 e = minus(mesh.positions[b], mesh.positions[a]);
            const Vec3 f = minus(mesh.positions[c], mesh.positions[a]);
            const float area = 0.5f * length(cross(e, f));
            if (!(area > 1e-12f)) continue;
            totalArea += area;
            triangles.push_back({&mesh, a, b, c, totalArea});
        }
    }
    if (triangles.empty() || totalArea <= 0) return groom;

    groom.points.reserve(static_cast<std::size_t>(settings.roots) * settings.pointsPerStrand);
    groom.strands.reserve(settings.roots);
    std::uint64_t rng = settings.seed;
    const Vec3 down{0, -1, 0};
    const std::uint32_t maxAttempts = settings.roots * 60;

    for (std::uint32_t attempt = 0; attempt < maxAttempts && groom.strands.size() < settings.roots; ++attempt)
    {
        const float targetArea = randomUnit(rng) * totalArea;
        const auto found = std::lower_bound(triangles.begin(), triangles.end(), targetArea,
            [](const Triangle& triangle, float value) { return triangle.cumulativeArea < value; });
        const Triangle& triangle = found == triangles.end() ? triangles.back() : *found;
        const PaintedMesh& mesh = *triangle.mesh;

        float r1 = randomUnit(rng), r2 = randomUnit(rng);
        if (r1 + r2 > 1.0f)
        {
            r1 = 1.0f - r1;
            r2 = 1.0f - r2;
        }
        const float b0 = 1.0f - r1 - r2, b1 = r1, b2 = r2;

        const Vec3& p0 = mesh.positions[triangle.a];
        const Vec3& p1 = mesh.positions[triangle.b];
        const Vec3& p2 = mesh.positions[triangle.c];
        const Vec2& uv0 = mesh.uvs[triangle.a], uv1 = mesh.uvs[triangle.b], uv2 = mesh.uvs[triangle.c];
        const Vec2 uv{b0 * uv0[0] + b1 * uv1[0] + b2 * uv2[0], b0 * uv0[1] + b1 * uv1[1] + b2 * uv2[1]};
        const float rootLuma = sampleLuma(texture, luma, uv);
        if (rootLuma >= settings.hairLuma || rootLuma <= settings.darkestLuma) continue;

        const Vec3 root{b0 * p0[0] + b1 * p1[0] + b2 * p2[0], b0 * p0[1] + b1 * p1[1] + b2 * p2[1], b0 * p0[2] + b1 * p1[2] + b2 * p2[2]};
        const Vec3 normal = normalized(cross(minus(p1, p0), minus(p2, p0)), {0, 0, 1});
        const Vec3 e1 = minus(p1, p0), e2 = minus(p2, p0);
        const float du1 = uv1[0] - uv0[0], dv1 = uv1[1] - uv0[1];
        const float du2 = uv2[0] - uv0[0], dv2 = uv2[1] - uv0[1];
        const float determinant = du1 * dv2 - du2 * dv1;
        Vec3 flow{0, -1, 0};
        if (std::abs(determinant) > 1e-12f)
        {
            const Vec2 flow2D = textureFlow(texture, luma, uv);
            const Vec3 dpdu = scaled(minus(scaled(e1, dv2), scaled(e2, dv1)), 1.0f / determinant);
            const Vec3 dpdv = scaled(minus(scaled(e2, du1), scaled(e1, du2)), 1.0f / determinant);
            Vec3 tangent = normalized(plus(scaled(dpdu, flow2D[0]), scaled(dpdv, flow2D[1])), down);
            if (dot(tangent, down) < 0) tangent = scaled(tangent, -1.0f);
            flow = normalized(plus(scaled(tangent, settings.flowWeight), scaled(down, 1.0f - settings.flowWeight)), down);
        }
        if (dot(flow, down) < 0) flow = scaled(flow, -1.0f);

        const Vec3 lateral = normalized(cross(normal, flow), {1, 0, 0});
        const float registerLength = settings.strandLength * (0.65f + 0.7f * randomUnit(rng));
        const float lateralFactor = (randomUnit(rng) * 2.0f - 1.0f) * settings.lateralSpread;
        const auto color = texture.sample(uv[0], uv[1]);

        Strand strand;
        strand.firstPoint = static_cast<std::uint32_t>(groom.points.size());
        strand.pointCount = settings.pointsPerStrand;
        strand.mesh = mesh.mesh;
        strand.radius = settings.radius;
        strand.sourceTriangle = static_cast<std::uint32_t>(found == triangles.end() ? triangles.size() - 1 : found - triangles.begin());
        strand.rootUv = uv;
        strand.tipUv = uv;
        strand.color = strand.tipColor = {color[0], color[1], color[2]};
        for (std::uint32_t i = 0; i < settings.pointsPerStrand; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(settings.pointsPerStrand - 1);
            Vec3 point = plus(root, scaled(flow, registerLength * t));
            point = plus(point, scaled(normal, settings.lift * (0.25f + 0.75f * t)));
            point = plus(point, scaled(lateral, lateralFactor * t));
            groom.points.push_back(point);
        }
        groom.strands.push_back(strand);
    }

    groom.rootsTraced = static_cast<std::uint32_t>(groom.strands.size());
    return groom;
}

Groom combInto(const Groom& painted, const Groom& hair, std::span<const Vec3> head, float reach, float least)
{
    Groom groom;
    groom.usedTexture = painted.usedTexture;
    if (head.empty()) return groom;

    Vec3 middle{};
    for (const Vec3& p : head) middle = plus(middle, scaled(p, 1.0f / static_cast<float>(head.size())));

    const auto looks = looksOf(hair);
    std::uint64_t rng = 0xA4093822299F31D0ull;
    for (const Strand& source : painted.strands)
    {
        const Vec3& root = painted.points[source.firstPoint];
        // Any of the strands about, nearer ones rather, so that neighbours do not all copy one.
        const Strand* beside = nullptr;
        std::uint32_t from = 0;
        float best = std::numeric_limits<float>::max();
        for (const Strand& strand : hair.strands)
        {
            const float luck = 0.6f + 0.8f * randomUnit(rng);
            // From its first half: a tip has no way left to run.
            for (std::uint32_t i = 0; i < strand.pointCount / 2; ++i)
            {
                const float away = length(minus(hair.points[strand.firstPoint + i], root));
                if (away > reach || away * luck >= best) continue;
                if (least > 0 && length(minus(hair.points[strand.firstPoint + strand.pointCount - 1], hair.points[strand.firstPoint + i])) < least) break;
                best = away * luck;
                beside = &strand;
                from = i;
            }
        }
        if (!beside) continue;

        Strand strand = *beside;
        strand.firstPoint = static_cast<std::uint32_t>(groom.points.size());
        strand.mesh = source.mesh;
        strand.sourceTriangle = source.sourceTriangle;
        const Vec3 apart = minus(root, hair.points[beside->firstPoint + from]);
        // Through the place, not only from it: hair that started at a gap's edge would leave the edge bare.
        from = static_cast<std::uint32_t>(randomUnit(rng) * static_cast<float>(from + 1));
        const float share = static_cast<float>(beside->pointCount - 1 - from) / static_cast<float>(beside->pointCount - 1);
        for (std::uint32_t i = 0; i < strand.pointCount; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(strand.pointCount - 1);
            const float at = static_cast<float>(from) + t * share * static_cast<float>(beside->pointCount - 1);
            const std::uint32_t below = std::min(static_cast<std::uint32_t>(at), beside->pointCount - 2);
            const Vec3 &a = hair.points[beside->firstPoint + below], &b = hair.points[beside->firstPoint + below + 1];
            Vec3 point = plus(plus(a, scaled(minus(b, a), at - static_cast<float>(below))), scaled(apart, 1 - 0.3f * t));

            // Over the curve of the head, not through it.
            const auto skin = std::ranges::min_element(head, {}, [&](const Vec3& p) { return length(minus(p, point)); });
            const Vec3 out = minus(point, middle);
            const float lowest = length(minus(*skin, middle)) + 0.0005f + 0.0025f * std::min(1.0f, 3 * t);
            if (length(out) < lowest) point = plus(middle, scaled(normalized(out), lowest));
            groom.points.push_back(point);
            const Look &here = looks[beside->firstPoint + below], &next = looks[beside->firstPoint + below + 1];
            const float past = at - static_cast<float>(below);
            groom.looks.push_back({plus(here.color, scaled(minus(next.color, here.color), past)),
                {here.uv[0] + (next.uv[0] - here.uv[0]) * past, here.uv[1] + (next.uv[1] - here.uv[1]) * past}});
        }
        // The head's vertices are far apart, which leaves steps in what was pushed off them.
        for (int pass = 0; pass < 4; ++pass)
            for (std::uint32_t i = strand.firstPoint + 1; i + 1 < strand.firstPoint + strand.pointCount; ++i)
                groom.points[i] = plus(scaled(groom.points[i], 0.5f), scaled(plus(groom.points[i - 1], groom.points[i + 1]), 0.25f));
        groom.strands.push_back(strand);
        ++groom.rootsTraced;
    }
    return groom;
}

void plant(Groom& hair, const Groom& sites, float furthestBack, float reach)
{
    constexpr std::size_t Nearest = 8; // One of these, so that no two dozen strands grow from one place
    std::uint64_t rng = 0xC97C50DD3F84D5B5ull;
    std::vector<std::pair<float, std::uint32_t>> near(sites.strands.size());
    if (near.empty()) return;

    const std::size_t taken = std::min(Nearest, near.size());
    for (const Strand& strand : hair.strands)
    {
        const Vec3 root = hair.points[strand.firstPoint];
        if (root[2] < furthestBack || strand.pointCount < 2) continue;

        for (std::uint32_t s = 0; s < near.size(); ++s) near[s] = {length(minus(sites.points[sites.strands[s].firstPoint], root)), s};
        std::ranges::partial_sort(near, near.begin() + static_cast<std::ptrdiff_t>(taken));
        if (near[0].first > reach) continue;

        const auto chosen = near[std::min(taken - 1, static_cast<std::size_t>(randomUnit(rng) * static_cast<float>(taken)))].second;
        const Vec3 apart = minus(sites.points[sites.strands[chosen].firstPoint], root);
        for (std::uint32_t i = 0; i < strand.pointCount; ++i)
        {
            const float left = 1 - static_cast<float>(i) / static_cast<float>(strand.pointCount - 1);
            Vec3& point = hair.points[strand.firstPoint + i];
            point = plus(point, scaled(apart, left * left));
        }
    }
}

void softenHairline(Groom& hair, const Groom& sites, const Vec3& middle, const Vec3& wound, float about, float reach)
{
    constexpr int Sectors = 8;
    std::uint64_t rng = 0x3BD39E10CB0EF593ull;
    std::erase_if(hair.strands, [&](Strand& strand) {
        const Vec3& root = hair.points[strand.firstPoint];
        if (length(minus(root, wound)) < about) return false;

        const Vec3 out = normalized(minus(root, middle));
        const Vec3 across = normalized(minus({1, 0, 0}, scaled(out, out[0]))), up{out[1] * across[2] - out[2] * across[1], out[2] * across[0] - out[0] * across[2], out[0] * across[1] - out[1] * across[0]};
        // The ways from it that hair still grows towards; how densely differs all over the head, and tells nothing.
        std::array<bool, Sectors> grows{};
        bool isOnScalp = false;
        for (const Strand& site : sites.strands)
        {
            const Vec3 off = minus(sites.points[site.firstPoint], root);
            const float far = length(off);
            if (far > reach) continue;

            isOnScalp = true;
            if (far < 0.5f * reach) continue;
            const auto dot = [&](const Vec3& axis) { return off[0] * axis[0] + off[1] * axis[1] + off[2] * axis[2]; };
            const float turn = std::atan2(dot(up), dot(across)) / (2 * std::numbers::pi_v<float>) + 0.5f;
            grows[std::min(Sectors - 1, static_cast<int>(turn * Sectors))] = true;
        }
        const float chance = randomUnit(rng);
        if (!isOnScalp) return false;

        // Three or four of them at the edge.
        const float edge = std::min(1.0f, static_cast<float>(std::ranges::count(grows, false)) / (Sectors * 0.375f));
        strand.radius *= 1 - 0.4f * edge;
        return chance < 0.8f * edge * edge;
    });
}

Groom takeFringe(Groom& hair, const Groom& sites, std::span<const Vec3> head, const Vec3& face, float over)
{
    const auto isOverSkin = [&](const Vec3& p) {
        if (p[1] < face[1] || p[2] < face[2]) return false;

        float skin = std::numeric_limits<float>::max(), grown = skin;
        for (const Vec3& h : head) skin = std::min(skin, length(minus(h, p)));
        for (const Strand& site : sites.strands) grown = std::min(grown, length(minus(sites.points[site.firstPoint], p)));
        return grown > skin + over;
    };
    const auto looks = looksOf(hair);
    Groom fringe, rest;
    fringe.usedTexture = rest.usedTexture = hair.usedTexture;
    rest.rootsTraced = hair.rootsTraced;
    rest.cards = hair.cards;
    for (const Strand& strand : hair.strands)
    {
        const auto first = hair.points.begin() + strand.firstPoint;
        Groom& into = std::any_of(first, first + strand.pointCount, isOverSkin) ? fringe : rest;
        Strand moved = strand;
        moved.firstPoint = static_cast<std::uint32_t>(into.points.size());
        into.points.insert(into.points.end(), first, first + strand.pointCount);
        into.looks.insert(into.looks.end(), looks.begin() + strand.firstPoint, looks.begin() + strand.firstPoint + strand.pointCount);
        into.strands.push_back(moved);
    }
    hair = std::move(rest);
    return fringe;
}

Groom bareOf(const Groom& sites, const Groom& hair, std::size_t least, float about)
{
    // The hair's lines, a point every couple of millimetres, by cells as wide as the reach.
    struct Place
    {
        Vec3 at{};
        std::uint32_t strand{};
    };
    const auto cellOf = [&](float value) { return static_cast<std::int64_t>(std::floor(value / about)) & 0x1FFFFF; };
    const auto keyOf = [&](std::int64_t x, std::int64_t y, std::int64_t z) { return (x & 0x1FFFFF) << 42 | (y & 0x1FFFFF) << 21 | (z & 0x1FFFFF); };
    std::unordered_map<std::int64_t, std::vector<Place>> cells;
    for (std::uint32_t s = 0; s < hair.strands.size(); ++s)
        for (std::uint32_t i = 0; i + 1 < hair.strands[s].pointCount; ++i)
        {
            const Vec3 &a = hair.points[hair.strands[s].firstPoint + i], &b = hair.points[hair.strands[s].firstPoint + i + 1];
            const int steps = std::max(1, static_cast<int>(length(minus(b, a)) / 0.002f));
            for (int k = 0; k < steps; ++k)
            {
                const Vec3 at = plus(a, scaled(minus(b, a), static_cast<float>(k) / static_cast<float>(steps)));
                cells[keyOf(cellOf(at[0]), cellOf(at[1]), cellOf(at[2]))].push_back({at, s});
            }
        }

    Groom bare;
    bare.usedTexture = sites.usedTexture;
    std::unordered_set<std::uint32_t> found;
    for (const Strand& site : sites.strands)
    {
        const Vec3& root = sites.points[site.firstPoint];
        found.clear();
        for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                {
                    const auto cell = cells.find(keyOf(cellOf(root[0]) + dx, cellOf(root[1]) + dy, cellOf(root[2]) + dz));
                    if (cell == cells.end()) continue;
                    for (const Place& place : cell->second)
                        if (length(minus(place.at, root)) < about) found.insert(place.strand);
                }
        if (found.size() >= least) continue;

        Strand strand = site;
        strand.firstPoint = static_cast<std::uint32_t>(bare.points.size());
        const auto first = sites.points.begin() + site.firstPoint;
        bare.points.insert(bare.points.end(), first, first + site.pointCount);
        bare.strands.push_back(strand);
    }
    return bare;
}

void liftOff(Groom& hair, std::span<const PaintedMesh> meshes, const UvBox& leftOut, float lowest, float clearance)
{
    Vec3 middle{};
    std::size_t count = 0;
    for (const PaintedMesh& mesh : meshes)
        for (const Vec3& p : mesh.positions)
            if (p[1] > lowest)
            {
                middle = plus(middle, p);
                ++count;
            }
    if (!count) return;
    middle = scaled(middle, 1 / static_cast<float>(count));

    // How far out the head reaches in each direction from its middle, on a cube's faces: cells by latitude would shrink to
    // slivers at the crown that no sample meets.
    constexpr int Side = 48;
    std::vector<float> reaches(static_cast<std::size_t>(Side) * Side * 6);
    const auto directionOf = [&](const Vec3& out) {
        int axis = 0;
        for (int i = 1; i < 3; ++i)
            if (std::abs(out[i]) > std::abs(out[axis])) axis = i;
        const float along = std::abs(out[axis]);
        const auto cellOf = [&](float value) { return std::clamp(static_cast<int>((value / along + 1) * 0.5f * Side), 0, Side - 1); };
        const int face = axis * 2 + (out[axis] < 0 ? 1 : 0);
        return (static_cast<std::size_t>(face) * Side + cellOf(out[(axis + 1) % 3])) * Side + cellOf(out[(axis + 2) % 3]);
    };
    for (const PaintedMesh& mesh : meshes)
        for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
        {
            const std::uint32_t corners[]{mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
            if (std::ranges::any_of(corners, [&](std::uint32_t c) {
                    return c >= mesh.positions.size() || c >= mesh.uvs.size()
                        || (mesh.uvs[c][0] >= leftOut.from[0] && mesh.uvs[c][0] < leftOut.to[0] && mesh.uvs[c][1] >= leftOut.from[1] && mesh.uvs[c][1] < leftOut.to[1]);
                }))
                continue;
            const Vec3 &a = mesh.positions[corners[0]], e = minus(mesh.positions[corners[1]], a), f = minus(mesh.positions[corners[2]], a);
            const int steps = std::max(1, static_cast<int>(std::max(length(e), length(f)) / 0.001f));
            for (int i = 0; i <= steps; ++i)
                for (int j = 0; i + j <= steps; ++j)
                {
                    const Vec3 out = minus(plus(a, plus(scaled(e, static_cast<float>(i) / steps), scaled(f, static_cast<float>(j) / steps))), middle);
                    const float far = length(out);
                    if (far < 1e-6f) continue;
                    float& reach = reaches[directionOf(out)];
                    reach = std::max(reach, far);
                }
        }
    for (Vec3& point : hair.points)
    {
        if (point[1] <= lowest) continue;
        const Vec3 out = minus(point, middle);
        const float far = length(out);
        if (far < 1e-6f) continue;
        const float reach = reaches[directionOf(out)];
        if (reach > 0 && far < reach + clearance) point = plus(middle, scaled(out, (reach + clearance) / far));
    }
}
}
