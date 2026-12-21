#include "ffx_model.hpp"

namespace denoiser_compare
{
namespace
{
constexpr int Tile = 8, MaskWidth = 8, MaskHeight = 4, KernelRadius = 8;

float kernelWeight(int i)
{
    const auto raw = [](int k) { return std::exp(-3.0f * static_cast<float>(k * k) / ((KernelRadius + 1.0f) * (KernelRadius + 1.0f))); };
    float sum = raw(0);
    for (int c = 1; c <= KernelRadius; ++c) sum += 2.0f * raw(c);
    return raw(i) / sum;
}

struct TileMeta
{
    bool cleared{}, light{};
};
}

Plane<float> FfxModel::denoise(const Frame& f)
{
    const int w = f.width, h = f.height;
    if (history.width != w || history.height != h)
    {
        history = Plane<Vec2>(w, h);
        lastMoments = Plane<Vec3>(w, h);
        lastViewZ = Plane<float>(w, h, SkyViewZ);
        fresh = true;
    }

    // The trace's 8x4 masks: the sky and pixels past the edge count as lit.
    const int maskColumns = (w + MaskWidth - 1) / MaskWidth, maskRows = (h + MaskHeight - 1) / MaskHeight;
    Plane<std::uint8_t> maskAll(maskColumns, maskRows, 1), maskAny(maskColumns, maskRows, 0);
    for (int my = 0; my < maskRows; ++my)
        for (int mx = 0; mx < maskColumns; ++mx)
            for (int y = my * MaskHeight; y < (my + 1) * MaskHeight; ++y)
                for (int x = mx * MaskWidth; x < (mx + 1) * MaskWidth; ++x)
                {
                    const bool lit = !f.lit.inside(x, y) || !isReceiver(f, x, y) || f.lit(x, y) > 0.5f;
                    if (lit) maskAny(mx, my) = 1;
                    else maskAll(mx, my) = 0;
                }

    const int tileColumns = (w + Tile - 1) / Tile, tileRows = (h + Tile - 1) / Tile;
    Plane<TileMeta> meta(tileColumns, tileRows);
    Plane<Vec2> reprojection(w, h);
    Plane<Vec3> moments(w, h);

    // ---- The temporal pass (ClassifyShadowTiles) ----
    for (int ty = 0; ty < tileRows; ++ty)
        for (int tx = 0; tx < tileColumns; ++tx)
        {
            const auto clear = [&](float value, bool light) {
                meta(tx, ty) = {true, light};
                for (int y = ty * Tile; y < std::min(h, (ty + 1) * Tile); ++y)
                    for (int x = tx * Tile; x < std::min(w, (tx + 1) * Tile); ++x)
                    {
                        reprojection(x, y) = {value, 0.0f};
                        moments(x, y) = {value, 0.0f, isReceiver(f, x, y) ? 1.0f : 0.0f};
                    }
            };

            bool anyReceiver = false;
            for (int y = ty * Tile; y < std::min(h, (ty + 1) * Tile); ++y)
                for (int x = tx * Tile; x < std::min(w, (tx + 1) * Tile); ++x) anyReceiver |= isReceiver(f, x, y);
            if (!anyReceiver)
            {
                clear(0.0f, false);
                continue;
            }

            // As far as the filters reach: 6 mask rows and 3 mask columns around.
            bool allLight = true, allShadow = true;
            for (int j = -2; j <= 3; ++j)
                for (int i = -1; i <= 1; ++i)
                {
                    const int mx = std::clamp(tx + i, 0, maskColumns - 1), my = std::clamp(ty * 2 + j, 0, maskRows - 1);
                    allLight &= maskAll(mx, my) != 0;
                    allShadow &= maskAny(mx, my) == 0;
                }
            if (allLight || allShadow)
            {
                clear(allLight ? 1.0f : 0.0f, allLight);
                continue;
            }

            for (int y = ty * Tile; y < std::min(h, (ty + 1) * Tile); ++y)
                for (int x = tx * Tile; x < std::min(w, (tx + 1) * Tile); ++x)
                {
                    if (!isReceiver(f, x, y))
                    {
                        reprojection(x, y) = {};
                        moments(x, y) = {};
                        continue;
                    }

                    // The quad's nearest pixel's motion (FFX_DNSR_Shadows_GetClosestVelocity).
                    Vec3 motion = f.motion(x, y);
                    float nearest = f.viewZ(x, y);
                    for (int q = 0; q < 4; ++q)
                    {
                        const int qx = std::min((x & ~1) + (q & 1), w - 1), qy = std::min((y & ~1) + (q >> 1), h - 1);
                        if (f.viewZ(qx, qy) < nearest)
                        {
                            nearest = f.viewZ(qx, qy);
                            motion = f.motion(qx, qy);
                        }
                    }

                    // AMD's 17x17 Gaussian among the neighbours on the pixel's surface (SurfaceNeighbourhood).
                    const Vec3 position = f.position(x, y), normal = f.normal(x, y);
                    const float tolerance = 0.05f * length(position - f.camera.eye);
                    float litSum = 0.0f, total = 0.0f, squares = 0.0f;
                    for (int j = -KernelRadius; j <= KernelRadius; ++j)
                        for (int i = -KernelRadius; i <= KernelRadius; ++i)
                        {
                            const int nx = x + i, ny = y + j;
                            if (!f.lit.inside(nx, ny) || !isReceiver(f, nx, ny)) continue;

                            const Vec3 apart = f.position(nx, ny) - position;
                            if (std::abs(dot(normal, apart)) > tolerance || std::abs(dot(f.normal(nx, ny), apart)) > tolerance) continue;

                            const float weight = kernelWeight(std::abs(i)) * kernelWeight(std::abs(j));
                            litSum += weight * f.lit(nx, ny);
                            total += weight;
                            squares += weight * weight;
                        }
                    const float effectiveSamples = squares > 0.0f ? total * total / squares : 1.0f;
                    const float mean = total > 0.0f ? litSum / total : 0.0f;

                    const float current = f.lit(x, y);
                    const Vec2 historyUv{(x + 0.5f) / w + motion.x, (y + 0.5f) / h + motion.y};

                    // The history and moments from the last frame's 2x2 on the pixel's surface (ReprojectFromSurface).
                    const float linearDepth = f.staticPreviousViewZ(x, y);
                    const float alignment = std::pow(1.0f - dot(normalize(f.camera.eye - position), normal), 8.0f);
                    const float depthTolerance = lerp(1e-2f, 1e-1f, alignment);
                    const float atX = historyUv.x * w - 0.5f, atY = historyUv.y * h - 0.5f;
                    const int cx = static_cast<int>(std::floor(atX)), cy = static_cast<int>(std::floor(atY));
                    const float fx = atX - cx, fy = atY - cy;
                    float surfaceHistory = 0.0f, weights = 0.0f;
                    Vec3 previousMoments{};
                    for (int t = 0; t < 4; ++t)
                    {
                        const int ox = t & 1, oy = t >> 1, px = cx + ox, py = cy + oy;
                        if (!history.inside(px, py)) continue;
                        if (std::abs(lastViewZ(px, py) - linearDepth) / linearDepth >= depthTolerance) continue;

                        const float weight = (ox ? fx : 1.0f - fx) * (oy ? fy : 1.0f - fy);
                        surfaceHistory += weight * history(px, py).x;
                        previousMoments = previousMoments + lastMoments(px, py) * weight;
                        weights += weight;
                    }
                    const bool hasHistory = weights >= 0.01f;
                    if (hasHistory)
                    {
                        surfaceHistory /= weights;
                        previousMoments = previousMoments * (1.0f / weights);
                    }
                    else previousMoments = {};

                    const float samples = previousMoments.z + 1.0f;
                    const float newMean = previousMoments.x + (current - previousMoments.x) / samples;
                    const float newSquares = previousMoments.y + (current - previousMoments.x) * (current - newMean);
                    float variance = samples > 1.0f ? newSquares / (samples - 1.0f) : 1.0f;
                    Vec3 m{newMean, newSquares, samples};

                    // The history clamped to the neighbourhood, its spread widened by the most its mean can be off by chance.
                    const float spatialVariance = std::max(mean - mean * mean, 0.0f) + 0.25f / effectiveSamples;
                    const float deviation = std::sqrt(spatialVariance);
                    float previous = current;
                    if (!fresh)
                    {
                        if (hasHistory) previous = surfaceHistory;
                        else
                        {
                            // FFX_DNSR_Shadows_ReadHistory: bilinear, clamped.
                            const float a = lerp(history.clamped(cx, cy).x, history.clamped(cx + 1, cy).x, fx);
                            const float b = lerp(history.clamped(cx, cy + 1).x, history.clamped(cx + 1, cy + 1).x, fx);
                            previous = lerp(a, b, fy);
                        }
                    }
                    const float clamped = std::clamp(previous, mean - 0.5f * deviation, mean + 0.5f * deviation);
                    const float discontinuity = (previous - mean) / std::max(0.5f * deviation, 0.001f);
                    m.z *= std::exp(-discontinuity * discontinuity / 20.0f);
                    if (m.z < 16.0f) variance = std::max(variance, spatialVariance) * std::max(16.0f - m.z, 1.0f);

                    const float historyWeight = std::sqrt(std::max(8.0f - m.z, 0.0f) / 8.0f);
                    reprojection(x, y) = {lerp(clamped, current, lerp(0.05f, 1.0f, historyWeight)), variance};
                    moments(x, y) = m;
                }
        }

    // ---- The three a-trous passes (FilterShadows) ----
    const auto filter = [&](const Plane<Vec2>& input, int step, Plane<Vec2>& output, bool writesCleared) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                const TileMeta& t = meta(x / Tile, y / Tile);
                if (t.cleared)
                {
                    if (writesCleared) output(x, y) = {t.light ? 1.0f : 0.0f, 0.0f};
                    continue;
                }
                if (!isReceiver(f, x, y))
                {
                    output(x, y) = {};
                    continue;
                }

                const Vec2 centre = input(x, y);
                const Vec3 centreNormal = f.normal(x, y);
                const float centreDepth = f.viewZ(x, y);
                // Depth sigma 1 m plus 5% of the depth (gi_shadow_filter.hlsl).
                const float depthSigma = 1.0f + 0.05f * centreDepth;

                const float varianceKernel[2][2]{{0.25f, 0.125f}, {0.125f, 0.0625f}};
                float variance = 0.0f;
                for (int j = -1; j <= 1; ++j)
                    for (int i = -1; i <= 1; ++i) variance += varianceKernel[std::abs(i)][std::abs(j)] * input.clamped(x + i, y + j).y;
                const float deviation = std::sqrt(std::max(variance + 1e-9f, 0.0f));

                const float kernel[2]{1.0f, 2.0f / 3.0f};
                float weightSum = 1.0f;
                Vec2 shadowSum = centre;
                for (int j = -1; j <= 1; ++j)
                    for (int i = -1; i <= 1; ++i)
                    {
                        if (i == 0 && j == 0) continue;

                        const int nx = std::clamp(x + i * step, 0, w - 1), ny = std::clamp(y + j * step, 0, h - 1);
                        if (!isReceiver(f, nx, ny)) continue;

                        const Vec2 neighbour = input(nx, ny);
                        float weight = kernel[std::abs(i)] * kernel[std::abs(j)];
                        weight *= std::exp(-std::abs(centre.x - neighbour.x) / deviation);
                        weight *= std::exp(-std::abs(centreDepth - f.viewZ(nx, ny)) / depthSigma);
                        weight *= std::pow(saturate(dot(centreNormal, f.normal(nx, ny))), 32.0f);
                        shadowSum = shadowSum + Vec2{weight * neighbour.x, weight * weight * neighbour.y};
                        weightSum += weight;
                    }

                output(x, y) = {shadowSum.x / weightSum, shadowSum.y / (weightSum * weightSum)};
            }
    };

    // The first pass writes the next frame's history; the second writes back where the temporal pass wrote, whose
    // cleared tiles hold their value there already; the third the shadow, with some contrast restored.
    filter(reprojection, 1, history, true);
    filter(history, 2, reprojection, false);
    Plane<Vec2> last(w, h);
    filter(reprojection, 4, last, true);

    Plane<float> shadow(w, h, 1.0f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const Vec2 r = last(x, y);
            shadow(x, y) = std::pow(std::abs(r.x), std::max(1.2f - r.y, 1.0f));
        }

    lastMoments = moments;
    lastViewZ = f.viewZ;
    fresh = false;
    return shadow;
}
}
