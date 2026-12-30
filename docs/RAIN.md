# Rain looks

Phantom FX's plan for better rain. This file records what the game already does, the
ideas that can improve it, and what has been built.

## What the game already does

- **Wet surfaces.** In rain the game's resolve draws `DR_TonemapRainFilter` /
  `DR_TonemapRainFilter_NoIR` instead of the dry resolve. Their shader adds a cube-map
  sky reflection on the ground from the game's floor normal map (`t0`), scaled by
  `inSpecular` (`t3`'s y). The add-on already replaces that sky reflection when traced
  reflections run (see `docs/DEVELOPMENT.md`, "Rain").
- **Rivers.** The game's `*Rpl` river shaders add its rain ripple rings from `t6` or
  `t4` (`NAddRippleNormal`); the add-on reproduces that when it traces water.
- **Atmosphere and sea.** Weather is `weather::Type::Rainy`: clouds, fog, the sea's
  wind and chop, and the physical sky already respond to it.
- **Falling rain.** `Primitive_TppFxRain*` draws the drops and `Prim_Poly_RainScroll*` its scrolling sheets, added over
  the lit scene at the render size, before the upscaler, without motion vectors (frame log, 2026-12-29). The upscalers
  blended them away, so each is drawn again into a target of its own (`drawRain` in `upscaler.cpp`): the upscaler's input
  is the scene less that, and the composite adds it back, stretched to the output size. A mask that had the upscaler keep
  the frame's own image there (FSR's reactive mask) left dots of the streaks.
- **What is missing.** The ground has no puddles or wetness beyond the flat reflection layer.

## Ideas, ranked

1. **Falling rain streaks and individual droplets (implemented).**
   World-space streaks around the camera, each with a bright leading droplet, hidden
   behind the scene's depth. They draw after the game's grading (or after FXAA when the
   game draws it) and before the HUD, so the UI stays clean. Settings: density, streak
   length, fall speed and brightness. They follow the game's rainy weather and fade in
   and out over about a second.
2. **Wet ground and puddles (first version implemented, see below).**
   Bias puddles to low, flat terrain using the terrain height atlas, darken wet
   albedo, lower roughness, flatten the normal inside puddles and add expanding ring
   normals where drops land. Can live in `terrain_material.hlsli` (for the ground
   relief) or a cheaper resolve-side mask.
3. **Puddle and ripple interaction on sea and rivers.**
   Rivers already receive the game's ripple texture; the sea is ours, so add rain
   rings and short-lived chop as a weather-driven normal/roughness layer.
4. **Rain lit by local lights.**
   Let streaks and near-camera mist pick up lamps, headlights and searchlights, and
   thicken the mist. This needs a light list or screen-space light approximation in
   the streak pass.
5. **Lens droplets (optional).**
   Camera-attached droplets that slide and refract the final image. Best kept to photo
   mode, since it can look wrong in third person.

## 1. Streaks and droplets: how it is built

### Hook point

The pass lives in `src/features/rain/` and runs as an after-draw step from
`addon::onDraw`:

- When the upscaler replaces FXAA, the overlay is drawn after the game's grading
  (`GamePass::Grade`), on the output-size UI target while upscaling, or on the
  render-size scene target at DLAA. It runs after the game's grading so the upscaler
  does not blur or upscale the rain.
- When the upscaler is off, the overlay is drawn after the game's FXAA pass
  (`GamePass::Fxaa`), so FXAA sees the clean scene and does not smear thin streaks.
- The pass takes the main G-buffer's reversed-Z depth, noted as the game binds it, to
  hide streaks behind geometry (`t8`).
- The camera is the main view's `cPSScene`, copied as the game writes it, before the
  upscaler adds its jitter. The post passes' own `b2` cannot be used: they keep other
  data in its registers. The rain's constants (`b8`) carry it to both shader stages.
- Additive blending writes RGB only, leaving scene alpha alone.

### Shader

`shaders/streaks.vs.hlsl` makes one camera-facing quad an instance: a drop at a random
place in a box, falling with gravity and wind. The box wraps around a point ahead of the
eye, so a drop's place depends on the world alone and the rain has real parallax. Half
the drops fill a 10 m box and half a 24 m one, so the air near the eye is not empty. A
streak is at least two pixels wide and dims with distance instead of breaking up.

`shaders/streaks.ps.hlsl` shades the droplet and its trail, and fades them where the
scene is nearer. Density sets the instance count: 20,000 at 1x, 60,000 at 3x.

### Known gaps

- Rain falls through roofs: a drop is hidden behind geometry, not under it.
- The wind is fixed, not the game's.

## 2. Puddles: how they are built

`puddles.*` blends one full-screen pass into the G-buffer: the albedo darkens, the normal turns
to the world's up, the roughness falls to 0.08 and the specular intensity rises to 1. The
material index and the alphas stay the game's.

- **When.** On the immediate context, before the list with the main view's indirect upscale
  (`GamePass::IndirectUpscale`). The ray tracing's kick reads the G-buffer before that same
  list runs, so a draw recorded inside the list would be too late for the rays. It runs after
  `sea::executing`, whose depth leaves the add-on's sea without puddles.
- **Where.** Level ground, by the slope of the plane that lies best through the rain cover's
  heights 1.5 m around (`CoverSurroundings`), which is the same from wherever the camera looks.
  Past the cover's reach and without ray tracing the plane goes through 20 points of the depth
  buffer instead (`SeenSurroundings`): what hides them or leaves the screen moves the pools as the
  camera turns (seen in game, 2026-12-30). The mean of the G-buffer's normals let the texture's
  stones decide on gentle slopes and broke the wet ground into dark specks. A pixel's own normal
  only keeps steep sides dry: boulders, stones, a tin roof's ridges. The depth's own slope is one value a triangle, and it cut the
  pools along the terrain mesh's edges (seen in game, 2026-12-29). World-space noise and the ground's own shape pick the pools, and their
  waterline falls as the ground soaks. They fade out between 120 and 220 m.
