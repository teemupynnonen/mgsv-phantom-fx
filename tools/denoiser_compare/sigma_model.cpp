#include "sigma_model.hpp"

namespace denoiser_compare
{
namespace
{
constexpr int TileSize = 16;
constexpr float PlaneDistanceSensitivity = 0.02f, MaxPixelRadius = 32.0f, TemporalSigmaScale = 3.0f, MaxAccumulatedFrames = 7.0f;
constexpr float DisocclusionThreshold = 0.02f; // NRD_DISOCCLUSION_THRESHOLD
constexpr std::uint32_t MaxStabilizedFrames = 5; // SigmaSettings::maxStabilizedFrameNum's default

// g_Poisson12 (Shaders/Poisson.hlsli): xy the offset, z its length.
constexpr Vec3 Poisson12[12]{{-0.3177509f, -0.6384952f, 0.7131912f}, {-0.7963010f, -0.4942757f, 0.9372320f}, {-0.2626214f, 0.0265380f, 0.2639588f},
    {-0.6795349f, 0.1810046f, 0.7032285f}, {-0.5855870f, 0.6848688f, 0.9010868f}, {-0.0752315f, 0.6942975f, 0.6983615f},
    {0.4257782f, 0.7310253f, 0.8459817f}, {0.2692065f, 0.1102493f, 0.2909073f}, {0.7616182f, 0.1974156f, 0.7867879f},
    {0.8221347f, -0.2546771f, 0.8606776f}, {0.4116027f, -0.5635660f, 0.6978706f}, {0.0014600f, -0.3250217f, 0.3250250f}};

bool isLit(float p) { return p >= Fp16Max; }
bool isBackfaced(float p) { return p == 0.0f; }
float gaussian(float r) { return std::exp(-0.66f * r * r); }
float kernelRadiusInPixels(float hitDistance, float pixelSize, float scale)
{
    const float unclamped = hitDistance / pixelSize * scale;
    return std::clamp(unclamped, std::min(unclamped, 2.0f), MaxPixelRadius);
}

// NRD's mirror at the screen's edges, so no tap is wasted outside it.
float mirror(float uv)
{
    const float f = uv * 0.5f - std::floor(uv * 0.5f);
    return std::min(1.0f - std::abs(1.0f - f * 2.0f), 0.99999f);
}

// Rotators as MathLib keeps them: (cos, sin, -sin, cos).
struct Rotator
{
    float x, y, z, w;
};
Rotator rotatorOf(float angle) { return {std::cos(angle), std::sin(angle), -std::sin(angle), std::cos(angle)}; }

float weyl(float p, std::uint32_t n) { return std::fmod(p + static_cast<float>(n * 10368889u) / 16777216.0f, 1.0f); }

// Cubic B-spline filtering of a texture (TextureCubic, FilterBicubic).
float cubic(const Plane<Vec2>& tiles, float u, float v)
{
    const auto weights = [](float t, float out[4]) {
        const float t2 = t * t, t3 = t2 * t;
        out[0] = (1.0f - t) * (1.0f - t) * (1.0f - t) / 6.0f;
        out[1] = (4.0f - 6.0f * t2 + 3.0f * t3) / 6.0f;
        out[2] = (1.0f + 3.0f * t + 3.0f * t2 - 3.0f * t3) / 6.0f;
        out[3] = t3 / 6.0f;
    };
    const float px = u * tiles.width - 0.5f, py = v * tiles.height - 0.5f;
    const int ix = static_cast<int>(std::floor(px)), iy = static_cast<int>(std::floor(py));
    float wx[4], wy[4];
    weights(px - ix, wx);
    weights(py - iy, wy);
    float sum = 0.0f;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) sum += wx[i] * wy[j] * tiles.clamped(ix - 1 + i, iy - 1 + j).y;
    return sum;
}
}

float SigmaModel::packPenumbra(const Frame& f, int x, int y)
{
    if (!isReceiver(f, x, y) || f.lit(x, y) > 0.5f) return Fp16Max;

    // Kept off NRD's backfaced sentinel (0) when the blocker touches the surface, as gi_shadow.hlsl does.
    const float distance = std::max(f.occluder(x, y), 1e-3f);
    return distance >= Fp16Max ? Fp16Max : std::min(distance * f.sunTangent * 0.5f, 32768.0f);
}

