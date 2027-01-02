# Phantom FX changelog

## Unreleased

- **Turning on frame generation no longer crashes the game.** 2.1.1 could crash as soon as DLSS or FSR Frame Generation started, in SDR and HDR alike. Plain SDR also goes back to the game's 8-bit swap chain, as in 2.1.0; HDR output and **Switch without a restart** still use the 10-bit one.
- **Snake now presses his own shape into the sand.** With **POM** on, the ground gives way under whatever part of him touches it: each boot as he walks, his knee when he crouches, and a furrow as wide as his body as he crawls. His horse leaves hoofprints. Only Afghanistan's rippled dune sand does this, and the game's flat footprints are hidden on that map while it is on.

## 2.1.1

- **Clouds cost much less on Low and Medium.** Each frame now draws a quarter of the clouds' pixels and keeps the rest from the
  frames before, and every quality reads the clouds' light less often deep inside them. Without a ray-traced **Lighting Mode** the
  clouds' ground shadow, which nothing used there, is no longer drawn. High, Ultra and **Full resolution** still draw every pixel.
- **No more white haze over the right of the screen at low render resolutions.** With upscaling at a render size below 984x552 (Performance at 1440x810, for example), the game's bloom was cut off and the bright sky at its edge smeared over whatever was on the right and bottom of the screen. Bloom now stays where the light is.
- **Lens effects keep the upscaled image's sharpness at low render resolutions.** With upscaling, the game's camera effects that redraw the screen (rain drops on the lens, blood, chromatic aberration, radial blur) used a copy of the scene at the internal render size and stretched it over the output, making the whole image look low-resolution while one was active. They now keep the output image's detail.
- **Intel XeSS joins DLSS and FSR.** XeSS is a third **Upscaler** choice, with Native AA and its own quality modes, for
  any recent GPU and best on Intel Arc. It adds `libxess.dll` beside the add-on.
- **Fog hides the clouds again.** In foggy weather, dark clouds showed in front of fog thick enough to hide the buildings beside
  you; the sky there is now the game's own fog, and the hidden clouds no longer shade the ground.
- **Clouds drift at the game's own pace, faster in rain.** They moved several times slower than the game's clouds, most visibly in rain; they now cross the sky as the game's own clouds do, in the game's wind direction, and faster in rain than in any other weather.
- **HDR turns on and off without a restart.** A new **Switch without a restart** setting (`hdr_hot`, off by default) keeps the scene
  in 16-bit float from start and turns **16-bit color precision** on, so the overlay's **HDR output** switch applies from the next
  frame: the colour space, the grading and the sky's clamp follow it, and the display is asked again each time, so turning HDR on in
  Windows first and then in the game works without restarting. With it off, HDR output takes a restart; SDR keeps 16-bit color
  precision's own switch. With the scene in float, SDR writes the 10-bit back buffer, which looked as before.
- **16-bit color precision is now its own switch.** The float scene that removes banding in smooth fog and sky was always on in SDR; it now has
  its own switch under Image, on by default, so it can be turned off independently of HDR output. Turning it off returns SDR to the game's 8-bit
  scene and saves about 0.3 ms at 4K; HDR output keeps it on. Changing it takes a restart.
- **Water and glass reflections no longer smear without DLSS Ray Reconstruction.** FSR and DLSS now get the water and glass surface depth for their motion and a history mask on river water, the sea and glass, so ripples and reflections stay sharp instead of melting into the previous frames.
- **Reflections cost less to denoise without DLSS Ray Reconstruction.** The reflections and the copy of them the game blends into its shiny surfaces now go through one denoiser together, where each had its own. On an Intel Arc B390 that denoising took as long as tracing them, or longer.
- **Distant sun shadows agree between direct light and bounce light.** The sun's shadow pass and the visibility rays of bounced light now use one 5 km reach instead of 5 km and 10 km; a blocker between the two ranges no longer shades one and not the other.
- **Bounce light's cache is now NVIDIA's SHaRC.** Global illumination and reflections reuse light from a cache in the
  world, until now a custom one; SHaRC takes its place, and less video memory. It looks the same. In a WIP measurement
  limited to commit `42ba427` (Intel Arc B390): 6.1% less GPU frame over six Mother Base GI-only views and 7.0% less
  over three Africa all-ray-traced views. Ray tracing now needs a graphics card with 16-bit shader types.
- **Far trees cost less in the ray-traced scene.** Skinned characters and trees farther than 25 m from the eye are now posed and refitted every other frame, their previous pose standing in between, halving that per-frame work without changing near characters or wind-swayed trees up close.
- **Ray-traced sun shadows are fast with one sun shadow ray.** The default one-ray trace avoids the multi-ray loop, which made it several milliseconds slower in the shader on Intel Arc.
- **The add-on's per-draw hooks cost less CPU.** The bound pixel shader is remembered when the game binds it, so draws no longer query it through Direct3D or take a shader-cache lock, the parallax passes skip draws when off, and upscaling batches its sampler lookups. In a frozen Mother Base test under Proton, CPU time per frame fell 18% at FSR DLAA and 22% at FSR Ultra Performance with the same frame and GPU times.
- **Clouds sit lower in the helicopter's cabin.** The cloud deck seen from the ACC now hangs lower and fills its windows from top to bottom, including on fair days, without washing out to white.
- **Clouds drift in the helicopter's cabin.** The ACC's clock is frozen, so its clouds stood still; there they now move with the wind in real time, pausing with the game.
- **Bright self-lit bulbs no longer blow out their rooms or reflections.** With **Self-lit surfaces** at half strength, a
  desk lamp's bulb could light its room like the sun and make polished surfaces flare white; emitted light is now capped
  at 1,000 game units, keeping the lamp's normal pool while glowing panels still light their surroundings.
