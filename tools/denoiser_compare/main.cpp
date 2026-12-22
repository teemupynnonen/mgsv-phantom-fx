// Compares the sun shadow denoisers, AMD's FidelityFX (master) and NVIDIA NRD's SIGMA (feat/nrd-sigma-shadow), as CPU
// models on scenes with a known answer. Linux, no GPU: docs/DEVELOPMENT.md, "Comparing the shadow denoisers".
//
// denoiser_compare [--scenario NAME|all] [--out DIR] [--width W] [--height H] [--frames N] [--sun-size TAN] [--check]
#include "ffx_model.hpp"
#include "png.hpp"
#include "scene.hpp"
#include "sigma_model.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>

using namespace denoiser_compare;

namespace
{
struct Options
{
    std::string scenario{"all"}, out{"denoiser_compare_out"};
    int width{256}, height{144}, frames{40}, truthSamples{64}, warmup{8};
    float sunTangent{0.004625f}; // tan(0.53 / 2 degrees): the game's sun size default
    bool check{};
};

// The scene: ground, a floating sphere, a pillar on the ground, a wall with a box before it, a fence of thin bars
// and a floating slab, under a sun from the left and behind.
World baseWorld()
{
    World w;
    w.spheres.push_back({{1.2f, 1.4f, 5.0f}, 0.7f, {}});
    w.boxes.push_back({{-1.6f, 0.0f, 4.0f}, {-1.2f, 2.6f, 4.4f}});
    w.boxes.push_back({{-4.5f, 0.0f, 3.0f}, {-4.1f, 2.2f, 9.0f}});
    w.boxes.push_back({{-3.9f, 0.0f, 5.5f}, {-3.5f, 1.8f, 5.9f}});
    for (float x = 0.5f; x <= 3.5f; x += 0.3f) w.boxes.push_back({{x, 0.0f, 7.0f}, {x + 0.05f, 1.4f, 7.05f}});
    w.boxes.push_back({{0.5f, 1.35f, 7.0f}, {3.55f, 1.4f, 7.05f}});
    w.boxes.push_back({{2.5f, 1.6f, 2.5f}, {4.0f, 1.7f, 3.5f}});
    return w;
}

Vec3 sunAt(float degrees)
{
    const float a = degrees * 3.14159265f / 180.0f;
    const Vec3 base = normalize({-0.5f, 0.7f, 0.35f});
    return {base.x * std::cos(a) - base.z * std::sin(a), base.y, base.x * std::sin(a) + base.z * std::cos(a)};
}

struct Scenario
{
    std::string name, what;
    // Fills frame i's world and view; the view's previous camera is the last frame's.
    std::function<void(int, World&, View&)> setup;
    int cutFrame{-1}; // Metrics also kept for the frames right after it
};

std::vector<Scenario> scenarios(const Options& o)
{
    const float aspect = static_cast<float>(o.width) / static_cast<float>(o.height);
    const auto camera = [aspect](Vec3 eye, Vec3 target) { return Camera::lookAt(eye, target, 60.0f, aspect); };
    const Camera still = camera({0.5f, 3.5f, -3.0f}, {0.0f, 0.5f, 5.0f});
    std::vector<Scenario> list;
    list.push_back({"static", "Camera, sun and scene still: convergence and flicker",
        [=](int, World& w, View& v) {
            w = baseWorld();
            v.camera = still;
            v.toSun = sunAt(0.0f);
        }});
    list.push_back({"pan", "Camera moving sideways 5 cm a frame: reprojection",
        [=](int i, World& w, View& v) {
            w = baseWorld();
            const float dx = 0.05f * static_cast<float>(i);
            v.camera = camera({0.5f + dx, 3.5f, -3.0f}, {dx, 0.5f, 5.0f});
            v.toSun = sunAt(0.0f);
        }});
    list.push_back({"moving_occluder", "The sphere moving 5 cm a frame, with its own motion: a moving shadow's lag",
        [=](int i, World& w, View& v) {
            w = baseWorld();
            w.spheres[0].velocity = {0.05f, 0.0f, 0.0f};
            w.spheres[0].centre.x += 0.05f * static_cast<float>(i);
            v.camera = still;
            v.toSun = sunAt(0.0f);
        }});
    list.push_back({"moving_sun", "The sun turning 0.2 degrees a frame: shadows move with no motion to follow",
        [=](int i, World& w, View& v) {
            w = baseWorld();
            v.camera = still;
            v.toSun = sunAt(0.2f * static_cast<float>(i));
        }});
    const int cut = o.frames / 2;
    list.push_back({"camera_cut", "A camera cut halfway: how fast each recovers",
        [=](int i, World& w, View& v) {
            w = baseWorld();
            v.camera = i < cut ? still : camera({-2.0f, 5.0f, 1.0f}, {1.0f, 0.0f, 6.0f});
            v.cameraCut = i == cut;
            v.toSun = sunAt(0.0f);
        },
        cut});
    list.push_back({"open_ground", "Ground alone: everything lit, which both must keep exactly",
        [=](int, World& w, View& v) {
            w = World{};
            v.camera = still;
            v.toSun = sunAt(0.0f);
        }});
    return list;
}

struct Accumulator
{
    double squares{}, signedSum{}, count{};
    void add(double error)
    {
        squares += error * error;
        signedSum += error;
        count += 1.0;
    }
    double rmse() const { return count > 0 ? std::sqrt(squares / count) : 0.0; }
    double bias() const { return count > 0 ? signedSum / count : 0.0; }
};

// What each denoiser gets right and wrong, over the measured frames.
struct Score
{
    Accumulator all, penumbra, edges, temporal, afterCut;
    double worst{};
    bool inRange{true};
};

// Pixels within 2 of a depth edge: where a filter can blur one surface's light onto another.
Plane<std::uint8_t> edgeMask(const Frame& f)
{
    Plane<std::uint8_t> mask(f.width, f.height);
    for (int y = 0; y < f.height; ++y)
        for (int x = 0; x < f.width; ++x)
        {
            if (!isReceiver(f, x, y)) continue;
            for (int j = -2; j <= 2 && !mask(x, y); ++j)
                for (int i = -2; i <= 2; ++i)
                {
                    const float z = f.viewZ.clamped(x + i, y + j);
                    if (std::abs(z - f.viewZ(x, y)) > 0.05f * f.viewZ(x, y))
                    {
                        mask(x, y) = 1;
                        break;
                    }
                }
        }
    return mask;
}

void writeStrip(const std::string& path, const Frame& f, const std::vector<const Plane<float>*>& panels)
{
    const int w = f.width, h = f.height, count = static_cast<int>(panels.size()) + 2;
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(w) * count * h * 3);
    const auto put = [&](int panel, int x, int y, float r, float g, float b) {
        const std::size_t at = (static_cast<std::size_t>(y) * w * count + static_cast<std::size_t>(panel) * w + x) * 3;
        rgb[at] = static_cast<std::uint8_t>(saturate(r) * 255.0f + 0.5f);
        rgb[at + 1] = static_cast<std::uint8_t>(saturate(g) * 255.0f + 0.5f);
        rgb[at + 2] = static_cast<std::uint8_t>(saturate(b) * 255.0f + 0.5f);
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const bool receiver = isReceiver(f, x, y);
            for (int p = 0; p < static_cast<int>(panels.size()); ++p)
            {
                const float v = (*panels[static_cast<std::size_t>(p)])(x, y);
                if (receiver) put(p, x, y, v, v, v);
                else put(p, x, y, 0.35f, 0.45f, 0.7f);
            }
            // Signed error of the last two (the denoisers): red too dark, cyan too bright, x2.
            for (int e = 0; e < 2; ++e)
            {
                const float d = receiver ? ((*panels[panels.size() - 2 + static_cast<std::size_t>(e)])(x, y) - f.truth(x, y)) * 2.0f : 0.0f;
                put(static_cast<int>(panels.size()) + e, x, y, d < 0 ? -d : 0.0f, d > 0 ? d : 0.0f, d > 0 ? d : 0.0f);
            }
        }
    if (!writePng(path, w * count, h, rgb)) std::cerr << "Could not write " << path << "\n";
}