Plane<float> SigmaModel::denoise(const Frame& f)
{
    const int w = f.width, h = f.height;
    if (output.width != w || output.height != h)
    {
        output = Plane<float>(w, h);
        historyViewZ = Plane<float>(w, h);
        historyLength = Plane<float>(w, h);
        frameIndex = 0;
    }

    // CLEAR_AND_RESTART on the first frame, RESTART on a camera cut; a restart stabilizes nothing.
    if (frameIndex == 0)
    {
        output = Plane<float>(w, h);
        historyViewZ = Plane<float>(w, h);
        historyLength = Plane<float>(w, h);
    }
    const bool restarts = frameIndex == 0 || f.cameraCut;
    const float frames = static_cast<float>(std::min(MaxStabilizedFrames, 7u));
    const float stabilizationStrength = restarts ? 0.0f : frames / (1.0f + frames);
    const float angle = weyl(1.0f / std::sqrt(3.0f), frameIndex) * 1.5707963f;
    const Rotator rotator = rotatorOf(angle), rotatorPost = rotatorOf(angle + 0.3926991f);

    // NRD's gUnproject: a pixel's size in world units at a view depth of 1.
    const float unproject = 2.0f * f.camera.tanY / h, minRectDim = static_cast<float>(std::min(w, h)) * unproject;

    Plane<float> penumbra(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) penumbra(x, y) = packPenumbra(f, x, y);

    // ---- Classify tiles: x 1 for a tile neither all lit nor all umbra, y its widest blur / 16, z all sky ----
    const int tilesX = (w + TileSize - 1) / TileSize, tilesY = (h + TileSize - 1) / TileSize;
    Plane<Vec3> tiles(tilesX, tilesY);
    for (int ty = 0; ty < tilesY; ++ty)
        for (int tx = 0; tx < tilesX; ++tx)
        {
            int lit = 0, umbra = 0, sky = 0;
            float radius = 0.0f;
            for (int y = ty * TileSize; y < (ty + 1) * TileSize; ++y)
                for (int x = tx * TileSize; x < (tx + 1) * TileSize; ++x)
                {
                    const int cx = std::min(x, w - 1), cy = std::min(y, h - 1);
                    const float p = penumbra(cx, cy), z = f.viewZ(cx, cy);
                    const bool inf = x >= w || y >= h || !(z < DenoisingRange), back = isBackfaced(p), l = isLit(p);
                    lit += (l || inf || back) ? 1 : 0;
                    umbra += (!l || inf || back) ? 1 : 0;
                    sky += inf ? 1 : 0;
                    if (!l && !inf) radius = std::max(radius, kernelRadiusInPixels(p, unproject * z, 1.0f));
                }
            const int all = TileSize * TileSize;
            tiles(tx, ty) = {(lit == all || umbra == all) ? 0.0f : 1.0f, saturate(radius / 16.0f), sky == all ? 1.0f : 0.0f};
        }

    // ---- Smooth tiles: x all sky, y the tiles' x blurred by how wide they blur ----
    Plane<Vec2> smooth(tilesX, tilesY);
    for (int ty = 0; ty < tilesY; ++ty)
        for (int tx = 0; tx < tilesX; ++tx)
        {
            const Vec3 centre = tiles(tx, ty);
            const float k = 1.01f / (centre.y + 0.01f);
            float blurry = 0.0f, sum = 0.0f;
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i)
                {
                    const float wgt = std::exp2(-k * static_cast<float>(i * i + j * j));
                    blurry += tiles.clamped(tx + i, ty + j).x * wgt;
                    sum += wgt;
                }
            smooth(tx, ty) = {centre.z, blurry / sum};
        }

    // ---- Blur and post-blur ----
    const auto blur = [&](const Plane<float>& inPenumbra, const Plane<float>* inShadow, const Rotator& rot, Plane<float>& outPenumbra,
                          Plane<float>& outShadow) {
        // The first pass takes its shadow from the penumbra's lit sentinel; the second the first's, packed.
        const auto shadowAt = [&](int x, int y) { return inShadow ? (*inShadow)(x, y) * (*inShadow)(x, y) : (isLit(inPenumbra(x, y)) ? 1.0f : 0.0f); };
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                if (smooth(x / TileSize, y / TileSize).x != 0.0f) continue;

                const float centrePenumbra = inPenumbra(x, y), viewZ = f.viewZ(x, y);
                if (!(viewZ < DenoisingRange)) continue;

                const Vec2 uv{(x + 0.5f) / w, (y + 0.5f) / h};
                const float tileValue = cubic(smooth, uv.x, uv.y);
                if (tileValue == 0.0f || isBackfaced(centrePenumbra))
                {
                    outPenumbra(x, y) = centrePenumbra;
                    outShadow(x, y) = std::sqrt(saturate(shadowAt(x, y)));
                    continue;
                }

                const Vec3 xv = f.camera.viewAt(uv, viewZ);
                const Vec3 nv = f.camera.directionToView(f.normal(x, y));
                const float pixelSize = unproject * viewZ, frustumSize = minRectDim * viewZ;
                const float noV = std::abs(dot(nv, normalize(-xv)));
                const float planeA = 1.0f / (PlaneDistanceSensitivity * frustumSize), planeB = -dot(nv, xv) * planeA;
                const auto geometry = [&](float weight, float zs, Vec3 xvs) {
                    weight *= smoothStep(1.0f, 0.0f, std::abs(dot(nv, xvs) * planeA + planeB));
                    return zs < DenoisingRange ? weight : 0.0f;
                };

                // Dense 5x5: the penumbra's size and a first filter.
                const float invCentrePenumbraInPixels = pixelSize / centrePenumbra;
                float sumShadow = 0.0f, sumPenumbra = 0.0f, result = 0.0f, estimate = 0.0f;
                for (int j = -2; j <= 2; ++j)
                    for (int i = -2; i <= 2; ++i)
                    {
                        const int px = std::clamp(x + i, 0, w - 1), py = std::clamp(y + j, 0, h - 1);
                        const float p = inPenumbra(px, py), zs = f.viewZ(px, py);
                        float weight = 1.0f;
                        if (i != 0 || j != 0)
                        {
                            const Vec3 xvs = f.camera.viewAt({uv.x + static_cast<float>(i) / w, uv.y + static_cast<float>(j) / h}, zs);
                            weight *= isBackfaced(p) ? 0.0f : 1.0f;
                            weight *= gaussian(std::sqrt(static_cast<float>(i * i + j * j)) * invCentrePenumbraInPixels);
                            weight = geometry(weight, zs, xvs);
                        }
                        result += weight == 0.0f ? 0.0f : shadowAt(px, py) * weight;
                        sumShadow += weight;

                        weight *= pixelSize / (pixelSize + p);
                        weight *= isLit(p) ? 0.0f : 1.0f;
                        estimate += weight == 0.0f ? 0.0f : p * weight;
                        sumPenumbra += weight;
                    }
                result /= sumShadow;
                sumShadow = 1.0f;
                estimate /= std::max(sumPenumbra, 1e-6f);
                sumPenumbra = sumPenumbra != 0.0f ? 1.0f : 0.0f;

                // Sparse: 12 Poisson taps over the penumbra's size, rotated each frame.
                const float blurRadius = kernelRadiusInPixels(estimate, pixelSize, 0.5f + tileValue * 0.5f);
                float skewX = lerp(1.0f - std::abs(nv.x), 1.0f, noV), skewY = lerp(1.0f - std::abs(nv.y), 1.0f, noV);
                const float skewMax = std::max(skewX, skewY);
                skewX = skewX / skewMax * blurRadius / w;
                skewY = skewY / skewMax * blurRadius / h;
                const float invEstimate = 1.0f / std::max(estimate, 1e-6f);
                float penumbraSum = estimate * sumPenumbra;
                for (const Vec3& offset : Poisson12)
                {
                    const Vec2 rotated{offset.x * rot.x + offset.y * rot.z, offset.x * rot.y + offset.y * rot.w};
                    const Vec2 tapUv{uv.x + rotated.x * skewX, uv.y + rotated.y * skewY};
                    const Vec2 mirrored{mirror(tapUv.x), mirror(tapUv.y)};
                    float weight = (tapUv.x != mirrored.x || tapUv.y != mirrored.y) ? 1.0f : gaussian(offset.z);
                    const int px = std::clamp(static_cast<int>(mirrored.x * w), 0, w - 1), py = std::clamp(static_cast<int>(mirrored.y * h), 0, h - 1);
                    const float p = inPenumbra(px, py), zs = f.viewZ(px, py);
                    weight *= isBackfaced(p) ? 0.0f : 1.0f;
                    weight *= saturate(p * invEstimate); // Keeps umbra out of a wide penumbra
                    weight = geometry(weight, zs, f.camera.viewAt(mirrored, zs));

                    result += weight == 0.0f ? 0.0f : shadowAt(px, py) * weight;
                    sumShadow += weight;

                    weight *= pixelSize / (pixelSize + p);
                    weight *= isLit(p) ? 0.0f : 1.0f;
                    penumbraSum += weight == 0.0f ? 0.0f : p * weight;
                    sumPenumbra += weight;
                }

                outPenumbra(x, y) = sumPenumbra == 0.0f ? centrePenumbra : penumbraSum / sumPenumbra;
                outShadow(x, y) = std::sqrt(saturate(result / sumShadow));
            }
    };

    Plane<float> data1(w, h), temp1(w, h), data2(w, h), temp2(w, h);
    blur(penumbra, nullptr, rotator, data1, temp1);
    blur(data1, &temp1, rotatorPost, data2, temp2);

    // ---- Temporal stabilization: the post-blur's shadow blended with its reprojected history, clamped to its 5x5 ----
    Plane<float> nextOutput = output, nextViewZ = historyViewZ, nextLength = historyLength;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            if (smooth(x / TileSize, y / TileSize).x != 0.0f) continue;

            const float viewZ = f.viewZ(x, y);
            if (!(viewZ < DenoisingRange)) continue;

            const float centrePenumbra = data2(x, y);
            const Vec2 uv{(x + 0.5f) / w, (y + 0.5f) / h};
            const float tileValue = cubic(smooth, uv.x, uv.y);
            const float input = temp2(x, y) * temp2(x, y);
            if (tileValue == 0.0f || isBackfaced(centrePenumbra))
            {
                nextOutput(x, y) = std::sqrt(saturate(input));
                nextViewZ(x, y) = viewZ;
                nextLength(x, y) = MaxAccumulatedFrames;
                continue;
            }

            float sum = 0.0f, m1 = 0.0f, m2 = 0.0f;
            for (int j = -2; j <= 2; ++j)
                for (int i = -2; i <= 2; ++i)
                {
                    const float s = temp2.clamped(x + i, y + j) * temp2.clamped(x + i, y + j);
                    float weight = 1.0f;
                    if (i != 0 || j != 0)
                    {
                        weight = isBackfaced(centrePenumbra) == isBackfaced(data2.clamped(x + i, y + j)) ? 1.0f : 0.0f;
                        weight *= gaussian(std::sqrt(static_cast<float>(i * i + j * j)) / 2.0f);
                    }
                    m1 += s * weight;
                    m2 += s * s * weight;
                    sum += weight;
                }
            m1 /= sum;
            m2 /= sum;
            float sigma = std::sqrt(std::abs(m2 - m1 * m1));

            // Where it was: 2.5D motion, its view depth last frame against the history's.
            const Vec3 mv = f.motion(x, y);
            const Vec2 lastUv{uv.x + mv.x, uv.y + mv.y};
            const float lastViewZ = viewZ + mv.z;
            const float bx = lastUv.x * w - 0.5f, by = lastUv.y * h - 0.5f;
            const int ox = static_cast<int>(std::floor(bx)), oy = static_cast<int>(std::floor(by));
            const float fx = bx - ox, fy = by - oy;
            const float threshold = minRectDim * viewZ * saturate(DisocclusionThreshold / 1.0f) - 1e-6f;
            float weights[4], lengthSum = 0.0f, weightSum = 0.0f;
            for (int t = 0; t < 4; ++t)
            {
                const int px = ox + (t & 1), py = oy + (t >> 1);
                const bool inScreen = historyLength.inside(px, py);
                const float bilinear = ((t & 1) ? fx : 1.0f - fx) * ((t >> 1) ? fy : 1.0f - fy);
                const bool kept = inScreen && std::abs(historyViewZ(px, py) - lastViewZ) <= threshold;
                weights[t] = kept ? bilinear : 0.0f;
                if (kept) lengthSum += historyLength(px, py) * bilinear;
                weightSum += weights[t];
            }
            float length = weightSum < 1e-4f ? 0.0f : lengthSum / weightSum;

            // Bilinear among the taps that pass: NRD's Catmull-Rom branch is gated on the custom weights summing past
            // 3.5, and with MathLib v11 they sum to 1 at most, so it never runs.
            float history = 0.0f;
            if (weightSum >= 1e-4f)
            {
                for (int t = 0; t < 4; ++t)
                    if (weights[t] > 0.0f) history += weights[t] * output(ox + (t & 1), oy + (t >> 1));
                history /= weightSum;
            }
            history = saturate(history);
            history *= history;

            sigma *= lerp(TemporalSigmaScale, 1.0f, 1.0f / (1.0f + length));
            const float clamped = std::clamp(history, m1 - sigma, m1 + sigma);
            const float antilag = 1.0f - std::sqrt(saturate(std::abs(clamped - history)));
            length *= antilag;
            const float historyWeight = length / (1.0f + length);
            const float stabilizationWeight = 1.0f - std::min(stabilizationStrength, historyWeight);
            const float result = lerp(clamped, input, stabilizationWeight);

            nextOutput(x, y) = std::sqrt(saturate(result));
            nextViewZ(x, y) = viewZ;
            nextLength(x, y) = std::min(length + 1.0f, MaxAccumulatedFrames);
        }

    output = nextOutput;
    historyViewZ = nextViewZ;
    historyLength = nextLength;
    ++frameIndex;

    Plane<float> shadow(w, h, 1.0f);
    for (std::size_t i = 0; i < shadow.data.size(); ++i) shadow.data[i] = output.data[i] * output.data[i];
    return shadow;
}
}
