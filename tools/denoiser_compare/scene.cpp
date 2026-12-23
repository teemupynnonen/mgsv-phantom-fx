#include "scene.hpp"

namespace denoiser_compare
{
namespace
{
struct Hit
{
    float t{Infinity};
    Vec3 normal;
    int sphere{-1}; // The moving sphere hit, or -1
};

void hitSphere(const Sphere& s, int index, Vec3 o, Vec3 d, Hit& hit)
{
    const Vec3 oc = o - s.centre;
    const float b = dot(oc, d), c = dot(oc, oc) - s.radius * s.radius;
    const float disc = b * b - c;
    if (disc < 0.0f) return;

    const float root = std::sqrt(disc);
    float t = -b - root;
    if (t <= 0.0f) t = -b + root;
    if (t <= 0.0f || t >= hit.t) return;

    hit.t = t;
    hit.normal = normalize(o + d * t - s.centre);
    hit.sphere = index;
}

void hitBox(const Box& b, Vec3 o, Vec3 d, Hit& hit)
{
    const float lo[3]{b.low.x, b.low.y, b.low.z}, hi[3]{b.high.x, b.high.y, b.high.z};
    const float origin[3]{o.x, o.y, o.z}, dir[3]{d.x, d.y, d.z};
    float near = -Infinity, far = Infinity;
    int axis = 0;
    float sign = 1.0f;
    for (int a = 0; a < 3; ++a)
    {
        if (std::abs(dir[a]) < 1e-12f)
        {
            if (origin[a] < lo[a] || origin[a] > hi[a]) return;
            continue;
        }

        float t0 = (lo[a] - origin[a]) / dir[a], t1 = (hi[a] - origin[a]) / dir[a];
        float s = -1.0f;
        if (t0 > t1)
        {
            std::swap(t0, t1);
            s = 1.0f;
        }
        if (t0 > near)
        {
            near = t0;
            axis = a;
            sign = s;
        }
        far = std::min(far, t1);
    }

    if (near > far || far <= 0.0f) return;

    // From inside, the far face: a ray leaving a surface turned away from the sun meets its own box at once.
    const float t = near > 0.0f ? near : far;
    if (t >= hit.t) return;

    hit.t = t;
    hit.sphere = -1;
    float n[3]{};
    n[axis] = sign;
    hit.normal = {n[0], n[1], n[2]};
}

Hit trace(const World& w, Vec3 o, Vec3 d)
{
    Hit hit;
    if (w.ground && d.y < 0.0f && o.y > 0.0f)
    {
        hit.t = -o.y / d.y;
        hit.normal = {0.0f, 1.0f, 0.0f};
    }
    for (std::size_t i = 0; i < w.spheres.size(); ++i) hitSphere(w.spheres[i], static_cast<int>(i), o, d, hit);
    for (const auto& b : w.boxes) hitBox(b, o, d, hit);
    return hit;
}

// The game's random numbers (gi_common.hlsli, MakeRandom and Random).
struct Random
{
    std::uint32_t state;

    Random(std::uint32_t seed, std::uint32_t index)
    {
        std::uint32_t hashed = seed * 747796405u + 2891336453u;
        hashed = ((hashed >> ((hashed >> 28u) + 4u)) ^ hashed) * 277803737u;
        hashed = (hashed >> 22u) ^ hashed;
        const std::uint32_t increment = (index << 1) | 1u;
        state = (hashed + increment) * 747796405u + increment;
    }