- **In the low spots.** `DipAt` compares a point with the rain cover's heights 5 m around, less the
  ground's lean: dips fill, humps stay dry, and the noise counts for less where there are any. Even
  ground keeps the noise whole, and so does a roof, where most of what lies around is far below.
  The ground relief's stones do the same finely: the terrain's shader packs how high the point it
  met stands over the mesh beside the sky its stones leave (`PackRelief` in `relief.hlsli`), and the
  water finds the crevices first. Without POM there are the dips alone, without ray tracing the noise.
- **Not on plants.** Grass, bushes and leaves are the specular target's material 43; grass
  blades mirrored the sky without this (seen in game, 2026-12-29).
- **Not under roofs.** `rain_cover.*` traces rays straight down on the ray-traced scene
  (`trace::Trace`): the height the rain falls to in a 0.5 m cell, 128 m across around the camera. The
  first kick traces every cell; after it a quarter of the world's rows a frame, picked by the frame's
  phase so the camera's motion cannot keep refreshing the same ones. Each texel carries the world cell
  it was traced at, so a reused texel starts afresh rather than sinking from the height of the place it
  held before. The puddles read the last kick's. Leaves and
  swaying cut-outs shelter nothing; a still cut-out does where its texture is solid, as a shed's tin roof is
  one, and the ground under it was wet (seen in game, 2026-12-29). A tent's cloth is a skinned model as a character is, so one counts only where it is also
  over two neighbouring corners 0.75 m around (`IsWide`); with all of them left out an Africa tent's floor was wet (seen in game,
  2026-12-29). Without a ray-traced effect there is no cover, and puddles form
  under roofs. The game's own cover (`inInterruptTexture`, the fog pass's `t0`) is no use: all its 512x512 texels were
  empty inside a tent in the rain, and no draw wrote it in four recorded dry frames (2026-12-29).
  A roof's height sinks 5 cm an update once its rays miss it (at the same cell), as swaying cloth made its edges
  flicker. The puddles take the camera the ray tracing takes (`gi_inputs::drawnCamera`): the
  last main-camera constants the game wrote had another eye height in 3 of 74 frames of a frozen
  scene, which lost every roof for that frame (2026-12-29).
- **Not on objects.** Moving meshes are red in the velocity `MotionBlurCameraVelocity` reads
  (`t3`). Crates and other small tops have the ground fall away around them.
- **Reflection.** The game's ground materials reflect next to nothing, so the pools read as
  shadows. The pass also writes how much of a pixel is water (`puddles::mask`), and the guides
  (`guides.cs.hlsl`) give that share water's own reflectance, as they do the sea.
- **What they mirror.** With traced reflections the water is one more smooth surface to them. Without,
  the game's screen-space search left the puddles bare (seen in game, 2026-12-30), so
  `puddle_reflections.*` draws its blend (`GamePass::ReflectionAdd`) with a search of its own on the water:
  64 steps up to 80 m along the mirrored ray, weighted by water's Fresnel. It takes the upscaler's jitter out,
  and bends the picture by only a quarter of a ring's tilt, as the whole tilt made the reflections jump
  about (seen in game, 2026-12-30). Only what is on screen can show.
- **Rings.** Where drops land the water's normal tilts (`Rings` in `puddles.ps.hlsl`): three grids of cells, one
  widening ring a cell at a time, on the game's clock. They start and stop with the rain (`fallingAfter`) and end
  where a pixel is too long to show one. They widen over about two seconds and their crests are lightened: the upscaler
  has no reactive mask, and blended faster, purely reflected rings away (seen in game at 15 fps, 2026-12-29).
- **How long.** `wetnessAfter`: full after 30 s of rain, dry 90 s after it.
- **Settings.** `rain_puddles`, `rain_puddle_amount`. The streaks have their own switch, `rain_streaks`,
  off by default.

Puddles lie on roofs too, which looks right. Left for later: they lie on wide flat rocks, and by noise rather than in the
terrain's hollows; and a ray that hits the ground sees it dry.

## Files

- `src/features/rain/settings.{hpp,cpp}` – `Rain` settings and menu description:
  `rain`, `rain_density`, `rain_length`, `rain_speed`, `rain_brightness`.
- `src/features/rain/rain.{hpp,cpp}` – lifecycle, camera and depth capture, target selection,
  state save/restore, constants and the draw.
- `src/features/rain/shaders/` – the streaks' vertex and pixel shaders, and the
  constants they share.
- `src/features/rain/puddles.{hpp,cpp}`, `shaders/puddles.ps.hlsl` – the puddles.
- `src/features/rain/puddle_reflections.{hpp,cpp}`, `shaders/puddle_reflections.ps.hlsl` – what they mirror
  without traced reflections.
- `src/features/rain/rain_cover.{hpp,cpp}`, `shaders/rain_cover.hlsl`, `shaders/rain_cover.hlsli` – what
  keeps the rain off the ground, traced.
- `src/features/rain/saved_state.hpp` – the game's bindings, put back after a draw.
- `src/features/rain/rain_shaders.hpp` – precompiled shader table.

## Verification

- Build and `ctest` (including the settings round-trip test, which now covers the
  Rain keys).
- In game: set weather to Rainy with the automation tools and check streaks, depth
  occlusion, fade in/out, density/length/speed/brightness sliders, and both upscaler
  on (DLSS/FSR) and off paths.