struct Result
{
    std::string name, what;
    Score noisy, ffx, sigma;
    int cutFrame{-1};
};

Result run(const Scenario& s, const Options& o)
{
    Result r{s.name, s.what, {}, {}, {}, s.cutFrame};
    FfxModel ffx;
    SigmaModel sigma;
    Camera previous{};
    Plane<float> lastTruth, lastNoisy, lastFfx, lastSigma;
    std::ofstream csv(o.out + "/" + s.name + ".csv");
    csv << "frame,rmse_noisy,rmse_ffx,rmse_sigma\n";
    for (int i = 0; i < o.frames; ++i)
    {
        World world;
        View view;
        view.index = static_cast<std::uint32_t>(i);
        view.sunTangent = o.sunTangent;
        s.setup(i, world, view);
        view.previousCamera = i == 0 ? view.camera : previous;
        previous = view.camera;

        const Frame f = render(world, view, o.width, o.height, o.truthSamples);
        const Plane<float> a = ffx.denoise(f), b = sigma.denoise(f);
        const Plane<std::uint8_t> edges = edgeMask(f);
        const bool measured = i >= o.warmup;
        const bool justCut = s.cutFrame >= 0 && i >= s.cutFrame && i < s.cutFrame + 6;

        Accumulator frameNoisy, frameFfx, frameSigma;
        for (int y = 0; y < f.height; ++y)
            for (int x = 0; x < f.width; ++x)
            {
                if (!isReceiver(f, x, y)) continue;

                const float truth = f.truth(x, y);
                const float values[3]{f.lit(x, y), a(x, y), b(x, y)};
                Score* scores[3]{&r.noisy, &r.ffx, &r.sigma};
                Accumulator* frames[3]{&frameNoisy, &frameFfx, &frameSigma};
                const Plane<float>* lasts[3]{&lastNoisy, &lastFfx, &lastSigma};
                for (int k = 0; k < 3; ++k)
                {
                    const float v = values[k], error = v - truth;
                    Score& sc = *scores[k];
                    frames[k]->add(error);
                    if (!std::isfinite(v) || v < -1e-4f || v > 1.0f + 1e-4f) sc.inRange = false;
                    if (justCut) sc.afterCut.add(error);
                    if (!measured) continue;

                    sc.all.add(error);
                    sc.worst = std::max(sc.worst, static_cast<double>(std::abs(error)));
                    if (truth > 0.02f && truth < 0.98f) sc.penumbra.add(error);
                    if (edges(x, y)) sc.edges.add(error);
                    // Change against the truth's change: flicker and lag, wherever the camera is.
                    if (i > 0 && !f.cameraCut && lastTruth.width == f.width) sc.temporal.add((v - (*lasts[k])(x, y)) - (truth - lastTruth(x, y)));
                }
            }

        csv << i << ',' << frameNoisy.rmse() << ',' << frameFfx.rmse() << ',' << frameSigma.rmse() << '\n';
        lastTruth = f.truth;
        lastNoisy = f.lit;
        lastFfx = a;
        lastSigma = b;
        if (i == o.frames - 1 || i == s.cutFrame + 2)
            writeStrip(o.out + "/" + s.name + (i == o.frames - 1 ? "" : "_after_cut") + ".png", f, {&f.truth, &f.lit, &a, &b});
    }
    return r;
}