    float next()
    {
        const std::uint32_t previous = state;
        state = state * 747796405u + 2891336453u;
        std::uint32_t word = ((previous >> ((previous >> 28u) + 4u)) ^ previous) * 277803737u;
        word = (word >> 22u) ^ word;
        return static_cast<float>(word >> 8) * (1.0f / 16777216.0f);
    }
};

// A point on the sun's disc (SunSample): uniform over a disc of the angular radius's tangent around it.
Vec3 sunSample(Vec3 toSun, float tangent, float u, float v)
{
    const Vec3 helper = std::abs(toSun.y) < 0.99f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 t = normalize(cross(helper, toSun)), b = cross(toSun, t);
    const float r = tangent * std::sqrt(u), phi = 6.2831853f * v;
    return normalize(toSun + t * (r * std::cos(phi)) + b * (r * std::sin(phi)));
}
}

Frame render(const World& world, const View& view, int width, int height, int truthSamples)
{
    Frame f;
    f.width = width;
    f.height = height;
    f.index = view.index;
    f.cameraCut = view.cameraCut;
    f.camera = view.camera;
    f.previousCamera = view.previousCamera;
    f.toSun = normalize(view.toSun);
    f.sunTangent = view.sunTangent;
    f.viewZ = Plane<float>(width, height, SkyViewZ);
    f.position = Plane<Vec3>(width, height);
    f.normal = Plane<Vec3>(width, height, {0.0f, 0.0f, 1.0f});
    f.lit = Plane<float>(width, height, 1.0f);
    f.occluder = Plane<float>(width, height, Infinity);
    f.moving = Plane<std::uint8_t>(width, height, 0);
    f.truth = Plane<float>(width, height, 1.0f);
    f.motion = Plane<Vec3>(width, height);
    f.staticPreviousViewZ = Plane<float>(width, height, SkyViewZ);

    // No truth rays with truthSamples <= 0: for timing runs, where only the denoised picture matters.
    const int strata = truthSamples > 0 ? std::max(1, static_cast<int>(std::sqrt(static_cast<float>(truthSamples)))) : 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            const Vec2 uv{(x + 0.5f) / width, (y + 0.5f) / height};
            const Vec3 d = view.camera.rayThrough(uv);
            const Hit primary = trace(world, view.camera.eye, d);
            if (!(primary.t < Infinity)) continue;

            const Vec3 p = view.camera.eye + d * primary.t;
            const Vec3 n = primary.normal;
            f.viewZ(x, y) = view.camera.toView(p).z;
            f.position(x, y) = p;
            f.normal(x, y) = n;

            // Where it was last frame: a moving sphere's point moved with it.
            const Vec3 previous = primary.sphere >= 0 ? p - world.spheres[static_cast<std::size_t>(primary.sphere)].velocity : p;
            if (primary.sphere >= 0 && (world.spheres[static_cast<std::size_t>(primary.sphere)].velocity.x != 0.0f
                || world.spheres[static_cast<std::size_t>(primary.sphere)].velocity.y != 0.0f
                || world.spheres[static_cast<std::size_t>(primary.sphere)].velocity.z != 0.0f)) f.moving(x, y) = 1;
            const Vec2 lastUv = view.previousCamera.uvOf(previous);
            f.motion(x, y) = {lastUv.x - uv.x, lastUv.y - uv.y, view.previousCamera.toView(previous).z - f.viewZ(x, y)};
            f.staticPreviousViewZ(x, y) = view.previousCamera.toView(p).z;

            const Vec3 origin = p + n * 1e-3f;
            Random random(view.index, static_cast<std::uint32_t>(y * width + x));
            const float u = random.next(), v = random.next();
            const Hit shadow = trace(world, origin, sunSample(f.toSun, f.sunTangent, u, v));
            if (shadow.t < Infinity)
            {
                f.lit(x, y) = 0.0f;
                f.occluder(x, y) = shadow.t;
            }

            if (strata > 0)
            {
                int reached = 0;
                for (int j = 0; j < strata; ++j)
                    for (int i = 0; i < strata; ++i)
                        if (!(trace(world, origin, sunSample(f.toSun, f.sunTangent, (j + 0.5f) / strata, (i + 0.5f) / strata)).t < Infinity)) ++reached;
                f.truth(x, y) = static_cast<float>(reached) / static_cast<float>(strata * strata);
            }
        }

    return f;
}
}
