# Phantom FX changelog

## Unreleased

## 2.1.0

### New

- **Relief on mud pools and other patches laid straight down onto the ground.** The ground decals the game projects from above,
  such as the mud pools on Africa's dirt roads, get the same relief as the other ground decals, so a pool's rim stands up and
  its water sinks instead of looking painted onto the road.

- **The building relief's height maps now come with the add-on.** They are installed into `PhantomFX/assets/height-maps`, so the relief shows
  on walls, roads and decals without making or copying any map by hand.

- **Relief on decals modelled into the world.** Patches and stones laid over the ground as their own models get the walls'
  relief too, so their surface stands out and shifts as you move instead of looking painted on. They blend into the
  ground as the game draws them, and do not cut the decals lying over them.

- **Relief on roads drawn with the game's layered shader, and ground decals that no longer cut each other.** Roads that
  blend a second texture over their own get their heights like walls do, and a ground decal's relief no longer writes
  depth, so a decal laid over another (a tyre-track road over gravel) is not clipped by it.

- **Relief now shades, shadows and hides like real geometry.** Stones, bricks and paths cast the sun's shadows inside their
  own relief, darken the ray-traced and ambient light in their cracks, and are cut by the depth they stand at. The ground's
  stones hide a character's feet but, wherever the characters can be told from the ground (every place checked), not the
  leaves, litter and decals lying among them. A plant or a character standing over a decal no longer takes the decal's stone
  shadows, and a flat decal laid over relief (a dirt patch over a stony path) no longer shows the shadows of the stones it covers.

- **Building relief: bricks stand out of walls.** The game's plain model shader is rebuilt with parallax occlusion mapping
  for the walls that have heights, made offline from each wall's own normal map (`tools/model_height`) and found by the
  normal map's path in the game, so the bricks stand out of the wall and shift as you move instead of looking painted on.
  First on the brick walls in Africa; any other model is drawn by the game. **Depth** scales the relief (1 by default).

- **Building relief: Ground decals, a toggle of its own.** The stone paths and patches the game lays over the ground get the
  same relief, so a flagstone path's stones stand up out of the dirt instead of looking printed on it. Off by default, and
  only on the decals that have heights; any other looks as the game draws it.

- **Ground relief: the terrain's stones and cracks now stand out of the ground.** The ground's shaders are rebuilt with
  parallax occlusion mapping: each pixel's view ray is marched through a height atlas of the terrain's materials, so the
  surface between them shifts as you move and stones hide what lies behind them, instead of looking painted on. It works
  from heights made offline from the game's own terrain normal atlases (`tools/terrain_height`), for Afghanistan and
  Africa, up to 12 cm of relief as shipped and only near the player: it fades out over the first tens of metres and leaves the game's
  distance rendering alone. The relief stands out of the ground rather than sinking into it. Its **Depth** slider scales the
  relief (0.7 by default, also `terrain_parallax_depth` in PhantomFX.ini), and a terrain without an atlas is drawn by
  the game. The Diagnostics page shows the heights, the texture's offset and a material repeat's size in the ground's place.
  Development builds add hot reload of the shaders and the atlases, and `tools/terrain_height/materials.json` tunes each material on its own. The relief also takes
  the sun: each point marches toward the sun through the heights, so stones cast short shadows that lengthen as it lowers and
  the ground reads as shape rather than as a picture. The shadows take only the sun's light, so they stay lit by the sky and
  vanish inside the game's own shadows, and Afghanistan's dune ripples are drawn deeper so they no longer read flat. With
  **Ambient occlusion (GTVBAO)** on, the occlusion sees the relief too: the gaps between stones and the foot of rocks darken
  under the sky's light, where before it saw the ground flat.
