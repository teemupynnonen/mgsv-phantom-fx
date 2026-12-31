// The clouds' pixel shader (docs/DEVELOPMENT.md, "Clouds"): drawn in place of tpp3dfw_generativeClouds with the game's vertex shader and bindings.
// Precompiled by fxc at build time; a dev build recompiles this file when it is saved (src/hot_shader.hpp).
#include "cloud_density.hlsli"

SamplerState LinearClamp : register(s11);
SamplerState PointWrap : register(s8);
Texture2D<float4> GameFog : register(t12);
Texture2D<float4> Dither : register(t15);
// The scene's depth (reversed: 0 is the far plane), bound by the game at its cloud draw.
Texture2D<float> SceneDepth : register(t13);
// The ground's cloud shadow (cloud_shadow.hlsl), drawn by clouds.cpp just before this draw.
Texture2D<float> CloudShadow : register(t16);
// The physical sky's parameters (volumetric_fog/shaders/atmosphere.hlsli), or nothing while it is off: then every texel reads 0.
Texture2D<float4> SkyParameters : register(t18);
static const int SkyDirectionTexel = 1, SkyAmbientTexel = 2, SkyFogTexel = 3, SkyFogShapeTexel = 4, CloudSunTexel = 7;
// The physical sky's light is in the game's exposed units already, and physical: a thick cloud's lit side gives back about what a
// white wall in the sun does (albedo / pi of the sun, with the phase's mean about 0.17), and its shaded side about the sky's own light.
// Measured in Africa at noon: at 2.5 and 3 every cloud clipped to a flat white, and at 1 a lit side still reached 1.0 against a sky of
// about 0.07; at these a lit side is a few times the sky, as a cumulus is, and a shaded side reads grey.
static const float PhysicalSunScale = 0.5, PhysicalSkyScale = 2.0;

static const float Pi = 3.14159265;
static const int Steps = 128;
// How far a ray may march: the layer's chord at the horizon is hundreds of kilometres, and stopping short shows as a hard band.
static const float FarReach = 150000;
// The light in the air under an overcast, in times the sky's ambient: about what the deck's base gives back (the march's skyT under an
// overcast, at the base's height). Rain's fog faded the deck into the pale sky behind it and the rain sky read nearly white; under a
// full deck that fog is lit by the deck, not by an open sky, so it is grey.
static const float DeckFogLight = 0.25;
// How far the clouds fade by 1/e into the sky behind them without the physical sky: skygl's 21 km is its 128 km reach over six;
// a little longer here, as the game's fog already takes up to half.
static const float HazeDistance = 30000, HazeReach = 70000;
// The game's moonlight at the sky's dome, cPSObject [10] (luminance): about 8 on a clear night, 4 under cloud (frame log,
// 2026-12-01). Its noon sun is 22000.
static const float DomeMoonLight = 6;
// Where a ray stops: once this little of the sky behind gets through, the rest of the cloud barely shows (skygl stops near 0.06).
// At 0.01, a thin cloud took a ray much deeper, every step with its seven lookups towards the sun and the sky.
static const float StopTransmittance = 0.05;
// How many lit steps share one reading of the light (the march's loop, below).
static const int LightEvery = 2;
// The same once half the ray's light is taken: what lies deeper shows half as much, so its light is read half as often.
static const int DeepLightEvery = 4;
// The fine steps inside a cloud, in coarse steps, and how many go on past its edge (two coarse steps' worth). A quarter kept a hard
// cloud's dense core from turning into a halftone; skygl's soft clouds have no such core, and half is enough for them.
static const float FineStep = 0.5;
static const int FineSteps = (int)(2 / FineStep);

float HG(float mu, float g)
{
    float g2 = g * g;
    return (1 - g2) / (4 * Pi * pow(max(1 + g2 - 2 * g * mu, 1e-4), 1.5));
}

// The Earth's radius: a point r metres out along the ground stands r^2 / 2R higher above the curved surface than the flat world says.
static const float EarthRadius = 6360000;