std::string number(double v)
{
    char text[32];
    std::snprintf(text, sizeof text, "%.4f", v);
    return text;
}

std::string report(const std::vector<Result>& results, const Options& o)
{
    std::ostringstream s;
    s << "# Sun shadow denoisers: FidelityFX (master) against SIGMA (feat/nrd-sigma-shadow)\n\n"
      << "CPU models on analytic scenes, " << o.width << "x" << o.height << ", " << o.frames << " frames, the first " << o.warmup
      << " left out, sun tangent " << o.sunTangent << ", truth from " << o.truthSamples << " rays a pixel. Error is denoised minus truth "
      << "(negative: too dark). Lower is better; `noisy` is the one ray a pixel both get.\n\n";
    const auto table = [&](const char* title, const std::function<const Accumulator&(const Score&)>& pick, bool showBias) {
        s << "## " << title << "\n\n| scenario | noisy | FFX | SIGMA |" << (showBias ? " FFX bias | SIGMA bias |" : "") << "\n|---|---|---|---|"
          << (showBias ? "---|---|" : "") << "\n";
        for (const auto& r : results)
        {
            if (pick(r.ffx).count == 0) continue;
            s << "| " << r.name << " | " << number(pick(r.noisy).rmse()) << " | " << number(pick(r.ffx).rmse()) << " | " << number(pick(r.sigma).rmse()) << " |";
            if (showBias) s << ' ' << number(pick(r.ffx).bias()) << " | " << number(pick(r.sigma).bias()) << " |";
            s << "\n";
        }
        s << "\n";
    };
    table("RMSE, every receiver", [](const Score& sc) -> const Accumulator& { return sc.all; }, true);
    table("RMSE in penumbrae (truth between 2% and 98%)", [](const Score& sc) -> const Accumulator& { return sc.penumbra; }, true);
    table("RMSE within 2 pixels of a depth edge (light bleeding across)", [](const Score& sc) -> const Accumulator& { return sc.edges; }, true);
    table("Temporal error: frame-to-frame change against the truth's (flicker, lag)",
        [](const Score& sc) -> const Accumulator& { return sc.temporal; }, false);
    table("RMSE in the 6 frames from the camera cut", [](const Score& sc) -> const Accumulator& { return sc.afterCut; }, false);
    s << "Images: `<scenario>.png` is truth | noisy | FFX | SIGMA | FFX error | SIGMA error (red too dark, cyan too bright, x2, "
         "sky blue); `<scenario>.csv` is each frame's RMSE.\n\n";
    for (const auto& r : results) s << "- **" << r.name << "**: " << r.what << "\n";
    return s.str();
}