- **Bounce light is now VB-SSGI, a visibility-bitmask gather.** It replaces SSILVB's gather (ported from the RenoDX
  MGSV add-on's indirect lighting, `renodx-mgsv` `src/games/mgsv/il`): a few slices through each pixel are marched
  over the prefiltered depth, each keeping a 32-sector occlusion bitmask, and the bounce takes light only from the
  sectors a surface uncovers first, so occluders stop the light and thin ones hide only what lies behind them. Its
  temporal accumulation (against the game's velocity buffer, which is forced on while it runs), a-trous denoiser and
  joint-bilateral resolve ghost and shimmer less, and the sampling noise is spread evenly over pixels and frames. The
  bounce is the light the hemisphere receives, so **Strength** now defaults to 3 (up to 6). **Samples** sets the slices
  (one per four) and the new **Visibility** the march steps along each side of one (2 to 8, 5 by default, so the
  occlusion test cannot be switched off). More new settings: **Resolution** (full, half or quarter; below full, each
  frame reads a different pixel of every block), **Denoise passes**, **History** and a **Debug view**. **Radius** is now
  a distance in metres (2.5 m by default, 0.25 to 8 m), the same around near and far surfaces; an old
  `indirect_light_radius` value, a share of the screen's height, now reads as that many metres, so check it in the menu.
  The `indirect_light` switch and the strength key are unchanged.

- **Bushes and grass move with the wind in the ray-traced scene.** Their traced shadows, bounce light and reflections
  move with them. The clone plugin's rocks and props stay put.

- **DevKit: a developer toolkit of its own, for any MGSV add-on.** It runs beside Phantom FX with shader lookup, a frame
  recorder, keyboard-free automation of a game copy, and an MCP server; `--preset tools` builds it without Phantom FX's
  changes to the frame. It is built from source and is not in the download.

- **Clouds shaped from Perlin-Worley and Worley noise.** The billows are soft and round, fading in over hundreds of
  metres instead of ending in a hard shell, and far clouds melt into the sky with distance. The noise and the density
  ramp are adapted from [kotivas/skygl](https://github.com/kotivas/skygl) (MIT).

- **Clouds: a Full resolution switch.** Under Clouds, **Full resolution** draws them at the game's render size instead
  of half of it, with any Quality: sharper edges and finer billows, for about four times the clouds' cost. Off by
  default.

- **Photo mode: no near clip plane.** The **No near clip plane** switch under Photo mode moves the free camera's near
  clip plane from 7 cm to 1 mm, so what the camera nearly touches no longer vanishes. Off by default.
- **"Steady rough reflections" under Reflections and light.** Much more precise reflections, especially on rough
  materials, but it can be costly. Off by default.

### Changed

- **The game's fog now always covers the clouds.** The "Fog on clouds" toggle is gone: with it off, distant clouds kept
  their own colour and showed a hard edge against the hazy hills, so the deck now always melts into the horizon.
- **The shaded sides of clouds are brighter.** The parts of a cloud facing away from the sun were a dark grey; the sky's
  light on them is now more than twice as strong with the physical sky, so they read as soft grey and keep their shape.
- **Clouds are shaded inside, not flat white.** Each billow shades the ones behind it from the sun, the thin folds
  between billows are darker than their rounded faces, and a cloud's underside and inner folds take less of the sky's
  light than its top, so a cumulus reads as a heap of billows instead of one cut-out shape.
- **Clouds show from the ACC.** The helicopter's sky has no cloud draw of its own, so with Clouds on its windows looked
  out on an empty sky. The clouds are now drawn there too, with or without Physical sky; without it they follow the
  ACC's own sun and moon as its clock changes, and show once you have been out in the field.
- **Cloudy, foggy and rainy weather fill the sky.** Coverage now sets a fair day's sky, and the weather moves it from
  there towards an overcast: cloudy about 40% of the way, fog about half, rain two thirds. Before, a cloudy sky looked
  the same as a sunny one at the usual coverage.
- **Clouds look like a sky of cumulus, not rows of streaks.** The cloud noise no longer stretches every cloud along one
  axis or repeats every few kilometres, which lined the clouds up in rows running to the horizon. Clouds now drift with
  the weather's wind and stop when the game is paused, gather in clumps with open sky between them, and rise tallest at
  their core. Coverage now follows its slider all the way, and the game's painted wisps no longer show through.
- **Clouds cost about a quarter of what they did, and no longer flicker or grain.** They are marched at half the render
  size, with steps sized to the layer instead of a fixed count, and each frame is blended into the last ten, so the
  edges are steady. They now have their own line in the Budget, with their real cost.
- **Clouds follow the curve of the Earth and fade into the distance.** The horizon is no longer a solid wall of
  cloud, and with Physical sky the far clouds take on the air's haze and the sun's colour at dusk instead of
  staying white.
- **The clouds and the sky start where they look best.** A new install gets Coverage 40% (a few clouds in clumps in fair
  weather, where 100% was a busy sky) and Physical sky gets Haze 10% (a little dust, so the far hills fade instead of
  standing razor-sharp). Both are the same sliders, at a different starting point.
- **Clouds stay at night.** Their coverage now comes from the weather, so the sky no longer clears itself when the
  sun sets.
- **Volumetric fog is now two switches: Light shafts and Physical sky.** Volumetric fog used to shadow the sun in the
  fog and, with its Look set to Physical, also replace the game's sky and haze, so one switch did two unrelated things.
  **Light shafts** (the `volumetric_fog` key) only shadows the sun in the fog. **Physical sky** (`physical_sky`, with
  **Haze**) only replaces the sky and the air, and now works without the light shafts. A settings file with the old
  Physical look turns both on, so nothing changes on screen.

- **The Sea looks like the game's again, with the add-on's waves and reflections.** The water is the game's darker
  teal, with its turquoise wash in the upper sea, and the sun sparkles on the waves out to the horizon as the game's
  does. The sparkles hold still under Ray Reconstruction instead of smearing with the wind, are dim under the moon,
  and the sea stops moving while the game is paused or in photo mode.

### Performance

- **Path tracing's rays wait less for each other.** With Ray Reconstruction, the lamps' light and the sun's rays now
  run alongside the global illumination's rays instead of each waiting for the last to finish, so the GPU stays busy
  through each trace's slowest rays. The image is the same. The budget counts their time in Global illumination's line.

- **Path tracing's distant hits read the light cache.** What a global illumination ray finds 10 metres or more away
  now takes its light from the light cache instead of tracing its own shadow and bounce rays. At DLAA in Africa that
  saves about 0.3 ms in most places, and about 3 ms of a 58 ms frame (night) in the heaviest areas of Africa. The image holds in the scenes
   checked. The Developer page's Light cache has the distance and a button that measures what the cache saves where you
   stand.

- **Path tracing's light costs several milliseconds less with Ray Reconstruction.** A ray's hit takes the light cache's
  light whenever it is a few cache cells away, not only past 10 metres. At Africa's spawn at night (1440x810, Ray
  Reconstruction) that took the global illumination's rays from about 21 to about 16.5 ms. The image looks the same.

- **Path-traced reflections on rough surfaces cost less.** On rough surfaces, which is most of what the game draws,
  the blurred reflection now looks only as far as the bounce light's rays (100 m with **Short rays**) and shows the
  sky past that. Where the light cache has nothing for what it hits, that hit is lit like the bounce light's own
  hits, without the reflection's extra rays. Leaves' cut-outs in a reflection are also read at the blur's own detail,
  not a sharp pixel's. At Mother Base's helipad the reflection pass went from 0.54 to 0.49 ms, and the image looks the
  same.

- **Ray-traced lights measure their volume once, not every frame.** At Mother Base at night with 128 lights traced, that
  was 128 dispatches a frame, about 3.3 ms: roughly 16% of a 1080p frame and 6-8% at 4K. A light undrawn for 60 frames
  is measured again, so a new map keeps none of the old one's boxes.

- **Path tracing traces no sun ray where the sun cannot light the surface.** A surface turned away from the sun, and
  not see-through like leaves or cloth the game lights from behind, gets no sun whatever its shadow, so its sun ray is
  skipped and it is taken as shadowed. That is often a large share of the screen with the sun low. With Ray
  Reconstruction the sun's rays are a small part of the frame: 0.15 ms of 36 ms at DLAA, nothing measurable at Ultra
  Performance. Ray-traced shadows without path tracing still trace every pixel, as their sky reflection reads the shadow.

### Fixed

- **Lamps no longer shine through the walls and roofs of buildings.** At night a lamp outside a cabin or hut could
  light its floor from above, with sharp shadows of the furniture inside, while the room should stay dark. The
  ray-traced lamp shadows now take the building's shell into account for lamps outside it, as the sun's shadows
  already did, so rooms keep only the light that comes in through their doors and windows. A lamp inside a building
  still lights it, but where the game builds the shell from several pieces, a piece that does not enclose the lamp
  can keep its light off a wall.
- **Dark places no longer shine with the game's own specular in ray tracing.** Only in the normal Ray Tracing mode
  (path tracing traces its own reflections), shelves, crates and floors in a room the rays leave dark kept the game's
  full sheen of the sky, so they looked wet and lit against black walls. The game's specular light now dims as much as
  the traced light dims the diffuse light there, and stays as it was where the sun or a lamp lights the surface. Path
  tracing is unchanged.
- **A fallback for the game's image missing under the HUD in a window larger than the game's resolution.** When
  the game renders below its window's size (borderless, or Windows display scaling), Phantom FX draws the HUD at the
  window's size over the game's image. If that image is found missing for a few frames in a row, the game now draws
  the HUD itself, as in exclusive fullscreen, and the log says so. This may be what #188 showed (the HUD over black),
  but that report's cause is not known, so it may not cover it.
- **Far clouds keep their shading under the game's fog.** With Fog on clouds and the game's sky, clouds near the horizon
  now fade softly into the sky and keep their lit tops and shaded bases. Before, the fog painted them over in a flat blue,
  so they looked like cut-outs pasted on the sky.
- **Clouds follow the weather.** A fair sky has a few separate cumulus that fill in as the game's own sky does, a cloudy
  sky brings many more and large banks, and rain closes them into a soft, dark grey deck that fades into the fog at the
  horizon. Before, the weather only made the same clouds bigger, even rain left most of the sky above you clear, and the
  rain's fog washed the clouds into a pale, flat sky, so bad weather looked like a fair day.
- **No dark band under the ACC's horizon.** With Sea on, the sea far below the helicopter showed as a dark strip across
  the bottom of the windows; the ACC now keeps the game's own sea, which fades into the sky.
- **Grass and bush shadows sway with the plants again, and no longer flicker.** The ray-traced shadows took one wind for
  all vegetation, from whichever plant the game drew last, so most clumps swayed out of step with the grass on screen
  and their shadows jumped as that wind changed many times a frame. Each plant now sways with its own material's wind,
  as the game moves it, by the same distance at its top.
- **Cloud shadows lie under their clouds again.** The shadows on the ground were worked out for the sky's sun, which sets
  below the horizon while the game still lights the ground with a sun 26 degrees up, so near dusk and dawn there were far
  more shadows than clouds. They now follow the sun the ground is lit by.
- **Clouds move faster when time does.** Their drift followed the real clock, so sleeping or speeding up the day left
  them where they were. They now follow the game's clock: the same pace as before at normal speed, faster when time
  runs fast, and still when it stops.
- **Physical sky is no longer blown out to white.** It was lit with the game's own sky sun, which is several times
  the sunlight on the ground and grows as the sun sets, so at dusk the whole sky clipped and the clouds lost their
  shape. It now takes the ground's sunlight back through the air, so the sky, the clouds and the sea keep their colour
  from noon to sunset.
- **The sky outside the ACC's windows is no longer blinding.** With Physical sky the windows showed a white glare:
  the horizon sat at eye level where the game lowers it, the haze below it and the full fog over the sky turned white
  against the dark cabin. The sky now lowers its horizon, keeps the horizon's colour below it and takes only the game's
  share of the fog, as the game's own sky does, so the ACC shows a blue sky. It also no longer flares up about 50 times
  when the helicopter's sky turns its sun to the horizon.
- **The light cache no longer makes fireflies in dark rooms.** A ray's distant hit took a cell's light as soon as it
  had one sample, and from a coarser cell area when it had few, which in an unlit interior divided one bright sample by
  a small weight, or averaged in a sunlit wall beyond the room. It now takes only the hit's own cell once a full cell's
  samples and some bounce light are in; a less-lit cell traces its own rays as before.

- **Glass reflections and shadows are right again.** Panes reflect sharply and their inner face keeps the sun's glow;
  the cheaper glass tracing of 2.0.0 is undone.

- **Textures stay sharper in the lower upscaling modes.** Ultra Performance looked muddy even at 4K because the
  texture bias only matched the render size. It now sharpens one more step, as AMD advises, and applies by itself:
  the **Texture detail bias** slider is gone.

- **The Mother Base emblem shows again in Sortie Prep.** It was a black square in front of Snake, the horse and the
  helicopter; it now keeps its texture and place, with a steady edge along a character.

- **Wall lamps no longer flicker with the upscaler, however still the camera.** The upscaler's jitter no longer reaches
  the depth their volumes test against. At Africa's villa lamps, 0.24% of the pixels flickered; now 0.000%.

- **A lamp drawn as two spots no longer makes its wall flicker.** Lights at one place are chosen together, so the wall
  no longer jumps between the rays and the game's unshadowed draw. At the villa's lamps its brightness swung
  `0.23 -> 0.79`; it now stays within `0.25 -> 0.28`.

- **Wall lamps no longer swap their light between frames while you move.** A spot's direction is now part of its
  identity, and the traced lights no longer change with the upscaler's jitter.

- Ray-traced light where things touch the ground: no pale glow under Snake's arm when he lies prone, and no black
  patches by a boot or a knee on a slope.
- The ray-traced ground is the game's own terrain as it draws it, near and far, so shadows, bounce light and
  reflections meet the ground where it really is.
- Ray-traced bounce light and reflections no longer leak in from outside: no orange glow or pale lines along pipes,
  frames and furniture standing close to a room's wall.
- Ray-traced shadows: opaque surfaces facing away from the sun no longer get sunlight through their own back, so shaded
  walls no longer show bright specular dots.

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