// Where a ray's height above the curved Earth, eyeY + rayY t + t^2 / 2R, crosses `height`: the later crossing (rising) or the
// earlier one (falling), -1 if it never does. Each root in the form that does not cancel in single precision.
float CurvedCrossing(float eyeY, float rayY, float height, bool rising)
{
    float c = eyeY - height;
    float d = rayY * rayY - 2 * c / EarthRadius;
    if (d < 0) return -1;
    float s = sqrt(d);
    float t = rising ? (rayY > 0 ? -2 * c / (rayY + s) : EarthRadius * (s - rayY)) : EarthRadius * (-rayY - s);
    return t > 0 ? t : -1;
}

// A world point's height above the curved Earth, the eye standing on the flat world's level.
float3 Curved(float3 where, float3 eye)
{
    float2 across = where.xz - eye.xz;
    return float3(where.x, where.y + dot(across, across) / (2 * EarthRadius), where.z);
}

float3 Encode(float3 linearColor)
{
    float3 high = 1.055 * pow(max(linearColor, 0.00001), 1 / 2.4) - 0.055;
    return linearColor <= 0.0031308 ? linearColor * 12.92 : high;
}

// The game's sun is ~68 after exposure; these bring a lit top near 0.9 without clipping the shadows away.
static const float SunScale = 0.1, AmbientScale = 1.4;
// The ACC without physical sky borrows the world's cloud light, tuned for the field's sky; its deck around the eye reads too bright.
// A rainy or dusk sky can dim the captured sky light almost to nothing, so keep a little of it for an overcast grey.
static const float SkyOnlyExposure = 0.25, SkyOnlyLightFloor = 0.035;
// The shading inside a cloud, tuned by eye against photographs of cumulus:
// SelfShadow how much the billow 120 m towards the sun shades this point; PowderDepth the metres over which the scattered light
// builds up and PowderFloor how dark a rim is before it does; SkyOcclusion how much the cloud above takes from the sky's light and
// SkyFloor what is left in its deepest fold.
static const float SelfShadow = 1.0, PowderDepth = 150, PowderFloor = 0.35, SkyOcclusion = 0.5, SkyFloor = 0.3;
// 0 the cloud, 1 the sun's transmittance only, 2 the alpha only, 3 the peak density, 4 the ground's cloud shadow.
static const int DebugView = 0;
// The add-on's full-screen draw marches at half the render size, or at full with the setting (g_cloudScale): each pixel stands
// for a 2 x 2 block of the scene, and clouds_composite.hlsl brings it back over the scene at full size. Out: the cloud, and how
// far its near edge is.
struct CloudOut
{
    float4 color : SV_Target0;
    float distance : SV_Target1;
};

CloudOut Out(float4 color, float distance)
{
    CloudOut result;
    result.color = color;
    result.distance = distance;
    return result;
}