// Sanity, not a verdict: both stay in range, beat the raw rays in penumbrae, and keep open ground exactly lit.
bool checks(const Result& r)
{
    bool ok = true;
    const auto fail = [&](const std::string& why) {
        std::cerr << "FAIL " << r.name << ": " << why << "\n";
        ok = false;
    };
    for (const auto& [label, sc] : {std::pair<const char*, const Score*>{"FFX", &r.ffx}, {"SIGMA", &r.sigma}})
    {
        if (!sc->inRange) fail(std::string(label) + " left [0, 1] or gave NaN");
        // Penumbrae only: elsewhere one ray is already exact, and any filter can only lose there.
        if (r.noisy.penumbra.count > 0)
        {
            if (!(sc->penumbra.rmse() < r.noisy.penumbra.rmse()))
                fail(std::string(label) + " penumbra RMSE " + number(sc->penumbra.rmse()) + " not below the rays' " + number(r.noisy.penumbra.rmse()));
        }
        else if (sc->worst > 1e-3) fail(std::string(label) + " darkened open ground by " + number(sc->worst));
    }
    return ok;
}
}

int main(int argc, char** argv)
{
    Options o;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        const auto value = [&]() -> std::string {
            if (i + 1 >= argc)
            {
                std::cerr << a << " needs a value\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--scenario") o.scenario = value();
        else if (a == "--out") o.out = value();
        else if (a == "--width") o.width = std::stoi(value());
        else if (a == "--height") o.height = std::stoi(value());
        else if (a == "--frames") o.frames = std::stoi(value());
        else if (a == "--truth-samples") o.truthSamples = std::stoi(value());
        else if (a == "--warmup") o.warmup = std::stoi(value());
        else if (a == "--sun-size") o.sunTangent = std::stof(value());
        else if (a == "--check") o.check = true;
        else
        {
            std::cerr << "Usage: denoiser_compare [--scenario NAME|all] [--out DIR] [--width W] [--height H] [--frames N] [--truth-samples N] "
                         "[--warmup N] [--sun-size TAN] [--check]\n";
            return 2;
        }
    }

    std::filesystem::create_directories(o.out);
    std::vector<Result> results;
    bool ok = true, found = false;
    for (const auto& s : scenarios(o))
    {
        if (o.scenario != "all" && o.scenario != s.name) continue;
        found = true;
        results.push_back(run(s, o));
        if (o.check) ok &= checks(results.back());
    }
    if (!found)
    {
        std::cerr << "No scenario " << o.scenario << "\n";
        return 2;
    }

    const std::string text = report(results, o);
    std::cout << text;
    std::ofstream(o.out + "/report.md") << text;
    return ok ? 0 : 1;
}