- **Warning beacons cast red light in daylight (dev builds).** The red warning lights around Mother Base keep their red pool of light during the day as well as at night.
- **Every warning beacon casts its red light, near or far (dev builds).** Beacons on Mother Base's moving cranes and on distant platforms gave none, and others lost theirs as the view changed.
- **The radio's red indicator stays visible in daylight.** Its small lamp now compensates for the frame's exposure, so
  its red glow and the light it casts stay visible up close during the day as well as at night.
- **Bare metal reflects what is around it.** The game paints one fixed picture of hills and sky on its shiny materials, and
  **Reflections** (RT) left it there, with the traced reflection barely showing on top. The picture now makes way, and the
  rays reflect as strongly and as sharply as the material asks.
- **No more bright lines between lamps on glossy floors.** With Direct lighting and without DLSS Ray Reconstruction,
  two lamps lighting the same floor drew a streak where their light met, as on Mother Base's helipads. Each lamp now
  keeps its own highlight.
- **Self-lit surfaces now visibly light what is around them.** Glowing panels and lamps gave so little light that the
  switch seemed to do nothing; they now give half their full strength, which can make interiors noticeably brighter.
- **The sea around Mother Base and the rivers' effects work on every copy of the game's data.** Some installs carry
  another release of the game's water shaders, which Phantom FX did not know: the **Sea** switch did nothing there, and
  rivers kept the game's own reflections. Both releases are now recognised.
- **Upscaling in borderless at a lower resolution now targets the chosen resolution.** When the game's window was larger than
  the resolution set in its settings, the upscaler and the UI took the window's size as their output; they now follow the
  chosen resolution, as DLAA and the game itself do, and the game stretches the frame to the window.
- **Reflections are one ray by default, with Path-traced as a scalability option.** **Ray-traced** quality casts one ray a
  pixel and shades its hit from the bounce light's cache, glowing surfaces or the sky, tracing more only where the
  cache has nothing yet, so it
  does not depend on Direct lighting, Self-lit surfaces or Steady rough reflections. **Path-traced** keeps the previous
  multi-bounce reflections, reflections in reflections and bounced light inside them, and is where **Steady rough
  reflections** now lives. Glass, mirrors and rivers' reflections use the same one-ray base and run with or without
  Ray Reconstruction.
- **Ray-traced reflections are a normal switch of their own.** **Reflections** (RT) now turns the traced reflections, glass
  and mirrors, and water's traced reflections on and off on their own, apart from the traced sunlight and lamplight,
  which live in the **Sun and lamp light** item. Ray-traced reflections no longer need a path
  tracing mode; an old `path_tracing=1` turns both switches on.
- **DLSS Ray Reconstruction is optional for reflections and traced light.** With it on, it denoises them; without
  it, NVIDIA's NRD denoises them instead, so both run on any GPU that traces rays and **Traced light** still lights
  every lamp from the rays rather than falling back to the game's shaders. Glass, mirrors and rivers' reflections are
  traced and NRD-denoised too.
- **Reflections and Traced light each work without the other.** With Traced light alone, surfaces keep the game's sky
  reflections; with Reflections alone, the traced ones take their place.
- **No more Experimental tags.** The outlined **Experimental** label is gone from Cloud, Bounce light, Sun shadows, Lamp
  shadows, Reflections, Traced light and the sea; the effects are listed like the rest.
- **Lighting Mode drops Ray traced: Ultra.** **Ray traced** now turns on traced reflections and traced light too, on any
  GPU that traces rays: DLSS Ray Reconstruction is optional and no longer gates the mode. Reflections, Sun and lamp light,
  Bounce light and the rest stay switches of their own under it. Saved settings that ran Ultra show as Ray traced with
  everything on.
- **Sun and lamp light is one item with one choice.** Under **Ray traced**, **Off / Shadows only / Traced light** replaces
  the separate Sun shadows, Lamp shadows and Direct lighting switches, so the list no longer grows or shrinks with the
  mode. **Shadows only** traces the sun's shadows and the lamps' (either can be unticked) while the game's shaders still
  shade them; **Traced light** replaces both with traced shading (the old Direct lighting), so the difference between
  traced shadows and traced light is explicit. **Traced light**'s settings show under it, and **Self-lit surfaces** is its
  switch for glowing bulbs and signs lighting what is around them.
- **Self-lit surfaces is now a switch.** The strength slider under **Traced light** becomes an on/off switch: on,
  bulbs and signs light what is around them; off, they still glow and show in reflections but light nothing. An old
  strength of 0 turns it off.