CloudOut main(float4 color : COLOR0, float4 uv : TEXCOORD0, float4 world : TEXCOORD1, float4 position : SV_Position)
{
    float exposure = m_scene[23].z;
    float3 eye = CloudEye();
    float layerBase = CloudLayerBase();

    float3 ray;
    float2 pixel = position.xy; // In the render's own pixels
    float domeAlpha = 1;
    float sceneDistance = 1e9;
    bool isNearSky = false; // Open sky within reach of the pixels that read this one
    if (world.w < -0.5)
    {
        // The add-on's full-screen draw (clouds.cpp): the ray from the camera's own matrices, and how far the
        // nearest surface is. m_scene[4..7] is the projection, [8..10] the view's axes in the world.
        const float scale = g_cloudScale;
        // The march's own pixel: with one in four marched a frame, this frame's of the 2 x 2 (clouds_resolve.hlsl keeps the rest).
        const int2 marched = int2(position.xy) * (int)g_cloudInterleave + CloudInterleaveOffset(g_cloudFrame, g_cloudInterleave);
        pixel = marched * scale + scale * 0.5;
        float2 ndc = float2(pixel.x / m_renderInfo.x * 2 - 1, 1 - pixel.y / m_renderInfo.y * 2);
        float3 viewRay = m_scene[8].xyz * (ndc.x / m_scene[4].x) + m_scene[9].xyz * (ndc.y / m_scene[5].y) + m_scene[10].xyz;
        ray = normalize(viewRay);
        // In the ACC the sky lowers its horizon to the bottom of the windows (the game's lift, sky_parameters.cs.hlsl): the same lift
        // here, or the deck ended in a line halfway down them with bare sky below it.
        if (g_cloudSkyOnly > 0.5) ray = normalize(ray + float3(0, SkyParameters.Load(int3(SkyFogShapeTexel, 0, 0)).w, 0));
        // The farthest of the block's surfaces: the march reaches behind every one of them, and the composite leaves out what lies
        // behind its own pixel's.
        int2 corner = marched * (int)scale;
        int last = (int)scale - 1; // At full size the block is the pixel alone
        float depth = min(min(SceneDepth.Load(int3(corner, 0)).x, SceneDepth.Load(int3(corner + int2(last, 0), 0)).x),
            min(SceneDepth.Load(int3(corner + int2(0, last), 0)).x, SceneDepth.Load(int3(corner + int2(last, last), 0)).x));
        // Reversed depth: sky is exactly 0, every surface a small positive value.
        sceneDistance = depth > 0 ? m_scene[6].w / (depth - m_scene[6].z) * length(viewRay) : 1e9;
        // One and two of the target's pixels out: as far as the history's neighbourhood and the composite's blend reach.
        const int apart = (int)(scale * g_cloudInterleave);
        const int2 bounds = int2(m_renderInfo.xy) - 1;
        [unroll] for (int k = 0; k < 25; ++k)
            isNearSky = isNearSky || SceneDepth.Load(int3(clamp(corner + (int2(k % 5, k / 5) - 2) * apart, 0, bounds), 0)).x <= 0;
    }
    else
    {
        // The game's dome: the sky the rays see (sky_capture.cpp), with the dome's own fade.
        ray = normalize(world.xyz - eye);
        domeAlpha = color.x;
    }

    if (DebugView == 5) return Out(float4(CloudShadow.SampleLevel(LinearClamp, pixel / m_renderInfo.xy, 0).xxx, 1), 0);
    if (DebugView == 4 && sceneDistance < 1e8)
    {
        float2 shadowUV = CloudShadowUV(eye + ray * sceneDistance, normalize(m_materials[0].xyz), CloudShadowCentre(eye));
        return Out(float4(CloudShadow.SampleLevel(LinearClamp, shadowUV, 0).xxx, 1), 0);
    }
    float baseCover = CloudBaseCover(domeAlpha);

    // The layer follows the Earth's curve: a flat slab ran a horizon ray through 150 km of cloud and packed the deck into a wall.
    // Curved, a level ray from the deck meets the base about 105 km out and leaves through the top soon after.
    float tEnter = 0, tExit = -1;
    float riseBase = CurvedCrossing(eye.y, ray.y, layerBase, true), riseTop = CurvedCrossing(eye.y, ray.y, LayerTop, true);
    float fallBase = CurvedCrossing(eye.y, ray.y, layerBase, false), fallTop = CurvedCrossing(eye.y, ray.y, LayerTop, false);
    if (eye.y < layerBase)
    {
        tEnter = riseBase;
        tExit = riseTop;
    }
    else if (eye.y < LayerTop)
    {
        tExit = fallBase > 0 ? fallBase : riseTop;
    }
    else if (fallTop > 0)
    {
        tEnter = fallTop;
        tExit = fallBase > 0 ? fallBase : riseTop;
    }
    // To the layer's own exit, not a fixed 12 km: at a grazing angle the chord through the layer is hundreds of kilometres, and cutting
    // it at 12 left the bottom of the deck unmarched, a hard-edged band of bare sky above the horizon.
    // Beside open sky, a surface in front of the whole layer does not stop the march: a covered pixel left clear bled into the sky
    // around it, an outline along every edge. The composite still hides the cloud behind the surface.
    if (isNearSky && sceneDistance < tEnter) sceneDistance = 1e9;
    tExit = min(min(tExit, tEnter + FarReach), sceneDistance);
    float span = tExit - tEnter;
    float farFade = 1 - smoothstep(60000, 150000, tEnter);
    // Without the physical sky the haze leaves under a tenth of a cloud past HazeReach, yet a ray along the horizon marched on through
    // a hundred kilometres of the layer, every cloud there with its lookups towards the sun. It stops there now; the steps keep the
    // length the whole chord gives them, or the march spent the same count of steps, finer, on the near part.
    if (world.w < -0.5 && g_cloudFog > 0.5 && SkyParameters.Load(int3(CloudSunTexel, 0, 0)).a <= 0.5) tExit = min(tExit, HazeReach);

    float2 windXZ = CloudWindXZ();
    float3 wind = CloudWind();

    float3 sunLight = m_object[10].xyz * m_materials[2].w * exposure;
    float3 ambient = m_materials[2].xyz * exposure + 0.00025 * sunLight;
    // The sky's blue, mostly greyed: a cloud's shaded side is a neutral grey, not lavender.
    ambient = lerp(ambient, dot(ambient, float3(0.2126, 0.7152, 0.0722)).xxx, 0.65);
    float3 towardsSun = normalize(m_materials[0].xyz);
    // With the physical sky, its own sun and sky: the game's cloud light stays white as the sun sets, so the clouds were white against
    // an orange sky at dusk and bright against a dark one after it.
    float4 deckSun = SkyParameters.Load(int3(CloudSunTexel, 0, 0));
    bool physical = deckSun.a > 0.5;
    // The ACC without the physical sky: its dome has no cloud material bound, so the cloud light's make-up (the sun's scale, the
    // ambient against the sun) is the world's last cloud draw's (cloud_wind.cs.hlsl). Its sun is the dome's own, this hour's: its
    // cPSObject [10] the sun's or the moon's light and cPSMaterial [0] towards it. The kept sun stayed whatever hour the field had,
    // and the ACC's clock moves on its own: from a night field the day's clouds were dark, from a day field the night's glowed.
    // Before the world has drawn its clouds once there is none, and the deck is left out.
    if (g_cloudSkyOnly > 0.5 && !physical)
    {
        if (CloudWindState[3].w < 0.5) return Out(0, 0);
        float3 sunNow = m_object[10].xyz;
        // Between sunset and moonrise the game's light is 0; the sky is lit still, as by the moon at least.
        float follow = max(dot(sunNow, float3(0.2126, 0.7152, 0.0722)), DomeMoonLight)
            / max(dot(CloudWindState[3].xyz, float3(0.2126, 0.7152, 0.0722)), DomeMoonLight);
        follow = max(follow, SkyOnlyLightFloor);
        sunLight = sunNow * CloudWindState[2].w * exposure * SkyOnlyExposure;
        ambient = CloudWindState[2].xyz * follow * exposure * SkyOnlyExposure + 0.00025 * sunLight;
        ambient = lerp(ambient, dot(ambient, float3(0.2126, 0.7152, 0.0722)).xxx, 0.65);
        towardsSun = normalize(m_materials[0].xyz);
    }
    if (physical)
    {
        sunLight = deckSun.rgb * (PhysicalSunScale / SunScale);
        float3 sky = SkyParameters.Load(int3(SkyAmbientTexel, 0, 0)).rgb * (PhysicalSkyScale / AmbientScale);
        ambient = lerp(sky, dot(sky, float3(0.2126, 0.7152, 0.0722)).xxx, 0.3);
        towardsSun = normalize(SkyParameters.Load(int3(SkyDirectionTexel, 0, 0)).xyz);
    }
    float mu = dot(ray, towardsSun);
    float phase = 0.7 * HG(mu, 0.6) + 0.2 * HG(mu, -0.2) + 0.1;

    float transmittance = 1;
    float3 light = 0;
    // How far the light actually scattered, weighted like it: a horizon cloud is kilometres away even though the ray met
    // the layer a few hundred metres out.
    float farWeight = 0;
    float sunSeen = 0, peak = 0;
    float nearEdge = 1e9; // Where the march first took light: the cloud's near edge, for the composite
    if (span > 1 && tEnter < 150000)
    {
        const int steps = max(16, (int)g_cloudSteps);
        // At least 25.6 km over the steps (100 m on Ultra, 400 on Low): a fixed count of steps took every pixel 256 times through the
        // layer, 20 m apart looking up, which cost as much over a clear sky as over a cloudy one. A cloud is kilometres across, and the
        // fine steps inside it are a quarter of this.
        float stepLength = max(span / steps, 25600.0 / steps);
        // Turned by the golden ratio each frame: the same dither every frame left a fixed grain the upscaler could not average.
        float jitter = frac(Dither.SampleLevel(PointWrap, position.xy / 8, 0).x + g_cloudFrame * 0.618034);
        const float lightStep = 350;

        // Adaptive: coarse steps through clear air, quarter steps inside a cloud, so a dense core is sampled finely
        // enough not to turn into a halftone.
        float t = tEnter + stepLength * jitter;
        int fineLeft = 0; // fine steps left before going back to coarse ones
        // The light last read (towards the sun, from above, and the overcast's deck above), and how many lit steps ago.
        float lightDepth = 0, lightAbove = 0, lightAbove2 = 0;
        int lightAge = DeepLightEvery;
        for (int i = 0; i < steps * 2 && t < tExit; ++i)
        {
            float3 level = eye + ray * t;
            float3 where = Curved(level, eye);
            // What one sample stands for: its pixel across (about a milliradian), and far out the step along, where steps are hundreds
            // of metres and the jitter alone would pick a different bit of the noise for each pixel.
            float footprint = max(t * 0.001, stepLength * FineStep * smoothstep(10000, 60000, t));
            const float group = CloudGroup(where, windXZ);
            float density = saturate(CloudDensityIn(group, where, wind, baseCover, footprint) * 4) * farFade * smoothstep(30, 250, t);
            peak = max(peak, density);
            // Every pixel's steps landed at the same depths, so a cloud's slabs read as rings around it. Each step's length varies by
            // its own turn of the dither, which breaks the rings into the same fine noise the jitter already makes.
            float wobble = 0.65 + 0.7 * frac(jitter + i * 0.618);
            if (fineLeft == 0)
            {
                if (density <= 0.004) { t += stepLength * wobble; continue; }
                // A coarse step landed inside: go back and come in finely, so the edge is found at the same place
                // by every pixel and not wherever the dither put its coarse step.
                t = max(t - stepLength, tEnter);
                fineLeft = FineSteps;
                continue;
            }
            float dt = stepLength * FineStep * wobble;
            t += dt;
            fineLeft = density > 0.004 ? FineSteps : fineLeft - 1;
            if (density <= 0.004)
            {
                lightAge = DeepLightEvery; // Out of the cloud: the next one is lit afresh, not with this one's light
                continue;
            }
            // The light towards the sun and from above, every LightEvery lit steps: its lookups reach 120 m to 5.5 km out, and the fine
            // steps are tens of metres apart, so the step after reads nearly the same light. Every step, these seven or eight lookups
            // were most of the clouds' cost, and more so with skygl's thinner clouds, which a ray goes deeper into.
            if (lightAge >= (transmittance > 0.5 ? LightEvery : DeepLightEvery))
            {
                lightAge = 0;
                // Towards the sun in world space, through the bulk of the same density: four steps lengthening to ~5.5 km.
                // The billows' own shadows: one full-detail lookup 120 m towards the sun. The coarse steps below start 175 m out and see
                // only the bulk, so every billow on a lit side was lit alike and the cloud read as one flat white shape.
                float billow = saturate(CloudDensityIn(group, Curved(level + towardsSun * 120, eye), wind, baseCover, footprint) * 4);
                float depth = billow * 240 * SelfShadow, reach = 0;
                [unroll] for (int k = 0; k < 4; ++k)
                {
                    float len = 1 + 1.9 * k;
                    float3 lightPos = Curved(level + towardsSun * lightStep * (reach + 0.5 * len), eye);
                    reach += len;
                    depth += saturate(CloudDensity(lightPos, windXZ, wind, baseCover, max(footprint, 200), true) * 4) * len * lightStep;
                }
                lightDepth = depth * Extinction;
                // The sky's light comes from above: what lies over a point shades it, so a cloud's underside and the folds inside it
                // go grey-blue while its tops stay bright. Two bulk lookups straight up.
                lightAbove = saturate(CloudDensityIn(group, Curved(level + float3(0, 200, 0), eye), wind, baseCover, max(footprint, 200), true) * 4) * 400
                    + saturate(CloudDensityIn(group, Curved(level + float3(0, 700, 0), eye), wind, baseCover, max(footprint, 200), true) * 4) * 600;
                // Under an overcast the deck above is kilometres thick and takes most of the sky's light everywhere, not only under a
                // billow: a rain cloud's base is an even dark grey.
                lightAbove2 = Overcast(baseCover) > 0
                    ? saturate(CloudDensityIn(group, Curved(level + float3(0, 1800, 0), eye), wind, baseCover, max(footprint, 200), true) * 4) * 1500
                    : 0;
            }
            ++lightAge;
            float opticalDepth = lightDepth;
            // Three octaves of ever-softer extinction (Wrenninge's approximation): a floor that high and that flat (0.7) lit every
            // side alike, and the clouds read as flat paint. Now the lit side stands out and the depth still keeps a shaded side grey.
            float sunT = 0.55 * exp(-opticalDepth) + 0.3 * exp(-opticalDepth * 0.25) + 0.15 * exp(-opticalDepth * 0.06);
            // Powder (Schneider): light scattered towards the eye builds up only some way into the cloud, so the thin rims between
            // billows are darker than their rounded faces. Fades out looking towards the sun, where a thin rim glows instead.
            float powder = 1 - exp(-density * Extinction * PowderDepth);
            sunT *= lerp(1, lerp(PowderFloor, 1, powder), saturate(0.5 - 0.5 * mu));

            float skyT = lerp(SkyFloor, 1, exp(-lightAbove * Extinction * SkyOcclusion));
            // Fair weather's range (a full 1 where nothing lay just above) lit the deck in rain as pale as the sky behind it, in hard
            // light and dark blobs.
            float overcast = Overcast(baseCover);
            if (overcast > 0) skyT = lerp(skyT, lerp(0.3, 0.45, exp(-(lightAbove + lightAbove2) * Extinction * 0.3)), overcast);

            float height = saturate((where.y - layerBase) / (LayerTop - layerBase));
            float3 scatter = sunLight * phase * sunT * SunScale + ambient * skyT * lerp(0.55, 1.0, height) * AmbientScale;

            // Energy-conserving step: the light this slab scatters, dimmed by what is in front of it.
            float stepT = exp(-density * Extinction * dt);
            float taken = transmittance * (1 - stepT);
            light += taken * scatter;
            nearEdge = min(nearEdge, t);
            sunSeen += taken * sunT;
            farWeight += taken * t;
            transmittance *= stepT;
            if (transmittance < StopTransmittance) break;
        }
    }

    // `light` is the radiance scattered along the ray, integrated through the march: the sun's part where it reaches, the sky's
    // where it does not. Multiplying it by the sun again, as this did, clipped every cloud to white or left only the ambient.
    float3 outColor = light / max(1 - transmittance, 1e-4);

    // A ray stopped at StopTransmittance counts as fully covered, and the rest are stretched to meet it, so a stopped ray does not let
    // the sky show through and there is no step between the rays that stopped and the ones that ran out of cloud just short of it.
    float alpha = saturate((1 - saturate((transmittance - StopTransmittance) / (1 - StopTransmittance))) * domeAlpha);
    if (DebugView == 1) outColor = (sunSeen / max(1 - transmittance, 1e-4)).xxx;
    if (DebugView == 2) return Out(float4(alpha.xxx, 1), 0);
    if (DebugView == 3) return Out(float4(peak, saturate(peak * 10), 0, 1), 0);

    // The game's fog, as the terrain behind gets it: its froxel volume (t12, 128 slices by log2 of the view's z in a 32 x 4
    // atlas, rgb the light scattered in, a what gets through) read at the cloud's own depth. Without it a cloud 20 km out
    // stayed dark while a mountain 10 km out was nearly all fog, and the deck ended in a hard edge on the mountains.
    if (world.w < -0.5 && physical && alpha > 0)
    {
        // The physical sky's air between the eye and the cloud (its Rayleigh and Mie, atmosphere.hlsli, per km, and its height
        // fog): the cloud is dimmed and reddened by what it passes, and the sky behind, which already holds the light the air
        // scatters in, shows through by as much. Without it a cloud 80 km out was as white and as sharp as one overhead, pasted on.
        float cloudDistance = farWeight / max(1 - transmittance, 1e-4);
        float4 fogShape = SkyParameters.Load(int3(SkyFogShapeTexel, 0, 0));
        float fogExtinction = SkyParameters.Load(int3(SkyFogTexel, 0, 0)).a;
        float3 depth = 0;
        [unroll] for (int k = 0; k < 8; ++k)
        {
            float t = cloudDistance * (k + 0.5) / 8;
            float h = Curved(eye + ray * t, eye).y;
            float km = max(h, 0) * 0.001;
            depth += float3(0.005802, 0.013558, 0.033100) * exp(-km / 8) + 0.00444 * exp(-km / 1.2)
                + fogExtinction * 1000 * exp(-(h - fogShape.z) / max(fogShape.x, 1));
        }
        float3 air = exp(-depth * cloudDistance * 0.001 / 8);
        float through = dot(air, 1.0 / 3);
        outColor *= air / max(through, 1e-4);
        // Fair weather: the cloud fades into the sky behind, which already holds the air's light. Under an overcast there is no open
        // sky behind, only more deck: the cloud keeps its cover and the air in front takes the grey light under the deck.
        // Towards the horizon the fog in front is lit from the open distance and the game's fog on the sea and ground is pale: there
        // the cloud fades into the sky again, or the dark deck met the pale sea in a hard line.
        float deck = Overcast(baseCover) * smoothstep(0.02, 0.2, ray.y);
        float3 underDeck = ambient * AmbientScale * DeckFogLight;
        float3 seen = alpha * lerp(outColor * through, lerp(underDeck, outColor, through), deck);
        alpha *= lerp(through, 1, deck);
        outColor = seen / max(alpha, 1e-4);
    }
    else if (world.w < -0.5 && g_cloudFog > 0.5)
    {
        float cloudDistance = (1 - transmittance) > 1e-4 ? farWeight / (1 - transmittance) : 0;
        float2 ndc = float2(pixel.x / m_renderInfo.x * 2 - 1, 1 - pixel.y / m_renderInfo.y * 2);
        float3 viewRay = m_scene[8].xyz * (ndc.x / m_scene[4].x) + m_scene[9].xyz * (ndc.y / m_scene[5].y) + m_scene[10].xyz;
        float viewZ = max(cloudDistance / length(viewRay), 1);
        float layer = saturate(log2(viewZ) * m_scene[25].x) * 127;
        float2 clip = (pixel - 0.5) / m_renderInfo.xy * float2(2, -2) + float2(-1, 1);
        float2 uv = clip * float2(0.014648, 0.123047) + float2(0.015625, 0.125);
        float2 slices = float2(floor(layer), min(floor(layer) + 1, 127)) / 32;
        float2 column = frac(slices), row = floor(slices) * 0.25;
        float4 nearFog = GameFog.SampleLevel(LinearClamp, uv + float2(column.x, row.x), 0);
        float4 farFog = GameFog.SampleLevel(LinearClamp, uv + float2(column.y, row.y), 0);
        float4 fog = lerp(nearFog, farFog, frac(layer));
        // The cloud fades into the sky behind, which already holds the haze the fog stands for, by half of what the fog takes.
        // Painted over with the fog's light instead, a far cloud kept its full cover in the fog's flat blue, with no lit top or
        // shaded base left (2026-11-29, Afghanistan at 13:05: the low clouds a blue cut-out against the sky). With all of it they
        // all but vanished: the game's fog, made to fade the ground, lets almost nothing through that far.
        // Not in the ACC: what is bound at t12 at its dome is not the game's fog volume.
        if (g_cloudSkyOnly < 0.5) alpha *= lerp(1, fog.a, 0.5);
        // The air's own haze over the distance, as skygl's (kotivas/skygl, clouds_pass.frag: exp(-d / 21 km)): the game's fog,
        // made for the ground, takes at most half here, and a ray along the horizon crosses a hundred kilometres of the layer, so
        // the far deck piled up into a white wall ending in a flat line above the mountains.
        // Faded out over the last stretch before HazeReach, where the march stops, so its end is not a line across the sky.
        alpha *= exp(-cloudDistance / HazeDistance) * saturate((HazeReach - cloudDistance) / (0.3 * HazeReach));
    }

    float3 encoded = Encode(max(outColor, 0));
    return Out(float4(encoded * alpha, alpha), nearEdge);
}