- **Lights can be moved inside their prefab.** A lamp's light often sits inside the fixture's mesh, behind the surface
  the rays shade. The remastering tool's **Prefab** controls move the light in its model's local space, so every
  placement of that prefab moves together, and the redrawn light, the ray-traced lights and their shadows and the
  bounce all follow. Prefab rules can also set the prefab lamps' **Brightness** together. Mother Base's
  green caged wall lamps now shine from their fixtures, on the wall around them as well as the floor.
- **Lamps no longer flicker on Linux.** With ray-traced lights on under Proton, lamps and floodlights lit a different
  patch each frame, even with the camera still: their redrawn light volumes read the upscaler's jitter from past the
  end of their constants, which is 0 on Windows but leftover memory under DXVK. The jitter is passed again, so the
  volumes hold still everywhere, and the lamps' bounds are worked out without it as before.
- **Ray-traced shadows no longer draw stray dark triangles on Intel Arc.** Some ray hits there named the wrong
  triangle, so a rock face or a patch of road took its shadow from somewhere else; those pixels now trace their
  shadow from the surface the game drew.
- **Ray-traced sun shadows now use NVIDIA's NRD shadow denoiser.** The sun's shadow rays go through NRD's SIGMA
  denoiser, the same library the bounced light uses, instead of AMD's FidelityFX denoiser, so one denoiser library
  handles both the bounced light and the sun's shadows.
- **More ground patches in Afghanistan now have relief.** With Parallax Occlusion Mapping on, gravel, pebble and rocky
  ground patches that still looked flat now show their stones like the ground around them, the gravel road's tyre ruts
  are deeper, and a wooden floor, stone room floors and a pile of nuts at a base have relief too. The stone floors' relief
  sinks into the floor rather than standing out of it, so the carpets laid on them are no longer pierced by the stones.
- **Ray-traced global illumination is about 3 ms cheaper at 1440p.** Most of its rays find nothing nearby, and the
  few that hit something used to light their hit while the rest of the GPU's batch waited. Those hits are now gathered
  and lit together in full batches. At Afghanistan's free roam spawn (1440p DLAA, Ray Reconstruction) the frame went
  from 51.6 to 48.4 ms of GPU time. The light is the same.
- **PhantomFX.log says more when the game freezes or crashes.** It now names your GPU, its driver and the upscaler
  configured, logs each step of FSR's start, and records when the graphics driver loses the GPU and why, so a bug
  report's log shows where things stopped.
- **Africa's huts no longer shade their own sunlit roofs with ray-traced shadows.** The corrugated roof sheets were
  missing from the ray-traced scene, so the sheets' shadow-casting copy darkened the roof under them in full sun.
- **Ray counts are now named for what they count and come first.** **Bounce light** shows **Ray count**, **Lamp
  shadows** shows **Shadow rays**, **Sun shadows** shows **Sun shadow rays** (also under **Reflections and light**), and
  **Reflections and light** shows **Reflection rays** and **Lamp rays** first, so ray-traced cost can be tuned on slower
  GPUs.
- **Clouds and POM now start on, and Physical sky starts off.** Clouds also begin at Medium quality, so a fresh
  install gets shaped clouds and surface relief without turning anything on, with the game's own sky.

## 2.1.0

### New

- **Parallax Occlusion Mapping** (off by default): stones, bricks and cracks stand out of the surface and shift as you
  move, instead of looking painted on.
  - It covers the terrain in Afghanistan and Africa, brick walls, roads, the patches and stones modelled into the world,
    and the paths, patches and mud pools laid over the ground. It fades out with distance and leaves the game's distance
    rendering alone.
  - **Depth** (1 by default) sets how deep it goes; **Distance** sets how far it reaches before it fades out.
  - It shades like real geometry: the sun casts short shadows inside it that lengthen as it lowers, the cracks darken
    under the ray-traced light and **Ambient occlusion (GTVBAO)**, and the ground's stones hide a character's feet.
  - Only the surfaces that have a height map get it; any other looks as the game draws it. The height maps come with the
    add-on, in `PhantomFX/assets/height-maps`.
- **Clouds** (off by default): volumetric clouds, shaped from Perlin-Worley and Worley noise adapted from
  [kotivas/skygl](https://github.com/kotivas/skygl) (MIT).
  - They follow the weather: a few separate cumulus on a fair day, large banks when it is cloudy, and a soft dark grey
    deck in rain. They stay at night.
  - Each billow shades the ones behind it, and with a ray-traced **Lighting Mode** the clouds cast shadows on the
    ground. They drift with the weather's wind and the game's clock, follow the curve of the Earth and fade into the
    horizon under the game's fog; with Physical sky they take the air's haze and the sun's colour at dusk.
  - They show from the ACC's windows too.
  - **Coverage**, **Size**, **Ground shadow** and **Quality**. **Full resolution** draws them at the render size instead
    of half of it: sharper, for about four times the cost. They have their own line in the Budget.
- **Bounce light is now VB-SSGI**, replacing SSILVB: a visibility-bitmask gather ported from the RenoDX MGSV add-on's
  indirect lighting, where occluders stop the light and thin ones hide only what lies behind them. It ghosts and
  shimmers less.
  - New settings: **Visibility**, **Resolution**, **Denoise passes**, **History** and a **Debug view**.
  - **Strength** now defaults to 3 (up to 6). **Radius** is now a distance in metres, 2.5 m by default; an old
    `indirect_light_radius` value now reads as that many metres, so check it in the menu.
- **Grass and bushes sway with the wind in the ray-traced scene**, each with its own material's wind as the game moves
  it, so their traced shadows, bounce light and reflections move with them. The clone plugin's rocks and props stay put.
- **Photo mode: No near clip plane**: moves the free camera's near clip plane from 7 cm to 1 mm, so what the camera
  nearly touches no longer vanishes. Off by default.
- **DevKit**: a developer toolkit for any MGSV add-on, with shader lookup, a frame recorder, automation of a game copy and
  an MCP server. It is built from source and is not in the download.

### Changed

- **Volumetric fog is now two switches: Light shafts and Physical sky.** **Light shafts** (`volumetric_fog`) only
  shadows the sun in the fog; **Physical sky** (`physical_sky`, with **Haze**) only replaces the sky and the air, and no
  longer needs the light shafts. A settings file with the old Physical look turns both on, so nothing changes on screen.
  A new install starts Haze at 10%, so the far hills fade instead of standing razor-sharp.
- **The Sea is re-tuned to look closer to the game's own.** Its colour and the sun's sparkles on the waves follow the
  game's sea; the add-on's waves and reflections are unchanged.

### Performance

- **Path tracing costs less.**
  - With Ray Reconstruction, the lamps' and the sun's rays run alongside the global illumination's rays instead of
    waiting for them.
  - With Ray Reconstruction, a ray's hit a few light-cache cells away takes the cache's light instead of tracing its
    own: at Africa's spawn at night, the global illumination's rays went from about 21 to 16.5 ms.
  - Reflections on rough surfaces look only as far as the bounce light's rays and show the sky past that: 0.54 to
    0.49 ms at Mother Base's helipad.
  - No sun ray for a surface turned away from the sun, which is often a large share of the screen with the sun low.
- **Steady rough reflections**, a scalability setting under Reflections and light (Ray traced: Ultra), off by default.
  Off, rough surfaces take their reflections' light from the light cache, which is cheaper. On, they trace it: steadier
  under Ray Reconstruction, with no crawling squares, for about 2 ms more in the prologue hospital (5.6 to 7.7 ms).
- **Ray-traced lights measure their volume once, not every frame.** At Mother Base at night with 128 lights, that was
  about 3.3 ms a frame.

### Fixed

- **Lamps no longer shine through the walls and roofs of buildings.** A lamp outside a cabin no longer lights its floor
  from above; rooms keep only the light that comes in through their doors and windows.
- **Dark rooms no longer shine with the game's own specular under Ray traced.** Shelves, crates and floors the rays
  leave dark no longer keep the game's full sheen of the sky. Ray traced: Ultra is unchanged.
- **Glass reflections and shadows are right again.** Panes reflect sharply and their inner face keeps the sun's glow;
  2.0.0's cheaper glass tracing is undone.
- **Textures stay sharper in the lower upscaling modes.** Ultra Performance looked muddy even at 4K; the texture bias
  now sharpens one more step, as AMD advises, and sets itself, so the **Texture detail bias** slider is gone.
- **Wall lamps no longer flicker.** Neither with the upscaler while the camera holds still, nor when the game draws a
  lamp as two spots, nor by swapping their light between frames while you move.
- **Physical sky is no longer blown out to white at dusk.** It is lit with the ground's sunlight instead of the game's
  far brighter sky sun, so the sky and the sea keep their colour from noon to sunset.
- **The ACC's windows no longer show a white glare with Physical sky, or a dark band with Sea.** The sky keeps the
  game's lowered horizon and share of fog, and the add-on's sea no longer draws in the ACC.
- **The Mother Base emblem shows again in Sortie Prep.** It was a black square in front of Snake, the horse and the
  helicopter.
- **The HUD no longer sits over a black screen** in a window larger than the game's resolution: if the game's image
  goes missing under the HUD for a few frames, the game now draws the HUD itself. The cause of the report (#188) is not
  known, so this may not cover every case.
- **Ray-traced light is right where things touch the ground.** No pale glow under Snake's arm when he lies prone, and
  no black patches by a boot or a knee on a slope. The ray-traced ground is the game's own terrain, near and far.
- **Ray-traced bounce light and reflections no longer leak in from outside.** No orange glow or pale lines along
  pipes, frames and furniture standing close to a room's wall.
- **Shaded walls no longer show bright specular dots under ray-traced shadows.** Opaque surfaces facing away from the
  sun no longer get sunlight through their own back.

## 2.0.0

### New

- **Lighting Mode: Ray traced: Ultra** (path tracing, NVIDIA RTX with DLSS):
  - Traced reflections on every surface, sharp on smooth ones and spread on rough ones, at the strength the game gives
    each material. **Reflections** slider.
  - Sunlight and every lamp and flashlight come from the rays, each with its own soft shadow.
  - Reflections keep materials' roughness, shine and normal maps, and show the game's real sky.
  - Glass and mirrors reflect what is really around them. Tinted lenses stay dark.
  - Rivers and other liquids get traced reflections.
  - Glowing bulbs and signs light their surroundings. **Self-lit surfaces** slider.
- **DLSS Ray Reconstruction** for the ray-traced effects (NVIDIA RTX): replaces DLSS and the add-on's denoisers, with
  NVIDIA's presets.
- **Sea**: replaces the sea around Mother Base with ocean waves that follow the wind and weather, with the game's foam on
  breaking crests. It reflects and takes shadows like the rest of the world. Sliders for **Wavelength**, **Height**,
  **Ripples**, **Choppiness**, **Long waves**, **Wave speed** and **Foam**. About 0.3 ms.
- **Water caustics**: sunlight patterns on river beds, with an **Intensity** slider. Needs no ray tracing.
- **Glass in the ray-traced scene**: windows cast shadows, and light through them dims with the viewing angle and the
  pane's dirt.
- **Depth of field: Background blur**: **Lens** (default, a real lens's smooth blur) or **MGSV** (the game's).
- **Opacity micromaps** (Global illumination, off by default, needs a restart): faster rays through foliage on RTX 40 and
  newer. About 4 ms saved in the jungle at night.
- **Photo mode**: hold C to move the camera slowly (0.5 m/s).
- **Diagnostics**: debug views for the global illumination's denoiser (NRD) and for the ray-traced scene.

### Changed

- **New menu**, laid out like a game's graphics menu:
  - Tabs: **Graphics**, **Sandbox**, **Budget** and **Diagnostics**.
  - One line per effect with its value and cost. Click it to fold out its settings.
  - A dot marks changed settings. Each has its own reset, plus **Reset all**.
- **Lighting Mode**: Off, Screen-space, Ray traced or Ray traced: Ultra. Replaces the Budget page's presets and leaves
  the frame rate and fog alone.
- **One switch each for soft shadows and contact shadows**, shared by the sun and the lamps. Screen-space mode now gives
  lamps soft shadows too. `soft_local_shadows` and `light_screen_space_shadows` in PhantomFX.ini are no longer read.
- **SDR keeps the picture in 16-bit colour** until the end, so fog and sky no longer band. About 0.3 ms at 4K.
- **Global illumination: light keeps bouncing** until it fades, instead of stopping after three bounces. Bright, closed
  rooms gain the most.
- **Motion blur is halved while frame generation runs**, as NVIDIA recommends.

### Performance

- Ray traced: Ultra:
  - Each pixel checks only the lights that can reach it: 4.4 ms saved at Mother Base at night.
  - Foliage textures are cheaper to test: up to 2 ms saved in the jungle.
  - Rays skip moonlight too faint to show.
  - Glass costs less to trace.
- **Short rays** (Global illumination, on by default): rays look 100 m and take the sky's light past that. About 0.7 ms
  saved in Afghanistan and 0.3 ms in the jungle at 4K.
- The CPU hands ray-tracing work to the GPU sooner: about 0.5 ms saved at Mother Base at night.

### Fixed

- Ray-traced scene:
  - Characters, the helicopter and swaying trees went missing with some other mods installed.
  - Destroyed props kept casting shadows and bouncing light.
  - The helicopter's cabin had no walls, so sunlight flooded in.
  - Clothes and other layered materials had the wrong colour in reflections and bounced light (Kaz's coat was white).
- Rays started inside walls in room corners and drew bright lines along the seams. Dim rooms are now about twice as dark.
- Global illumination:
  - Light flickered along object edges and in grass with upscaling.
  - The denoiser misjudged motion near the camera.
  - Spot lights' cone edges gave bright specks.
- Ray-traced shadows:
  - A lit halo around sunlit characters in front of shaded walls.
  - Flicker along object edges with upscaling.
- Depth of field: jagged steps around in-focus edges, worse at lower render sizes.
- Motion blur:
  - The **Strength** slider did nothing.
  - A moving character's outline showed stair steps with upscaling.

## 1.9.0

This release focuses on shadows, with a lot of it built by ZioPao.

### New

- **Lamp soft shadows (PCSS)**: a lamp's shadow is sharp where it meets a surface and softens with distance. Off by
  default.
- **Contact shadow settings**: **contrast**, **reach**, **thickness** and **fade**, for the sun and the lamps.
- **Motion blur** on the Display page: the game's blur, now also with upscaling, with a **Strength** slider.

### Changed

- Contact shadows fade out with distance and leave far shadows to the shadow map.
- Foliage casts contact shadows, so clumps shade themselves.
- Lamp contact shadows cost a fraction of what they did.
- The **Shadows** page is reorganised.
- Ray-traced shadows:
  - Hair lets some light through instead of casting solid shadows.
  - Scaffold tarps cast shadows.

### Fixed

- HDR: the sun was a ring instead of a disc.
- A fine grid pattern over dark areas and fog with upscaling. In SDR, smooth fog can show slight banding (#54).
- Motion blur was pixelated with upscaling, and clipped HDR highlights.
- Lamp contact shadows stopped working past 10 m when **Contact shadow thickness** was raised.
- Ray-traced shadows:
  - Sunlight came through building walls indoors.
  - A Mother Base wall turned black up close with global illumination.

## 1.8.0

This release focuses on fixing and improving the visuals of the prologue's hospital.

- Fix the intro breaking with ray-traced lights on: the lamps were drawn into the hospital mirror's
  view too. The mirror is left to the game, and DLSS takes the frame's main camera.
- Ray-traced lights stop at the game's light volumes for the global illumination's bounce and the
  lamp shadows too. Big fill lights and a moon spot no longer tint the warm ward blue.
- Ray-traced shadows follow what the game's own shadow maps hold:
  - Light passes through a surface met from behind, so the searchlight comes in through the
    hospital windows, and low-poly rocks no longer shadow themselves where light meets shade.
  - Meshes the game never draws into its shadow maps cast no ray-traced shadow. A stairwell window
    no longer keeps the moonlight off its wall.
  - Invisible shadow-only stand-ins no longer block lamps.
  - Mesh groups the game hides cast no shadow. The hidden rubble over the hospital entrance no
    longer leaves dark blots on its porch.
- A spot light's ray-traced shadow starts where the game's shadow map starts.
- A stale sun no longer lingers after a menu, in the global illumination and the physical sky.
- Fix upscaling in exclusive fullscreen: the image stayed at the render size in a box in the
  middle of the screen, HUD included, instead of filling it.
- The menu and the Budget page name each effect the same way: global illumination shows RTGI on
  both, and the upscaler's item shows DLSS or FSR beside its name.
- Remove **Old paths** from the Diagnostics page: the ray tracing's earlier behaviour, kept to compare
  against, is gone. The ray-traced shadows, lights and global illumination are unchanged.
- **Sun size** now also sets the sun's disc for the ray-traced global illumination, which had a
  fixed 0.54 degrees, and shows under **Global illumination** too. At the default 0.53 degrees it
  looks as before.
- Remove **Draw distance**. The game loads and draws its world as it does without the add-on.

## 1.7.0

- Add **presets** on the Budget page: **Screen-space** (soft and contact shadows, GTVBAO, SSILVB)
  or **Ray-traced** (ray-traced shadows, lights and global illumination). Both unlock the frame
  rate and turn on the volumetric fog with the physical sky.
- A first start, without a settings file, uses the Screen-space preset at Quality: DLSS on NVIDIA,
  FSR on other GPUs.
- The left-hand list scrolls with the mouse wheel when the window is too short for it.
- Fix scattered rocks and stones in the ray-traced scene sitting up to 34 cm from where the game
  draws them: a rock's ray-traced shadow fell on its own top, and rocks cast shadows from empty
  ground.
- DLSS and FSR now run before most of the game's post processing, as NVIDIA recommends: the lens
  flares, bloom and the colour grading go over the clean, anti-aliased image, and when upscaling they
  draw at the output resolution. The depth of field stays before DLSS, which keeps its focus edges
  steady. With HDR, DLSS gets the scene's light before any grading.
- Remove **Depth of field** and its **Aperture** shapes. The game's own depth of field stays, and
  photo mode blurs with it: **f-stop**, F4 and the autofocus work as before.

## 1.6.0

- **Global illumination** rebuilt: rays from the pixels, each hit lit afresh every frame, with
  NVIDIA's NRD denoiser (RELAX). Light no longer lingers for a second or leaves blotches as the
  camera moves, and grass and bushes no longer boil.
- Add **Ray quality** to global illumination: Low 1, Medium 2 or High 4 rays (Medium by default).
- Fix wires, fences and grass blades flickering in global illumination with the upscaler's jitter.
- Ray-traced lights: light stays inside the game's light volumes, so it no longer leaks through
  walls and floors where no ray was stopped. Spot light beams (moonlight through a vent) stay the
  game's.
- Ray-traced lights: softer, cleaner lamp shadow edges.
- Ray-traced shadows: rooms' inner walls, floors and ceilings are now in the scene. Indoors, a
  shelf's shadow no longer hangs below it, and no dark line crosses the wall above a door.
- Ray-traced shadows: a helicopter's windows no longer keep the sun out of its cabin.
- The sun and moon move smoothly. The game moved them in steps, so shadows ticked forward about once
  a second.
- Physical sky: no grey band between the sea and the horizon at Mother Base.

## 1.5.1

- Ray-traced shadows: fix characters' own shadows. Hair cast none, the bald head under it cast a
  jagged one, and a low-detail stand-in of the outfit shadowed the neck and chest.
- Ray-traced shadows: fix stripes along the folds of Snake's suit, and black blotches flickering on
  faces in the helicopter.
- Ray-traced shadows: fix shadows of the leaves of a bush the camera backs into.
- Global illumination: leaves let light through, so bushes are no longer black inside.
- Global illumination: a flashlight's bounce lingers about a second again after the light moves.
  1.5.0's faster fade made dark speckles flicker.
- The Budget page splits the ray tracing's cost per effect: its rays, its filter and its share of
  the scene.

## 1.5.0

- Add **Ray-traced lights**: every lamp, spot light and flashlight casts shadows from rays traced
  through the game's own scene, where most of the game's lights shone through walls and characters.
  With global illumination on, their light bounces too. **Ray quality** (1 to 8 rays a pixel) and
  **Flashlight brightness** (1x to 16x, 8x by default) in the overlay. Needs DXR 1.1. Off by default.
- Add **Draw distance**: Vanilla, Extended or Far. Extended loads full detail out to about 450 m
  instead of 320 m and the distant world to about 1.8 km, keeps more detail at a distance and draws
  models and vegetation farther. Far loads the distant world to about 2.3 km. Loading farther takes
  effect when a location loads. Costs memory and CPU time.
- Ray-traced shadows: **Show the game's shadows too, near you** adds the game's shadow map within
  about 90 m.
- Ray tracing now includes characters and what they hold, posed as the game draws them, and reads
  the scene only from the game's memory.
- Global illumination lights rays that reach the sky with the game's sky light, or its baked light
  where it has none, so Mother Base is no longer dark red.
- New overlay: pages for Shadows, Lighting, Atmosphere, Camera, Display and World, and a Budget page
  with each effect's GPU cost and its switch.
- Remove the photo mode lens shot (F5) and its `lens_shot_frames` setting.
- `PhantomFX.log` now logs only start-up, sizes and failures, not periodic statistics.

## 1.4.0

- **Ray-traced shadows** and **global illumination** now trace the game's own world, read from its
  memory: every model it has loaded, with its textures, the terrain from its heightmap, and the
  plants and props it scatters over the ground. Buildings, rocks and trees out of view keep casting
  shadows and bouncing light, and see-through parts (fences, pylons, gratings, leaves) cast shadows
  with their holes.
- Fix rays going wrong everywhere when the camera got close to a wall.
- Fix black patches in cliff hollows, from hidden rocks the game keeps there.
- Fix terrain shadows flickering.
- Fix tall lattices' shadows (power pylons) breaking up at the default sun size.

## 1.3.0

- Add **Global illumination (GI-1.2)**: ray-traced indirect light after AMD's GI-1.2. Sunlight and
  skylight bounce between surfaces, also those off screen, and the sky only lights what it can
  reach. Replaces the game's baked probe light and SSAO, and GTVBAO and SSILVB while on. Needs a
  GPU that traces rays (DXR 1.1). Off by default.
- Add **Ray-traced shadows**: the sun's shadows from rays traced through the game's world, in
  place of the game's shadow map, soft shadows and sun contact shadows. They soften with distance
  as the sun's disc makes them and reach as far as you can see, where the game's end at about
  90 m. Leaves and grass keep the game's shadow map near you. Needs a GPU that traces rays
  (DXR 1.1). Off by default.
- Ray-traced shadows and global illumination move to their own overlay section, **Ray Tracing
  [EXPERIMENTAL]**.
- Add a **Character** swapper under Utility: play as Venom Snake, the avatar, a male or female
  soldier, Ocelot or Quiet, in any outfit the game has a model for. Soldiers can take any face.
- Remove **Double shadow resolution**: it cost 1.5 GB of video memory for no visible gain. The
  `double_shadow_resolution` line in `PhantomFX.ini` is now ignored.

## 1.2.0

- Add **Double shadow resolution**: the sun's shadow map at twice the width and height of the
  game's shadow quality (16384x16384 at Extra High), for sharper shadow edges and small shadows.
  Uses 768 MB more video memory. Off by default.
- Add **Haze** to the volumetric fog's physical look: from clear air to as thick as the game's own
  haze.
- Photo mode: weather and time of day changes now show while the game is paused.
- Fix the sandstorm's vignette sitting off-centre while upscaling.
- Diagnostics shows what each effect costs on the GPU: a table with a bar, milliseconds and share
  of the GPU frame for upscaling, the sun and lamp shadows, GTVBAO, SSILVB, the volumetric fog, the
  depth of field and HDR, each opening to its passes. "Show the costs over the game" keeps it in a
  corner with the overlay closed, and `PhantomFX-performance.txt` beside the log holds the same
  numbers. "Measure the real cost" times the GPU frame with everything on, then leaves out one
  effect at a time, so what the passes change in the game's own work counts too. Nothing is timed
  while the costs are not on screen.
- **Indirect lighting (SSILVB)** costs about a quarter of what it did: it now traces at half the
  render size and upscales the result along depth edges.
- **Ambient occlusion (GTVBAO)** and SSILVB read smaller copies of the depth for distant samples
  (XeGTAO's depth mips), which keeps them cheaper up close to walls and floors.
- **Lamp contact shadows** cost far less: each lamp now traces only the part of the screen it can
  light, instead of the whole screen.

## 1.1.0

- Rename the mod from MGSV DLSS to Phantom FX. Its files are now `PhantomFX.*`: delete
  `MGSVDLSS.addon64`, and rename `MGSVDLSS.ini` to `PhantomFX.ini` to keep your settings.
- Add NVIDIA DLSS Frame Generation: 2x to 6x, or Dynamic to reach the display's refresh rate. It
  runs with any DLSS mode, DLAA included, and turns on NVIDIA Reflex; the overlay shows the
  latency. The game then presents through Direct3D 12 by way of NVIDIA Streamline, so turning it
  on takes a restart. Needs an RTX 40 (2x) or RTX 50 GPU and Windows' hardware-accelerated GPU
  scheduling.
- With frame generation on, ReShade and its add-ons still see the game as Direct3D 11, so add-ons
  that follow the game's DLSS keep working.
- Add **AMD FSR** upscaling, chosen with the new **Upscaler** setting: FSR 4 on Radeon RX 7000 and
  9000, FSR 3.1 on other GPUs. It takes DLSS's place with the same modes at AMD's ratios, Native AA
  in place of DLAA, and the same sharpening.
- Add **FSR frame generation** (2x) on any GPU, with either upscaler. Like DLSS Frame Generation it
  takes a restart; it has no Reflex.
- Add **HDR10 output**: the sun, sky, lamps, fire and reflections keep their light beyond the game's
  white, up to the display's peak, while the rest looks as the game graded it. **Peak brightness**
  (the display's own by default) and **Paper white** in the overlay. Needs HDR on for the display in
  Windows; turning it on takes a restart. Off by default.
- Add **Soft shadows (PCSS)**: contact-hardening soft shadows from the sun's shadow map, sharp
  where an object meets the ground and softer further from it. **Sun size** in the overlay. Off by
  default; works in any mode and applies at once.
- Add **Sun contact shadows** and **Lamp contact shadows**: Bend Studio's screen-space shadows add
  contact shadows to the sun's shadow map (feet, rocks, grass) and give lamps, spot lights and
  flashlights short shadows of their own. The sun's are cheap; the lamps' cost one trace per light,
  so they are a separate toggle. Grass, bushes and leaves receive them but cast none, so clumps
  don't darken themselves; the shadow map still shadows them. Off by default; works in any mode and
  applies at once.
- Add **Ambient occlusion (GTVBAO)**: ground-truth visibility bitmask ambient occlusion in place of
  the game's SSAO, on the indirect light only, so it no longer darkens sunlight. Radius and strength
  in the overlay. Off (the game's own SSAO) by default; works in any mode and applies at once.
- Add **Indirect lighting (SSILVB)**: screen-space indirect lighting with visibility bitmask, one
  bounce of sunlight and lamplight between nearby surfaces, tinted by their colour. Radius and
  strength in the overlay. Off by default; works in any mode and applies at once.
- Add **Volumetric fog**: the game's own haze and fog with the sun shadowed in it, for light shafts
  through trees, buildings and dust. **Look** Physical draws the sky and the air as in nature
  (Hillaire's atmosphere, as in Unreal Engine) with height fog that follows the game's weather.
  Off by default; works in any mode and applies at once.
- Add **Depth of field**: a gather in place of the game's sprite-based depth of field, smooth at
  full resolution where the blur is slight, with blurred foreground spreading over what lies
  behind it and lights blurred before the tonemap. **Aperture** shapes out-of-focus lights with 5
  to 9 blades. Off (the game's own) by default; works in any mode and applies at once.
- The overlay is grouped into **Upscaling**, **Visuals**, **Utility** and **Diagnostics**, with
  each feature's settings indented under it.
- Sliders set away from their default get a **Reset** button.
- Add a photo mode on **F2**: the game freezes, the HUD hides, and a free camera flies with WASD,
  the mouse, Space and Ctrl (Shift for faster).
- **F3** hides the HUD, menus and subtitles at any time.
- Photo mode focuses on the centre of the screen. **f-stop** in the overlay's Utility section sets the
  blur, and **F4** turns it off and on.
- **F5** in photo mode takes a lens shot: the frozen scene rendered from points across the lens's
  opening and averaged, as a real lens forms its image. **Lens shot frames** sets how many.

## 1.0.0

Initial release.

- Replace the game's FXAA with NVIDIA DLAA, or upscale with DLSS Quality, Balanced, Performance,
  Ultra Performance or a custom render scale. The game renders its 3D scene at the lower
  resolution itself; the HUD, menus and subtitles stay at full resolution.
- Add the camera jitter and motion vectors DLSS needs, which the game has no use for itself.
- Give characters motion vectors whatever the game's motion blur setting, and leave the blur out
  while DLSS runs, so it does not smear the DLSS image.
- Keep DLSS running with the game's post processing turned down, which would otherwise turn off the
  FXAA that DLSS replaces.
- Keep texture detail in the upscaling modes with a matching texture detail bias.
- Add an **Unlock frame rate** option that lifts the game's 60 fps cap, in any mode.
- Let the game start under ReShade: on its own it closes at start-up under any Direct3D wrapper.
- Configure the mode, DLSS preset, sharpening (AMD FidelityFX RCAS) and texture detail bias in the
  ReShade overlay. Settings are saved beside the add-on, with a log for troubleshooting.
- Target the Steam release of the game, version 1.0.15.4 (title screen "Ver. 1.15"), on NVIDIA RTX
  GPUs.
