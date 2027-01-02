# Phantom FX development

## Build

Requires Visual Studio 2022 (or Build Tools) with the C++ workload, CMake 3.25 or later, and the
Windows SDK, whose `fxc.exe` precompiles the Direct3D 11 shaders (configure fails without it; point
`-DPHANTOM_FXC=<path>` at one if it is not found). `src/core` is a git submodule, so fetch it in a fresh
clone or worktree, and again when a pull moves it. The shaders are generated (the `phantom_shaders`
target) before `phantom_fx` builds. From a x64 developer prompt:

```
git submodule update --init --recursive
cmake --preset release
cmake --build --preset release
```

CMake downloads MinHook, the DLSS SDK v310.9.1 headers, loader, `nvngx_dlss.dll` and `nvngx_dlssd.dll`, the
ReShade 6.8.0 add-on headers with the Dear ImGui header, and the nlohmann/json 3.12.0 header, each pinned by commit
and checked by SHA-256. Frame generation needs the Streamline SDK 2.14.1, which only its release archive carries:
the first configure downloads it once (about 280 MB, checked by SHA-256) and keeps the headers,
license and x64 runtime files. FSR needs the AMD FSR SDK 2.3.0's API headers and AMD's signed
Direct3D 12 DLLs, pinned by commit and checked by SHA-256 like the rest (about 66 MB). XeSS needs the Intel XeSS SDK
3.0.2's API headers and `libxess.dll`, pinned the same way (about 78 MB). It also fetches NVIDIA NRD
v4.18.0 by commit, and the Direct3D 12 Agility SDK 1.620.1 from NuGet, checked by SHA-256. The add-on is
written to `build/release/PhantomFX.addon64` together with `nvngx_dlss.dll`, `nvngx_dlssd.dll`, Streamline's `sl.*.dll`
and `nvngx_dlssg.dll`, AMD's `amd_fidelityfx_*_dx12.dll`, Intel's `libxess.dll`, and `PhantomFX/D3D12/D3D12Core.dll`.
It builds with `/W4 /WX`. The version comes from `project()` in `CMakeLists.txt`: it fills the
add-on's version resource (`src/version.rc.in`), which ReShade shows and logs, and the first line
of `PhantomFX.log`.

### The tools build

The `tools` preset (`cmake --preset tools`, into `build/tools`) is for debugging **another mod's** rendering:
the hooks and the Developer page without PhantomFX's own changes to the frame. It sets `PHANTOM_FX_TOOLS_ONLY`
(`ToolsOnly` in `src/dev_tools.hpp`), which turns the enhancements off whatever the settings or F1 say, forces
upscaling and frame generation off, and leaves the game's shaders unpatched (no dither out, no HDR in,
`onCreatePipeline`). What it keeps: every hook, the frame recorder, the shader list, DevKit's page and the
automation lines. What it loses: the tools that read PhantomFX's own passes answer that the scene is not
running. Its Developer page says so, and `PhantomFX.log` says it when something asks for the enhancements.

### The diagnostic log

The `release` preset is what players get: `PhantomFX.log` holds only what happens once (startup,
the game build, sizes, what was identified, failures, and NGX's and Streamline's own messages). The
`dev` preset (`cmake --preset dev`, `cmake --build --preset dev`, into `build/dev`) sets
`PHANTOM_FX_DIAGNOSTIC_LOG`, which adds the statistics logged every few seconds and the work that
only feeds them (`DiagnosticLog` in `src/core/log.hpp`, tested with `if constexpr`):

- the global illumination's light, rays, largest values and cost (the output and counters copied
  back from the GPU every ten seconds), its lights and exposures, its scene, its characters' bones
  and its CPU time a frame, with the time of every draw hook (`gi_inputs`' `HookTimer`) and of the
  constant capture's unmaps, and the reads the capture refused for a write of another size (the first
  also logged with its sizes);
- the ray-traced lights' "Lights in ten seconds";
- the physical sky's parameters, copied back from the GPU every ten seconds;
- the upscaler's frame counts every 1800 presents;
- each module's expired notes (see "Command lists" under "What the add-on changes"), in its status
  line, and the global illumination's kicks from a camera smaller than the depth it packs (see
  "Smaller views");
- the shadow probe's findings, while its debug view shows;
- Developer, **Log global illumination often**.

Its log's first line says "with the diagnostic log". Builds for in-game checks use this preset. It also writes
`build/dev/DevKit.addon64`, the separate developer add-on with travel, cutscenes and the Lua console, which runs
beside PhantomFX on its frame start (`src/devaddon/README.md`). The preset also sets `PHANTOM_FX_DEV_TOOLS` (`DevTools` in `src/dev_tools.hpp`),
which adds the overlay's **Developer** page, below Diagnostics: **Costs on file**, a line on the remastering tool
(**F6** marks, **F7**
opens its panel: `src/remaster/README.md`) and the log switch above, and the debug cases (see "Debug cases").
Travel, cutscenes and the Lua console are the separate `DevKit.addon64`'s page (`src/devaddon/`), which the dev
preset also builds; most of PhantomFX's own tools live in `src/dev/`, and what another MGSV add-on can use in
`src/devkit/`; both READMEs say how the core reaches them and how to detach them.
It is left out of a release build altogether, not just switched off: CMake drops the folder's files
and the `InspectPixels` kernel, and the little the core keeps for it stands behind `DevTools` or
`#if PHANTOM_FX_DEV_TOOLS`. Those files hook the system's file calls, patch Steam's interfaces and
run what they are told, which security software rightly flags.
`tools/automation/check_release.py` looks through a built add-on for the tools' known markers.

A dev build also reloads the ray tracing's Direct3D 12 kernels as their sources are saved (`src/dev/hot_kernels.hpp`):
a thread watches each kernel's `.hlsl` and the shared includes, compiles what changed with the build's DXC, and the
renderer swaps in the new pipelines at the start of a frame. An edit shows in about a second (saving a shared include
recompiles every kernel, about 2 s); what was saved after the add-on was built compiles when the game starts, and a
renderer that starts again (ray effects switched off and on) gets every edit so far. A failed compile is logged in `PhantomFX.log` and the kernel in use stays. Only a
kernel's body reloads: a new or moved register or binding still needs a rebuild.

`cmake --install build/release --component addon --prefix <dir>` collects the add-on, its DLLs,
player documentation and licenses for distribution. The DLLs are at the install root;
documentation and licenses are in `PhantomFX/`.

## Shaders

The Direct3D 11 shaders are dedicated `.hlsl` files under each feature's `shaders/` directory, with the
parts they share in `src/shaders/*.hlsli`. CMake precompiles each one with the Windows SDK's fxc at
build time (`phantom_precompile_shader` in `src/core/cmake/phantom_shaders.cmake`) into
`build/<preset>/phantom_shaders/<name>.hpp`; a release build ships only that bytecode and cannot
compile HLSL at run time. The generated `g_<name>` array is wrapped by a `Shader` (`src/d3d11_helpers.hpp`: bytecode, its size, the
source path relative to `src/`, the profile) in the feature's `*_shaders.hpp`. That header is a shim: it
holds no HLSL, only `#include "phantom_shaders/<name>.hpp"` and one `Shader` constant a shader. The
Direct3D helpers make it (`pixelShader`, `computeShader`, `vertexShader`).

Names: `<name>.ps.hlsl`, `<name>.cs.hlsl` and `<name>.vs.hlsl` for pixel, compute and vertex shaders,
`.hlsli` for what files share, and a plain `.hlsl` for the Direct3D 12 kernels. The sea's `surface.hlsl`
(the body of `surface_vs.hlsl` and `surface_ps.hlsl`) keeps its older names.

A shader with compile-time variants has one small `.hlsl` per variant that defines them and includes
the body. The numbers in a name are the flags in the order the body's header comment lists them, each
0 or 1: `water_surface_0_0_1.ps.hlsl` is `LAYERED 0`, `TWO_CHANNEL 0`, `RIPPLES 1`, and
`sky_draw_0_0_1.ps.hlsl` is `MOON 0`, `FLOAT_SCENE 0`, `HDR_OUTPUT 1`. The shim indexes them the same way
(`Water[0][0][1]`, `SkyDraw(moon, floatScene, hdrOutput)`).

To add a shader:

1. Create `<name>.ps.hlsl` (or `.cs.hlsl`, `.vs.hlsl`) in the feature's or pass's `shaders/` directory;
   what it shares with others goes in a `.hlsli` beside it or in `src/shaders/`.
2. Add `<name>|src/<path>|<profile>` (for example `hdr_grade|src/features/hdr/shaders/grade.ps.hlsl|ps_5_0`)
   to `PHANTOM_FX_SHADERS` in `CMakeLists.txt`. The name is the generated header's.
3. In the feature's `*_shaders.hpp`, include `phantom_shaders/<name>.hpp` and add
   `inline constexpr Shader X{g_<name>, sizeof(g_<name>), "<path relative to src/>", "<profile>"};`.
4. Create it with `pixelShader(device, X, "name")`, `computeShader(device, X, "name")` or `vertexShader(device, X, "name")`
   (`src/d3d11_helpers.hpp`).

`PHANTOM_DEV_SHADERS` (set by the `dev` preset; `-DPHANTOM_DEV_SHADERS=ON` turns it on for any preset)
makes the helpers compile `Shader::source` from the checkout at run time (`src/shader_source.cpp`):
includes are found next to the file, then from `src/`. A shader edit then shows within a second, without
a build or a restart (`src/core/shader_reload.cpp`): a worker thread watches every shader the helpers
made and the files it includes, compiles the ones that changed, and the context's `PSSetShader`,
`VSSetShader` and `CSSetShader` bind the newest in place of the one a feature holds. They are hooked for
the immediate context and for the deferred contexts the game records most of its frame on (another
class in `d3d11.dll`). The log says "Shader reload: ... drawn from its saved source", or why a shader
was kept. A changed constant buffer or binding still needs a build. The bytecode is still precompiled by the next build, so a compile error fails
that build either way. With it off, a release build is checked after linking
(`phantom_forbid_runtime_compile`, `src/core/cmake/check_no_runtime_compile.ps1`): the build fails if the add-on
imports any `D3DCompile*` function (`D3DReflect`, which only reads bytecode, is fine), and the script's
`-Source` mode fails on `.cpp`, `.hpp` or `.h` files naming one outside `d3d11_helpers.hpp`,
`shader_source.hpp` and `shader_source.cpp`.

The Direct3D 12 kernels (ray tracing, global illumination, the rays' shadows and lights, the reflections and
traced light) are separate `.hlsl` files compiled by DXC into DXIL headers, as before (`add_gi_kernels` in
`CMakeLists.txt`).

## Test

```
ctest --test-dir build/release
```

This runs the tests that need neither the game nor a GPU (a `PHANTOM_DEV_SHADERS` build adds
`shader_source`, and a dev build also adds the remastering tool's `marks`).
`tests/shader_source_tests.cpp` (with `PHANTOM_DEV_SHADERS`): five of the add-on's shaders, one of each
kind of variant (glass, water, sky draw, sun light, path-traced sun), compile from the checkout through
`compileShaderFile` into DXBC, so a broken path or `#include` shows up without a game.
`tests/upscaler_tests.cpp`: settings
(defaults, round trip, clamping, invalid files and values), the mode maths (render scales, texture LOD
bias), the render size plan (DLSS's own size or the nominal one, rounded up to even and never above the
output size, Custom's DLSS quality, the settings that make a new plan), the frames (when one starts,
the frame a pass belongs to, the main view, which uploads get the jitter and after which frames) and
the camera maths (main-view recognition, jitter direction and units, reprojection, camera cuts, jitter
phases and the Halton sequence, the camera frame generation gets). The main view and a sun pass from
frame logs, pasted in as the log printed them, check main-view recognition and a light pass's view space
on the game's own numbers. The constant capture runs on a WARP device: a thread reads only its own
writes and only at their size, and each effect keeps only what it reads.
`tests/scene_description_tests.cpp`: what the ray-traced scene takes of a model file, from small FMDL
files it writes: the mesh roles of each case measured in the game (a tarp's stand-in, a pylon's
lattice, glass, sky domes, inner walls, decals, hair, bushes), what each role gives its rays, a
cut-out mesh's texture, a mesh's layer and how its technique reads the mask, unreadable files and skins.
`tests/scene_contents_tests.cpp`: the scene contents over a fake scene memory with room limits: when
models, variants, characters and textures are let go, waiting for room, a variant without room (never
traced, as today), texture copies arriving and replacing one another, a layered mesh's coordinates in the
pool, characters built, refitted and made again, the palette budget, frames without a newer list, the
instance cap's order and the terrain rings' remaking. `tests/light_choice_tests.cpp`:
which lights a kick gives the rays: the most pixels first, then the nearest, the light cap's edge, the
same choice whatever order the lights come in and wherever the upscaler's jitter put each light's edges,
two spots at one place pointing apart taken as two lights, and two spots at one place taken or left out
together, a
light drawn from another eye left and counted, one reaching no pixel left out; a light's reach (around
the camera, behind it, a narrow spot's, the viewport's corner); a light as the rays take it (its range,
its rays' radius, where its shadow map starts) and its key from two cameras. `tests/game_shaders_tests.cpp`:
the game's shaders on a WARP device, each created from a DXBC header carrying a row's checksum: a sun
shader known by its checksum and drawn with it, unknown and missing shaders, every copy of one shader
known, code that is not DXBC, the first of a row's shaders kept (the ray-traced lights' twins),
everything let go at device teardown, and vertex shaders by their source name.
`tests/shader_bytecode_tests.cpp`: the dither patch on a WARP device, on shaders compiled as the game's
are: a dither centred on zero and one added whole, each flat at the dithered image's average once
patched, and the G-buffer's fade mask kept.
`tests/command_list_notes_tests.cpp`: how a module's notes go from a deferred context to its command list
and are handed over: once, a context starting empty after its finish or at a gone one's address, a list
run inside a deferred context joining its notes in the order they run, a forgotten list, notes expiring
at the fourth present, the next frame recorded during a present, and the lists waiting at the kick.
`tests/kick_traces_tests.cpp`: what a kick traces, from settings through the effect plan and what the kick
finds: traced light keeping the rays of what it replaces, reflections on their own, with and without Ray Reconstruction, the lamps waiting
for the game's tables, a kick without a sun or lights, a cost measurement leaving the light out, the scene
view and the glass's targets. `tests/shared_textures_tests.cpp`: a shared output on a WARP device: nothing to
read until written, the same size keeping what it holds, a new size or a replaced texture leaving it unwritten.
`tests/d3d12_host_tests.cpp`: Direct3D 12 work at a point of the immediate context, on WARP devices: each side reads what
the other just wrote, frame after frame as the lists come round, and a failed evaluation leaves the next one fine.
`tests/light_bins_tests.cpp`: a light that reaches a place is in that place's bins, wherever the light, the place and
the eye are, in the bins or past them, however far it reaches, and stays out of places off its box.
`tests/kernel_table_tests.cpp`: what the build makes of the compiled kernels: each kind of binding its own type,
what the root signature binds left out, a slot with two names, a name with two shapes and a kernel without
bindings failing.
`tests/settings_tests.cpp`: every described setting saved and read back, unknown keys, a missing file and invalid
values. `tests/water_tests.cpp`: the water features' shaders compile and the caustics' web tiles.
`tests/remaster_tests.cpp`: the rule file read, written and read back, and lamps found by their place.
`src/dev/remaster/marks_tests.cpp` (dev builds): the marks' file and a mark's material found again.
The core brings its own three: the frame order and latch, the settings file format and the GPU timer.
Everything else is checked in the game.

## Package a release

From the repository root, after building and testing:

```
cpack --config build/release/CPackConfig.cmake -B build/release
```

This produces `build/release/PhantomFX-<version>.zip` and its `.sha256` checksum:

| Path in the ZIP | What |
| --- | --- |
| `PhantomFX.addon64`, `nvngx_dlss.dll`, `nvngx_dlssd.dll` | The add-on and the DLSS and Ray Reconstruction models, beside `mgsvtpp.exe` |
| `PhantomFX/D3D12/D3D12Core.dll` | The Direct3D 12 Agility SDK runtime, for opacity micromaps |
| `PhantomFX/assets/height-maps/decals/*.dds` | The building relief's height maps, named by their normal map's path hash (`tools/model_height`) |
| `PhantomFX/assets/height-maps/terrains/afgh.dds`, `mafr.dds` | The ground relief's height atlases, one a map (`tools/terrain_height`) |
| `sl.interposer.dll`, `sl.common.dll`, `sl.dlss_g.dll`, `sl.reflex.dll`, `sl.pcl.dll`, `nvngx_dlssg.dll` | NVIDIA Streamline and the frame generation model |
| `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll`, `amd_fidelityfx_framegeneration_dx12.dll` | AMD FSR upscaling and frame generation |
| `libxess.dll` | Intel XeSS upscaling |
| `PhantomFX/README.md`, `CHANGELOG.md`, `LICENSE` | Player documentation and the add-on's license |
| `PhantomFX/*-LICENSE.txt` | NVIDIA DLSS, NVIDIA Streamline, NVIDIA NRD (the global illumination's and the sun's shadows' denoiser), NVIDIA SHaRC (the global illumination's light cache), AMD FSR SDK, Intel XeSS SDK, MinHook, ReShade, Dear ImGui, nlohmann/json (the material rules), AMD FidelityFX (RCAS), Bend Studio (screen-space shadows), three-gtvbao and Intel XeGTAO (GTVBAO), AMD Capsaicin (global illumination), SSRT3 (GTVBAO's sectors), RenoDX, Jolt Physics (strand hair), Unreal Engine's sky atmosphere, Microsoft Agility SDK |

CPack packages only the `addon` component, so SDK headers, static libraries, tests, debug symbols
and local settings are left out. ReShade is installed separately by the player.

You run `.github/workflows/release.yml` by hand on GitHub (Actions > Release > Run workflow, on master) to do this there: it builds, runs the tests and
`tools/automation/check_release.py`, and packages the ZIP and its `.sha256`. The version is the one in `CMakeLists.txt`. The tag defaults to `vX.Y.Z`
(the version) and can be set with **tag**; without **force_release** that tag must already exist on master's current commit. Ticking **force_release**
deletes an existing release and tag for it, creates the tag on master's current commit, and then creates the release from the ZIP and checksum, a draft
unless **publish** is ticked. It writes no release notes: write them in the draft on GitHub before publishing it. Tick **build_only** to only build and
test the ZIP, with no release; the ZIP is then the run's artifact.

## Sources

The code is laid out by what it does for the player:

- `src/features/`: one folder per feature, with its settings and what draws it. A pull request for
  one feature stays in its folder.
- `src/passes/`: the game's passes that several features change, and what they share there. A
  feature plugs into a pass; the pass composes the features' parts into the game's draw.
- `src/core/`: the static library every add-on links, and what more than one of them uses (see "The core").
- `src/`: the add-on itself (the settings in force, the window, the cost measurement) and what only it uses
  (the 2D-pass redirect, the render size, the weather).

### The core

`phantom_fx_core` (`src/core/`, namespace `fxcore`) is the static library an add-on links for what more than one of
them uses: the frame's slots and draw chain (`order.hpp`), the frame latch, the log and clock, the Direct3D helpers,
the GPU timer, the camera maths, the game's constants, shaders and lights, the constant capture and the settings file
format. Its headers keep the names they had in `src/`, so the add-on includes `"log.hpp"` or `"game_shaders.hpp"`
unchanged; those files keep the `phantom_fx` namespace, while the core's own code is `fxcore`.

`src/core/docs/addon-core.md` (the core repository, a submodule here) is the guide for a new add-on: the target and what the core publishes, a working entry point and
its events, the draw schedule, settings with their own file, tests, and what the core does not provide yet. The core is a
CMake project of its own (`src/core/CMakeLists.txt`), so another add-on adds it with `add_subdirectory` and links
`phantom_fx_core`; it fetches MinHook itself and builds alone.

### The add-on

| File | Purpose |
| --- | --- |
| `src/addon.cpp` | ReShade add-on: exports, events, build line, MinHook set-up, NGX's wrapped context |
| `src/core.cpp`, `src/core.hpp` | The settings in force: loaded and saved (`PhantomFX.ini`), the diagnostics, the enhancements switch (F1), the effects a cost measurement leaves out; every change goes to every module as a `Configuration` (`configureModules`) |
| `src/modules.cpp`, `src/modules.hpp` | The feature and pass modules, one row each: what each does as the game's device comes and goes, at each change of the settings and at each present |
| `src/phantom_fx_settings.cpp`, `src/phantom_fx_settings.hpp` | Phantom FX's settings, its features' together (`forEachFeature`), loaded and saved by walking their descriptions; the diagnostics, the effect plan (which lighting effects run, and what replaces what) and `Configuration`, what each module configures itself from |
| `src/effects.hpp` | The lighting effects, in the cost measurement's order, and how one the plan runs is doing (`Health`) |
| `src/features/setting_visitor.hpp` | What a feature's description says: its item, its settings' keys, ranges and controls |
| `src/menu.cpp`, `src/menu.hpp` | The "Phantom FX" overlay window: its pages, each feature's item drawn from its description, and what the running game adds to it (`statusOf`) |
| `src/menu_budget.cpp`, `src/menu_budget.hpp` | The window's sections, and each effect as a budget line: its state, its switch and its timed passes |
| `src/fxui/` | fxui, the reusable frame budget settings window for ReShade add-ons (see its README.md) |
| `src/performance.cpp`, `src/performance.hpp` | The passes' GPU costs: timestamp queries, the averages, the real cost measurement, `PhantomFX-performance.txt` (see "Costs") |
| `src/performance_menu.cpp` | The Budget tab, the costs over the game, and the costs as text |

### Features

Each folder holds the feature's `settings.cpp` and `settings.hpp` (its settings and `describe()`), and
what draws it, when that is the feature's own.

| Folder | What draws it |
| --- | --- |
| `upscaling/` | `upscaler.*`: DLSS or FSR before the grading, in place of FXAA: NGX, composite, the grading at the output size, texture LOD bias. `frames.*`: the frames the upscaler runs on: when one starts, its main view and its jitter. `render_size_plan.*`: the render size plan, from the upscaler, mode and output size, with DLSS's own size from NGX. `d3d12_host.*`: Direct3D 12 work at a point of the immediate context, for FSR and Ray Reconstruction (see "FSR upscaling"). `shaders/inputs.cs.hlsl`, `shaders/composite.ps.hlsl`, `shaders/blur_source.ps.hlsl`, `shaders/stretch.vs.hlsl`, `shaders/stretch.ps.hlsl`: the upscaler's inputs and motion vectors, composite with RCAS and debug views, stretch fallback. `fsr_upscaler.*`: FSR upscaling on Direct3D 12. `xess_upscaler.*`: XeSS upscaling on Direct3D 12 (see "XeSS upscaling"). `ray_reconstruction.*`: DLSS Ray Reconstruction on Direct3D 12 (see "Ray Reconstruction"). `fxaa.*`: hook on the FXAA plugin, the FXAA pass at any post processing setting. `bloom_area.*`: hook on the bloom filter, its working area at low render sizes |
| `frame_generation/` | `presenter.*`: the game's stand-in swap chain, presented through Direct3D 12. `frame_generation.*`: DLSS Frame Generation, Streamline, its inputs and camera, Reflex. `fsr_frame_generation.*`: AMD's swap chain and its inputs |
| `sun/` | Settings only: the sun size the soft and ray-traced shadows and the global illumination share |
| `soft_shadows/` | Settings only: one switch for the sun's soft shadows, a mode of the sun light pass's shaders (`passes/sun_light_pass.*`), and the lamps' (`lamp_soft_shadows/`) |
| `sun_contact_shadows/` | `sun_contact_shadows.*`: the sun's screen-space shadow, traced once per depth a command list records |
| `lamp_contact_shadows/` | `lamp_contact_shadows.*`: a shadow-mapped point or spot light's screen-space shadow, drawn into the light targets' alpha between its two draws. `shaders/light_shadow.ps.hlsl`: that draw |
| `lamp_soft_shadows/` | `lamp_soft_shadows.*`: the replacement shaders a point or spot light with a shadow map lights with, and their options. `shaders/point_light.ps.hlsl`, `shaders/spot_light.ps.hlsl`: the game's `SSLighting2_Point` and `SSLighting2_Spot` rebuilt, with the light's shadow map filtered by contact-hardening soft shadows |
| `contact_shadows/` | Settings only: one switch for the sun's and the lamps' contact shadows, and the contrast, reach, thickness and fade of their trace (`passes/contact_shadow_trace.*`) |
| `ray_traced_shadows/` | `gi_shadow.*`: the sun's shadow rays and NVIDIA NRD's sigma shadow denoiser on Direct3D 12. `shadow_denoiser.*`: NRD's `SIGMA_SHADOW` denoiser without NRI. `shaders/gi_shadow.hlsl`: the rays, their denoiser inputs and the output's unpacking |
| `ray_traced_lights/` | `local_lights.*`: the game's point and spot light draws kept for their stencil, their light drawn again at the sun pass's list with specular and the rays' shadow (see "Ray-traced lights"). `light_choice.*`: which lights a kick gives the rays (each light's reach, the light cap) and each light as the rays take it. `lamp_shadow_rays.*`, `shaders/light_shadows.hlsl`: the lamps' shadow rays and filter, a trace (see "What a kick traces"). `strand_lamp_rays.*`, `shaders/strand_lamps.hlsl`: which lamps reach the strand hair, another; `shaders/light_strands.ps.hlsl`: their light on it |
| `global_illumination/` | `river_light.*`: a river's own light under the global illumination. `gi_light.*`, `shaders/gi_light.hlsl`: the light on Direct3D 12, its rays, the denoiser's inputs and the render size (see "Global illumination"); their hits' light and the hash grid cache in `passes/ray_tracing/shaders/gi_hit_light.hlsli`. `gi_denoiser.*`: NVIDIA NRD's RELAX denoiser without NRI. `gi_lighting.*`: the game's sky and sun in the light's terms. `light_combine.*`: the traced light in place of the game's probe light at the resolve |
| `ray_traced_reflections/` | `settings.*`: the **Reflections** switch and its strength, rays, quality and steady rough reflections. `reflections.*`: the traced reflections added at the resolve and blended as the game blends its own (see "Ray-traced reflections"). `shaders/add_reflections.cs.hlsl`, `shaders/reflection_blend.ps.hlsl`, `shaders/reconstruction_guides.cs.hlsl`, `shaders/sky_to_ray_units.cs.hlsl`, `shaders/reflections.hlsl`: those draws. `reflection_rays.*`, `shaders/reflection_denoise.hlsl`: its passes on Direct3D 12, with their packing for `passes/ray_tracing/radiance_denoiser.*` when DLSS Ray Reconstruction is off. `forward_surfaces.*`, `glass.*`, `water.*`, `shaders/glass_surface.ps.hlsl`, `shaders/glass_surface_color.ps.hlsl`, `shaders/mirror_surface.ps.hlsl`, `shaders/water_surface.ps.hlsl` (and its variants), `shaders/surfaces_composite.ps.hlsl`, `shaders/surface_output.hlsli`: the forward surfaces, their surfaces drawn beside the game's and what they reflect added over the scene (see "Forward surfaces: rivers, liquids and glass"), with or without Ray Reconstruction. `sky_capture.*`: the game's sky drawn again for the rays |
| `direct_lighting/` | `settings.*`: Traced light's settings under **Sun and lamp light**, lamp rays and self-lit surfaces. `direct_lighting.*`: the lamps' light added at the draw point and the masks' atlas (see "Ray-traced reflections and direct lighting"). `shaders/add_lamp_light.ps.hlsl`, `shaders/mask_copy.cs.hlsl`: those draws. `lamp_rays.*`: its passes on Direct3D 12. `shaders/direct_light.hlsl`: the point and spot lights, and their light back from `passes/ray_tracing/radiance_denoiser.*` when DLSS Ray Reconstruction is off |
| `ambient_occlusion/` | `gtvbao.*`: GTVBAO's occlusion multiplied into the indirect light at the upscale. `shaders/gtvbao_apply.ps.hlsl`: that multiply |
| `indirect_light/` | `ssgi.*`: VB-SSGI's bounce, added to the diffuse light the resolve reads. `shaders/ssgi_gather.cs.hlsl`, `shaders/ssgi_accumulate.cs.hlsl`, `shaders/ssgi_filter.cs.hlsl`, `shaders/ssgi_resolve.cs.hlsl` (with `shaders/ssgi_common.hlsli`): the gather (with its per-tap visibility test), the temporal accumulation, the a-trous denoiser and the resolve. A dev build compiles them from the checkout at run time, like every shader (see "VB-SSGI") |
| `volumetric_fog/` | `atmosphere.*`: the larger fog texture, the game's fog pass over all of it, the shadowed fill before the resolve. `shaders/fog_media.cs.hlsl`, `shaders/fog_visibility.cs.hlsl`, `shaders/fog_integrate.cs.hlsl` (with `fog_inputs.hlsli`): the game's fog formula per froxel with the sun shadowed; `shaders/transmittance.cs.hlsl`, `shaders/multiple_scattering.cs.hlsl`, `shaders/sky_view.cs.hlsl`, `shaders/sky_ambient.cs.hlsl`, `shaders/sky_parameters.cs.hlsl`, `shaders/sky_draw.ps.hlsl` (variants `sky_draw_<moon>_<float scene>_<HDR output>.ps.hlsl`), `shaders/atmosphere.hlsli`: Hillaire's atmosphere tables, the physical fog and sky (Epic Games' reference, MIT) |
| `terrain_parallax/` | `terrain_parallax.*`: the game's two terrain G-buffer shaders replaced by ones that march the eye's ray through the terrain's heights, and the sun's shadow through them (see "Ground relief"). `height_atlas.*`: the height atlas files and which map a terrain draw belongs to. `surface`: what the relief drew, the stones' shadow on the sun for the sun pass (`passes/sun_light_pass.*`) and the relief's lift for GTVBAO (`passes/visibility_bitmask.*`). `shaders/terrain_material.hlsli` (the body of `terrain.ps.hlsl` and `terrain_near.ps.hlsl`): the game's shader rebuilt step for step, with the march. `tools/terrain_height`: makes the atlases |
| `water_caustics/` | `water_caustics.*`: the light a river's waves focus on its bed, drawn over the river's own draw. `caustics_map.*`: the tiling web, made at start-up. `shaders/caustics.ps.hlsl`: that draw |
| `clouds/` | `clouds.*`: the cloud deck in place of the game's cloud draw, at half size with its history and composite, its wind and ground shadow (see "Clouds"). `cloud_noise.hpp`: the 3D noise and its mips, shared with `tools/noise-preview`. `cloud_density.hlsli`: the one density. `clouds.hlsl`, `clouds_resolve.hlsl`, `clouds_composite.hlsl`, `clouds_vs.hlsl`, `cloud_shadow.hlsl`: the march, the history, the composite, the full-screen triangle, the ground's shadow |
| `sea/` | `sea.*`: the sea's waves and its surface in the G-buffer in place of the game's sea, its level and wind from the game's, its depth for the guides and its level for the ray-traced scene (see "Sea"). `shaders/spectrum.cs.hlsl`, `shaders/fft.cs.hlsl`, `shaders/fft_columns.cs.hlsl`, `shaders/maps.cs.hlsl`, `shaders/surface.hlsl` (the body of `surface_vs.hlsl` and `surface_ps.hlsl`), `shaders/sea_common.hlsli`: the spectrum, the FFT, the maps, the surface |
| `photo_mode/` | `photo_mode.*`: photo mode (F2), the game's pause, a free camera through the camera selector, the game's input held back; hiding the UI (F3); the dev build's Enter teleport. `focus.*`: its autofocus |
| `hdr/` | `hdr.*`: the float scene, in SDR too while 16-bit color precision is on, and HDR10 output: the swap chain, the float scene targets and their sRGB views, the shader patches, the grading and output passes (see "HDR"). `shaders/capture.cs.hlsl`, `shaders/encode.cs.hlsl`, `shaders/decode.cs.hlsl`, `shaders/reduce.ps.hlsl`, `shaders/grade.ps.hlsl`, `shaders/grade_upgrade.ps.hlsl`, `shaders/output.ps.hlsl`: the encode and decode of the float scene, bloom's reduction, the grading, the output to PQ or, in SDR, to the game's 8 bits with a dither |
| `frame_rate/` | `frame_rate.*`: hook on the frame wait setter, the optional 60 fps unlock |
| `motion_blur/` | `motion_blur.*`: hooks on the motion blur plugin, velocity passes every frame |
| `depth_of_field/` | `depth_of_field.*`: the game's depth of field with its focus edges at the render size: each pixel's own cover from its depth, the far layer kept apart, the composite, and the lens's far blur (see "Depth of field"). `shaders/coverage.ps.hlsl`, `shaders/far_prefilter.ps.hlsl`, `shaders/far_gather.ps.hlsl`, `shaders/far_fill*.ps.hlsl`, `shaders/composite.ps.hlsl`, `shaders/lens_composite.ps.hlsl` (with `dof_common.hlsli`, `dof_composite.hlsli`): the cover, the lens's passes and the composites |

### Passes

| File | Purpose |
| --- | --- |
| `src/passes/velocity_request.hpp` | An effect's request for the engine's velocity passes (SSGI's temporal accumulation); the motion blur hook reads it and sets the engine's flag |
| `src/passes/sun_light_pass.*` | The game's sun light pass drawn with replacement shaders, with soft shadows, the sun's contact shadows, the ray-traced shadow and the ground relief's stones' shadow composed in, and the strand hair lit as hair (`src/features/strand_hair/shaders/strand_light.hlsli`); it also notes the sun's direction for the ground relief. `src/passes/shaders/sun_light*.ps.hlsl`: the game's sun light shaders rebuilt with them |
| `src/passes/local_light_pass.*` | The game's point and spot light draws, with the lamps' contact shadows and soft shadows composed in: the marking and lighting draws |
| `src/passes/contact_shadow_trace.*` | Bend Studio's screen-space shadow trace, for the sun's and the lamps' contact shadows. `src/passes/shaders/contact_shadow_trace.cs.hlsl`: Bend's trace ported to FXC |
| `third_party/bend_sss/bend_sss_cpu.h` | Bend Studio's dispatch layout, unchanged (Apache License 2.0) |
| `src/passes/forward_water_pass.*` | The game's rivers and liquids, with what the rays replace in their draw and the caustics composed in. `src/shaders/forward_scene_common.hlsli`: the HLSL the shaders over the game's forward draws share: the scene's constants, the fog, the scene's depth |
| `src/passes/indirect_light_pass.*` | The game's sky light, upscale and resolve: the G-buffer notes, the resolve's white occlusion and diffuse light, the diagnostics views, the ray-traced scene's notes. `src/passes/shaders/indirect_light_show*.ps.hlsl`: the diagnostics views |
| `src/passes/visibility_bitmask.*` | The visibility bitmask march GTVBAO uses: the depth prefilter, the march, the denoiser; VB-SSGI takes the prefilter's distance mips for its per-tap occlusion test (`prefilterDistances`). `src/passes/shaders/visibility_prefilter.cs.hlsl`, `visibility_march.cs.hlsl` (with `src/shaders/visibility_march.hlsli`), `visibility_denoise*.cs.hlsl`: the march (GTVBAO, from three-gtvbao), XeGTAO's noise and denoiser |
| `src/passes/shaders/` | The HLSL of the passes above, one file a shader (`sun_light*.ps.hlsl`, `contact_shadow_trace.cs.hlsl`, `indirect_light_show*.ps.hlsl`, `visibility_*.cs.hlsl`); their `*_shaders.hpp` shims in `src/passes/` name each one's bytecode, source and profile |
| `src/shaders/` | The HLSL the features' and passes' Direct3D 11 shaders share, `#include`d by relative path: `forward_scene_common.hlsli`, `hdr_common.hlsli`, `visibility_march.hlsli` |
| `src/features/clouds/cloud_noise.hpp`, `cloud_density.hlsli` | The clouds' noise cube (Perlin-Worley and Worley channels) and the density's ramp and haze, adapted from kotivas/skygl's cloud shaders (MIT; `licenses/skygl-LICENSE.txt`) |
| `src/passes/ray_tracing/ray_tracing.*` | The ray-traced scene's frame on Direct3D 11: the kick, the waits, the shared textures the global illumination and the ray-traced shadows hand back |
| `src/passes/ray_tracing/kick_traces.*` | What each kick traces, the one answer for everything that makes, runs or reads a trace (see "What a kick traces") |
| `src/passes/ray_tracing/trace.*` | A trace's steps, and the traces in the order the frame runs them (see "What a kick traces") |
| `src/passes/ray_tracing/shared_textures.*` | What Direct3D 11 and 12 share: the Direct3D 11 half of a trace's results, and the rows that open, transition and bind a trace's textures |
| `src/passes/ray_tracing/gi_renderer.*` | The Direct3D 12 side: the device, the scene's frame (the scene contents' update, then the recording), each feature's passes recorded in turn, the probes |
| `src/passes/ray_tracing/light_bins.*` | Which of the frame's lights can reach a place, in bins along each world axis (see "Light bins") |
| `src/passes/ray_tracing/scene_contents.*` | The scene contents: the game's models, their variants, characters, terrain rings and the game's own terrain patches in them, the sea's plane and textures the ray-traced scene holds, made as the scene memory has room and let go after a while unplaced; each frame's instances of them; their diagnostics (status, the probes' hits, F10's `models.txt`) (see "Ray-traced scene") |
| `src/passes/ray_tracing/scene_memory.hpp` | The scene memory: the seam the scene contents reach the GPU through (the pool, structures, texture slots, instances) |
| `src/passes/ray_tracing/gi_scene.*` | The ray-traced scene on Direct3D 12, the scene memory: the geometry pool, bottom-level structures (a geometry per mesh, compacted), the geometry table, the game's textures' slots, the frame's instances and top level (see "Ray-traced scene") |
| `src/passes/ray_tracing/engine_scene.*` | The game's loaded models from its visibility managers and object brush, its characters from its model list, their model files read once, its texture manager, the terrain's heightmap inputs (see "Scene objects") |
| `src/passes/ray_tracing/scene_description.*` | What the ray-traced scene takes of a model file: its FMDL meshes, each with its mesh role from its material, its alpha and shadow bytes and its model source, their base textures and skins; the flags, texture and alpha threshold a role gives its row of the geometry table (see "Ray-traced scene", "Mesh roles") |
| `src/passes/ray_tracing/engine_brush.*` | The game's object brush: its loaded blocks' vegetation and props, read from their placement records (see "Scene objects") |
| `src/passes/ray_tracing/gi_inputs.*` | What the ray tracing takes from the game's draws: the main camera of the frame drawn, its skinned meshes' bones, the terrain's inputs and its patch draws |
| `src/passes/ray_tracing/gi_textures.*` | Shared copies of the game's textures the ray-traced scene's meshes use, from its texture manager (see "Ray-traced scene") |
| `src/passes/ray_tracing/gi_d3d12.hpp` | The kernels, root signature and descriptor tables every ray-traced feature shares |
| `src/passes/ray_tracing/gi_slots.hpp` | The slots of those tables, a type a kind; `gi_bindings.h`, generated, names each one (see "Kernels and their slots") |
| `tools/kernel_bindings/` | Build tool: C++'s slot names, `Kernel` enum and table of DXIL, from the compiled kernels (see "Kernels and their slots") |
| `src/passes/ray_tracing/shaders/` | HLSL the ray-traced features share: `gi_shared.h` (also C++), `gi_common.hlsli` (among much else, where a pixel's rays leave its surface), `gi_shadow.hlsli` (which side shadow rays leave from), `gi_shadow_sigma.hlsli` (the shadow denoiser's bindings), `gi_hit_light.hlsli` (a ray's hit lit as the global illumination lights it, the hash grid cache), `ggx_specular.hlsli` (the specular of what path tracing's rays hit), `gi_scene.hlsl` |
| `src/passes/ray_tracing/nrd_common.hpp` | What the NRD denoisers share: the camera and the format and texture-pool helpers |

### Shared

| File | Purpose |
| --- | --- |
| `src/render_scale.cpp`, `src/render_scale.hpp` | Hook on the renderer's per-frame step: the engine renders at the requested size |
| `src/ui_redirect.cpp`, `src/ui_redirect.hpp`, `src/ui_redirect_shaders.hpp` | The draw call every module sees; the grading, the 2D pass and `GammaControl` on output-size targets while the engine renders below them, with the scene's depth for the 2D pass's depth-tested draws |
| `src/core/game/game_constants.hpp` | The game's constant buffers by name (see "Constant buffers"): the system, scene, sun and lamp light, material, object, bones and probe constants, each with its slot, and a light pass's view space in the world |
| `src/core/capture/constant_capture.cpp`, `src/core/capture/constant_capture.hpp` | The constant capture: what each of the game's threads last wrote to the constant buffers the contact shadows and the ray tracing read, copied at the game's unmap after the upscaler's jitter, read by type and only at the size written |
| `src/core/game/camera.cpp`, `src/core/game/camera.hpp` | The main camera in the scene constants: main-view recognition, jitter, reprojection, camera cuts |
| `src/core/game/game_shaders.cpp`, `src/core/game/game_shaders.hpp` | The game's shaders the add-on knows, in one table: each pixel shader's checksum, the game pass it draws and what tells it apart from its pass's others (a sun's shadow map, a light's kind); its vertex shaders by source name (the 2D pass, models, terrain); its input layouts' position formats. Every copy the game makes is known; a draw looks its pixel shader up once (`DrawnShader`) |
| `src/core/game/game_lights.hpp` | What a point or spot light shader is (its row in `game_shaders.hpp`), for the local light pass and the ray-traced lights: its kind and twin, a light's range, its sphere on screen |
| `src/core/game/device_check.cpp`, `src/core/game/device_check.hpp` | Lets the game start under ReShade (see below); the build check |
| `src/core/game/game_code.hpp` | The game's image, checks of its code, hooks (MinHook) and code patches |
| `src/game_memory.hpp` | Guarded reads of the game's objects |
| `src/character.cpp`, `src/character.hpp` | The overlay's character swapper: the game's player characters and outfits |
| `src/range_allocator.hpp` | First-fit ranges, for the ray-traced scene's large buffers |
| `src/passes/ray_tracing/half_float.hpp` | A 16-bit float read as a float |
| `src/core/order.cpp`, `src/core/order.hpp` | The frame's slots and the draw chain: which feature owns a draw |
| `src/core/gpu_timer.cpp`, `src/core/gpu_timer.hpp` | What an add-on's passes cost on the GPU, for other add-ons; PhantomFX uses `src/performance.*` |
| `src/core/settings/ini.cpp`, `src/core/settings/ini.hpp` | The settings file's `key=value` format |
| `src/game_loop.cpp`, `src/game_loop.hpp` | Hooks on the main loop's frame start and end, for Reflex and the weather menu |
| `src/fidelityfx.cpp`, `src/fidelityfx.hpp` | Loads the AMD FSR API, for FSR upscaling and frame generation |
| `src/weather.cpp`, `src/weather.hpp` | The overlay's weather and time control, on the Sandbox tab (see "Weather and time") |
| `src/sun_movement.cpp`, `src/sun_movement.hpp` | The sun and moon move every frame instead of in the game's steps (see "Sun movement") |
| `src/game_dither.cpp`, `src/game_dither.hpp` | The game's colour dither taken out of its shaders as they are made (see "Dither") |
| `src/game_light_volumes.cpp`, `src/game_light_volumes.hpp` | The game's light volumes moved by the upscaler's jitter, in its 24 light vertex shaders as they are made (see "Ray-traced lights", "The jitter on the game's light volumes") |
| `src/dev_tools.hpp` | Whether the build has the Developer page (the dev preset) |
| `src/dev/` | The development tools, in a dev build alone; its README says how to detach them. `dev.*`: the core's one door to them, and the Developer page |
| `src/devkit/` | What another MGSV add-on can build on, in a dev build alone (its `README.md`): the saves redirection, Lua in the game, travel, cutscenes, and its own Developer page in plain ImGui. Built as the separate `DevKit.addon64` (`src/devaddon/`) |
| `src/devkit/game_lua.cpp`, `src/devkit/game_lua.hpp` | Lua in the game's script state, and the DevKit add-on's console (see "Game Lua") |
| `src/devkit/travel.cpp`, `src/devkit/travel.hpp` | The DevKit add-on's travel: free roam in another map, and the way the page's tools leave a mission (see "Travel") |
| `src/devkit/cutscenes.cpp`, `src/devkit/cutscenes.hpp`, `src/devkit/cutscene_list.hpp` | The DevKit add-on's cutscene player and its list (see "Cutscenes") |
| `src/remaster/` | The remastering rules: they change the game's materials as they are made, saved in `materials.json` and built into the add-on (see its `README.md`, and "Materials") |
| `src/dev/remaster/` | The remastering tool that writes them: a dev build's marks, and the panel that tunes them |
| `src/devkit/frame_log.cpp`, `src/devkit/frame_log.hpp` | DevKit's render diagnostics: the shaders the game creates (search, assembly), F10 frame record (off unless `DevKit/frame-log` exists), constant and texture dumps |
| `src/devkit/automation.cpp`, `src/devkit/automation.hpp` | DevKit: the runner over `src/devkit/commands.*`, the lines that stand on the game alone, the waits and F9, and the registry add-ons plug into (see "Debug cases") |
| `src/devkit/extension.hpp` | DevKit's C API for another add-on: its lines, state, status, F9, waits and render-thread jobs |
| `src/dev/devkit_link.cpp` | PhantomFX's lines in DevKit's command files: the held camera, records, costs, probes, scene, settings, sky and the debug case |
| `src/dev/inspect_trace.cpp`, `src/dev/inspect_trace.hpp`, `src/dev/inspect.hlsl`, `src/dev/inspect_shared.h` | A debug case's record of every pixel, a trace of its own |
| `src/dev/shaders/sun_light_game_shadow.ps.hlsl` | A debug case's reference shader: the sun pass's replacement that writes the game's own shadow per pixel (`GAME_SHADOW`), compiled only in a dev build (see `src/dev/game_shadow.*`) |
| `src/dev/game_shadow.cpp`, `src/dev/game_shadow.hpp` | A debug case's reference: the game's shadow per pixel, drawn at the sun pass |
| `src/dev/held_camera.cpp`, `src/dev/held_camera.hpp` | A debug case's camera, which photo mode's camera update takes |
| `src/dev/perf_record.cpp`, `src/dev/perf_record.hpp` | What frames cost, on file, a row a second and captures for comparing frames (see "Costs on file") |
| `src/devkit/save_redirect.cpp`, `src/devkit/save_redirect.hpp` | The automation copy of the game: its saves, backups and display settings kept apart from the player's |
| `tools/automation/` | Dev builds: `fx.py` talks to the running game, `case.py` reports a debug case, `perf.py` reads and compares the costs on file, `scout.py` scouts showcase shots (a pose, time and weather, Phantom FX on and off, kept in a shot list), `mcp_server.py` gives the same tools to an MCP client with `test_mcp.py` checking it without the game, `install.ps1` and `launch.ps1` run the automation copy; `check_release.py` fails if any of it reached a release build |
| `src/resource_dump.cpp`, `src/resource_dump.hpp` | Format names, constant rows, DDS saving for the dumps |
| `src/core/shader_bytecode.cpp`, `src/core/shader_bytecode.hpp` | DXBC checksum (bytes 4 to 20 of the container), the instruction walk, the output saturation patch, the dither patch |
| `src/core/log.cpp`, `src/core/log.hpp` | The add-on's log file (`PhantomFX.log`, `DevKit.log`), one per game session |
| `src/core/clock.hpp` | `QueryPerformanceCounter` ticks and the milliseconds between them |
| `src/core/frame_latch.hpp` | A module's settings as configure sets them and as the frame being recorded uses them, latched at present |
| `src/command_list_notes.hpp` | A module's notes by deferred context, then by command list, until the immediate context runs it; their merge in the order they run, and their expiry (see "What the add-on changes", "Command lists") |
| `src/core/hresult.hpp` | `check`: a failed Direct3D or Windows call as an exception naming the step |
| `src/core/d3d11_helpers.hpp` | Direct3D 11 helpers for the effects: `Shader` from precompiled bytecode (or, in development builds, its `.hlsl`), dynamic constant buffers, compute textures, texture sizes |
| `src/core/shader_source.cpp` | Development builds only (`PHANTOM_DEV_SHADERS`): compiles a shader's `.hlsl` from the checkout at run time, `#include`s and all |
| `src/core/cmake/phantom_shaders.cmake` | Finds fxc in the Windows SDK; `phantom_precompile_shader` (a shader's bytecode into `build/<preset>/phantom_shaders/<name>.hpp`, rebuilt when the source or anything it `#include`s changes); `phantom_forbid_runtime_compile` (runs the check below after linking a release build) |
| `src/core/cmake/check_no_runtime_compile.ps1` | Fails a release build whose add-on imports any `D3DCompile*` function, and `-Source` fails on source that names one outside the development-only files |
| `src/d3d12_helpers.hpp` | Direct3D 12 helpers for the ray tracing, FSR and the presenter: barriers, the device on Direct3D 11's GPU behind ReShade's proxy, shared textures and fences opened in Direct3D 12 |
| `src/version.rc.in` | Version resource template: name, author and version from `CMakeLists.txt` |

### A new feature

A new lighting effect takes:

1. Its folder in `src/features/`: `settings.cpp` and `settings.hpp` with its settings and
   `describe()`, which gives their `PhantomFX.ini` keys, ranges, controls and menu text, and what
   the effect replaces or builds on (`needs`: it runs only while that runs); and what draws it. The settings file goes in `PHANTOM_FX_FEATURES` and the
   renderer's in `add_library` (`CMakeLists.txt`), its settings in `Settings` and `forEachFeature`
   (`src/phantom_fx_settings.hpp`), and its `Effect` in the lighting step that switches it on (`effectsAddedBy`):
   the step's menu shows its item. Two effects the player switches as one, such as the
   sun's and the lamps' soft shadows, are two features with one switch: the second takes the first's `menuId` and no
   `iniKey`, and shares its item and budget line. A setting every ray-traced effect shares takes `isRaySetting`: the
   menu shows it in Lighting's Rays item. A feature without a switch can give its item's line a value instead: one
   choice with `isItemValue`, such as the upscaler's mode. Each setting's reset gives back what `Settings{}` holds,
   with the lighting step the menu shows applied.
2. Its `Effect`, at its place in the cost measurement's order (`src/effects.hpp`).
3. Its renderer's row in `Modules` (`src/modules.cpp`): its `attach`, `configure`, `present` and
   `detach`. Its `configure` keeps its settings (in a `FrameLatch`) and whether the effect plan
   runs it (`configuration.effects.runs`), so the game build, the cost measurement and the
   enhancements switch follow. Where it changes a game pass others change too, it plugs
   into that pass (`src/passes/`). Where it handles the game's draws itself, it knows them by their
   game pass (`row()` of the draw's `game_shaders::DrawnShader`; a shader the table lacks is a new
   row in `src/core/game/game_shaders.hpp`) and goes in the draw events (`onDraw`, `onDrawIndexed` in
   `src/addon.cpp`): what it only takes from a draw is a `note`, which returns nothing and runs with
   the other notes, before every owner; what may draw it in the game's place, or skip it, is a `draw`,
   which goes with the owners and takes game passes no other owner takes.
4. Its timed passes in `Pass` (`src/performance.hpp`), and its budget row in `EffectLines`
   (`src/menu_budget.cpp`): their names and its `health`, which says whether it waits or failed.

Any other feature takes steps 1 and 3. What the running game adds to its menu item (a state, a
message, choices the GPU cannot run) comes from its `statusOf` in `src/menu.cpp`.

## Game version

Steam app 287700, `mgsvtpp.exe`, title screen "Ver. 1.15", file version 1.0.15.4,
`version_info.txt` `Tpp_steam_mst_en_day3900Mgo_patch_0707_1632`. The add-on logs the build line:

| Field | Value |
| --- | --- |
| TimeDateStamp | `0x6A4CB898` (2026-07-07) |
| SizeOfImage | `0xA01D000` |
| Image base | `0x140000000`, no ASLR, so the RVAs below are fixed for this build |

Direct3D 11 at feature level 11.0. The game creates 24 deferred contexts and records almost every
draw on them; the immediate context mostly executes command lists.

## Install for testing

Into the game folder (`steamapps\common\MGS_TPP`), beside `mgsvtpp.exe`:

| File | From |
| --- | --- |
| `dxgi.dll` | `ReShade64.dll` from the official `ReShade_Setup_6.8.0_Addon.exe` (6.8.0.2155, add-on build; the setup is a zip) |
| `ReShade.ini` | Minimal: no effects, Generic Depth and Effect Runtime Sync disabled |
| `PhantomFX.addon64` | This build |
| `nvngx_dlss.dll`, `nvngx_dlssd.dll` | This build (the DLSS SDK's, copied beside the add-on) |
| `PhantomFX/D3D12/D3D12Core.dll` | This build (the Agility SDK's), for opacity micromaps |
| `DevKit.addon64` | The `dev` or `tools` build, for the command files, F9 and the developer tools |

ReShade writes `ReShade.log`, the add-on `PhantomFX.log` and `PhantomFX.ini`. Uninstall by deleting
these files.
The game can be started directly while Steam runs (`steam_appid.txt` is present), with the game
folder as working directory.

The graphics settings live in `Steam\userdata\<id>\287700\local\TPP_GRAPHICS_CONFIG` (JSON;
`window_mode`, `width`, `height`, `motion_blur_amount`, ...). Editing it by hand works.

## Start-up device check

**Symptom.** With any Direct3D wrapper (ReShade as `dxgi.dll` or `d3d11.dll`, with or without
add-ons, or RenderDoc) the game exits silently about 1.3 s after start: no window, no error, no
crash report. ReShade's log shows the device and the 24 deferred contexts, no swap chain, then
"Exiting". Without a wrapper the game starts normally.

**Cause.** After creating the device, the renderer start-up (`0x2BA1B0`) calls `0x2B9BA0` at
`0x2BA60B`. That function enumerates the process modules (`K32EnumProcessModules`,
`GetModuleBaseNameA`), finds `d3d11.dll` (string at `0x21178F0`), takes its range
(`GetModuleInformation`) and checks 97 vtable entries, from vtable + 0x18, of a Direct3D object
reached through the global at `0x2B9D0A8` (`[[[g]+8]]`). Wrapper objects have their vtables in
the wrapper's DLL, so it returns false and the caller (`je 0x2BAA37`) quits through
`PostQuitMessage` (`0x7082A`), and `WinMain` returns 0. Traced with Frida: `ExitProcess(0)` from
the CRT, `PostQuitMessage` from `mgsvtpp.exe+0x7082A`, under both ReShade and RenderDoc.
It is a local check; nothing is sent anywhere.

**Fix.** ReShade loads add-ons inside `D3D11CreateDevice`, before the check runs.
`passDeviceCheck()` (`src/core/game/device_check.cpp`) verifies the build and the function's first bytes
(`40 53 48 81 EC 60 04 00 00`) and writes `mov al, 1; ret` (`B0 01 C3`) over its start, in memory
only. The game file is never changed. Without the add-on, ReShade alone cannot run the game.

## Frame rate

**What the game does.** `framerate_control` in `TPP_GRAPHICS_CONFIG` (`videoout_setting`) is
`Auto`, `Limited30` or `Variable`; the game's menu does not offer it. Traced statically, checked in
game:

- The config loader (`0x52BC30`) stores each video-out value as a 48-bit name hash: `window_mode`
  at video out + 0x10, `vsync` + 0x18, `framerate_control` + 0x20. `Auto` is `0x373A4C315329`
  (read in game). The apply code tests `0xC5A0FE4F5128` (`Limited30`) and `0x9E7769C788E4`
  (`Variable`).
- Applying the video-out settings (`0x24BB40`) sets the frame period at `[[0x2B641C8] + 0x60]`
  (1/59.94 s, 1/29.97 s with `Limited30`) and calls `SetGameFrameWaitType` (`0x81090`, through
  `0x80EE0`) with a wait type hash: `0xA5D6397A8E12` for `Auto` and `Limited30`, `0xA29EF1CEFC2`
  for `Variable`. Lua can call it too (`FoxGameFrame.SetGameFrameWaitType`).
- `SetGameFrameWaitType` keeps the hash at `0x29E3D68` and sets the wait callback of the main
  loop's clock `__game_main` (`0x1A46790`). Each main loop frame ends in that wait (`0x7FDB0`,
  `0x1A464D0`, `0x1A46D80`). The `Auto` wait (`0x807E0`) sleeps until the next period tick: the
  60 fps cap. The `Variable` wait (`0x803F0`) does not wait; it returns the measured frame time,
  averaged over up to 30 frames.
- Game time: the frame start (`0x7F840`) steps by the clock's measured frame time unless the frame
  controller's mode (`+0x64`) is 1 (fixed step). In game it is 0, so unlocked frames take shorter
  steps (0.0104 s at 96 fps) and game speed does not change. Lua's `SetFrameRateMode` (`0x17AA70`)
  can switch the mode; the settings do not.

**Unlock.** `src/features/frame_rate/frame_rate.cpp` verifies the build and the setter's first bytes
(`40 53 48 83 EC 20 48 B8 12 8E 7A 39 D6 A5 00 00`, which hold the `Auto` wait hash) and hooks it
with MinHook at `AddonInit`. While "Unlock frame rate" is on, a request for the `Auto` wait gets the
`Variable` wait; every other type passes through, so `Variable` in the config and Lua's choices are
kept. Switching the option calls the setter at once with the last requested type, so it applies
live. When a check fails nothing is hooked and the config decides. Checked in game: 60 fps off,
about 95 fps at once when turned on (the CPU limit on the test PC), 60 again when turned off; with
the option saved on, the game's first requests at start-up get the `Variable` wait.

## Diagnostics

RenderDoc cannot capture this game (see "Known limitations of the tools"), so the DevKit add-on
(`DevKit.addon64`, not PhantomFX: any MGSV mod can use it) has its own recorder, `src/devkit/frame_log.cpp`.
The frame recording is off unless a `DevKit/frame-log` folder exists beside the add-ons when the game starts;
without the folder it registers no recording event and costs nothing. It only reads state; the frame renders
unchanged. Its files go into that folder:

- Every shader the game creates is kept (bytecode and the source name in its debug data) and logged once to
  `DevKit.log` (stage, checksum, size), whether or not the folder is there. The DevKit overlay page searches them
  by stage, hash or source name and shows a shader's assembly; the command-file lines `shaders [<text>]` and
  `shader <hash start|name> [save]` do the same, and `save` writes `<stage>_<hash>.dxbc` and `.asm` into
  `DevKit/shaders`. With a `shaders` folder inside the frame-log folder, every shader's bytecode is saved there
  as it is created. The game's shaders keep reflection and debug info (cbuffer
  and variable names, `#line` source paths), so `D3DDisassemble` names every pass.
- F10 (or the `frame` line, which waits for it) records a frame to `frame-<n>.txt`, after thirty warm-up presents
  (the game records a list many frames before the immediate context executes it, and a list is read only
  if it was recorded while this runs: with one warm-up frame a free-roam frame held 34 calls, the interface alone,
  and with thirty 7,000), in GPU order: command lists
  recorded on deferred contexts appear, indented, where the immediate context executes them. Each
  call lists shaders, targets, depth, viewport, blend, depth state, shader resources, UAVs and
  constant buffers. `frame-<n>-writers.txt` lists the call stacks of constant buffer maps by size.
  Once both are written, `DevKit.log` says "Frame captured" with the file name; DevKit shows nothing on screen.
- `trigger.txt` (a shader hash, or any text of a record line) makes F10 wait for a rare call: it
  records frame after frame, each over the last, until a line has that text, then keeps that frame
  and the one before it as `frame-<n>-before.txt`. F10 again stops waiting and keeps the frame.
  It costs a record a frame while it waits, and the folders the lights and the scene dumped into go as
  it turns over, all but the frame before's.
- `dump.txt` (`<checksum> <count>` per line) makes the first calls with those shaders add their
  constant buffer contents (as the game wrote them on that thread) and save their textures as DDS
  in `frame-<n>/` once their command list has run, so a list's textures are as it left them, not as
  each of its calls saw them. ` constants` after the count leaves the textures out. An indexed call
  also saves `<call>-vertices.txt`: each index's vertex (its first four floats) and the bounds in NDC
  of those in front of the eye; and `<call>-streams.txt`: every other bound vertex buffer slot from
  its offset, an element a line as floats (an instanced draw's per-instance data, such as the clone
  shaders' matrix rows).
- With Ray-traced lights on, a dev build's redraw of the lights saves what it draws from into the same
  folder, for each batch it draws: `lights-<n>-before-diffuse.dds` and `-specular` (the light targets),
  `-after-` the same once drawn, `-share.dds` (the rays' share, R16), `-depth.dds` (64 bits a pixel, the
  depth in the first 32) and `-lights.txt` (each light's shader, world position and way, colour, range,
  whether traced and its volume's index count).

The overlay's Diagnostics section has, for everyone: debug views of the motion vectors, of
where the engine's object velocity was used, of the global illumination denoiser's history (red
where it started a pixel's light over within three frames, yellow under ten) and of NRD's validation
layer for that denoiser (see "Global illumination", "Denoiser"), jitter off, the game's FXAA for comparison (DLSS stays
ready), and the frame, fallback and reset counts. All are off by default and not saved. Every 1800
frames with DLSS on, `PhantomFX.log` gets a status line with the same counts.

### Debug cases

So lighting faults can be looked into without anyone sending pictures or numbers back and forth; the skill
`.agents/skills/mgsv-automation` tells agents how to work with it. Dev builds only, with both `PhantomFX.addon64`
and `DevKit.addon64` loaded (DevKit reads the key and the command files; PhantomFX plugs its lines and the case in):
**F9** freezes the game where it is and records a case; F9 again lets it go. The game stays frozen in between, so
more can be asked of the same frame. F9 while the case still records stops it and lets the game go at its end: DevKit runs
one script at a time and drops the key's while one runs, so before, F9 did nothing until the case finished. With the
ray tracing off a case keeps only the frame, the game's own picture and the costs: the scene's records would each wait
out their minute (3600 presents) for nothing, holding every other line up. Aim the screen's centre at the fault first if there is one spot to look at.
An MCP client gets the same tools from `tools/automation/mcp_server.py` (`docs/AUTOMATION.md` has the command to
register): its `start` installs, launches, presses the startup notices away and stops in free roam as one job; a long
replay or scenario run is a job too, and a case comes back with its pictures. It closes a copy it started after ten minutes with no tool
call, and when the server exits.

- **What a case holds** (`DevKit/cases/<time>/`): the frame as traced and as the game draws it, from
  the same frozen camera and world (`traced.dds`, `vanilla.dds`); the ray tracing's textures (depth, normals,
  albedo, the light, the sun's and lamps' shadows, reflections, the lamps' light); what the game's shadow map
  alone says of each pixel (`game-shadow.dds`, 1 lit, 0 blocked, -1 no answer: `SHADOW_MAP` with `GAME_SHADOW` in
  `src/dev/shaders/sun_light_game_shadow.ps.hlsl`, drawn after the sun pass with its inputs as bound); what the scene is at
  (`state.txt`), the settings; what the frozen frame costs (`perf.json`, "Costs on file"); and two records of every pixel.
- **A record** (`scene.bin`, `revealed.bin`: `GIInspectPixel`, `InspectPixels` in `src/dev/inspect.hlsl`) has what the
  camera's ray meets first, what the scene has within a tolerance of the game's surface, what blocks the ray to the
  sun, and the game's distance. The `.tsv` beside it names every hit as the probes do.
- **The revealed scene** answers what the scene lacks. The record is taken again with everything the scene leaves
  out in it (`engine_scene::Reveal`): models hidden from every pass or faded out, hidden mesh groups, hidden
  characters, and the meshes the mesh rules drop, each marked with why. A
  camera ray that finds nothing in the scene at the game's surface finds it here, and a ray to the sun finds what
  the game cast with. Taken as the scene restarts through the enhancements switch, as model files are read again
  with their dropped meshes.
- **The report** (`tools/automation/case.py`, `report.md`, with `scene-check.png`, `sun-check.png` and
  `light-ratio.png`) compares three things with what the game itself says of the same frame: the scene with the
  game's surfaces, the rays' shadow with its shadow map, the traced light with its own. Each finding is a region
  with a pixel to probe and, from the revealed scene, what is there and why it was left out. Run it with
  `uv run --with numpy --with pillow --with scipy python tools/automation/case.py`.

The running game takes commands from files, which `tools/automation/fx.py` sends. DevKit's own lines are listed in
`src/devkit/automation.hpp`, PhantomFX's are registered in `src/dev/devkit_link.cpp`, and `help` lists both:
the probes at any pixel (`probe <x> <y>`), the camera anywhere while frozen, settings and debug views, the Lua
console, and `reveal <hash>`, which tries the scene with a model in it: a fix for a left-out model can be seen
working before it is written. `fx.py case` records a case without the key.

**Automation copy.** `tools/automation/install.ps1` puts this build into a separate copy of the game (downloaded once from Steam's depot; install stops with the command to run when it is missing),
`launch.ps1` runs it off-screen, `fx.py --copy boot` steps it from launch to free roam in about 40 seconds, and
`fx.py --copy acc` goes on into the helicopter's cabin (`TppMission.ReserveMissionClear` for mission 40050). The title
screen shows the same cabin but moves on by itself: a freeze there lands in a loading screen, which stalls under the pause
and renders nothing. It reads
and writes its own saves (`DevKit/saves`, `src/devkit/save_redirect.hpp`), and `launch.ps1` checks the player's
files are unchanged afterwards. Never run it beside the player's game: `launch.ps1` would put back saves the
player's game wrote meanwhile.

**Back to a case.** `fx.py replay [<case>]` takes a case of either game, the latest by default, and installs the
checkout's build into a fresh copy with the case's settings; then it goes to the case's map and the player's
place, sets its time and weather, freezes its camera, records the case again as `<case>-replay` and says how nearly
the view matches. It takes about a minute, so a fix is checked against the player's frame after every rebuild. The cabin
is reached as above. A story mission or a cutscene comes back as that place in the map's free roam, without what it
put there.

**Scenarios.** Spots that have looked wrong, or matter most, are kept in `tools/automation/scenarios.json`: each one's
place, why it is there and the numbers its report gave, what to expect from then on. `fx.py scenario <name> "<why>" [<case>]`
makes one from a case; `fx.py scenarios` takes a fresh copy with this checkout's build and the player's settings through
them all, in about a minute each, and says what got worse, past what runs of one spot differ by (`WORSE_*` in `case.py`). Each
run leaves `before-after.png` beside its report. After a change meant to show, `--accept` takes the run as the new
expectation. A scenario's `via` names a free roam to go through first, where the way in changes the frame. Each scenario's
picture and depth stay in `mgsv-automation/baselines`, out of the repository: they are the game's images. The numbers depend on
the settings, so a run under others is a reason to accept, not a fault.

### Costs

The **Budget** tab shows what the add-on's passes cost on the GPU (`src/performance.cpp`): one row
per effect with a bar, its milliseconds and its share of the GPU frame, each opening to its passes,
averaged over about half a second. The GPU frame runs from a timestamp at the frame's first
command list to one at its present. Frames are timed only while the costs are on screen (the
settings window open, or **Show the costs over the game**), measured, or in a dev build kept on
file ("Costs on file"); otherwise no query is made.

- **Timestamps.** Each pass ends a timestamp query before and after its work (`performance::Timed`),
  on the context it records on, inside one disjoint query per frame on the immediate context. The
  game records a frame on its deferred contexts while the immediate context executes the one
  before, so a deferred context's queries follow it to its command list at `FinishCommandList` and
  count for the frame that executes the list. DLSS's passes run on the immediate context and count
  for the frame at once. The results are
  read back up to four frames later with `DONOTFLUSH`, never waiting; a frame whose clock was
  disjoint is left out.
- **Ray tracing.** Its Direct3D 12 queue ends a timestamp between its phases (`Recorder::mark`,
  each with its pass), and `gi_renderer` hands each frame's times to
  `performance::timedOnDirect3D12` as it reads them back. Direct3D 11 waits while Direct3D 12
  works, so the G-buffer pack and the waits, less all the Direct3D 12 passes, are the hand-over.
  Each ray-traced effect counts its own passes; the scene's build and the hand-over split evenly
  between those working, else count under the first that is on.
- **What a row holds.** The sun light pass is the game's own lighting drawn with the replacement
  shaders, so it includes the game's work. The game's fog pass is timed because the add-on draws it
  over the larger texture. Frame generation runs on Direct3D 12 and is not timed; FSR's upscale
  shows as the Direct3D 11 time around it.
- **Real cost.** The timed passes miss what they change in the game's work: GTVBAO leaves the
  game's SSAO out, the physical look the game's sky. **Measure the real cost** times the GPU frame
  with everything on, then leaves out, one more at a time and only where running: the sea, the
  water's caustics, the volumetric fog, the ray-traced shadows, the ray-traced lights, the global illumination (its light passes,
  then the rest), VB-SSGI, GTVBAO, the lamp and the sun contact shadows, the soft shadows, the
  sharpening and last the upscaler (the game's FXAA at the same render size, as the Diagnostics
  comparison). The lighting effects go in `Effect`'s order, and what runs is the effect plan's
  (`planEffects`, `src/phantom_fx_settings.hpp`): a replaced effect stays off while its replacer is left out,
  so each step leaves out one effect alone. 1.5 s to settle and 2.5 s timed per step; the
  difference between steps is what the effect left out costs. The steps run through
  `upscaler::leaveOut`, which the settings, `PhantomFX.ini` and the overlay never see, and the
  effects come back at the end. HDR is not measured: its cost is the float scene's, which SDR has
  too. The GPU frame, not the frame time, is compared, as the 60 fps cap would hide the difference.
- **Report.** While the costs show over the game or are measured, `PhantomFX-performance.txt`
  beside the log holds them, rewritten every second and once more after, so it keeps a finished
  measurement. `PhantomFX.log` gets each measurement's result.

### Costs on file

So a play session needs no one watching it. With **Record the costs** on the Developer page ticked, a dev build keeps the
costs running and writes what each second cost to `DevKit/perf/<time>.jsonl` (`src/dev/perf_record.cpp`): the
frames' times with their spread, the GPU frame, each pass, each traced phase, the lights, the scene as the second's last
kick had it with what the second built, and the rays' counters, with the map, the game's clock, the camera and whether the
game is frozen. A line with the settings in force, as PhantomFX.ini's lines, comes first and whenever they change. It is
off by default and stays as set across starts, by a `recording` file in that folder: a setting would put a tool's line in
every player's PhantomFX.ini. With it off and no capture running, the recorder asks nothing of the game.

- `perf.py log` reads a session by stretch of the same place, then its worst seconds.
- The `perf <file> [<frames>]` line takes the same over a set number of the GPU's frames into a file of its own, recording
  or not. A debug case takes one before anything else, as `perf.json`.
  With no one timing, it takes a few presents more while the timing starts, all of the same frozen frame.
- Each capture and row also holds `cpu` when both process CPU readings succeed: the game process's CPU time
  (`GetProcessTimes`, all threads) as milliseconds a frame and as a percentage of one core (`100` is one core saturated),
  so a CPU-bound regression shows up beside the frame and GPU times. On Linux `tools/automation/cpu_probe.py` samples the
  same process from `/proc` for a release build.
- `perf.py ab <test> ...` compares changes on the frame as it stands: base, test, base, test, base, each after settling,
  so a GPU that drifts as it warms shows up. Judge a difference only against the drift it reports. If a line fails it stops
  without a table. `--images` also saves each frame and says how far it moved from the base.

Compare GPU times, not frame rates: the automation copy's frame rate says little when its window is out of sight.

### Weather and time

The overlay's Sandbox tab has **Weather and time** (`src/weather.cpp`), to see the sky in every condition:
a 24-hour time-of-day slider, a clock stop, and a weather override with fog density for Foggy.
It calls what the game's `WeatherManager` script functions call, on the game thread at the main
loop's frame start (the game loop is hooked with or without frame generation for this), and reads
the state back there for the overlay. Nothing is saved.

- **Manager.** A singleton at `[0x2BD3600]`, made on first use (`0x5348C0`). Its object at `+0x80`
  is the clock: seconds since midnight as a float at `+0xED0`, the stop byte (`PauseClock`) at
  `+0xEC8`, the time scale at `+0xED4`. `SetCurrentClock` (`0x5365C0`) calls `0x536550(manager,
  seconds)`, which also passes the time to `[[[[0x2C3A8A0] + 8] + 0x98] + 0x78] + 8`'s first virtual.
- **Requests.** The object at `+0x58` has one 16-byte slot per priority from `+0x2C`
  (`REQUEST_PRIORITY_NORMAL` 0, `EXTRA` 1, `PLAYER` 2, `FORCE` 3, `DEMO` 4): user (a name hash),
  transition time, weather type byte (`0xFF` none), and for fog its density plus 10000 x the fog
  type (`FOG_TYPE_PARASITE` 0, `NORMAL` 1, `EERIE` 2). The strongest filled slot wins.
  `RequestWeather` (`0x5361D0`) calls `0x551430(requests, priority, user, type, transition)`, then
  for fog `0x551B80` (density) and `0x551BB0` (fog type); `CancelRequestWeather` (`0x534680`)
  calls `0x54F8F0(requests, priority, user)`. A transition of 0 takes the game's default; under
  1e-5 the weather switches at once. Bytes at `+0xC1C` mark the weather types the location has
  settings for; requests for the others are ignored.
- **Types** (`TppDefine.WEATHER`): Sunny 0, Cloudy 1, Rainy 2, Sandstorm 3, Foggy 4.
- The menu forces with priority `FORCE` and its own user id, as `TppWeather.ForceRequestWeather`
  does with "Script". Releasing it sets the transition of the game's strongest remaining request
  (the weather system's: user hash `0x7F387469`, transition 20) to the instant one first; with its
  own transition the forced weather stayed in place. `StoreToSVars` copies every slot into the save, so a checkpoint keeps the
  override; the menu recognises its user id after a restart.

### Game Lua

`src/devkit/game_lua.cpp` runs Lua in the game's own script state, on the game thread at the main loop's
frame start, the way the game's own calls into it run. The DevKit add-on's Developer page has a **Lua
console** on it: Run runs the box's code at the next frame start, and the output box shows what it
printed and returned, or its error with the stack.

- **Lua.** Lua 5.1.5 is linked into the exe (its copyright string at `0x24B47A0`). The base
  library's table at `0x24B6A70` gives `loadstring` (`0x1A2E2E0`), which calls `luaL_loadbuffer`
  (`0x1A178E0`), and `pcall` (`0x1A2E6C0`), which calls `lua_pcall` (`0x1A116C0`);
  `luaL_checklstring` calls `lua_tolstring` (`0x1A12150`); `tostring` pushes `"nil"` with
  `lua_pushlstring` (`0x1A118C0`); `pcall` also calls `lua_pushboolean` (`0x1A11750`). Traced for
  5 s in free roam, every `lua_pcall` came from the main loop's thread on one `lua_State`.
- **Script system.** The game calls Lua inside a scope: `0x6A590(scope, restoreTop, runQueued)`
  takes the reader lock at `0x2B64200`, runs the system's queued work when asked (`0x6AD50`; the
  game's per-frame callers ask) and notes the stack's top; `0x6A960(scope)` restores the top when
  asked and releases the lock. The scope holds the system (the pointer at `0x2B641F0`), the top and
  the restore flag; the system's `lua_State` is at `+ 8`. A chunk run this way returned
  `vars.missionCode` and the player's position in game, with the stack balanced after.
- **Harness.** Each run loads a small Lua function and calls it with the code, a chunk name and
  whether to try the code as an expression first (`return ` before it, as an interactive Lua does).
  While the code runs, `print` collects lines in place of the game's; the code runs under `xpcall`
  with `debug.traceback` when the game has the debug library. The lines and the returned values come
  back as one string; an error comes back as marked text after those lines, never raised, as another mod's hooks
  turn a raised one into a crash.
- **Hooks.** Before the tools run, each function above is checked against this build's bytes at its
  address (`devkit::game::matchesPastHooks`, `src/devkit/game.hpp`). A function another mod hooked is accepted when
  the rest of the bytes, past the hook's jump and the `int3`/`nop` it fills the rest of the cut instruction with,
  are this build's. Infinite Heaven's IHHook hooks these functions, so its game's Lua tools call
  through it. A function whose code differs elsewhere still makes the tools unavailable, and the log
  names its address.

### Travel

The DevKit add-on's Developer page has **Travel** (`src/devkit/travel.cpp`): Afghanistan, Africa or Mother
Base free roam from any free roam, after one loading screen, without the helicopter and the sortie
screens. It runs a chunk through Game Lua, and `DevKit.log` says whether the game left or why not.

- **Leaving.** The chunk calls `TppMission.ReserveMissionClear` with `FROM_HELISPACE` and the
  destination's free roam (30010, 30020, 30050), the call free roam's own scripts make; the free
  roam sequence then ends the mission (`MissionGameEnd`, `MissionFinalize`) and
  `TppMission.ExecuteMissionFinalize` saves and loads the next one. It only runs in free roam
  (elsewhere it would end a story mission), when `TppMission.CheckMissionState()` allows it, and
  not into Mother Base while one of its cutscenes waits (`gvars.mbFreeDemoPlayNextIndex`), which
  can stop loading with the player on foot.
- **Arrival.** Free roam to free roam, the game's `LoadingPositionToFree` puts the player where they
  stood, which in another map is mid-air or underground. The chunk wraps
  `TppMain.ReservePlayerLoadingPosition` once: after the game's own, when `vars.missionCode` is the
  destination, it sets the start on foot, clears the helicopter route, sets the initial and mission
  start positions and points `StageBlockCurrentPositionSetter` there, so the map streams in around
  it. The spots: in Afghanistan (1448.61, 337.787, 1466.4) and Africa (-510.73, 5.09, 1183.02),
  where `TppPlayer.FailSafeInitialPositionForFreePlay` puts a player found off the map; at Mother
  Base (9.12, 8.75, -42.43), the Command platform's first helipad (landing point
  `cl00pl0_mb_fndt_plnt_heli_30050` in `mbdvc_map_mbstage_parameter.lua`, the same in every
  layout).
- **Shared.** The leaving and the arrival on foot are Lua helpers in `src/devkit/travel.cpp`, which
  `travel::depart` puts ahead of a chunk. The cutscene player leaves the same way.

### Cutscenes

The DevKit add-on's Developer page has **Cutscenes** (`src/devkit/cutscenes.cpp`): a searchable list of the
game's cutscenes and a Play button, for free roam and the ACC. The game calls a cutscene a demo.
Search takes the mission's code or title, the name in its script or the demo id.

- **List.** `src/devkit/cutscene_list.hpp` holds 198 cutscenes: each mission's `demoList` (157, without the
  names that repeat a demo id and the placeholders that are not cutscenes) and 41 of the 47 in
  `TppDefine.MB_FREEPLAY_DEMO_PRIORITY_LIST`. Only the running mission's list is in memory, so the
  file is written out from the game's `s*_demo.lua` scripts.
- **Story missions.** The chunk clears free roam or the ACC with Travel's Lua (`travel::depart`),
  with the cutscene's mission next. That starts the player on foot, and a wrap of
  `TppSequence.SaveMissionStartSequence` adds a sequence of ours and makes it the mission's
  start. Its name starts `Seq_Demo`, so the game takes it for a cutscene start: no mission title, no
  fade-in. It loads the cutscene's demo block when the mission's `demoBlockList` has one, then calls
  `TppDemo.ReserveInTheBackGround`, which moves the player and `StageBlockCurrentPositionSetter`
  to the cutscene's start, and `TppDemo.Play` with `waitTextureLoadOnDemoPlay`, which holds 10 s
  under the cutscene's first camera. The name is looked up again through `dem_invDemoList`: the game
  files a demo id under one name only, and calls `onEnd` under that one.
- **Stages.** A mission can reload part way through to other packs, at times in another location
  (`TppMission.Reload`, `TppMissionList.missionPackTable`). A demo block holds the cutscene, but the
  actors and the set can be in those packs: Hellbound's `Demo_MotherBase` on the mission's first
  stage is Huey alone in fog, over a map that has no Mother Base. So the list gives such a cutscene
  its stage, as the fields `TppMission.Reload` takes, and the sequence reloads there first, keeping
  the `SaveMissionStartSequence` wrap for the second start. The game takes that reload for a mission
  start (`TppMission.IsMissionStart`) and puts the mission's preloaded demo block back, so the
  cutscene's block has to load after it. The start position goes first, in both of its copies
  (`TppPlayer.ResetInitialPosition` and `ResetMissionStartPosition`). Coming from the ACC the
  player has the mission's `NO_HELICOPTER_MISSION_START_POSITION`, the reload copies
  `gvars.ply_missionStartPos` back over the initial one, and on another location nothing exists
  there: `Mission.CanStart` stays false and `Seq_Mission_Prepare` never ends.
- **Placing.** Some cutscenes are placed by the mission's script
  (`DemoDaemon.SetDemoTransform`, mostly `MotherBaseStage.GetDemoCenter`). The list gives those a Lua
  function, which runs as the demo starts (`onInit`). `s10040`'s two stay unplaced: the script only
  moves them on some of the mission's routes.
- **The way out.** `TppMission.AbortForRideOnHelicopter`, the menu's abort, back to the ACC of the
  location: Afghanistan's for any location but Africa and Mother Base. No mission is cleared, so the
  story and the score stay as they are. It runs when the cutscene ends or is skipped, and when 60 s
  pass without it starting. A cutscene's start wait turns a soldier into Snake and its end turns them
  back, so the 60 s path puts `mvars.dem_tempPlayerInfo` back itself. A mission that starts on a
  cutscene is not in game until the cutscene ends (`mis_missionStateIsNotInGame`), and
  `TppMission.Update` leaves an abort waiting until it is, so the sequence calls
  `TppMission.EnableInGameFlag` first.
- **Mother Base.** These use the game's queue (`TppDemo.SetNextMBDemo`), since
  `TppMbFreeDemo.PlayMtbsEventDemo` and the `f30050` sequences set up the cluster, the time, the
  weather and the buddy. Arriving from the ACC, `missionPackTable[30050]` fills the queue itself
  (`TppDemo.UpdateMBDemo`), so that is wrapped to put the pick back, until the game plays it. The end
  of a cutscene runs `demoOptions[name].OnEnd`, which can start story events, change the buddy or
  end the mission, and sets `gvars.mbFreeDemoPlayedFlag`. All of that lands in the save, also with an
  abort's `isNoSave`, which still writes the `gvars`. So the chosen cutscene and those it leads to
  (`GetNextDemoNameOrNil`) run without `OnEnd`, and their flags go back. `NuclearEliminationCeremony`
  ends in the credits and a mission clear, which give heroism and write the save, so the last of its
  chain clears `mvars.f30050_demoName` and the sequence ends as any other. If the game plays another
  cutscene than the pick, the wraps go, that one runs as usual and the status says so. The player
  stays in Mother Base free roam afterwards.
- **Status.** The scripts cannot call out, so while a cutscene is on its way the add-on reads
  `TppDemo.phantomFxStatus` once every 60 frames. `DevKit.log` gets "playing", "done" or the
  problem. A Mother Base cutscene says "playing" as the game
  asks for it and "done" at the end of its chain. Between the two, Play is refused: leaving mid-cutscene
  would lose the end that puts the end scripts back. It is a field of a module because the game's
  `_G` has a metatable that drops new globals without an error.

Known limits:

- A cutscene runs in the mission's time and weather. The sequence that plays it in the story often
  sets its own (`TppClock.SetTime`, `TppWeather.ForceRequestWeather`).
- `DdogGoWithMe` and `QuietWishGoMission` are not in the list. They start when the player leaves
  Mother Base by helicopter (`TppDefine.MB_FREEPLAY_RIDEONHELI_DEMO`, `Seq_Demo_Play_Sortie`), and
  their `OnEnd` is what ends the mission, so they cannot run without it.
- `DevelopedBattleGear1`, `2`, `4` and `5` are not in the list. The queue only opens the hangar
  (`TppDemo.IsBattleHangerDemo`): `Seq_Demo_BattleHanger` picks the cutscene from
  `TppStory.GetBattleGearDevelopLevel`, and the hangar's pack too, so only the save's level can play,
  and at level -1 the pack does not exist. Forcing the level could leave a save in a hangar on a
  level it has not reached.
- The five cutscenes of `f30010` do not load: four are in a side op's pack and `Demo_RecoverVolgin`
  needs the `recoverVolginDemo` label. Their labels say so, and the 60 s limit ends them in the ACC,
  saying so in the log.
- The 60 s limit starts in our sequence. A hang before that, in `Seq_Mission_Prepare`, stays on the
  black screen until the game is killed.
- Mother Base cutscenes have no time limit. If the game never asks for the pick, nothing says so.

## How Fox Engine renders

Recorded in Afghanistan free roam at 1920x1080 windowed, all settings Extra High, depth of field
on, motion blur Off and Low. Resource names are the pointers of one session; formats and sizes
are stable. Pass names are the shaders' source files.

1. Clears; volumetric fog volume (`VolFog_TppVolFog`, 512x256 `R16G16B16A16_FLOAT`).
2. G-buffer, reversed-Z: terrain depth prepass (`NewTerrain_Depth`), objects (`fox3ddf_*`, skinned
   `fox3ddf_skin*`), terrain (`NewTerrain_PackedMaterial*`), decals. Three `B8G8R8A8_UNORM`
   targets and depth `D32_FLOAT_S8X24_UINT`, cleared to 0, tested `greater_equal`.
3. With motion blur on only (the add-on forces it on, see "Velocity without motion blur"):
   velocity. Dynamic meshes, including Snake, soldiers and D-Horse, are drawn again with
   `GBufferVelocity` / `GBufferMaskedVelocity` (stencil ref 1) into a velocity target, then
   `MotionBlurCameraVelocity` adds camera motion from depth into a second target.
4. SSAO at half size (960x540) with a separable compute blur (see "Ambient occlusion"), screen-space and SH lighting,
   shadow maps (one 8192x8192 `D24_UNORM_S8_UINT` atlas), sun light into two
   `R16G16B16A16_FLOAT` 1920x1080 targets (see "Sun light and shadows"), then a separable compute
   filter over the lighting that
   reads depth and normals (shaders embedded in the exe, `04ef76054aae7a8f2d30c0386c915839` and
   `960e322bda3a4d1ca1a48bc3569c2840`; they have their own `cCameraCenterOffset` constant).
5. **Tonemap early:** `DR_VolFog_TppTonemap` writes the scene target `B8G8R8A8` 1920x1080 through
   an `_SRGB` view. Everything after is LDR, stored sRGB-encoded. `CopyDepthBuffer` makes the depth
   copy the later passes test against.
6. Sky, forward and transparent objects (`*3dfw*`), screen-space reflections (half size, blurred
   mip chain, `LocalReflectionAddBuffer`), particles (`Prim_Poly_*`).
7. Exposure (`Tonemap_Lum_Lacc`), bloom and lens flare at 480x270 (`TonemapBrightpass`,
   `SSLensFlarePass1/2`, `blur_kawase`), depth of field (`DOF_Scatter*`, composited into the scene
   target every frame with depth of field on; see "Depth of field").
8. A 960x540 layer blended over the scene (`CopyRenderBuffer`, blend ONE / SRC_ALPHA).
9. With motion blur on: `MotionBlurTile`, `MotionBlurTileNeighbour`, `MotionBlurBakeVelocityDepth`,
   the scene halved by a `CopyRenderBuffer`, two `MotionBlurMcGuire` passes at 960x540 between two
   8-bit targets (the second reads the first's result), blended over the scene (`CopyRenderBuffer`,
   SRC_ALPHA / INV_SRC_ALPHA). `MotionBlurMcGuire` places its samples in texture coordinates: the
   step is the velocity times `cPSObject` c11.w times `cPSSystem`'s `m_renderBuffer.zw`, and the
   result's alpha is scaled by its input's alpha.
   - `MotionBlurTile` keeps the longest velocity of each 2x2, halving from the render size to tiles
     of 32 render pixels (five passes, 1280x720 to 40x23 in frame 6607); `MotionBlurTileNeighbour`
     keeps the longest of each tile's 3x3.
   - `MotionBlurBakeVelocityDepth` writes at half the render size each pixel's speed, depth and the
     longer of its own velocity and its tile's (`t4`, bilinear). It point-samples the velocity and
     depth at the render size by texture coordinate, makes that coordinate from the clip position,
     and reads no size of its own target.
   - `MotionBlurMcGuire` reads only the scene (`t0`) and the bake (`t5`). It point-samples the bake at
     its own pixel and at each of its six taps for its depth and velocity tests, which set the weights
     and the result's alpha.
10. Colour grading: `ColorCorrection_BlndLut_Tex_Gen` builds a 256x16 LUT; the scene target is
    copied to its twin; `Tonemap` applies the LUT from the copy into the scene target.
11. **FXAA:** the scene target is copied to its twin again; `Fxaa` reads the copy and writes the
    scene target.
12. **UI:** `Draw2D*` (HUD, prompts, menus) draws straight into the scene target, alpha-blended.
13. `GammaControl` reads the scene target through an `_SRGB` view and writes the back buffer
    (`R8G8B8A8_UNORM_SRGB`). Present.

Film grain, chromatic aberration and the camera filters exist (`Draw2D_TppNoiseFilter`,
`Draw2D_TppDirDisp_CA`, `Draw2D_TppCameraWaterDrops`, ...) but did not run in the recorded frames;
they are situational. `TemporalAA_CopyVelocity` exists and never ran.

### Resources

| Resource | Format | Size | Role |
| --- | --- | --- | --- |
| Back buffer | `R8G8B8A8_UNORM_SRGB`, 3 buffers, DISCARD | window | Only `GammaControl` writes it |
| Scene target | `B8G8R8A8_TYPELESS` (UNORM and UNORM_SRGB views) | render | LDR scene from step 5 on; FXAA output; UI |
| Scene copy | `B8G8R8A8_TYPELESS` | render | `CopyResource` of the scene target; FXAA and LUT input |
| G-buffer | 3 x `B8G8R8A8_TYPELESS` | render | Albedo, normal, specular/material (content per CourrÃ¨ges, not checked) |
| Depth | `R32G8X24_TYPELESS`: DSV `D32_FLOAT_S8X24_UINT`, SRV `R32_FLOAT_X8X24_TYPELESS` | render | Reversed-Z, the G-buffer's |
| Depth copy | same | render | Made by `CopyDepthBuffer`; used from step 5 |
| Dynamic velocity | `B8G8R8A8_TYPELESS` | render | R = 255 where a dynamic mesh drew, G = 0, B/A = velocity |
| Velocity | `B8G8R8A8_TYPELESS` | render | R = G = 0, B/A = camera and object velocity |
| Lighting | 2 x `R16G16B16A16_FLOAT` | render | HDR light accumulation |

### Shaders

Checksums are the DXBC header checksum (bytes 4 to 20) as lowercase hex.

| Pass | Vertex shader | Pixel shader |
| --- | --- | --- |
| `Fxaa` (FXAA 3.11, `fox\source\system\Gr\Dg\shader\Fxaa.hlsl`) | `dd1e3d1240e73daa7e53e861845472f6` | `deef1a5e3462ab091b5612a37662d15d` |
| `Tonemap` (applies the LUT) | `3deca0fd1a4b712a99b1419546693ce1` | `422ba739df267d9f92d4d62b0d2b4e09` |
| `ColorCorrection_BlndLut_Tex_Gen` | `d6d688ebb016cfb9133b359f233af9f9` | `82a954d0fe3755bb0a79aaaded5cce74` |
| `GammaControl` | `a3a7925d91d305283bb6e2ccc51504e8` | `12790f061c5f1460aa40c264e4bc9f07` |
| `DR_VolFog_TppTonemap` | `11a3b2f867ec3409c20a2f58c0bb11dd` | `00a609370c2e8b47a645263f91f6d3e8` |
| `GBufferVelocity` | `653764512e1d19ffe60c3db8c1c2f2d2` | `89e3198a5285240f75a44e714406b36c` |
| `GBufferMaskedVelocity` | `b93ed456c7b3d164c14ff09f15d5144d` | `66b808b723708f6cf72b98f690f0aa44` |
| `MotionBlurCameraVelocity` | `ea21bed4add8b4f64839b58145cf3cb4` | `5d0241dd9804f41c780cd36669c71198` |
| `MotionBlurTile` | `c0d86c3bea9821b283fe78493614fa05` | `519f12495c42e4b6a27d56a05514b0c5` |
| `MotionBlurTileNeighbour` | `0d214bed7b73fea12f2cf5e22039a103` | `890e554ba4f340d1d82ddf218d3e339e` |
| `MotionBlurBakeVelocityDepth` | `0f934876edd8b1120384905cd7e3477f` | `d89d8bcef5a286dee3f697d3aae068fa` |
| `MotionBlurMcGuire` | `926f38e58184c050456e4bdb9bfe184a` | `475283f0d10c84d3c1b47e2ba153c916` |
| `CopyRenderBuffer` (generic copy, used many times) | `da1404ad7d2b4c9d6dc7b57828737141` | `9f93a957f1e21656e0d86bf112b71d6d` |
| `CopyDepthBuffer` | `33c68dfbe259d05896722b16de33562d` | `b61f24562a2421162537203cc932a8e4` |
| `Draw2D` | `49fdf6e5a7ec2e0b1461ef43eaed943e` | `ceb72d101a7b403a4e9ad06d5e55f02d` |
| `Draw2D_Ui2_BL` | `7e254e83e180ad51690ed8cb3b9206db` | `670bf1eb7e25589eeec593f59ba2ce69` |
| `NewTerrain_Depth` (first G-buffer pass) | `19db120cc51b6a18587f315dc7135436` | `45bc53d23272dbfcd9108a611174c65a` |
| `fox3ddf_blin` (common object) | `2d242c4792e9edde4e8b12ca2d3810f5` | `3942f4da227e6ac7c19daf284d4d7024` |
| `fox3ddf_skin` (skinned) | `feec72cb73d30137114267d174e4ae14` | `0ab79b77cd13e962000f47e9afe333cc` |
| `ModelForward_ShadowOpaque` | `f241bee6390b176e669aabd0eceada09` | `4b5d963e9de0def40f7aaff71e62ba9a` |
| `SunLight_DL_CS_ES` (sun inside the shadow range) | `c6a508fd91f99886f583eda88a8855c7` | `56ed4db892a7940f038146eeb0df0d30` |
| `SunLight_DL_ES` (sun beyond it) | `d5b3bd0acc405d7a4d115aa9f38a45cb` | `92726e8d231c8ed85f0db90400ef2258` |

### FXAA pass

- Pixel shader: `t0 g_Image` (the scene copy, `B8G8R8A8_UNORM` view, so values are sRGB-encoded),
  sampler `s11 g_samplerLinear_Clamp`, `cb0 cPSSystem`; `fxaaQualityRcpFrame` is
  `cb0[2].zw` = `m_renderBuffer.zw`.
- Writes the scene target (`B8G8R8A8_UNORM` view) with the depth copy bound and depth off.
- The copy's alpha varies (0 to 253 in a dump), consistent with luma in alpha for FXAA.
- It runs in a deferred command list together with the LUT pass, before the UI's list.

### Constant buffers

The add-on reads these by name through `src/core/game/game_constants.hpp`, whose `static_assert`s check each
register's offset.

`cPSSystem`, slot `b0` (64 bytes):

| Register | Field | Value seen |
| --- | --- | --- |
| c0 | `m_param` | 0 |
| c1 | `m_renderInfo` | (1920, 1080, 0, 0) |
| c2 | `m_renderBuffer` | (1920, 1080, 1/1920, 1/1080) |
| c3 | `m_dominantLightDir` | sun direction, w = 1 |

`cVSScene` / `cPSScene`, slot `b2` (480 bytes, dynamic, written with Map `WRITE_DISCARD`). Matrices
are rows, applied as `dp4(row, v)`:

| Registers | Field | Main view, G-buffer and velocity passes |
| --- | --- | --- |
| c0-c3 | `m_projectionView` | P x V |
| c4-c7 | `m_projection` | `(-1.75,0,0,0) (0,3.111,0,0) (0,0,A,B) (0,0,1,0)`: A = -1.725e-5, B = 0.069 |
| c8-c11 | `m_view` | world to view |
| c12-c15 | `m_shadowProjection` | shadow |
| c16-c19 | `m_shadowProjection2` | **previous frame's P x V** |
| c20 | `m_eyepos` | camera position, w = 1 |
| c21 | `m_projectionParam` | (1/P00, 1/P11, B, A) |
| c22 | `m_viewportSize` | (1920, 1080, near 0.069, far 4000) |
| c23 | `m_exposure` | |
| c24-c26 | `m_fogParam[3]` | |
| c27 | `m_fogColor` | |
| c28 | `m_cameraCenterOffset` | (0, 0, 0, 0) |
| c29 | `m_shadowMapResolutions` | (8192, 4096, 8192, 4096) |

- The projection is reversed-Z with a finite far plane: depth = A + B / z, 1 at z = 0.069, 0 at
  z = 4000. Clip w is view z. P00 is negative (the view's x axis is mirrored). P11 = 28/9 here,
  vertical FOV about 35.6 degrees; it changes with the camera.
- The game fills several instances per frame from different buffers: shadow views (`c4-c7`
  orthographic, `c7 = (0,0,0,1)`), the main view, and the post-processing passes. They are told
  apart by content, not by buffer.
- Slots are reused per pass. In `MotionBlurCameraVelocity`, `c8-c11` hold the previous P x V and
  `c16-c19` the inverse view. In post passes `c16-c19` hold fog colours. In shadow passes
  `c16-c19` hold the main view's P x V.
- With motion blur Off, the main view's `c16-c19` equalled `c0-c3` in the one frame recorded. The
  velocity passes the add-on forces on (motion blur Off) do get the previous P x V: with the camera
  following Snake on a sprint, his body's velocity is near zero while the ground's is over 10 px.

`cVSObject` / `cPSObject`, slot `b5` (208 bytes): `m_viewWorld` c0-c3, `m_world` c4-c7,
`m_useWeightCount` c8, `m_localParam[4]` c9-c12. `VSBones`, slot `b6` (3072 bytes):
`g_vsBone` (32 x `float4x3`) and **`g_vsPrevBone`** (32 x `float4x3`).

### Velocity

- Encoding, the same in `GBufferVelocity` and `MotionBlurCameraVelocity`: v = (current NDC -
  previous NDC) x `m_renderInfo.xy` x 0.5 / 64, i.e. pixels / 64; length clamped to 1; y negated;
  stored as v x 0.5 + 0.5 in B (x) and A (y), 8-bit. So: 0.5 pixel steps, at most 64 pixels,
  screen-space x right, y down, pointing from the previous position to the current one.
- `MotionBlurCameraVelocity` reconstructs view position from depth (`t2`) with
  `m_projectionParam` and `clip.xy - m_cameraCenterOffset.xy`, goes to world with `c16-c19` and to
  the previous clip position with `c8-c11`, and keeps the dynamic velocity (`t3`) where its mask is
  set.
- The game runs the velocity passes only with motion blur Low or High (config values `Small` and
  `Large`). They cover skinned characters with per-bone previous positions: dumps show Snake's legs
  and arms with their own motion and the standing horse with camera motion only. Nearby trees are
  drawn too (wind); grass and bushes are not.
- With the add-on's jitter, the current position is projected with the jittered matrices and the
  previous one with the engine's unjittered previous P x V (`c16-c19`, which the add-on leaves
  alone), so the stored velocity includes this frame's jitter.
- The vertex shader projects the current position with `cVSObject.m_viewWorld` and `c4-c7`, and the
  previous one from `g_vsPrevBone` with `c12-c15` (not checked) and then `c16-c19` (previous P x V). The scale
  (pixels / 64) is a literal in the pixel shader, so it does not depend on the blur amount.

### Velocity without motion blur

What decides whether the velocity passes run, traced statically in this build:

- `GrPluginMotionBlur` (class info `0x2B75C20`, 0x80 bytes) has its vtable at `0x20F8830`. Slot 6
  (`0x1E2D80`) runs before the frame's geometry and slot 8 (`0x1E2E20`) draws the blur; they are
  called PreExec and Exec here, after `fox::gr::PluginDeferredGeometry::PostExec`, the one name
  the string table gives. Both take (plugin, pass context, view).
- PreExec: the shutter is the camera's (`[[view+0x570]+0x128]`, or the plugin's own at `+0x6C`
  when `+0x68` is set), at least `[0x2B75AC8]`. If the dword `[0x2B75AC4]` (motion blur on) is
  set and shutter x `[0x2B75ACC]` exceeds the constant at `0x20F732C`, it sets bit 0 of the
  64-bit frame flags at `[[context+0xD0]]` (`or qword [rax], 1` at `0x1E2DDE`).
- `PluginDeferredGeometry::PostExec` (`0x1C54D0`, GPU marker `MakeVelocityBuffer`) tests that bit
  (`test byte [rcx], 1` at `0x1C558F`) and only then draws the two velocity lists (`[plugin+0x70]`
  and `[plugin+0x78]`, created unconditionally at `0x1C5050`) and `MotionBlurCameraVelocity`.
- Exec repeats the test, then sets the blur's shutter ratio at `[plugin+0x70]`: shutter x amount
  times the frame rate (1 over the double at `[[view+0x570]+0x130]`, or 60 when bit 0 of
  `[plugin+0x78]` is set), capped at 1 and doubled. It draws the blur through three renderer calls
  (vtable `+0x468`, which takes `plugin+0x6C`, `+0x470`, `+0x478`): tiles, neighbours, bake, the
  McGuire passes and the composite. The cap is reached whenever frame rate x shutter x amount passes
  1, so a scale on the amount alone does not shorten the blur there.
- The flag is cleared every frame: when the add-on stops setting it, the next frame has no
  velocity passes. The three globals have no RIP-relative writers; they are written through
  pointers, presumably from the graphics settings. The add-on writes the amount (see "What the add-on
  changes", "Motion blur").

Leads not needed in the end: the graphics settings object is the singleton at `[0x2B74910]`
(0x1E0 bytes; the current settings at `+0x38`, the next at `+0x108`, 0xD0 bytes each: video out
0x38, then quality, each value a 48-bit string hash, `motion_blur_amount` first).
`0x1D38F0` stores new settings and `0x1BCD50` notifies the listeners in the array at `0x2B735E0`
(count at `0x2B735D8`, vtable slot 2). The `GrPluginSettings` entity (reflection at `0x1C55CA0`)
has `isMotionBlur`, `isPatchVelocity` and `isTemporalAA` bits in its `flags`, set from level data.
Some functions jump into the `.xdata` section (`0x2F03000`, 111 MB, entropy 6.7), which holds
virtualised code (for example `0x1D3850`); static analysis stops there.

### FXAA with post processing down

Lower post processing settings turn the FXAA pass off, and with it DLSS, which replaces that pass.
Traced statically in this build:

- `GrPluginFxaa` (class info `0x2B799A0`, name string `0x21032D0`) has its vtable at `0x2103220`.
  Slot 8 (`0x2155A0`, Exec) takes (plugin, pass context, view), like the motion blur plugin's.
- Exec runs the FXAA filter at `[plugin+0x68]` (its vtable `+0x20`, with the view in `rdx` and
  `r8`) only when bit 7 of `[[view+0x570]+0x100]` is set (the view has post effects) and the dword
  `[0x2B79984]` is non-zero. Exec is that dword's only reader; the post processing setting clears
  it. Exec does nothing else.


All screen-space reconstruction shaders read `m_cameraCenterOffset` (`cb2[28]`) and subtract it
from the clip position: lighting (`Lighting_*`, `SSLighting2_*`, `SunLight_*`), SSAO, screen-space
decals, subsurface scattering, the rain filter and `MotionBlurCameraVelocity` (42 pixel shaders,
plus the embedded compute shaders through `cCameraCenterOffset`). The engine therefore supports an
off-centre projection and passes the offset to the reconstruction. Units and sign, from
`MotionBlurCameraVelocity`: `clipSpacePosXY = inBasePos.zw - cb2[28].xy`, then
`viewPos.xy = clipSpacePosXY * (1/P00, 1/P11) * viewZ`, so the offset is the NDC shift the
projection adds, and the shader removes it. In the game's own frames it is 0.

The two embedded compute shaders (`04ef7605...`, `960e322b...`) turned out to be the skin
subsurface-scattering filter: they only process pixels whose light buffer alpha is set (skin) and
read the offset from their own constant buffer, which the add-on does not set.

How the scene constants reach the GPU, from the call stacks of their Map calls:

| RVA | What |
| --- | --- |
| `0x2B9E30` | Per-pass "apply": updates the bound constant buffers (`0x2486E0` for the scene buffer) and binds |
| `0x2486E0` | Uploads the scene buffer object (`[ctx+0x130]`) through `0x2C5A10` |
| `0x2C5A10` | Generic upload: for each slot `Map(WRITE_DISCARD)`, `memcpy` from the CPU copy at `[slot+8]` (`[slot+0x18]` x 16 bytes), `Unmap`, bind |
| `0x2D664F`, `0x2B9E60`, `0x29190D`, `0x291EB0` | Most frequent callers of the upload for 480-byte buffers (157 of the 234 maps in the warm-up and recorded frames came from `0x2D664F`) |

Every scene-constant upload is a Map / memcpy / Unmap, and ReShade's `unmap_buffer_region` event
fires before the real `Unmap` with the data still mapped, on deferred contexts too. The code that
builds the projection itself was not found. Many functions store to offsets `0x150`, `0x160` and
`0x1C0` together (the candidates `0x1EB190`, `0x206630`, `0x20AA00`, `0x272390` and a dozen more);
the ones read fill other structures, so the scene block has no single writer to hook.

### Render size

The renderer keeps the size it renders at apart from the display's. Traced statically, then
confirmed by setting the wanted size in game.

- The renderer object (vtable `0x21086E0`) holds the display size at `+0x180`, the wanted render
  size at `+0x188`, the current one at `+0x190` and flags at `+0x198`.
- A display mode request (`0x2496A0`, slot 10) stores the display size and sets the wanted size to
  it, at least 512 and rounded up to even, with flag 2 when it differs from the current size.
  Applying the video-out settings (`0x24BB40`) sets flag 4 instead.
- The per-frame step (`0x24C220`, slot 6, on the render thread): with flag 4 it first takes the
  wanted size from the display object (`[+0xF0] + 0x30`); with flag 2 and a wanted size that differs
  from the current one it copies it and calls `0x24B2A0`. That rebuilds every size-dependent target:
  five groups through `0x242AC0` (group, width, height), three objects through their virtual
  `+0x10`, `0x27B4E0`, a generation counter at `0x2B9404C`, and `0x1BE4C0`, which lets the plugins
  resize theirs. Call stacks recorded during development show the same path rebuilding the
  targets when the game's window goes from its first 1024x576 to the configured size.
- The swap chain is not part of this: the display object resizes it on its own (`0x24AD80`,
  `ResizeBuffers` through `0x19F59A0`), and the window keeps the display size.
- With the wanted size set to 960x540 for a 1920x1080 window, the whole frame follows: G-buffer,
  lighting, SSAO and the depth-of-field and bloom chains at half size and below, the half-size
  layer (480x270). An F10 record had no 1920x1080 target apart from the back buffer.
  `GammaControl` stretches the scene target over the back buffer: it samples at
  `uv x m_renderInfo.xy x m_renderBuffer.zw` with a linear clamp sampler, the console-style
  sub-rectangle mapping, so any scene size fills the screen. FXAA's `fxaaQualityRcpFrame` and the
  colour grading follow by themselves.
- Except in exclusive fullscreen (`window_mode` `FullScreen`): there `GammaControl` draws with a
  viewport of the render size, centred in the back buffer (2228x1254 at `806,453` for 3840x2160 in
  F10 record frame-13946), so a smaller scene shows 1:1 in a box. No other screen-size draw in that
  record has an offset viewport; the only others draw tiles of two small targets (128x512 and
  128x256). Windowed and borderless draw it over the whole back buffer.
- `cPSSystem`'s `m_renderInfo` and `m_renderBuffer` are set per pass to that pass's target size
  (data breakpoints caught 512 for the fog volume pass): `0x2C586E` and `0x2C5F75` copy them into a
  per-context copy of the buffer with `memcpy`.
- `ChangeMainViewportSize` (`0x1C658E0`) stays an empty stub; nothing else was needed.

### The 2D pass

- The HUD, menus, subtitles and camera filters are drawn with the `Draw2D*` shaders. Their vertex
  shaders (67 in a full shader dump, up to 73 created in a session) are generated as
  `...\Draw2D*_vs.hlsl`, and the game's shaders keep that path in their debug data; many other
  shaders also contain the word `Draw2D` there, so only the path identifies them. In
  the recorded frames they draw into the scene target in the command list after FXAA's, with the
  scene's depth-stencil bound: the stencil is cleared to 1, a mask written with reference 0 and
  later draws tested against 1; depth testing is off. The viewport is the scene size and positions
  arrive in clip space through `cVSWork`'s matrix, so the same draws work at any target size.
- Their pixel shaders read nothing from `cPSSystem` but `m_renderInfo` (`c1`) and `m_renderBuffer`
  (`c2`): the UI shaders for a screen-space mask (`blendScreen`), the filters (radial blur, blood
  and water drops, the video player) for screen coordinates.
- 16 camera filters also read `cPSScene`'s `m_viewportSize.xy` (`c22`, slot b2), the render size.
  `Draw2D_TppNoiseFilter`, the sandstorm's grain and vignette, places the vignette with
  `2 x pixel / m_viewportSize.xy - 1`; at another target size its centre moves off the screen's.
- The only `Draw2D` draws before FXAA in the records are lens flares into the half-size layer.
- `GrPlugin2D`, `GrPlugin2DFrontmost` (vtables `0x20F2EB0`, `0x20F2F50`, Exec `0x1C0AD0`) and
  `GrPlugin2DShrink` (`0x20F2FF0`, Exec `0x1C0C70`) only queue the 2D work: a flag set around their
  Exec saw none of the draws, which the worker threads record later.

### Sun light and shadows

How the game shadows the sun, from the frame records and the shaders' disassembly. There is no
screen-space shadow mask: the sun pass samples the shadow map itself, so the shadow value exists
only inside its pixel shader.

- **Shadow map.** One 8192x8192 `D24_UNORM_S8_UINT` atlas, two by two cascades of 4096x4096,
  drawn right before the sun: `ModelForward_ShadowOpaque` (skinned), `ModelForward_ShadowOpaqueRigid`,
  `ModelForward_Shadow` and `NewTerrain_Shadow`. Characters are in it like everything else.
- **Light targets.** Two `R16G16B16A16_FLOAT` targets at the render size, diffuse and specular,
  cleared, then filled by `BilateralUpscale2x2` (blend off, the half-size ambient), the point and
  spot lights (`SSLighting2_*`, additive) and the sun. After the sun, the skin subsurface filter
  (the two embedded compute shaders) reads them; `DR_VolFog_TppTonemap` tonemaps.
- **Sun pass**, full-screen triangles, additive (ONE / ONE), stencil reference 10:
  `TPPSunLightReflectMap` and `SH_FresnelMap` fill a 128x256 sky reflection texture;
  `SSLighting2_Stencil` draws a box (36 indices) into the stencil to mark the shadow range;
  `SunLight_DL_CS_ES` lights inside it with the shadow map; `SSLighting2_Stencil` flips the stencil
  with a full-screen triangle; `SunLight_DL_ES` lights everything beyond, with no shadow at all.
  Both read the G-buffer (`t0` normal, `t1` specular, `t2` depth), the shadow atlas (`t3`,
  comparison sampler `s15`), the cloud shadow (`t4`), lookup tables (`t8`, `t9`), the material
  table (`t10`), a random texture (`t12`) and the sky reflection (`t15`); `cPSScene` (b2),
  `cPSLight` (b3) and, for the clouds, `cPSObject` (b5). In rain the pass draws `SunLight_DL_CS`
  (`7e5c2fc99c9d84ddd32df4e789e7082a`) and `SunLight_DL` (`853f56a63e5bc66e6ee301c85ebfeaa8`)
  instead: the same without the sky reflection (`t15`), as `DR_TonemapRainFilter*` reflects the sky
  there. `SunLight_ES` exists but did not run in the recorded frames.
- **Shadow** (`SunLight_DL_CS_ES`): the view position through `c12`-`c14` gives cascade 0;
  `c16`-`c19` (`m_shadowProjection2` in this pass) place cascades 1 to 3 (offset in rows 0 to 2,
  scale in row 3, depth scale in `c16.w`). The first cascade that holds the position wins; with
  `c19.w` set, the borders are dithered by the random texture. Four comparison taps half a texel
  apart, with a 2x2 pixel dither, average to `s`, and the shadow is `(1 - s)^2`. It then fades to lit
  towards the end of the range (`cPSLight` `c6.x`, `c8.xy`), is offset by `c6.w`, and multiplied by
  the cloud shadow (`t4` through `cPSObject` `c9`, `c10`, `c12.zw`) and a height fade (`c11`).
- **Lighting**: a disc-shaped sun (the light direction moves towards the reflection by its angular
  size, `cPSLight` `c1.w`), specular from the lookup tables, translucency for foliage, and a sky
  reflection. The shadow multiplies the diffuse light; the specular by `max(shadow, c7.x)`; the sky
  reflection by `max(shadow, c2.x) x c2.y`. The far pass is the same with a shadow of 1.

| `cPSLight` | Sun light |
| --- | --- |
| c0 | Direction towards the sun, view space |
| c1 | Colour (times `m_exposure.z`); w the sun's angular size |
| c2 | Sky reflection: shadow floor, scale, minimum F0 |
| c3 | Sky reflection colour |
| c6 | x shadow range fade, w shadow offset |
| c7 | x specular shadow floor |
| c8 | Shadow range: x centre depth, y start distance |

The normal decode adds `1e-7` inside its `rsqrt`, which the disassembly prints as `0.000000`;
`fxc /dumpbin /Lx` shows every literal in hex. It keeps a normal that faces the camera exactly from
dividing by zero.

- **Strand hair** (`src/features/strand_hair`, dev builds). The game's light has no notion of a hair, so the strands' G-buffer draw
  fills a fourth target with each pixel's strand (its way, its colour, its depth; `shaders/strand_record.hlsli`), and the replacement
  sun shaders light the pixels whose depth still is the strand's as hair (`shaders/strand_light.hlsli`): the shine off its
  surface, the light through it and the light off its far side go to the specular target, which the albedo does not multiply, and
  the light handed from hair to hair to the diffuse one.
  - The hair of the top does not follow the cards, which are patches that each start somewhere else. Each of its strands grows from a
    place of its own on the scalp (`growAt`), runs from a parting back to the tie (`Parting` in `comb.hpp`), and then `scruff` breaks
    it up into pointed locks of uneven length. Over it lie locks traced on the game's own cards (`takeOverlay`), which end short of the
    tie and stand off at their tips. Starts show at the hairline and the parting only; the rest lies under longer hair.
  - In rain the hair gets wet (`wetnessAfter` in `shading.hpp`: soaked after 30 s, dry 90 s after it, in the game's time, by the weather
    alone: under a roof too). Wet hair is darker and its shine narrower (`strands_vs.hlsl`, `strand_light.hlsli`); the strands' record
    carries it to the sun and the lamps. Under rain clouds the sun gives it nothing to shine with, so `sun_light.ps.hlsl` adds the sky
    overhead there. `strand_hair wet <0 to 1>` tries it in any weather.
  - The thin locks before his ears and over their front edge are the cards' own, picked by where they end (`takeEnding`). They are added
    after `leaveOutAstray`, which takes out all other hair that crosses an ear.
  - The eyepatch's straps lie on the scalp in the game's model, so strands bury them. `layStrap` finds their lines in the mesh, and where
    the game's hair leaves one to be seen (`SnakeStrapShown`) lays a strap woven from threads as high as half the hair there stands,
    with the hair pressed in under it, but for a few locks. The
    threads are drawn as the beard is: they shine as a surface, and go with the head.
  - How much hair the light comes through is measured, not traced: each frame that draws the strands adds them up into a 4 mm grid of
    their density about the head (`shaders/strands_density.cs.hlsl`), and a light sums it on the way to itself
    (`shaders/strand_density.hlsli`). The shadow rays halved the light at each ribbon met, one ray a pixel, which left grain in a
    ponytail lit from behind; from a strand's pixel (the pack's normal alpha 0) they now pass hair and stop at the rest.
  - The lamps light the strands so too (`light_strands.ps.hlsl`), before the game's shader, and leave it none of their light there;
    with traced light, which skips the strands' pixels, they are drawn again on the strands alone. Each lamp has its own shadow on
    them, a bit a pixel (`strand_lamps.hlsl`): by the lamps' one share, a lamp behind the head shone through it onto the beard.
    The strands' shadow rays leave from the strand itself (`ShadowRayStart`), and a beard's hairs take no light through the face
    they lie on (`HairOffSkin`). The
    lamps with ray-traced lights and traced light off, beams and the sky still light the strands from the G-buffer, as the cards.
  - They are drawn once. The game's velocity draw would draw them all again, so it is one quad instead, about the hair's box
    (`shaders/strands_velocity_ps.hlsl`): it works each pixel's motion out from the depth and the sway the G-buffer draw left in the
    record. The G-buffer draw cannot store the motion itself, as the game sets the last frame's matrices for its velocity draws alone.
    Checked against drawing them again in the same frame, the head shaken and the camera turned: 98.9% of the pixels within one step
    of 255, 3 at most.
  - Their ribbons have corners only where a hair bends (`stations.*`), in four levels by how wide a pixel is at the head, two indices
    a station; the hairs never kept far away are not in the index buffer.
  - The simulation steps by the game's own time (`game_loop::seconds`), so the hair stands still through a pause and slows down in slow
    motion; it takes whole steps of 1/360 s and keeps the rest for the next frame (`takeTime`).
  - Without a ray-traced effect the hair still needs Snake's models, his bones as drawn and the main camera. `ray_tracing::present` then
    keeps their readers on for them alone (`engine_scene::setActive` with `hairModels`, `gi_inputs::setActive` with `onlySkinned`), and
    `poseStrands` poses the hair before the frame's first list with main camera draws runs; with one, the kick does. Nothing of it needs
    Direct3D 12. The lamps then light the strands as the game lights any surface: only the ray-traced lights' pass knows hair.
  - Three settings soften the strands (`render::Softness`). Soft light, off by default and without a ray-traced effect alone, shades
    whole locks from the density where the hair hangs (`InLock` in `strands_vs.hlsl`) and gives side by side hairs one tone
    (`Shading::tones`). Soft strands blends each pixel along and across its strand before the upscaler (`strands_soften.cs.hlsl`),
    less the farther the head is, and the composite's sharpening leaves hair out. Fine, see-through hairs draws the strands again at
    four samples a pixel (`strands_fine_ps.hlsl`), which costs as much as their G-buffer draw; the softening pass lights them by the
    hair about them. The last two need the upscaler's pass, and
    Ray Reconstruction goes without them, as it takes the light apart by the G-buffer's strands. `strand_hair soft 1 1 1` tries them out.
  - The ponytail's guides share most of their swing (`Sway::together`), and hair keeps its length as it swings (`Guides::follow`): each
    on its own, they splayed and crumpled the ponytail at a run.
  - The game poses Snake less often than it draws: his head stands still for a step or two, then jumps. `FeltHead` evens its way out and
    limits how fast the hair feels it rise or drop; before, a crouch threw the ponytail up and down by 50 degrees from step to step.
  - Colliders (`body.cpp`): the body that stands where the head does, whatever Snake wears, gives one convex shape per bone from its
    points near the neck; they are made anew when the clothes change. The guides collide with them in Jolt, and every loose hair is
    pushed out of them after (`Simulation::pushOut`), as hair over the nape follows its guides only in part. The shapes stand about 5 mm
    off the clothes, so hair may sink that far (`hairRadius`). `strand_hair` reports how many points they pushed.
    The game poses the head before the body, so a reading often has them a pose apart, in some sessions more than in others: in a
    crouch the shoulders then struck the ponytail from 13 cm off. `HeadLink` hangs them under the hair's head by the body's own head bone.
  - Cost on an Intel Core Ultra X7 358H's graphics at 1440x810, with the head 0.4, 2.5 and 6 m away (2026-12-30): 6.2, 1.9 and
    1.4 ms, from 37.9, 15.6 and 7.1. perf files name the passes `StrandDensity`, `StrandHair` and `StrandVelocity`.

### Sun movement

The game moves its sun and moon light in steps, so shadows tick forward about once a second. Found
2026-10-25 at Mother Base from the outside (`ReadProcessMemory`, Frida hardware watchpoints; scripts in
`%TEMP%\mgsv-sunstep`). `src/sun_movement.cpp` patches the step out at start-up.

- **The light's update** (`0x79D330`, every frame) takes the sky's sun or moon direction (`+0x60`,
  `+0x70` of the light's settings; `+0xC8` 1 for the sun, 2 for the moon) and clamps it to its limit
  angle (`+0x88` sun, `+0x8C` moon). With the stepped flag (`+0xCC` bit 3) it keeps the light at the
  last step (`+0xF0`, the one before at `+0xE0`) until the sky's direction is `(90 - limit) / steps`
  degrees away (steps at `+0xD0`), then blends from the old step to the new over `+0xBC` seconds with
  a Hermite ease, marking the light as moving only while it blends. Without the flag it takes the sky's
  direction every frame.
- **Where the values come from.** `TppAtmosphere` has properties for this
  (`divisonNumOfDirLightSteppedMove`, `interpolateTimeInSecondOfDirLightSteppedMove` and the
  `localFlags` bit 11), but every frame `0x6B96E0` overwrites them from the weather's parameters
  (`0x550410`): `0x23A` above 0 turns steps on, `0x238` is the blend time, `0x239` the step count.
  Seen at Mother Base: 1000 steps, limit 29 degrees, blend 0: a jump of 0.061 degrees every 1.2 s
  (the clock runs 20 times real time).
- **Patch.** The flag's test at `0x79D51D` ends in `je` to the unstepped path; the add-on turns it
  into `nop; jmp` to the same place. The light then counts as moving every frame, as it already did
  between steps in the weather seen (`+0x54` bit `0x800` of the light was clear there too).

### Dither

The game adds a fixed 8x8 ordered dither to some of its colour, against banding in its 8-bit scene.
Before the upscaler it is a cell per render pixel, which DLSS enlarges with the image: a grid over
dark areas, worst at night in fog (issue #28). Found 2026-10-28 in the shaders' disassembly
(`%TEMP%\mgsv-fog\all`) and the frame records.

- **The textures.** Four 8x8 `B8G8R8A8_UNORM` textures, read through `g_samplerPoint_Wrap` (`s8`) at
  `frac(pixel / 8)`. Red is an ordered pattern from 1 or 2 to 253 or 254, averaging a half; alpha
  averages a quarter (64 of 255; 71 in one), flat in two of them and ordered in the others; green and
  blue hold 1. 42 pixel shaders call one `inMesh` and add it to their colour: the three sky draws
  (`t8`) and `DR_VolFog_TppTonemap_MD` (`t15`) its red as `(d - 0.5) / 128`, `tpp3dfw_constant_sky`
  and `tpp3dfw_generativeClouds` as `(d - 0.5) / 64`, the other forward materials (`fox3dfw_*`, glass)
  mostly its alpha as `d / 128` on their fog's colour and transmittance. 211 G-buffer shaders read the
  same textures as `g_tex_mesh`: red against the model's fade, which dissolves it, and alpha times
  `cPSSystem` `m_param.w` as the alpha test's threshold, so the textures stay.
- **When.** All 7 frame records with `Sky_Draw_TppNoSky` (fog) resolve with `DR_VolFog_TppTonemap_MD`;
  none of the other 161 does. The plain resolve has no dither. The dither is added after TppTonemap,
  in linear colour before the sRGB view encodes it: at night's 8 to 16 of 255 a step of 1/256 is
  several levels.
- **Patch.** `create_pipeline` hands Direct3D a copy of each shader with an `inMesh` texture (by
  reflection) in which every sample of it is a `mov` of the textures' average in each channel (a half,
  1/255, 1/255, a quarter), in the sample's swizzle, and nops to the same length. Every pixel then gets
  what the dither added on average: the centred forms nothing, the forward materials a quarter of
  1/128, so they keep their brightness. It runs before HDR's patch, which finds its TppTonemap the
  same way; both orders give the same code. The add-on's own sky draw has no dither either.
- **SDR.** Without the dither SDR's 8-bit scene banded a little in smooth fog (2026-10-28: steps of 1
  and 2 levels at DLSS Quality); with it, DLSS's image was softer. It comes out while the scene
  is float: HDR output, SDR with `hdr_hot=1`, or SDR while 16-bit color precision is on (Image, on
  by default), where the float scene dithers once at the output (since 2026-10-30, issue #54, see
  "HDR"). Without the float scene, SDR keeps the game's own 8-bit scene and its dither.
- **Left as they are.** The G-buffer's alpha test with the ordered alpha stipples cut-out edges (hair,
  manes) before DLSS too; taking it out would make those edges hard. The shadow filters'
  `MicroDither` and the sun pass's 2x2 tap offset move a comparison by an eighth of a texel.
- Checked over the 806 pixel shaders the frame log saved: exactly the 42 (and HDR's 4 copies of
  them) patched, all taken by Direct3D on an RTX 5080.

### Ambient occlusion

How the game's SSAO works, from frame records at 3840x2160 with SSAO Off, Low and Extra High, and
the shaders' disassembly.

- **Methods.** `ssao` in `TPP_GRAPHICS_CONFIG`. The engine has `GrPluginLineIntegralSSAO`,
  `GrPluginAmbientObscuranceSSAO` and `GrPluginScreenSpaceAmbientOcclusion`
  (`AmbientOcclusionSettings` methods `LINE_INTEGRALS` and `HORIZON_BASED`). Low runs the line
  integrals only; Extra High adds the ambient obscurance. Medium and High were not recorded.
- **Line integrals** (Low and up): `SSAOLineIntegrals` at half size into a `B8G8R8A8` target, from
  a half-size depth, the depth and a 4x4 `R16G16_FLOAT` rotation texture;
  `blur_Gaussian1D_Bilateral_X` and `_Y` at half size; `SSAOAlphaToRGB` up to the render size.
- **Ambient obscurance** (Extra High): `CopyDepthBuffer` into a `D24_UNORM_S8_UINT` copy;
  `AmbientObscuranceSSAO` at half size into `R16G16_FLOAT` (occlusion, depth) from that copy and the
  G-buffer normals; a separable compute blur; a compute pass that combines it with the line
  integrals into an `R8_UNORM` texture at the render size. Its `cPSObject` (b5) `c9`-`c11`: normal
  scale 1, radius 0.2 m, bias 0.0144, intensity 1, contrast 2.5, 11 taps, faded out from 50 to
  500 m.
- **Where it applies.** Only the deferred resolve reads the result, as `inOcclusion` (`t13`), and
  multiplies all light by it, the sun included: `occlusion x (diffuse x albedo + specular)`. All ten
  resolve variants bind the same slots (`inAlbedo` `t8`, `inLightDiffuse` `t9`, `inLightSpecular`
  `t10`, `inDepth` `t11`, `inOcclusion` `t13`). With SSAO Off no AO pass runs and `t13` is a 1x1
  white texture.
- **Indirect light.** The probe and sky lighting is lit at half size (`SH_SphereMap`,
  `SSLighting2_SH_MultiBlend` in stencil volumes, the baked occlusion volumes of
  `SSLighting2_SH_Occlusion`, `SSLighting2_SH_SkyLight_Encode`); `BilateralUpscale2x2` then writes
  it into the diffuse light target with blend off. Its pixel shader writes `SV_Target0` only, so the
  specular target, also bound, stays clear. The sun and the local lights add to the diffuse light
  afterwards; the sky reflection is part of the sun pass (see "Sun light and shadows"). In every
  record the sky light pass, which binds the G-buffer normals as `g_NormalTexture` (`t0`), directly
  precedes the upscale in the same command list; the upscale binds the depth as `inDepthBuffer`
  (`t2`) and `cPSScene` (b2).
- **`SH_SphereMap`'s light** (`b7`, `PsWork`): `g_psParamSH`, four 4x4 matrices (`c0` to `c15`: the
  probe's light, a matrix a colour, then the sky's occlusion), and `g_psParamSHSky`, three (`c16` to
  `c27`: the sky's light); the ambient it draws is the probe's light plus the sky's times the occlusion
  (clamped to 0..1). Read at Mother Base 2026-10-23: the sky and the occlusion all zero, the probe's
  light near 800 at `c3.w`: its ambient is all baked into the probes. The global illumination takes
  the sky's light for its rays that reach the sky, and the probe's light where the game gives no sky
  (Mother Base was black-red with the sun's bounce alone).
- **G-buffer normals** (`DecodeViewSpaceNormal`): `z = 2 b^2 - 1`, and `xy` the direction of
  `2 rg - 1` scaled to `sqrt(1 - z^2)`. They are in the view space the passes reconstruct positions
  in, with x mirrored.

| Pass | Pixel shader |
| --- | --- |
| `SSAOLineIntegrals` | `1e716301e9c644c4d59c620e9b84f7de` |
| `AmbientObscuranceSSAO` | `9f963f50539aafc2ee77b888c56d3a0f` |
| `SSLighting2_SH_SkyLight_Encode` | `ac49de83da6ebb80336de04c4ef7d022` |
| `BilateralUpscale2x2` | `1314ac1eb31bb06b4e972fdc2c24ccbf` |
| `DR_VolFog_TppTonemap`, the resolve recorded; nine variants in `src/passes/indirect_light_pass.cpp` | `00a609370c2e8b47a645263f91f6d3e8` |

### Engine addresses

| RVA | What |
| --- | --- |
| `0x2B9BA0` | Start-up device check (returns `al`) |
| `0x2BA60B` | Its call in the renderer start-up `0x2BA1B0`; fail path `0x2BAA37` |
| `0x70810` | Quit helper (`PostQuitMessage` at `0x7082A`) |
| `0x70430` | Window procedure (`WM_DESTROY` posts quit at `0x7051D`) |
| `0x19F4F29` | `D3D11CreateDevice` call |
| `0x2C5A10` | Constant buffer upload (Map at `0x2C5B02`) |
| `0x1E2D80`, `0x1E2E20` | `GrPluginMotionBlur` PreExec and Exec (vtable `0x20F8830`, slots 6 and 8), hooked |
| `0x1C54D0` | `PluginDeferredGeometry::PostExec`, `MakeVelocityBuffer`; velocity test at `0x1C558F` |
| `0x2B75AC4`, `0x2B75AC8`, `0x2B75ACC` | Motion blur on, minimum shutter, amount (read by PreExec and Exec) |
| `0x2155A0` | `GrPluginFxaa` Exec (vtable `0x2103220`, slot 8), hooked |
| `0x30C8A0` | The bloom filter's Exec, hooked; its 246x138 area at `0x30D095`, `0x30D0A5`, `0x2120308`, `0x2120320` |
| `0x2B79984` | FXAA on, cleared by lower post processing settings (read only by the FXAA Exec) |
| `0x1C658E0` | Script binding `ChangeMainViewportSize`: an empty stub (`xor eax, eax; ret`) in this build |
| `0x24BB40` | Applies the video-out settings: frame period and wait type from `framerate_control` |
| `0x81090` | `SetGameFrameWaitType` (wait type by hash), hooked; the current type at `0x29E3D68` |
| `0x807E0`, `0x803F0` | The `Auto` (60 fps) and `Variable` frame waits of the `__game_main` clock |
| `0x7F840`, `0x7FDB0` | Main loop frame start (game time step, frame count) and end (frame wait), hooked |
| `0x2C6C7BC` | The main loop's frame count, copied there from the loop object's `+0x150` |
| `0x24C220` | Renderer per-frame step (vtable `0x21086E0`, slot 6), hooked: applies the wanted render size |
| `0x2496A0` | Renderer display mode request (slot 10): display and wanted render size |
| `0x24B2A0` | Rebuilds the size-dependent targets at the current render size |
| `0x24AD80` | Display object: swap chain resize |
| `0x1C0AD0`, `0x1C0C70` | Exec of the 2D plugins (`GrPlugin2D`, `GrPlugin2DFrontmost`; `GrPlugin2DShrink`) |
| `0x437B60` | Main camera selector's update: the active camera into the render view's `GrCamera`, hooked for photo mode; the selector at `[0x2BA1668]` |
| `0x2B65D40` | Pause manager (vtable `0x20C56C0`, Create `0xF1C80`); game time (`0x816A0`) stops while a request is active |
| `0x1A45540` | Reads the window's raw input for the game's mouse and keyboard, hooked for photo mode |
| `0x2BD3600` | `WeatherManager` (see "Weather and time"); clock at `+0x80`, requests at `+0x58` |
| `0x536550`, `0x551430`, `0x54F8F0` | Set the clock, request and cancel weather, called by the weather menu |
| `0x537DD0` | `WeatherManager` update; its pause bit 8 test at `0x537FBF`, made to run in photo mode |
| `0x22C6F0`, `0x22C8B0` | Model visibility tests (see "Scene objects"); `rcx` the visibility manager, `r8d` its capacity |
| `0x165BD0` | `StageBlockControllerData` setup: copies a location's streaming settings into a description and creates its stream controller (see "Draw distance") |
| `0x15F010` | Creates the stream controller from that description (only the setup calls it) |
| `0x2B73434` | The level of detail's reference resolution, set by `GrTools.SetLodFactorResolution` (`0x1BB2D0`); 0 uses each view's width |
| `0x2B74330`, `0x2B77FB0` | The models' and the vegetation's `RejectionLengthBias` settings; `+0x64` the value the draw jobs read |
| `0x205AF0` | Selects those two settings' value by a graphics quality's name |
| `0x79D330` | Sun and moon light update (see "Sun movement"); its stepped test at `0x79D51D`, patched |
| `0x6B96E0` | Sets the light's settings from the weather's parameters every frame (`0x550410` reads one) |

### Scene objects

Every loaded model the game may draw, on screen or not, with its world matrix and its model file, found
2026-10-22 from the outside (Frida and `ReadProcessMemory`; scripts in `%TEMP%\mgsv-rtscene`), in a
level at Camp Omega's cliffs. No names in the exe: the class names here are descriptive.

- **Visibility manager** (vtable `0x21065C8`), the one with capacity 6144 (`0xDEF9D00` in that run;
  two more with capacity 256 had no records). The visibility tests `0x22C6F0` and `0x22C8B0` take it in
  `rcx` and the capacity in `r8d`, about 300 calls a second from the job threads (one a view: main
  camera, shadow cascades). Objects are handles: bits 16 to 27 a chunk, bits 8 to 15 a slot. The chunk
  table at `+0x88` has 24-byte entries (chunk pointer, handle tag, element size `0x30` at `+0x10`); 256
  records a chunk, chunks not contiguous. The tag's low 32 bits are the chunk's handle (`0x3` in the top
  nibble, the chunk's number in bits 16 to 23); its high 32 bits hold other data in some chunks (Africa,
  2026-10-23: from chunk 11 of the 6144 manager, from chunk 0 of three smaller ones with 248, 39 and 5
  records). Read as one 64-bit word, the scene's walk stopped at the first such chunk and left about
  60% of the placements out (1,075 records of 2,675), which draw capture then filled in where they were
  drawn. Every manager the tests run with counts, not only the one whose test comes first in a frame.
- **Record** (`0x30` bytes): `+0x10`, `+0x18` the box as signed 16-bit x, y, z in half metres (min, max);
  `+0x20` the manager plus `0x100` while in use; `+0x28` the owner. One record an instance.
- **Instance group** (vtable `0x2106720`, constructor `0x239770`): `+0x40` its model, `+0x4C` the
  instance count, `+0x50` the records, `+0x58` the ids, `+0x60` the matrix holder (vtable `0x210D9A0`),
  whose `+0x20` and `+0x28` begin and end an array of world matrices (4x4, column-major: translation
  at `+0x30`, `1` at `+0x3C`). The props and buildings the game draws one by one with skinning shaders
  and `m_useWeightCount` 0 (see "Ray-traced shadows").
  The holder's instances (`+0x10`, `0x60` bytes each, vtable `0x210D998`, in the matrices' order) point to their matrix
  at `+0x28`; an instance's byte at `+0x1E` has bit `0x02` while the group does not draw it. Destructible props (barrels,
  a hut's window panes) are such groups: the game moves a few single models of the prop onto the placements near the
  player and stops drawing the group's copy there, and stops drawing a broken one's (2026-11-02, read with the `owner`,
  `drawn` and `peek` automation lines: of a hut's 18 window panes, the bit was set on the three a single model stood on and
  on the one the player broke, which the main camera's draws no longer held; clear on the others, each drawn once a frame,
  the six about 170 m away included). Nothing else in the group, its instances' records, their ids or its model changed
  when a pane or a barrel broke. The scene leaves those instances out (`undrawnInstances` in `engine_scene.cpp`), and
  places a group whole when its instances do not read as these. Before, a broken barrel stayed in the rays and a
  standing prop near the player was there twice; a rule placing such props from their single models alone dropped every
  pane without one, and with it the dirt in their light.
- **Model** (vtable `0x20F4D90`, `0x200` bytes), shared by a group's instances or an instance itself:
  `+0x40` the world matrix (also at `+0xA0`), `+0x80` the local box (min, max as float4), `+0x118` the
  resource handle (vtable `0x21027C0`, `0xA0` bytes: `+0x30` the file's 64-bit path hash, `+0x60` the
  file in memory, `+0x68` its size). Models whose file has bones are animated (their matrix is often
  identity); the rest are rigid. `+0x1A4` the passes it is hidden from, a bit a pass: the draw-list
  builder (`0x25BE00`) leaves it out of a pass whose bit is set; the game's model handles set it to 0
  (shown) or all bits (hidden) (`0x2165F0`). `+0x1A8` the passes it may be drawn in, `+0x1AC` a layer
  the builder matches. Found 2026-10-23 in Afghanistan: 294 of 882 single models hidden, among them
  copies of cliff rocks a few metres from the drawn ones (in the ray-traced scene, rock filling the
  hollows the game shows open). Frame records with the draws' constants: no hidden model was drawn,
  every shown one in view was. The scene leaves hidden models out. `+0x1B8` the model's fade, 0 (gone)
  to 1 (as drawn); the constructor (`0x1C77B0`) sets 1 (`+0x1BC` 0.9, `+0x1C0` 1). Watched 2026-10-27
  in Mother Base, read four times a second: a model faded in from 0.03 to 1 in steps of about 0.14,
  several times, and three near the camera dipped to 0.83, held, and came back to 1. Held at 0: of 257
  shown rigid models only two, a building's outer shell (model `84a2063b554c5d57`, mesh 0, main view
  only, 1,318 triangles) and one whose meshes the scene leaves out anyway, and 23 hidden ones; none of
  240 instance groups' models. The shell stayed at 0 while the player walked 45 m away and back. What
  writes the fade is not found; the draw-list builder does not read it. The shell lay 13 cm off a wall
  the game drew, and an F10 frame there held no draw of it; in the scene, the wall's global
  illumination rays met its inside (63 of the shadow probe's 64 within 1 m) and the wall went black up
  close, where the copy tolerance (gi_common.hlsli) no longer skipped it. The scene leaves models faded
  to 0 out. Open: whether a model faded to 0 still casts in the game's shadow maps (the shell casts
  nothing: main view only).
- **The model file** is the whole FMDL (version 2.04), kept in memory: section 0 (meshes, vertex
  formats, buffer offsets, LOD face ranges, boxes) and section 1 (the vertex and index data). The
  layout matches the community's FmdlTool: meshes (block 3, 48 bytes: vertex count, first face vertex,
  first face info, alpha enum), mesh formats (block 10), vertex formats (block 11, position usage 0 as
  three floats), buffer offsets (block 14: positions, other attributes, 16-bit indices), face infos
  (block 17, per LOD). Checked on one model: positions span exactly its box, every LOD's indices fit.
- In that level: 4096 records, 216 groups (3156 instances), 454 single models (285 of them rigid),
  and 7 more owner types not decoded yet (`0x20FAFC0`, `0x2113C20`, `0x210CCB0`, `0x20F6760`,
  `0x21139A0`, `0x20F67E0`, `0x210CC30`). Of 36 rigid G-buffer draws sampled, 29 were group or model
  instances; 5 were meshes near (-1463, -549, -331) (below the world, not identified), 2 unmatched.
- Not in this manager: terrain, the object brush's vegetation and props, characters.
- **Clone arrays** (vtable `0x21566E0`, found 2026-10-23): Fox Engine's `StaticModelArray`, entities
  placing one model many times (rows of rocks and props): `+0x78` the model resource (as a model's),
  `+0x80` the model's path hash, `+0x98` its `.geom`'s, `+0xC8` the matrices' count (32 bits), `+0xD0`
  the world matrices (as an instance group's), `+0xE0` a colour each. Nothing in the visibility manager
  points at them, but each one's placements are an instance group's: all 3,089 placements of the 329
  arrays in Afghanistan had a group of the same model at the same matrix, and the game draws them from
  the groups (frame records: every drawn placement had a group record). The scene took them as well
  until 2026-10-23, every one twice; their constructors (`0x4438E0`, `0x443A20`) and destructor
  (`0x443C50`) are no longer hooked.
- **Object brush** (found 2026-10-23): the vegetation and scattered props over the terrain. The brush
  (`ObjectBrush`, vtable `0x2165200`; constructors `0x483460`, `0x483550`, destructor `0x483A80`) has its
  name at `+0x48` and its plugins at `+0x130` (count) and `+0x138` (links, vtable `0x20BBAA8`, the plugin
  at `+0x18`, null where an index is unused). The plugins: clone (`0x2166630`), bush (`0x21A63F0`) and
  fluttering grass (`0x21AD270`) keep their model resource at `+0x90`, its hash at `+0x98` and their scale
  range at `+0xA8`, `+0xAC`; skeleton models (`0x21A40E0`, destructible objects with their own resource
  type) and static models (`0x2165C60`) are not taken yet. The loaded blocks (`ObjectBrushBlock`, vtable
  `0x2165350`; constructors `0x483650`, `0x483730`, `0x483860`, destructor `0x483B20`), the 5 x 5 around
  the camera, name their brush at `+0xA0` (the brush's name object), keep their id at `+0xB8` (row x 64 +
  column) and their placements at `+0x98`: a range (begin, end), then 16-byte groups from begin + 24
  (the records' address, their count (16 bits), the plugin index (8), 1 (8), a type (32)), each record 24
  bytes: Y (float), X and Z (16-bit, 255 a metre around the block's centre), the rotation (four halves,
  x y z w), the block's id, the plugin index and a scale byte (across the plugin's range), an id. The list
  ends in other data; only records naming their block and their group's plugin count. The grid was
  fitted in Afghanistan: 128 m blocks from (-4096, -4096); with it the placements' heights match across
  block edges (median 0.36 m against 16 m for the rotated fit) and those within 4 m of a known terrain
  point sit 1.6 m from it. Read in game 2026-10-23: 46,359 records in 234 groups of 25 blocks, each
  naming its block and group's plugin, none repeated. The first reading took the groups from begin + 16,
  which paired each count with the group before's records: 8,750 records were read twice and about
  21,500 not at all (the shadow probe listed every bush crossed twice). The 255 to the metre was
  measured 2026-10-25 in Africa against the game's own draws: a frame record with the clone shader's
  draws dumped (their per-instance stream, `<call>-streams.txt`: three matrix rows, then 0 1 0 0) gave
  794 instances, each with a record of the same rotation, scale and height; read as 255 to the metre,
  all 794 sat where the game drew them (within the dump's 6 digits), read as 256, 2 did and the rest
  up to 34 cm nearer the block's centre: the ray-traced scene's rocks missed the drawn ones, and sun
  rays from a drawn rock's top started inside the scene's copy of it.
- **Texture manager** (found 2026-10-23): the global `0x2B79B18` points to it (vtable `0x21046E8`). It
  keeps an array of 0x78-byte texture records, as many as its capacity (`+0x28`, 4881 in that run, `+0x2C`
  the count, 2649); a record's handle (`+0x40`, vtable `0x2104710`, 0x50 bytes) has the texture's path
  hash at `+0x20` (the FMDL's block 21 value), its record's index at `+0x34` and its resource at `+0x10`,
  whose first word points to an entry holding the `ID3D11Texture2D` at `+0x10` (and `+0x10` to one
  holding its shader resource view at `+8`). The manager's streaming list (`+0x10` to `+0x18`, 24-byte
  nodes whose first word points 0x10 into a record) leaves a few loaded textures out. Neither the model
  objects nor their materials hold the texture: the draws bind it by id.
- **Every model** (found 2026-10-23, corrected 2026-11-04): object registries, chained from the global at
  RVA `0x2B73298` through `+0`, each keep a list of each object type's instances: `+0x30` points to a table
  of pointers to list headers by type number less one (`+0x38` of an object, a word; models are type 3, the global at
  RVA `0x29E51B4`), each header the first object, the last and the count; objects are linked last to first
  through `+0x10` (and back through `+0x18`), and hold their registry at `+0x30` (the game's own unlinking,
  `0x1B5640`). One registry held all 1242 models in Afghanistan, two more held none. The table was first
  read at `+0x1E8` of the object at RVA `0x2BA04A8`, but that object is 0x1E0 bytes (`0x1B3B80`): the table
  just happened to be allocated right after it, until another mod changed what the game allocates and
  the scene lost every character, the helicopter and the swaying trees. On 2026-10-23, an earlier count, the model list held 882 models in Afghanistan: 566
  rigid, 360 skinned (as noted then; they add up to 926). Characters are among them and in no visibility manager. So, at times, are a few rigid models, the
  scene taking those from here: the helicopter's cabin between missions (`84a2d14c3f28beb5`, `84a3b06a43ea483f`, at
  (0, 1200, 0), 71% of the frame there), 438 models in all there, and none at Mother Base or in Afghanistan. Arriving
  from another map no visibility manager holds it; straight from Mother Base one can. Without them the rays had no
  walls: the cabin was lit 4 times as brightly as the game's, and the sun's rays reached 76% of the frame the game's
  shadow map has blocked.
- **Characters** (found 2026-10-23): a skinned model (its file has bones) is an ordinary model object:
  its world matrix at `+0x40` (identity while unused), the passes it is hidden from at `+0x1A4`, its
  bone count at `+0xF8`, and at `[+0x188] + 0x78` its skinning palette: a 3x4 matrix (rows, translation
  in the fourth column, in the model's space and with the bind pose taken out) for each of its file's
  bones, in the file's bone order. A mesh's palette is that array through its bone group: the draw's
  `b6` slot k is the model's bone `group[k]` (checked at the draw replay `0x2D6310`: equal to the last
  bit, for a soldier's body). The game keeps pools of bodies: of 18 soldier bodies of one file, 4 were
  shown and animated, 14 hidden with identity matrices and the bind pose (palette all identity).
  The palette is current when the frame's draws are replayed. Weapons and props a character holds are
  skinned models of their own (a rifle: 2 bones, one weight a vertex), placed at the hand: their world
  matrix is made from the hand's bone, its bottom row (0 0 0 1) give or take rounding (0.99999988
  measured for the 1), which the scene took for no matrix until 2026-10-23.
- **Skinned model files**: block 0 the bones (48 bytes: name, parent, box, flags; then the local and
  the world (bind) position as float4: positions only, no rotations); block 5 the bone groups (68 bytes:
  a word, the count, 32 bone numbers); a mesh's bone group at `+6`. Its second vertex stream adds the
  bone weights (usage 1, four 8-bit unorms) and bone numbers (usage 7, four 8-bit integers into the
  mesh's bone group) beside the texture coordinates (usage 8, two halves).
- **Mesh flags** (an FMDL mesh's first two bytes, alpha and shadow), measured 2026-10-23 from the
  game's own draws: hooking the draw packet replay `0x2D6310` (`rcx` the replay state, its constant
  buffers at `+0x28`, 32-byte slots with the source at `+8`; `rdx` the packet, an indexed draw's count
  and first index in the low 16 and next 24 bits of `+0x18`) for a second, each draw taken to its
  model by the object constants' translation and to its mesh by its index range, and its pass by the
  scene constants' `c7` (`(0,0,0,1)` for the orthographic shadow views). Per mesh:
  shadow bit 0: drawn in the main view only, never into the shadow maps (alpha 0: 32 meshes, alpha
  32: 11); alpha 80 (bit 6) with shadow 0: main view only (35); alpha 160 with shadow 64 or 65
  (decals): main view only (53); alpha 0 and 32 with shadow 0: both passes. A pylon's lattice: the
  visible mesh (alpha 32, shadow 1) main view only, a mesh with alpha 128 and shadow 66 (bit 1) shadow
  maps only. Sky domes 4 to 7.6 km wide, centred on the camera (scales 2000 to 3800, alpha 80,
  shadow 5), have shadow bit 0. Measured again 2026-10-23 in Afghanistan, every rigid draw for a
  second, with the same hook: alpha 128 with shadow 64 casts (all 16 draws of 7 meshes went into the
  shadow maps through `ModelForward_Shadow`, the alpha-tested shadow shader; a trench's ceiling grating,
  its frame opaque and its grid such a quad); alpha 160 with shadow 64 is mixed, decided by the
  material's technique (the FMDL material type's StrCode64: two meshes of `0x69CCC8871944` cast, one of
  `fox3DDF_Blin_NC` did not), so the flags alone do not tell. The game keeps a pass mask in each mesh's
  draw item (`+0x80`), which its draw-list builders test (`0x25BE00` and five like it); reading those
  is the exact answer, not done yet. A tree's twigs in Africa (model `84a32080686afb21`, mesh 0, alpha
  160 with shadow 64) cast in the game's shadow maps and were missing from the rays' shadows, so until
  the pass masks are read the ray-traced scene takes every decal (2026-10-23): it takes all but shadow
  bit 0 and alpha bit 6, and since 2026-10-25 the opaque meshes with shadow bit 0 as well ("Ray-traced
  scene", "Characters"). Which of them the shadow pass
  alpha-tests was measured per draw (its `cPSSystem` `m_param.w`, 1 testing, 0 not): alpha 32 (bit 5)
  and the shadow-only decal (alpha 128, shadow 66) test; alpha 16 (drawn forward, shadow 4) does not and casts a
  solid shadow. The scene takes alpha bits 5 and 7 as cut out, the rest as opaque. Alpha bit 4 marks a mesh drawn
  forward, not glass: most of those are `fox3DFW_ConstantSRGB`. One with shadow bit 0 the game never casts,
  and the scene leaves it out for every model. Glass is known by its material instead (see "Ray-traced reflections and direct lighting",
  "Glass and mirrors"): taken as solid, a helicopter's windows kept the sun out of its cabin (2026-10-25).

### Materials

The pixel shaders' `cPSMaterial` (`b4`, `float4 m_materials[8]`) has no copy on the GPU: it comes from a pool in main
memory at every draw, so a write to the pool shows at the next one. Zeroing the self-lit materials from outside
the running game put out a floodlight panel and a wall lamp's bulb and they came back with the values; the light
those lamps throw on the walls stayed, as it is a game light of its own (2026-11-01). The remastering tool
(`src/remaster`, `src/dev/remaster`) stands on this, and tunes those game lights apart, by their place, where the add-on
records their light draws (its README, "Lamps"). A prefab rule there moves a lamp's light inside its prefab model
("Prefabs"): `local_lights` converts the prefab's world offset into the light pass's view space and adds it to the
recorded view-space `cPSSLight` position. A moved light takes no volume of the game's, which fits it only where the game has it: it shines over all
its reach, stopped by the rays alone.
`light_choice::forRays` then sees the moved world position, so the redrawn light, shadow rays, ray-traced lights and
bounce all follow. Placements come from the scene snapshot (`remaster::setPrefabPlacements`).
A light kind's rule finds spots by colour instead ("Light kinds") and can open their cone.

- **The pool.** At `[0x2B743B0]`: its rows at `+0x8`, their number at `+0x10` (5248), those in use at `+0x14`, a slot
  for each row at `+0x20` (12 bytes: the next in its hash bucket at `+2`, its uses at `+4`, its state at `+8`). A handle
  is the row << 17 with what it is a handle to in the low bits, 7 for a material.
- **A material.** 0xD0 bytes: its name's StrCode64 at `+0x8` (48 bits), a hash of the rest at `+0x18`, its technique's
  handle at `+0x20` (kind 4 on model materials; 2 and 12 for others), the registers it uses at `+0x24`, its textures in
  the low 4 bits of `+0x25`, the eight registers at `+0x30`, the textures' handles at `+0xB0`.
- **A technique.** Pool at `[0x2B743A8]`, rows of 0x50 bytes: its name's StrCode64 at `+0x8`; at `+0x28` a list of its
  parameters (their number, then at `+8` a pointer to the low 32 bits of their names); at `+0x30` an object whose `+8`
  points at the packing, a byte for each register component: parameter << 2 | which of its components. So
  `SelfColor` fills register 0 of the self-lit techniques and `SelfColorIntensity` is x of register 1. The game's own
  setter by name is `0x27A1C0`.
- **Self-lit shaders.** `fox3dfw_constant*`: texture x `cb4[0]` x `cb4[1].x` x the exposure (`cb2[23].z`), linear.
- **A draw.** The replay `0x2D6310` takes the material's row from the low 15 bits of the packet's first word (all ones
  for none), `0x2D6A60` copies its registers into constant slot 4 (`0x2C5F30`), and `0x2C5A10` maps the buffer
  `WRITE_DISCARD` and copies them in. Each slot holds its buffer, its source in main memory at `+8` and its size at `+0x18`.
- **Making one.** A model's first build is `0x26B1D0`, in the order of the file's material instances; `0x26C750` makes
  a model's materials again from its file, and `0x1CDC70` is the game's own call of it. A model's materials: `[model +
  0x188]`, their number at `+0x58`, their handles at `+0x60`. Values go in raw, but for `MatParamIndex_0` to `3`, which
  `0x269D30` scales. `0x27AD70` looks a builder's hash up, else makes a row and calls `0x1C8960`.
- **Merging.** `0x1C8960` takes a handle, hashes the material (`0x27AC10`: name, technique, counts, textures, registers),
  and if an equal one is in the pool (`0x279FA0`, the same fields) drops it and returns that one. So a row is one look
  and a row's uses can span model files: a lamp type is one row. Changing a material at run time is `0x1CA1B0` (a
  row of its own, cloned if shared), the write, `0x1C8960` again; `0x276B70` is that for one vector, with hundreds of
  callers. A row's hash is only for this merge: a write that leaves it stale makes the next equal build a row of its own.
- **Where the player is.** The script variables' block (`[0x2C16920]`) holds `vars.locationCode` at `+0x10`, `missionCode` at
  `+0x12`, `playerPosX` to `Z` at `+0xEC` and `playerRotY` at `+0x108`, each a read away, without Lua.
- **Files share vectors.** 322 of 707 loaded files have a material vector that two materials read, so a value cannot
  be changed by writing it in the file. Names are not unique either: 734 names over 1332 material instances;
  `ca117249330f` had three lamps of 221182, 100000 and 600 in one mission.
- **The values.** Mission 10070 had 21 self-lit material instances of at least 10: 61 to 341,182, median 20,000, the sun
  about 20,000. Of 2670 rows 15 use all eight registers. Most materials carry only `MatParamIndex_0`, UV repeats,
  `Incidence_Color`, the glass parameters or the self-lit ones: a surface's colour and roughness are its textures'.

## What the add-on changes

DLSS runs after the game's depth of field and before the rest of its post processing, in the place
of its FXAA, at native resolution (DLAA) or from a lower render size (Quality, Balanced,
Performance, Ultra Performance, Custom): the lens flare layer, bloom's composite and the grading then
work on its image, as NVIDIA's guide asks. The depth of field stays before it, as in Unreal Engine's
order: its blur radius comes from the jittered depth, and drawn after DLSS its focus edges flickered
with the jitter (2026-10-25: gone with **Jitter off**, still there at DLAA, where DLSS's image was
its colour). Bloom and exposure are still measured from the scene before DLSS, as the game measured
them before FXAA.
Everything runs from ReShade events, apart from the start-up device check, two hooks on the motion
blur plugin, the hook on the renderer's per-frame step, the optional frame rate unlock (see "Frame
rate"), the photo mode hooks (see "Photo mode"), the game loop hooks (see "Frame generation" and
"Weather and time") and, with frame generation, the swap chain detour.

- **Shaders.** `init_pipeline` identifies pixel shaders by DXBC checksum: `Fxaa`,
  `MotionBlurCameraVelocity`, `GammaControl` and the grading's `CopyRenderBuffer`,
  `ColorCorrection_BlndLut_Tex_Gen` and `Tonemap`. All are drawn as one full-screen triangle, so
  `draw` only looks at the bound pixel shader for 3-vertex draws. The 2D pass's vertex shaders are
  known by their source path (see "The 2D pass").
- **Command lists.** The game records a whole frame on its worker threads, finishes about 44
  command lists, and only then executes them on the immediate context in one burst, followed by
  Present (measured over 200 frames: never a finish after the first execute of a frame). What a
  module notes as a deferred context records (the upscaler's grading, FXAA pass and velocity
  texture, the ray tracing's inputs and camera, the point and spot lights, the timed passes) is kept
  by context in the module's `CommandListNotes` (`src/command_list_notes.hpp`), moved to the command
  list at `FinishCommandList` (ReShade's `execute_secondary_command_list` with the new list and the
  deferred context) and handed over once, as the immediate context is about to run the list (the
  same event, which fires before the real call).
  - Notes merge in the order the immediate context runs them; each module's `merge` says what later
    means for each note: flags add up, the latest texture, sky or sun wins, the point and spot
    lights and the timed passes append, the first camera stays.
  - A list a deferred context runs inside it (the same event with the context and the list) joins
    the context's notes after what it noted so far. The game is not known to do it: the log says so
    once if it does.
  - Notes that waited through three presents without being handed over expire at the fourth: a
    context never finished, a list never run. The diagnostic log counts them, in the upscaler's
    status line, the global illumination's (with its cameras), "Lights in ten seconds" and a
    "Costs:" line when there are any; normal play should have none.
- **Where DLSS runs.** Post processing starts its own command list: in all 126 F10 records (SDR and
  HDR, DLAA and upscaling, render sizes 1280x720 to 3840x2160) the list before it ends with a draw
  into the scene (particles, forward geometry), and it opens with exposure (a `CopyRenderBuffer` from
  the light target to a quarter size), then `CopyReductionX4` and the depth of field. Lens flares
  into the half-size layer may follow in lists of their own; the next list holds the half-size
  layer's composite, the LUT build, `Tonemap` and `Fxaa`; then come the UI's list and
  `GammaControl`'s. A list that records the LUT build, `Tonemap` or `Fxaa` holds the grading, and
  DLSS runs at the frame's first such execute, before the list. The FXAA hook always keeps that
  list (below).
- **FXAA skipped.** The `Fxaa` draw is recorded for its bindings (the scene target and the depth
  copy, which DLSS reads) and then skipped: FXAA would only blur DLSS's image. The frame is recorded
  before it executes, so the frame's own FXAA pass is known when its grading starts. The
  skip is decided while recording, so a frame DLSS cannot handle (a mode change) shows without
  anti-aliasing.
- **Frames and jitter.** A frame starts with the first main-view scene upload after the immediate
  context executed anything; all of its main-view uploads get that frame's jitter. The FXAA pass
  carries the frame it was recorded in, and DLSS runs only if that is still the latest frame and
  directly follows the last evaluated one (otherwise it falls back or resets).
- **Jitter.** At `unmap_buffer_region`, with the data still mapped, 480-byte constant buffers are
  checked by content (`camera.cpp`): a perspective `c4-c7` (`c7 = 0,0,1,0`), aspect matching
  `c22.xy`, `c28 = 0`. Those uploads get `c4.z += jx`, `c5.z += jy`, and `c28.xy = (jx, jy)` in NDC.
  Where `c0-c3` is P x (something affine), `c0 += jxÂ·c3` and `c1 += jyÂ·c3` as well (motion blur's
  pass keeps other matrices in `c8-c11` and is still jittered). Shadow views are orthographic and
  untouched. Halton(2, 3), 8 phases at DLAA; DLSS gets (jx, jy) in render pixels, x right, y down,
  confirmed with 4x jitter (only that sign is sharp). The upload whose `c0-c3` is `P x V` with `V`
  in `c8-c11` and the largest viewport (`c22.xy`) is the frame's camera, captured before the jitter;
  the first one with ties. Until 2026-10-26 the first won, and DLSS never ran in the intro: its mirror's
  reflection is a camera of its own, drawn first at 1080x608 ("the camera's viewport is not the FXAA
  pass's size"). A frame DLSS did not run
  on leaves the next unjittered, so menus and 3D views without FXAA never shake.
- **Motion vectors.** A compute shader before DLSS: camera motion from the depth copy (the FXAA
  pass's depth target, `R32_FLOAT_X8X24_TYPELESS` view; the G-buffer depth plus forward geometry)
  and one clip-to-previous-clip matrix, `prev P x V x inverse(cur P x V)`, built on the CPU in
  double, so the camera's absolute position cancels. The pixel's NDC has the jitter removed, so
  the vectors carry none. Where the engine's velocity mask is set, the motion is clamped to within
  half a quantisation step (64/255 px) of the engine's decoded velocity less this frame's jitter,
  unless the engine's value is saturated at 64 px: object motion at 8-bit precision, static parts
  of masked objects at full precision. Checked in game:
  zero on every frame with a still camera; the previous DLSS output warped by the vectors aligns
  with the current one at offset 0 (searched in 1/8 px) on a pan; within 0.25 px of
  `MotionBlurCameraVelocity`'s output.
- **Camera cuts.** Reset when the camera moves more than 2 m, turns more than 25 degrees or
  changes P11 by more than 10% in one frame (gameplay stays far below: 2 m is 120 m/s at 60 fps).
  The title screen alternates between two cameras 1197.7 m apart with identical orientation
  every 2 to 5 frames, so it resets that often there; gameplay showed none. In three launches
  this happened only in the title's first 15 seconds (about 40 resets), never later while the
  menu showed.
- **Evaluation.** In the add-on's own `ID3DDeviceContextState`: the inputs pass copies the colour
  (the scene target with the depth of field, through a view of FXAA's render target format:
  sRGB-encoded LDR, as the resolve tonemapped it, into `R8G8B8A8_UNORM`), depth (`R32_FLOAT`) and
  motion (`R16G16_FLOAT`); NGX evaluates through ReShade's wrapped immediate context with
  `DepthInverted | MVLowRes`, no `IsHDR`, MV scale 1 and a 1x1 exposure texture holding 1. NGX is
  only ever called on the immediate context. With the scene in float, as on every supported build
  since 2026-10-30, the colour is the scene's linear light before any tonemap or grading, in
  `R16G16B16A16_FLOAT`, and the feature has `IsHDR` (see "HDR").
- **Composite.** A full-screen draw writes the DLSS output with RCAS (AMD FidelityFX, MIT; 33% by
  default) and alpha 0: at DLAA over the scene target, through FXAA's view; when upscaling into the
  UI target (below). The grading reads only the colour and writes its own alpha (luminance, for
  FXAA). RCAS and the debug views therefore come before the grading.
- **Frame generation's hudless colour** is copied from the same target at the immediate context's
  next execute after the `Fxaa` list, once the grading has drawn and before the UI does.
- **Render size.** `render_scale.cpp` checks the build and the per-frame step's first bytes
  (`40 53 48 83 EC 20 48 8B D9 8B 89 98 01 00 00`) and detours it with MinHook. Before the step runs
  it writes the requested size to the wanted size and sets flag 2, so the engine rebuilds its targets
  itself, on its own thread, between frames. A wanted size the hook did not write is the engine's own
  choice (start-up, a display change); it is restored when no size is requested (Off, DLAA). A
  request only applies while the display size matches the one it was planned for, and with flag 4
  set the step is left alone and corrected on the next frame. A mode change therefore costs one
  rebuild, like a resolution change, and Off renders at native resolution again from the next frame.
- **Plan.** At each present, for the upscaling modes: NGX's optimal render size for the output size
  and the mode (Custom: output x scale), rounded up to even as the engine rounds its own. The output
  size is the engine's chosen resolution when it has one; in borderless below the desktop resolution
  it is the game's resolution, not the swap chain's, and the game stretches the frame to the window.
  Only the mode, the custom scale and the output size make a new plan; the overlay applies the custom
  scale and the texture bias when their sliders are released, so a drag does not rebuild the
  targets every frame. The feature is created for render -> output with the mode's quality value.
  Jitter phases follow the ratio, `ceil(8 x (output / render)^2)` (32 at Performance).
- **The UI at the output size** (`ui_redirect.cpp`). While the engine's targets are smaller than
  the swap chain, the add-on keeps a target in the scene's format (`B8G8R8A8_TYPELESS`, float with
  HDR) at the output size, a second one for copies, and a `D24_UNORM_S8_UINT` depth-stencil:
  - Before the first command list that draws on it runs, it is filled: DLSS composites into it, or
    when DLSS did not run this frame (menus without a 3D view, loading screens, fallbacks) the
    render-size scene target is stretched into it bilinearly, as `GammaControl` would have. The
    grading and the UI never draw over a stale frame. A 2D draw on the immediate context, which runs
    no command list, fills it first itself.
  - The fill hangs on the command lists' notes. At each present, a frame whose `GammaControl` read
    the target before anything filled it is counted (`UiFillWatch`); three in a row give the target
    up until the output size changes, and the game draws its UI at the render size and stretches the
    frame itself, as in exclusive fullscreen. Issue #188 (the UI over black, borderless at 1920x1080
    in a 2048x1152 window) looks like such frames, but was never reproduced here, on 2.0.0 or later,
    and its cause is not known. `diagnostic skip_ui_fill 1` makes the watched fault (2026-11-30: the
    log says so after three frames, and the frame shows the game's image).
  - The grading's full-size draws go to it too, whoever draws them (the game, or HDR's grading).
    Their render target is swapped, without the depth-stencil; viewports and scissors are scaled by
    output / render; slot b0 gets a copy of the game's `cPSSystem`, made on the context before each
    draw, with `m_renderInfo` and `m_renderBuffer` at the output size (partial copies, as for
    `cPSScene` below); the game's bindings come back after. The shaders address their inputs by
    texture coordinate (`CopyRenderBuffer` from the clip position through `cPSObject` c12, `Tonemap`
    at `SV_Position x m_renderBuffer.zw`), so smaller inputs still line up.
  - In every F10 record the only `CopyRenderBuffer` draws into a render-size target are the depth of
    field's copy of the scene (its input has the render size; it stays, before DLSS), the
    half-size layer's composite over the scene (lens flares) and, with motion blur on, the blur's
    composite: those two go to the output target.
  - The motion blur gathers at half the output size from DLSS's image, as it does at half the render
    size without upscaling (frame 141835, 1920x1080 to 3840x2160, before this: it gathered at 960x540
    from the jittered scene before DLSS, and its composite stretched that four times over the
    output, pixelated). Two more targets at half the output size stand in for the game's two, in the
    scene's format: the game's are 8-bit, which clipped HDR highlights while the camera moved.
    Before the first `MotionBlurMcGuire` pass, the output target is halved bilinearly into the
    first, with the alpha of the game's own halved scene (the output target has the composite's
    alpha, which the blur would take for its own). Each pass then reads the add-on's target in place
    of the game's, writes the other, and keeps the game's `cPSSystem`, so the samples land as far
    away on screen; the composite reads the last one. The game's targets are matched by address on
    the recording thread, within the frame being recorded.
  - The blur's velocity and depth (`MotionBlurBakeVelocityDepth`) are baked at half the output size
    too, into a third surface in the game's 8-bit format, and both passes read it at `t5` in place of
    the game's. With the game's bake at half the render size, each gather pixel took its depth and
    velocity tests from a bake pixel up to three times its width, and a moving character's
    silhouette stepped by it: 5-6 px at Ultra Performance and 2-3 px at Quality over 3840x2160, none
    at DLAA, where the two sizes match (issue #48). The bake reads no size of its own target (see
    "How Fox Engine renders", step 9), so it is drawn again with the game's constants, only its
    target, viewport and scissor changed. The tiles it reads stay at the render size: they are 32
    render pixels wide and read bilinearly by texture coordinate. The game's own bake still draws, so
    the passes fall back to it whenever the add-on's is missing.
  - With the scene in float the blur takes the same route without upscaling too (DLAA, or the
    upscaler off), as the game's two targets are 8-bit. They are the game's shared half-size scratch
    targets, which its SSAO draws into earlier in the frame (frame 141835, #491 to #496), so they
    are not made float where the game creates them. The first pass halves the scene the game's own
    halving `CopyRenderBuffer` read (the last copy on the thread whose target the pass reads), and
    the composite stays on the scene, reading the add-on's result at t0; the game's input goes back
    after the draw. The bake keeps the game's: it already has the gathers' size. The blur's surfaces
    are made apart from the other output-size targets, so this route makes only them: 41 MB at 4K
    (8 MB of it the bake's, unused here), where the full set would add 166 MB unused.
  - `Tonemap` (the grading): the output target is copied into the second target on the context, and
    the grading reads it (slot 0) and writes the output target. The graded image is stretched back
    into the render-size scene target, which the game copies next for its 2D filters (chromatic
    aberration, radial blur, water drops), and also copied into the output-size second target:
    redirected 2D filters sampling the game's render-size scene copy read that output-size copy
    instead, so the image under them keeps the upscaled detail.
  - A draw with a `Draw2D` vertex shader bound (tracked per context from `bind_pipeline`) into the
    render-size scene target is made by the add-on on the output target instead, with viewports and
    scissors scaled by output / render and its own `cPSSystem` (`c1` and `c2` at the output size)
    in slot b0, then the game's bindings are restored and the game's draw is skipped. Slot b2 gets
    a copy of the game's `cPSScene`, made on the context before each such draw, with
    `m_viewportSize.xy` copied over from a buffer holding the output size (a partial copy into a
    constant buffer, which Direct3D 11.1 drivers allow). A shader resource in slots 0 to 7 that
    holds the render-size scene format and size, other than the bound target, is replaced by the
    output-size copy while the draw runs; the game's bindings come back after it. Not with the upscaler
    off or the FXAA comparison on, which leave that copy unfilled. A clear of the
    scene target from such a context goes to the output target.
  - Only draws whose viewport covers the scene target are made there. As a save loads, the game
    builds the Mother Base emblem with `Draw2D` shaders in corners of the scene target (1024x1024,
    512x512 and 256x256 from 0,0, then 128x128 down to 8x8 in a row from 256,0) and reads it back
    into the BC3 texture the sortie prep shows. Made on the output target, the game read back an
    empty corner and the emblem was black at every mode until the next load (2026-11-04).
  - Every clear of a render-size depth-stencil also clears the output-size one, so the 2D pass's
    stencil masks work.
  - A `Draw2D` draw that tests depth, blending over, is made in two passes of its own
    (`compositeBehind`): into a float scratch layer, premultiplied; then over the
    target, through `shaders::CompositeBehind`. The sortie prep's emblem is the only such draw in
    the F10 records (frame 20182, #874: `Draw2D_Ui2_BL`, `greater_equal`, no depth write) and the
    one UI image the game hides behind the 3D view: without the scene's depth it passed everywhere
    and stood in front of Snake and the horse. The second pass reads the game's render-size
    depth-stencil, without the upscaler's jitter (the scene is drawn jittered) and without the
    one-pixel holes hair leaves in it (a dither pattern the image's upscaler fills and the depth
    keeps). Read nearest against the draw's depth, the emblem's edge changed with the jitter every
    frame, and nearest again over 2x2 closed the holes but grew every outline by a render pixel, a
    band of backdrop between a character and the emblem. So the pixel's coverage is measured
    instead: the depth is compared with the draw's at four places across the pixel, bilinearly, and
    the emblem is blended in by `1 - coverage`. Where the pixel is partly the character, the grey
    the upscaler mixed into it is replaced too: the backdrop is taken from nearby places nothing
    covers, and the emblem takes its place (`out = pixel + (1 - cover) * (emblem - alpha * backdrop)`).
    A depth-tested draw the composite cannot take, one that blends other than over (the training
    area's circles, additive, in Mother Base's records) or one with stencil, is drawn on the output
    target with the filled depth as before.
    Depth a redirected 2D draw writes stays on the output-size depth, so a later fill drops it;
    none writes depth in the records.
  - Without upscaling (DLAA), the game draws the emblem itself, against its own render-size depth
    and so against the jitter: the same two-pass draw is made in place on the scene target. Only for
    draws that test depth, leave stencil alone and blend over; the rest stay the game's own.
  - The composite's surfaces are made when first needed (the layer in `R16G16B16A16_FLOAT`, the
    backdrop in the target's format) and again when the target's size or format changes. The stretch
    that fills a depth-stencil with the scene's depth, `fillDepth` and `shaders::StretchDepth`, stays
    for a draw the composite cannot take: it writes `SV_Depth` through a full-screen triangle, with
    the stencil left alone.
  - `GammaControl` reads the output target's `_SRGB` view in place of the scene target.
  - When `GammaControl`'s viewport has its scene's size and the back buffer is larger (the exclusive
    fullscreen box), every `GammaControl` draw gets the viewport and scissor over the whole back
    buffer: the redirected one, frame generation's hudless one, the HDR one, and the game's own when
    the redirect declines, which then stretches the scene as it does windowed.
  - The window, swap chain and mouse are untouched; the engine never learns the output size differs.

  Checked in game: at 1920x1080 windowed, Performance (960x540) on the title menu and in free roam
  with the menu text and HUD at full resolution; at 3840x2160 borderless, Quality 2560x1440,
  Balanced 2228x1254, Performance 1920x1080 and Ultra Performance 1280x720, the HUD pixel for pixel
  the same in Performance and Ultra Performance.
  Modes switched at runtime many times: over 22,000 frames had 4 fallbacks, each the frame right
  after a mode change. With the 60 fps cap lifted, every mode ran at 93 to 96 fps at 4K: the game is
  CPU-limited there on an RTX 5080.
- **Texture LOD bias.** Material samplers get `log2(render / output)` plus the overlay's offset
  (-1 at Performance), through biased copies bound after the game's (`push_descriptors`), on every
  context, except for the 2D pass. The game creates 16 distinct samplers (logged in development):
  point, bilinear, trilinear and anisotropic in wrap and clamp variants, and two comparison
  samplers. The rule takes the mipmapped, non-point wrap or mirror samplers; screen-space passes
  use the clamped and point ones, and a bias would also move their explicit mip reads.
- **Motion blur.** DLSS needs the engine's velocity for characters, which the game draws only
  with its motion blur on. `motion_blur.cpp`
  checks the build and the first bytes of PreExec (`80 79 68 00 49 8B 80 70 05 00 00`) and Exec
  (`48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20`) and detours both with MinHook at `AddonInit`.
  While DLSS replaces FXAA (any DLSS mode, not the FXAA comparison) or **VB-SSGI** runs, PreExec runs
  the game's code and then sets the velocity bit, and Exec draws the blur only when the game's
  setting asks for it and the add-on's **Motion blur** toggle is on. So the velocity passes run
  every frame whatever the game's setting â€” VB-SSGI's temporal accumulation reprojects with the
  buffer they draw. Off and the comparison give both back to the game's setting from the next frame.
  When a check fails nothing is hooked and the game's setting stays in charge. `AddonUninit` removes
  all engine hooks with `MH_Uninitialize`. The blur runs after DLSS, at half the output size while
  upscaling (see "The UI at the output size").
  After PreExec, the add-on writes the amount that gives Exec's shutter ratio (see "Velocity without
  motion blur") the game's own times the **Strength**, from the same view's frame rate and shutter
  (`motion_blur::scaledAmount`). Above 100% it grows only up to Exec's cap. While frame generation
  runs the ratio is halved as well, as NVIDIA's DLSS-G guide asks: frame generation gets the blurred
  image, and each frame it shows covers half the motion. Checked with F10 records (the DLSS rows
  before the blur came back with the toggle):

  | Motion blur | Add-on | Velocity passes | Blur passes |
  | --- | --- | --- | --- |
  | Off | DLAA | yes | none |
  | Off | Off | none | none |
  | Low | DLAA, before the toggle | yes | none |
  | Low | Off, or the FXAA comparison | yes | tiles and both McGuire passes |
  | On | Performance at 4K, toggle on (frame 141835) | yes | tiles and both McGuire passes |

  With motion blur Off, the object motion debug view covers Snake standing and sprinting and the
  nearby trees; the ghosting of limbs moving toward the camera, seen without the hooks, is gone.
  The still-camera motion vectors stay zero, still-camera stability and a pan match the build
  without the hooks, and 10,000 frames had no fallback.
- **FXAA with post processing down.** `fxaa.cpp` checks the build and the first bytes of the FXAA
  plugin's Exec (`49 8B 80 70 05 00 00 8B 90 00 01 00 00`) and detours it with MinHook at
  `AddonInit`. While DLSS replaces FXAA, the detour keeps the view test and runs the filter without
  testing the post processing dword, so DLSS has its pass at every setting. Off and the comparison
  give the pass back to the game's setting from the next frame. Checked on the title menu with post
  processing Low and DLAA: DLSS ran on every frame (before DLSS moved ahead of post processing).
- **Bloom at low render sizes.** The bloom filter's Exec (`0x30C8A0`, slot in the vtable near `0x2120208`) reduces
  the scene to targets a quarter of the render size, then again into a fixed 246x138 corner of them, where
  `TonemapBrightpass`, `SSLensFlarePass1/2` and `blur_kawase` work; its last copy stretches the corner back
  over the target. Below 984x552 the corner is larger than the target: it is cut off, and the last copy's
  clamped sampling smears its edge over the right and bottom of the screen. `bloom_area.cpp` detours Exec and, when the
  render size changes, writes the area that fits into the viewport's immediates (`0x30D095`, `0x30D0A5`) and the
  constants made from it (`0x2120308`, `0x2120320`). Nothing else reads those but a start-up initialiser (`0x2028B88`,
  the 69), done before the first frame. The blur's step is in the target's pixels, so bloom in a smaller area is
  proportionally wider.
- **Fallbacks.** Missing or mismatched FXAA bindings, sizes that differ, a frame recorded out of
  step, no FXAA pass, no plan yet or a render size the engine has not reached yet after a mode
  change leave the frame without DLSS and without FXAA (stretched into the UI target when
  upscaling, where the grading still draws), and log the reason once. An exception or NGX error
  stops DLSS until a mode is chosen again; the engine then renders at native resolution. A size
  change recreates the feature and textures.

Not handled:

- The skin subsurface-scattering filter gets no jitter offset (see "Jitter"). Its shaders only use
  the offset for the view direction of a pixel, which the jitter (at most half a pixel) turns by
  about 0.01 degrees, so it is left alone.
- Heat haze (`Primitive_TppHeatHaze`, `hazeMirage*`), particles, and grass and bushes moving in the
  wind have no motion vectors. None was seen to ghost in the tested scenes; a DLSS
  bias-current-colour mask drawn with the same vertex shaders would be the fix if one does.
- The title screen's resets (see "Camera cuts"): only in its first 15 seconds, so left alone.
- Bloom and the lens flares start from the scene before DLSS, jitter included; at a quarter of its
  size it averages out.
- The motion blur's velocity and depth exist only at the render size, and its bake point-samples
  them. A moving silhouette therefore still steps by a render pixel where that is wider than the
  gather's two output pixels: at Ultra Performance over 3840x2160, by 2 and 4 px in turn, as the
  gather's 2 px pixels fall on the render's 3 px ones (3 px on average). Sampling them bilinearly
  would not help: it would blend a character's depth and velocity with the background's into values
  that belong to neither.

## Frame generation

DLSS Frame Generation runs through NVIDIA Streamline, which supports Direct3D 12 and Vulkan only,
so the game presents through Direct3D 12 by the route of the Days Gone add-on (1.7.1). With
`frame_generation` set to `2x` to `6x` or `dynamic` in `PhantomFX.ini`, it starts with the game;
changing the multiplier, or turning generation off, applies at once. With it off at start-up none
of this is installed and the game presents as in 1.0.0.

- **Swap chain.** The game makes its swap chain on its render thread with
  `IDXGIFactory::CreateSwapChain` (`R8G8B8A8_UNORM_SRGB`, `DISCARD`, 3 buffers, `ALLOW_MODE_SWITCH`,
  first 1024x576, then `SetFullscreenState(FALSE)` and `ResizeBuffers` to the configured size).
  ReShade loads the add-on inside `D3D11CreateDevice`, before that; the add-on then detours DXGI's
  own `CreateSwapChain` (factory slot 10) behind ReShade's factory proxy. The function is read
  from the table entry in `dxgi.dll`'s file and relocated, since some setups replace the entry in
  memory. The game's swap chain becomes a stand-in (`src/features/frame_generation/presenter.cpp`)
  whose back buffer is a texture in the game's format that Direct3D 11 shares with Direct3D 12. A
  native Direct3D 12 device
  on the same GPU makes its queue and the real flip-model swap chain through Streamline's proxies,
  so Streamline owns presentation. Flip model takes no sRGB formats, so the real swap chain is
  `R8G8B8A8_UNORM` in plain SDR (`R10G10B10A2_UNORM` with HDR output or switching); the copy moves the same bits. Each present signals a shared fence after the
  game's frame; Direct3D 12 copies the back buffer into the swap chain's current one, and Direct3D
  11 waits for the copy before the next frame draws into the same texture. Calls that do not
  concern the back buffer pass on to the real swap chain, and the stand-in reports the game's own
  present count. When Streamline does not start (an unsupported GPU, missing files), the game keeps
  its own swap chain. The add-on module is pinned while the stand-in can exist.
- **ReShade.** ReShade wraps the stand-in as the game's swap chain: its overlay and effects draw
  into the back buffer before the copy, and add-ons get Direct3D 11 events as without frame
  generation. RenoDX's DLSS 5 add-on kept finding the game's DLSS with frame generation on.
- **Hudless colour.** Frame generation finds the HUD where its hudless colour differs from the
  back buffer, and `GammaControl` changes every pixel on its way to the back buffer (it applies the
  brightness setting), so the hudless colour goes through `GammaControl` too. After DLSS's composite,
  its image (the scene target at DLAA, the UI target when upscaling; both `B8G8R8A8_TYPELESS` at
  the output size) is copied into a source texture before the UI draws over it. Where a context
  records `GammaControl`, the add-on records the same draw once more, with the game's constants and
  sampler, from the source's sRGB view into a shared `R8G8B8A8_TYPELESS` texture through an
  `R8G8B8A8_UNORM_SRGB` view, the back buffer's bits. Streamline is told it is `R8G8B8A8_UNORM`
  (`hudLessBufferFormat`), as the real swap chain holds them. The hudless colour counts only when
  the command list that drew it executed after DLSS ran in the same frame. The 2D camera filters
  (blood and water on the screen, radial blur) draw with the HUD, so they count as HUD.
- **Inputs.** DLSS's render-size depth (`R32_FLOAT`, reversed-Z) and motion (`R16G16_FLOAT`, render
  pixels, without the jitter) are created shared while the game presents through Direct3D 12. Each
  present tags them and the hudless colour through Direct3D 12 as `eOnlyValidNow`, so Streamline
  copies them in the command list that copies the back buffer, before Direct3D 11 reuses them. A
  frame without DLSS (Off, menus without a 3D view, loading screens, a fallback) turns generation
  off until DLSS runs again; the history resets with DLSS's.
- **Camera.** From the main view captured before the jitter (`camera::streamlineCamera`).
  Streamline takes row vectors and a view space with x right, y up and z forward; Fox's view
  mirrors x (P00 < 0), so the mirror moves into the view: `cameraViewToClip` is P with its first
  column negated, transposed; right is the view's row 0 negated, up row 1, forward row 2; the
  position is `m_eyepos`, near and far `m_viewportSize.zw`, the field of view from P11.
  `clipToPrevClip` is the motion pass's `prev P x V x inverse(cur P x V)`, transposed.
- **Reflex.** Frame generation paces its frames with Reflex, whose markers must carry one frame
  number on every thread. The main loop runs on the game's main thread: its frame start
  (`0x7F840`) steps game time and increments the frame count at the loop object's `+0x150` (copied
  to `0x2C6C7BC`), the update follows, and its frame end (`0x7FDB0`) ends in the frame wait. The
  loop thread itself makes the frame's first main-view upload, about 4 ms before the frame end; a
  worker thread executes the frame, DLSS included, during the next loop frame, and the render thread
  presents it right after. Traced in game: the frame recorded during loop frame N was evaluated and
  presented as N, every frame. `src/game_loop.cpp` checks both functions' first bytes
  (`40 53 56 57 48 83 EC 60 48 C7 44 24 20 FE FF FF FF` and
  `48 83 EC 28 C7 81 A8 00 00 00 00 00 00 00`) and detours them with MinHook: before the frame
  start, Reflex sleeps and marks the simulation start of count + 1; before the frame end, the
  simulation end and the render submit start. The frame's first main-view upload takes the loop's
  count, which the evaluation, the tags and the present markers carry. When a check fails nothing
  is hooked and the present marks the next frame's sleep and simulation.
- **Frame rate.** The Reflex sleep at the frame start is separate from the game's frame wait at the
  end: with `framerate_control` `Auto` the wait still holds 60 fps, and Reflex sleeps only while the
  GPU is behind. **Unlock frame
  rate** works as without frame generation. Dynamic chooses the multiplier for the display's
  refresh rate and Reflex then holds the rendered frame rate below it: on a 144 Hz display it
  rendered 47 fps at 3x, 141 presented.

Checked in game at 3840x2160 borderless on an RTX 5080, with RenoDX's DLSS 5 add-on loaded:
the stand-in made the Direct3D 12 swap chain and followed the game's resize; DLSS ran with frame
generation in DLAA and Quality, through mode and preset changes (each rebuild one "frame rate over
100 ms" warning in `sl.log`), at 2x and Dynamic (3x); the overlay and ReShade's frame counter drew
into the frames; the game released the swap chain cleanly at exit.

## FSR upscaling

With `upscaler=fsr` in `PhantomFX.ini` AMD FSR takes DLSS's place after the FXAA pass, with the
same inputs, composite and sharpening. AMD's runtime picks the version: FSR 4 on Radeon RX 7000 and
9000, FSR 3.1 on other GPUs; the overlay's status line shows it. The port follows the Days Gone
add-on (1.7.1). FSR runs on Direct3D 12 only.

- **Interop.** The colour, depth, motion and output textures are created shared while FSR is chosen.
  A native Direct3D 12 device on the game's GPU opens them
  (`src/features/upscaling/fsr_upscaler.cpp`, on `d3d12_host::Host`, which Ray Reconstruction shares); Direct3D 11 signals a shared fence and flushes after the inputs pass, Direct3D 12 runs FSR on its own queue,
  and Direct3D 11 waits on the GPU before the composite reads the output.
- **Colour.** FSR is made for linear colour, so the inputs pass decodes the sRGB-encoded image into
  `R16G16B16A16_FLOAT`, the game's 8-bit LDR one too, and the composite encodes FSR's output again,
  as for DLSS in its HDR mode. With the scene in float FSR runs in its HDR mode.
- **Camera.** Reversed-Z with a finite far plane (`FFX_UPSCALE_ENABLE_DEPTH_INVERTED`, not
  infinite); near and far from `m_viewportSize.zw`, the vertical field of view from P11, metres.
  Motion vectors and jitter are DLSS's: render pixels, motion toward the previous frame without the
  jitter, jitter with y down. FSR's transparency-and-composition mask, and DLSS's bias-current-colour mask, take the
  forward surfaces' history mask (`forward_surfaces::upscalerGuides`): 1 on water and the sea, the cover on glass.
- **Modes.** AMD's ratios: Quality 1.5x, Balanced 1.7x, Performance 2x, Ultra Performance 3x, and
  Native AA in place of DLAA. The FSR context is made for the render and output sizes and HDR; a new
  one starts a new history. The upscaler not chosen frees its memory, and both do with upscaling off.

## XeSS upscaling

With `upscaler=xess` in `PhantomFX.ini` Intel XeSS Super Resolution takes DLSS's place, on the route FSR takes
(`src/features/upscaling/xess_upscaler.cpp`): the same shared textures, inputs, composite and sharpening.
`libxess.dll` also offers Direct3D 11, but in a separate library for Intel GPUs only, so Direct3D 12 is used on
every GPU. The DLL needs the Visual C++ Redistributable.

- **Colour.** Linear, as for FSR. With the game's 8-bit scene XeSS gets `XESS_INIT_FLAG_LDR_INPUT_COLOR`; the exposure is 1.
- **Camera and motion.** Reversed depth (`XESS_INIT_FLAG_INVERTED_DEPTH`); motion and jitter as for DLSS and FSR.
- **History mask.** The forward surfaces' mask is XeSS's responsive pixel mask, which it clamps at 0.8. XeSS
  takes a mask on every frame or none, so frames without one get an empty texture.
- **Modes.** Intel's ratios: Quality 1.7x, Balanced 2x, Performance 2.3x, Ultra Performance 3x, and Native AA.
  Custom stops at 3x. The quality setting follows the sizes (`upscaler::xessQuality`); XeSS is initialised again
  when it, the output size or HDR changes.

## FSR frame generation

With `frame_generation=fsr` the presenter makes AMD's frame generation swap chain in place of
Streamline's proxy, on the same stand-in route; Streamline is not loaded and there is no Reflex. It
works with either upscaler, and switching between DLSS and FSR frame generation takes a restart.

- **Queue.** AMD's swap chain paces the frames and generates on the queue it presents from, so the
  presenter gives it the copy queue: the copy, the hudless copy and FSR's preparation of depth and
  motion come first on that queue, and Direct3D 11's next frame still waits only for the copy.
- **Inputs.** The same as DLSS Frame Generation's: the upscaler's depth and motion, the hudless
  colour drawn through `GammaControl`, and the camera from `camera::streamlineCamera` (position and
  axes in the world, near and far, field of view). FSR generates at present, after Direct3D 11 may
  have drawn the next frame's hudless colour, so it reads a Direct3D 12 copy, made
  `R8G8B8A8_UNORM` from the typeless SDR texture (`R10G10B10A2_UNORM` with HDR or HDR switching).
- **Frames.** Each frame configures generation with the game loop's frame number, which must rise by
  one; a gap resets it. Frames without upscaling turn generation off. The generation context follows
  the back buffer's size, format and HDR, and is made again after a resize.

## Ray Reconstruction

With **Ray Reconstruction** (`ray_reconstruction=1`, under the upscaler, DLSS only, shown while a
ray-traced effect is on) NVIDIA's DLSS Ray Reconstruction takes DLSS's place: one model that denoises the ray-traced light and upscales, as NVIDIA's
DLSS-RR Integration Guide (DLSS SDK 310.9.1) describes it. It runs for a frame when it is asked for, the
scene is float (see "HDR"), NGX says this PC runs it, and the ray-traced scene's kick made its guides
that frame, so with the global illumination, the ray-traced shadows or the ray-traced lights on;
otherwise DLSS runs, and the upscaler's status line says why.

- **On Direct3D 12** (`src/features/upscaling/ray_reconstruction.cpp`). NGX's Direct3D 11 path for it
  crashed on its first evaluation, inside NVIDIA's code, in both the SDK's 310.9.1 and the driver's
  310.9.16 (2026-10-30): `NGXCubinD3D11::MarkBufferResourceAsAccessWrittenD3D11` (its
  `ngx_cubin_d3d11.cpp`, line 950) reads a dispatch's list of written resources, which only a later
  virtual call sets, through a null pointer (an access violation reading `0x34`). Neither the camera's
  matrices nor another add-on following NGX made a difference. So, as FSR, it runs on a native Direct3D 12
  device on the game's GPU: the upscaler's colour, depth, motion and output and the guides are shared
  textures, Direct3D 12 waits on a shared fence for Direct3D 11's inputs and Direct3D 11 for its output.
  The colour is the float scene's linear light (`IsHDR`), the depth the hardware's (reversed-Z), the
  motion per render pixel; the preset `ray_reconstruction_preset` (Default, F, E or D, NGX's values, for
  every quality mode, as DLSS's preset); world-to-view and view-to-clip matrices for row vectors
  (`camera::StreamlineCamera`), which Streamline always passes; at least 32 jitter phases, as the guide
  asks. Turning it off releases the feature and keeps NGX: shutting NGX down on Direct3D 12 broke frame
  generation's feature on the presenter's device (Streamline: "NGX evaluate feature failed 0xbad00004"
  from that moment). Ray Reconstruction and DLSS each keep their own history, so the one taking over
  from the other starts over. Where it cannot start, or fails, DLSS runs in its place from that frame for
  the session; the release ships NVIDIA's release `nvngx_dlssd.dll` beside the add-on.
- **Guides** (`GuideSource` in `ray_tracing.cpp`, at the kick, from the G-buffer at the render size): the
  world-space normal with the roughness (the specular target's `x`) in `w`, `R16G16B16A16_FLOAT`, NGX's
  packed roughness; the diffuse albedo, linear, `R8G8B8A8_UNORM`; the specular albedo, `R16G16B16A16_FLOAT`
  (a few hundredths, too small for 8 bits), as the game weights its sky reflection (`SKY_REFLECTION`): the
  material table's colour (`g_MaterialTexture` row 0.25) times the specular target's intensity `y`, times
  the Fresnel table `g_lut1` at the view angle for the material's F0 (row 0.75) or the sun pass's least F0
  (`cPSLight` `c2.z`, 0.21 on Mother Base's deck, 0 in the helicopter; the frame before's), times half of
  1 minus the roughness. The game's materials are tuned to that weighting: with a physical one (NVIDIA's
  `EnvBRDFApprox2`), Snake's red arm (an 11% white specular of roughness 0.59) reflected 3 to 4 times as
  much and the sky's light turned it grey. The game then scales its sky reflection by `max(shadow, c2.x)`
  times `c2.y`, which the guide leaves out: `c2.x` was 1, and `c2.y` (0.36 to 0.49) drifts with the time
  of day, a scale for the sky map rather than for the material. Where the sky is: no normal or roughness,
  albedo 0.5, no specular albedo. The sun pass's `t9` and `t10` give the tables
  (`indirect_light_pass::materialTables`).
- **The painted reflections** (`view_reflection.*`, `guides.cs.hlsl`). The game's `*_vr` G-buffer shaders ("view
  reflection": bare metal, and variants for paint, skin and eyes, 49 pixel shaders) blend a cube map (`t11`, 256 x 256,
  the same hillside everywhere) into the albedo. From the disassembly of `fox3ddf_blin_vr_ps` and eleven others (2026-12-23), with
  `s` the SRM's red, `b` its blue, `v` the material table's row 0.75 `z` and `k = b + (1 - b) v`: the base colour is
  dimmed by `1 - (s + (1 - s) v) v k`, and the cube map, at mip `5 (1 - b)`, is added times `s v k`, `F0 k` and the table's
  colour. The normal target's alpha holds `b`. While the reflections are traced those draws leave `t11` unbound, and the
  guides add that weight to the specular albedo, and interpolate the normals' `w` roughness from the G-buffer's towards
  the sharper roughness whose lobe is as wide as a texel of that mip (0.06 to 0.31), in proportion to the painted part's
  share of the total reflectance; the interpolated roughness can therefore exceed 0.31 when the G-buffer's is larger. The
  lamps and the game's reflection blend keep the G-buffer's roughness, from the lobe guide's `w` and the specular albedo's
  alpha. A lamp's cover (`*lightcover*_vr`) keeps its cube map, which is also the inside of its lamp. A Path-traced hit
  that takes its material (a glossy surface's first hit and its later bounces, not the matte hits of rough surfaces or
  Ray-traced quality's cached first hit) carries the same painted weight from the material table's row 0.75 `z` (in
  the guides' material alpha) and the SRM's blue sharpness: a shiny material seen inside a reflection reflects as
  strongly as itself, while its own direct light stays the base material's.
- **Depth of field guide.** Ray Reconstruction runs after the game's depth of field, which blurs the
  noisy light into spots, and NVIDIA's guide asks for its guide then: `luminance(after - before)`, with
  luminance `(r + 2g + b) / 4`, `R16_FLOAT` at the render size, 0 where nothing was blurred. On a frame
  `DOF_ScatterCompositeFinal` drew (noted at its recording, `Recorded::dofFrame`), the upscaler's input
  pass makes it from the scene and the float copy the composite drew over (`hdr::sceneBeforeDof`), both
  decoded to linear light. Preset D cannot take it, so it gets none.
- **Noisy light for it** (`kick_traces::KickTraces::isForReconstruction`, `GIFrameConstants::reconstruction`).
  Ray Reconstruction asks for samples apart at every render pixel, without other denoisers. While it
  denoised the frame before (the upscaler counts its frames, `ray_tracing::reconstructed`), the kick
  leaves the light and the shadows to it: the global illumination takes a sample a render pixel, one ray
  (two on foliage) whatever the **Ray count** setting, its grid the render size, without NRD (not even made) or
  `PrepareGuides`, and `CompositeLight` passes each render pixel's own rays' light on (`PerRenderPixel` in
  `gi_light.hlsl`), without the foliage memory, whose light is other pixels' and frames'; the sun's shadow is each pixel's rays as they found the sun (`TraceSunShadows` for one ray or
  `TraceSunShadowsMulti` for two or four writes the output, the denoiser is left out and starts over after); the lights' shadows are each pixel's rays'
  share (`TraceLocalLightShadows` writes the output, the filter is left out), their starts white noise in
  place of the interleaved gradient noise, which is a pattern across the screen. A frame it left to DLSS, or
  none, turns the denoisers back on for the next. The global illumination's light is made again when its
  grid changes. Its denoiser's debug views are off meanwhile. Measured on a 2560x1440 render (a base,
  2026-10-30): the light 2.1 ms with NRD at half size, 1.8 ms a render pixel; the sun's shadows 2.8 to
  3.4 ms with the denoiser, 1.4 ms without.

## Ray-traced reflections and direct lighting

Two lighting effects trace the scene's reflections and direct light while the global illumination runs.
**Reflections** (`ray_traced_reflections=1`, under lighting, `Effect::RayTracedReflections`) traces the
reflections, with its own switch like the other ray-traced effects; **Sun and lamp light** is one item under
**Ray traced** with one choice (`Off / Shadows only / Traced light`), shared by three features
(`FeatureInfo::menuId = SunAndLampMenuId`): **Shadows only** turns on the sun's and the lamps' traced shadows
(`ray_traced_shadows`, `ray_traced_lights`), which can each be unticked, and **Traced light** (`direct_lighting=1`,
`Effect::DirectLighting`) traces the sun and every point and spot light in place of their shaders and replaces both shadow effects while on. Both
build on the global illumination (`FeatureInfo::needs`: without it the plan has them `Lacking`, and their
budget lines say what they need). **Reflections** has two qualities: **Ray-traced** (`reflections_mode=ray_traced`, the
default, `g_Frame.rayCounts.w = 0`) casts one reflection ray a pixel and shades its hit from the bounce light's cache,
its own glow or the sky, tracing further only at a hit the cache has nothing for, and independent of Direct lighting, Self-lit surfaces, Steady
rough reflections and Ray Reconstruction; **Path-traced** (`reflections_mode=path_traced`, `rayCounts.w = 1`) keeps
the multi-bounce path below, for reflections in reflections and bounced light inside them. Reflection rays still
averages 1, 2 or 4 of them a pixel in either. Both trace the same with or without DLSS Ray Reconstruction; only the
denoiser changes. With it, it denoises them. Without it, NRD does (`passes/ray_tracing/radiance_denoiser.*`), an instance
for each on guides they share (`PrepareDenoiseGuides`). An instance stays while its effect runs, whether or not a
frame has something for it, and a gap restarts its history alone. RELAX's specular SH denoiser takes the reflections,
without the specular albedo it would blur (`PrepareReflectionDenoise`): `TraceReflections` leaves it off when the
denoiser runs, and `ApplyReflectionDenoise` multiplies it back. The reflection map goes with them: the map is the same
rays' light, less of it, so the SH's second texture, which the denoiser filters by the same weights, holds how much it
blends, that times its travel and that times its light's luminance, and its colour is the reflections' unfiltered-by-albedo
light, which keeps every channel. Where a blur mixes sky and hits, the map takes the mix's tint. Until 2026-12-29 the map had a
second denoiser of its own. Left out of the denoiser, the share stayed a coin toss a pixel and counted the rays that
got away twice. RELAX's diffuse SH denoiser takes the lamps' diffuse light with where it comes from (`TraceLampLight`
packs it). `TraceLampLight` also leaves every lamp's own specular light without shadows, so without noise, and
`ApplyLampDenoise` keeps as much of it as the shadows left of the diffuse light. The unshadowed light stays before
exposure in the half-float intermediate, the exposure applied after the shadows' share so a bright lamp's highlight
cannot overflow it; past the denoiser's range the shadowed specular stays instead. Until 2026-12-23 it drew one
highlight from the light's mean direction instead, which put bright lines where two lamps are as strong as each other.
The sun's shadow keeps NRD SIGMA. Glass, mirrors and the
rivers' reflections trace with or without Ray Reconstruction too: without it their signal runs its own RELAX specular
denoiser, an instance made once the first of them is drawn, denoising from the frame after (`radiance_denoiser::Signal::Surfaces`), with guides from the surfaces' depth and normals (`PrepareSurfaceReflectionDenoise` /
`ApplySurfaceReflectionDenoise`). The frames Ray Reconstruction denoised before take its noisy path
(`kick_traces::KickTraces::isForReconstruction`, `ray_tracing::isForReconstruction`), while
`isDirectLighting` and `isReflecting` run whether or not it is on. Primary visibility stays the G-buffer, as
in Cyberpunk 2077's path tracing. An old `path_tracing=1` switch turns both on.

Traced light does what the ray-traced shadows and lights do, with rays of its own, so it replaces them in
the plan while its switch and the global illumination's are on, and with them what they replace (soft
shadows, sun contact shadows, the lamps' contact and soft shadows): replacers chain, and the farthest along
that is on takes the place (`EffectPlan::replacers`). The sun size and the flashlight brightness show in its
item too. Without those switches the hybrid stays: the game's reflections and light shaders, with the
ray-traced shadows and lights where they are on (and the reflections where their switch is on). While Traced
light lacks the global illumination, the shadows' switches stay on and they run in its place, and the item says
so in Traced light's message.

The menu draws Sun and lamp light as one item and `menu_budget.cpp` merges the three effects into one budget line
(`sunAndLampLight`): the line holds the choice with `itemChoice()` instead of a switch, and its state is Traced
light's when chosen, else the shadows'. `sunAndLampLightOf()` and `applySunAndLampLight()` in
`phantom_fx_settings.cpp` map between the choice and the three switches.

- **Reflections** (`TraceReflections`, `src/features/ray_traced_reflections/shaders/reflections.hlsl`): `g_Frame.rayCounts.y`
  rays a render pixel (**Reflection rays**, 1, 2 or 4, one by default) along a reflection the surface's roughness spreads (GGX's visible normals, Heitz 2018, roughness squared,
  from Ray Reconstruction's normal guide), averaged, whose alpha test reads cut-outs at the ray's cone, spread by the roughness
  as its hits' textures are (`PixelCone`). In **Ray-traced** quality (`reflections_mode=ray_traced`, the default,
  `g_Frame.rayCounts.w = 0`) each ray stops at its first hit: a self-lit mesh gives its glow (`HitMaterialOf`), any other
  hit takes the light cache's light (`CachedLight`), and a ray that gets away takes the sky (`SkySeen`). A hit the cache
  has nothing for is shaded matte, as a rough surface's below, with its shadow rays and diffuse ray: left dark, a hit
  nearer than a cell is wide was black for good, where things touch. It reads neither **Steady rough reflections** nor
  Direct lighting's self-lit switch or Ray Reconstruction. In **Path-traced** quality (`reflections_mode=path_traced`,
  `rayCounts.w = 1`) the path below runs: on a surface of roughness 0.5 and up (`RoughSurface`), most of what
  the game draws, a reflection is a faint blur: the ray looks as far as the global illumination's diffuse rays
  (`LightRayReach`, 100 m with **Short rays**) and takes the sky past it, and its hit takes the light cache's light for
  its place (`CachedLight`), one ray a pixel; where no ray has lit that cell yet, at a self-lit mesh, and nearer than the cell is wide, it is
  shaded as below, but matte (`isMatte`, as the diffuse rays shade their hits): no specular light or normal map, the
  sun's ray left out by chance in dim light (`SunRayChance`), and the diffuse lobe's ray only, as the blur shows none of
  the rest (unless **Steady rough reflections**, `tracesRoughHits`, `reconstruction.w = 1`, traces its hits' light). A cell is a tile deep along the ray's main axis, a metre at a room's distance, through a wall:
  until 2026-11-06 the rays from a dark room's wall beside a pipe 2 cm off it read the cell at the pipe's back, which
  held light the pipe lit afresh had none of, and drew a pale line along it at 4 to 10 times the wall's light, and
  dotted white blobs on a box (a debug case: recorded in 7 sessions the line lit 199 to 400 of 400 rows,
  in 4 with the rule none). The reflections cost 0.08 ms more there at 4K (1.63 to 1.71 ms). On a glossy
  surface the hit has its material (see "Hits" below) and takes the sun, a light and a self-lit mesh afresh, each
  diffuse by its albedo. The sun and the light are specular by GGX too; a self-lit mesh's specular light is the
  specular ray that meets it. One of its lobes then goes on, chosen by what each reflects: the
  specular one, on a glossy hit, by GGX's visible normals again, so a reflection holds reflections, up to three
  specular rays a path (`SpecularRays`), or the diffuse one, whose ray ends the path at the sky's light or the
  light cache as the global illumination's rays do. A ray that gets away takes the
  sky the game draws (see "The sky" below), as the disc of the sun stays the sun's specular. Its light times the
  specular albedo guide and the exposure goes to the resolve, which scales it by the menu's **Reflections**
  strength (`path_traced_reflections`, 1 by default) and adds it to the game's specular light
  (`reflections::addReflections`), and its hit distance to Ray Reconstruction (`pInSpecularHitDistance`,
  65504 where it got away), which moves the reflections with what they reflect. The game's sky reflections
  make way: the sun pass leaves its own out (`SKY_REFLECTION 0`), traced light's too, which keeps it while reflections
  are off (`sun_light_path_traced*_sky.ps.hlsl`); indoors the sky's specular pass
  (`SunLight_ES`) is skipped, and in rain the rain filter's on wet surfaces goes (below). With the sun pass's
  shaders unavailable its sky reflection stays (the budget line says so).
- **The game's reflection blend, from the rays.** The game's reflection of what is around a surface is not a
  material's reflectance but a look of its own: `LocalReflectionTPP` and `LocalReflectionAddBuffer` give
  `scene x (1 - w) + w x I x S x F x (1 - t) x hit`, with `I` the specular intensity, `S` the pass's strength
  (`cPSObject` `c12.x`), `F = R + (1 - R)(1 - NV)`, `R = (1 - roughness)^4` whatever the material's F0, and
  `w = I x S x (1 - t) x` the fades: the surface's distance (gone at 100 m) and the ray turning towards the eye
  (gone at -0.5 towards it), `t` being how far across the screen the march went against its reach (`c12.z / 2`),
  all times the fog to the 8th. On the sortie screen's floor (roughness 0.6, F0 0.1, seen at NV about 0.2, frames of
  2026-10-30) `w` reaches 0.6 to 0.9 and `F` is 0.8, where GGX reflects 0.13 and the sky reflection's weight, which
  `Reflection` carries, is 0.1: at that weight alone such floors lost the reflection of what stands on them. So the
  blend stays, with the rays as its source. `TraceReflections` writes each hit into a map like the game's
  (`g_ReflectionMap`, `ray_tracing::reflectionMap`: the light by `F`, capped at 4, and the fades; nothing on the sea,
  which keeps water's reflectance, rougher than 0.9 or below an `F` of 0.1, as the game's mask) and the ray's way
  across the screen (alpha of `Reflection`). `ReflectionBlend`, drawn for `LocalReflectionAddBuffer`, fades them by
  `t` and the fog (`FogAt`), and takes the menu's **Reflections** strength. A ray lacks the screen-space march's
  limits: what is off-screen or hidden reflects too, without a fade at the screen's edges. A hit behind the eye gives
  the blend nothing. Only where a surface was drawn in front of the G-buffer's, water, which the G-buffer
  and so the rays lack, does the blend keep the screen-space map: where the depth the reflections' mask read
  (`LocalReflectionMask`, `2d9cb6c5e467cff5e9c6401b4aafebb7`, `t0`) is nearer than the G-buffer's as the kick packed
  it (`ray_tracing::surfaceDepth`). Glass there leaves it out (`forward_surfaces::surfaceWeights`): that map is the surface's behind
  the glass.
- **Glass and mirrors** (`glass.*`, `TraceSurfaceReflections`). The game's glass has no reflection of its surroundings.
  `fox3dfw_glass*` (disassembly and frames of 2026-10-31) sample a cube map, `t2`, or the common one, `t11`, 128 x 128,
  and draw `(ambient + diffuse) x lerp(R, lerp(GlassColor, R, F), GlassColor.a) + specular`, with `R` the cube map by
  `ReflectionColor` (by the colour of `t0` in the `_color` variants), premultiplied by `alpha = cover x F x` the
  vertex's alpha, `cover` being `t0.x` or, in those variants, `t0.a`. `F` is Schlick's from the material table's F0, but
  glass's rows have an F0 of 0.58 to 0.95 (rows 54, 154, 158: 0.88), so it hardly varies with the angle: how much
  a pane reflects is its texture's. The windows measured have `GlassColor` (1, 1, 1, 1), the doctor's lenses (1, 1, 1, 0).
  The eyes' shell is additive glass (ONE, ONE). A mirror, `fox3dfw_parallax_refrection`, is no reflection at all: a
  painted picture of the room (`t0`, 512 x 512), its UV shifted by a height map, unlit, by a mask (`t2.y`); with a
  negative `cPSMaterial` `c0.x` it reads a texture across the screen, flipped, the intro's mirror camera. Where they
  draw: model glass after the sky and before the game's reflection blend, in the list before it, writing depth; `_prim`
  glass, alpha bit 6 in its file, among the particles after the blend, without depth: 16 of the 17 glass draws of
  four frames (a truck, the hospital's windows, a doctor's glasses). Every glass draw of 141 F10 records comes
  before the list with `Tonemap_Lum_Lacc`, which opens with it. Their pixel shaders' hashes in a frame record
  are the game dither's patched ones (`22ab650c`, `79fd24a8`, `61ff7b30`, `800abf58`, `d12d4eca`, `1e3ae7c7`): find glass by
  its vertex shaders. So while the reflections are traced:
  - **The draws** (`glass::draw`). Each leaves out what it reflects with (`GameShader::reflectionSlot` unbound, reading
    black), which keeps its tint, highlights, cover and fog, and is drawn again with the game's vertex shader and its
    depth test into three shared targets: the depth, the normal with `GlassRoughness`, and the weight the
    game's shader gives its reflection, `cover x (1 - GlassColor.a + GlassColor.a x F) x ReflectionColor x` the fog's
    share, with what clean glass's two faces reflect (F0 0.04: 8% head-on) in place of the game's `F` (an F0 of 0.58 to 0.95
    times a cube map times the light on the pane: at the game's `F` the traced surroundings turned Kaz's dark sunglasses into
    pale tinted mirrors, 2026-11-05) (`GlassSurface`; `MirrorSurface`: its mask and the fog, the normal from the position across the pixel, as
    its vertex shader gives none). The last drawn is the nearest, as the game sorts what blends; the weights blend as the
    game blends, so a pane drawn twice, as many are, weighs as it shows. A mirror with the live picture stays the game's
    (its texture is a render target), and so does whatever a smaller camera's view draws.
    Its shadow map leaves the draw too (`t8`, `s15`), replaced by a 1x1 lit one and the sampler that always compares
    (`forward_surfaces::tracedShadow`): the map's shadow no longer matches a scene the rays shaded, and the composite
    dims the pane by the rays' shadow at its own pixels instead.
  - **The trace** (`ray_tracing::traceSurfaces`). Before the exposure's list, a frame that drew a surface signals the fence,
    and Direct3D 12 traces the marked pixels on the scene the kick built, in a list of their own (`gi_renderer::traceSurfaces`), up to
    `SpecularRays` as any glossy surface; Direct3D 11 waits. The rays' hits come from the same `ReflectedLight`. So
    whatever the game draws reflects, with its own shape and normal map, a character's visor without the rays' pose,
    and a frame without glass traces nothing. The cost goes to the **Reflections** line of the budget.
  - **The composite** (`forward_surfaces::executing`, `Composite`). The reflection by the menu's **Reflections** and the weight, sRGB
    encoded and added by the surface's alpha, in the scene's encoded values, as the game blends its glass, over a copy of the
    scene, before the exposure, the depth of field and the upscaler read it. So a particle in front of a pane has the
    reflection over it. A traced reflection is added to what the draw left, as encoding the sum of the two would need
    each pane's own colour. The rays' shadow on the pane itself (`TraceSurfaceReflections`, `g_ForwardShadow`: a ray from
    the surface towards the sun's disc, one sample) dims it as the sun's absence does, to 0.85: a pane is mostly what it
    reflects and the sky behind it, so blocking the sun barely changes it.
  - **The rays.** Glass used to be left out for its alpha and shadow bytes. It is now `MeshRole::Glass`, taken by its material: any
    with a `GlassColor` vector, which four techniques have and no other (`fox3DFW_Glass_CommonRef`, `_CommonRef_LNM`,
    `_LNM` and two unnamed); mirrors are `MeshRole::Mirror`, by their technique, `fox3DFW_ParallaxReflection`. They are non-opaque
    in their structures, so `CutOutBlocks` lets every ray through in one place. A ray towards the sun or a lamp keeps, past
    each pane it crosses, what the pane neither reflects nor covers (`PaneTransmittance`: 1 - its cover, `GlassCover`, by
    its row of the table, the same split a reflection's ray takes), so a pane's dirt and frosting dim the light behind it,
    as hair does (`NO_DUPLICATE_ANYHIT_INVOCATION`, so each pane counts once). A mirror lets it through; the global
    illumination's rays and the camera's pass as before. Only a reflection's rays meet them
    (`RayAlongReflection`, `TraceReflectionRay`): by chance, as much as a pane's cover (`Base_Tex_LIN`, red, or alpha in a colour
    texture) by its table's row gives, a ray reflects as from a mirror, and otherwise goes on, through at most `MostPanes`, with
    nothing behind the pane taken for a copy of it. A mirror reflects all of a ray: it has no row of the table, and its mask is
    on the second texture coordinates, which the scene does not keep. So glass shows in reflections, and mirrors in each
    other. The rays leave out glass's tint.
  - **Ray Reconstruction** (`forward_surfaces::guideReconstruction`). Most glass draws no depth, so the motion, made from depth, moved a
    pane's detail as what is behind it, and with the guides of that too its cracks melted away in motion and came back
    once still (the player's hospital window, 2026-10-31: the same pose settled, then arrived at in half a second, 0.6 m to
    the side; the same held-still turn of 0.08 radians as a control, which depth does not change). Most of that detail is the
    traced reflection's: with the game's reflection in its place, `path_traced_reflections=0`, the pane has a third of it
    and keeps 87% moving. Where a pixel's glass covers at least `DominantCover` of it, 0.1, its depth, motion, normal,
    roughness and reflection hit distance go in place of what is behind, as NVIDIA's guide (3.4.1, 3.4.9) asks of a window.
    In one scene, detail kept moving went from 45% to 71%, off the glass 85%, and the difference from settled from 0.0114 to
    0.0073; turning stayed at 71 to 72%, as a wrong depth predicts. Cover 0.5 keeps less than 0.25, and 0.1 and 0.05 are the
    same. Blending the albedos too gained no more than repeat runs differ by (0.0074 to 0.0070) and takes three textures, so
    they stay as they are. The gap left to 85% is unexplained; the reflection's noise is the suspect, as neighbouring pixels
    differ by about four times its mean.
  - **FSR and DLSS without Ray Reconstruction** (`forward_surfaces::upscalerGuides`, `surface_guides.cs.hlsl`). They have no
    normal, roughness or hit-distance inputs: a water surface's ripples scroll and the sea's waves change its normal without
    a motion vector matching the shading, and most glass draws no depth. So the same pass gives them the dominating
    forward surface's depth for their motion, and a history mask (1 on river water and the sea, the cover on glass) that
    FSR takes as its transparency-and-composition mask and DLSS as its bias-current-colour mask. It is one compute dispatch
    a frame, on the render size, when the reflections are on. Until 2026-12-29 the depth and mask reached only Ray
    Reconstruction, through its guides, and water and glass smeared under FSR and DLSS.
  - The glass with `Prim_TppFxGlassMat*` and `tpp3dfw_MetalicBacteriaGlass` are
    no part of this: none drew in 205 F10 records.
- **Hits** (`HitMaterialOf`, `gi_hit_light.hlsli`). The G-buffer's shaders (`fox3ddf_blin` and its family) take a
  surface's look from three textures and one number, and the scene reads the same from the model file: the
  material parameters `SpecularMap_Tex_LIN` (`g_tex_srm`: red the specular rate, green the roughness, the G-buffer's
  `rt2` y and x), `NormalMap_Tex_NRM` (`g_tex_normal`: x in alpha, y in green, z what is left, on a frame of the
  vertices' normal, their tangent and `cross(normal, tangent)` times the tangent's w) and the vector
  `MatParamIndex_0` (x its row of the game's material table, `rt2` z, `cb4[0].x`). FMDL's vector parameters: block 4's
  count at `+7` and first at `+10`, block 7's entries as a texture's (name, then index), each index four floats into
  section 1's part 0. The textures are copied as the base textures are (`gi_textures.cpp`), as data, not sRGB. Each
  row of the table becomes its specular colour at normal incidence in the guides' pass (`g_MaterialSpecular`,
  256 x 1: the row's colour times the Fresnel table at a cosine of 1, as the sun pass and the guides work it out), with
  its painted cube-map share (row 0.75 `z`) in alpha, which the SRM's rate scales. The vertices' normals and tangents (usages 2 and 14, four halves each) go into the
  pool after a mesh's other bytes, 16 bytes a vertex (`GIGeometry::normalOffset`); `Skin` turns a character's with its
  pose. Normal maps and the SRM are read at the level of detail of the ray's cone; the reflections' cone spreads
  with the surface's roughness, so a sharp reflection reads sharp textures. Only the reflections read all this: to
  the global illumination's diffuse rays a hit stays a matte surface of its triangle's normal, as the materials cost
  them 2.5 ms a frame and showed nothing (9.7 ms against 7.2, 2026-10-30), and the light cache stays diffuse.
- **Self-lit meshes** (`SampledEmitterLight`, `gi_hit_light.hlsli`). Nothing in the G-buffer glows. What does is drawn
  forward by `fox3dfw_constant*` (a bulb, a sign): its texture times the vector `SelfColor` times the x of
  `SelfColorIntensity`, times the exposure, in the game's light units (seen 80 to 221,182, with the sun about 20,000).
  The scene took these for glass and dropped them. A mesh whose colour times intensity reaches 10 is now
  `MeshRole::Emissive`, whatever its alpha and shadow bytes (`0x10`, `0x25` on most), but for an additive one
  (alpha bit 0): those are glow cards around lamps, four vertices, no surface. The sky's dome, the moon (intensity 1)
  and a mesh painted black fall below it. Self-lit meshes give light and take none, and rays towards lights pass them
  (`GI_GEOMETRY_EMISSIVE`, with `GI_GEOMETRY_NO_SHADOW`). While they show nowhere, without direct lighting or the
  reflections, every ray passes them, as a black hit would dim what is behind. A placed mesh within 200 m of the
  eye is an emitter: the 64 strongest at the eye go in the frame's constants (`GIEmitter`), each with the reach of its own light past which a
  surface does not consider it. Their diffuse light is sampled directly at the pixel
  (`TraceLight`), at the rays' hits (`HitOwnLight`) and in the cache's cells (`HitDirectLight`): one chosen by its
  light there (weighted reservoir sampling), a triangle of it and a point on that, with a shadow ray; it is an
  unbiased estimate. A diffuse ray that meets an emitter takes none of its light, as that would count it twice; a
  specular ray always does, which is how it shows in a reflection. A self-lit mesh left out of the 64, or on a
  character, gives its light to the diffuse rays that meet it. The intensities are set for how a bulb looks, and
  rooms are lit by the lamps placed beside them: a mesh lights others with half its intensity (`SelfLitShare`,
  0.3% until 2026-12-23, which showed no difference in play),
  at most 1,000 game units (`SelfLitCeiling` in `gi_hit_light.hlsli`; `MostEmission` in `ray_tracing.cpp` is the 20,000-unit
  upper bound), which also caps the light a bulb shows in a reflection. Traced light's **Self-lit surfaces** switch (`self_lit_surfaces`, on by
  default; an old `path_traced_emission` of 0 turns it off) says whether they light others: off, no emitter goes in the
  constants and the diffuse rays take none of their light (`g_Frame.emission.z`), while the specular rays still see them
  glow. Taken whole, a quarantine platform ceiling tube gave 52,462 at a metre against a median of about 620
  (163 to 7,953) from the game's lamp at the same fixture, 8 pairs, and its corridors came out 9 to 37 times vanilla's
  light. At a hundredth a tube lights about as its lamp does, but the lamps already carry it: a corridor with 21 tubes to
  8 lamps was still 3.3 times vanilla's (1.5 without them). At 0.3% both corridors measured were about twice vanilla's
  (on the side Snake's back does not cover in vanilla's frame), 2026-11-04. Half has not been measured in a corridor. Most of that is light bouncing off the white
  walls (albedo about 0.58), which the game's exposure does not see: it measures its own light (`light_combine.hpp`).
  A frame at Mother Base at night spends 2.5 to 3 ms on them at 1920 x 1080: about 1.5 ms the shadow rays, about 1 ms choosing
  one, and 0.3 ms the triangle and its texture. Dropping them outright is not free: 15% of the deck
  changes by over 10%. Rolling for their rays as for the moon's below saved 0.8 ms at most, and at that it visibly stirred
  the walkway around its lit windows, 1.5% of the frame over 10%, so they keep every ray.
- **Dim sun rays** (`SunRayChance`, `gi_hit_light.hlsli`). Under Ray Reconstruction a matte hit, a diffuse ray's or a cache
  cell's, whose sun or moon light would be under 0.5 after the exposure traces its ray only in proportion, and counts that ray
  for those it left out, so its light stays the same on average. At night most hits spend a ray on moonlight too faint to show.
  With reflections' hits rolling too, that saved 0.26 to 0.83 ms. At most 0.2% of a frame moved by over 10%, about what doing
  nothing moves, but in Africa the worst 1% moved 2.1 to 2.5% against 0.7 to 1.6%, and the light read 0.3 to 0.4% darker. A
  limit of 2 saved up to 1.72 ms but took 2% off the jungle, where the moon is all the light there is; the cause was not looked
  into. Reflections' hits keep every ray. They were 0.01 to 0.10 ms of those savings (the reflections' and glass's phases), and
  what they add up to is clamped (`BrightestHit`). A highlight that clamp holds at 4 stays 4 with every ray, but averages 4 times
  the chance when a ray stands for those left out, and a floor does nothing for a chance above it. A matte hit has nothing there
  to lose: the cosine it is lit by cancels the chance's, so a counted ray's light stays near 0.5 by the albedo.
- **The sky** (`sky_capture.*`). The sky's light is nine numbers, without a horizon, clouds or the sun's glow, so a ray
  that got away reflected a smooth blur. The sky reflection map cannot stand in: `TPPSunLightReflectMap` fills it
  from baked cubes (`g_EnvSpecCubeTexture`), and the sun pass reads two levels of one rate from it. So the game's
  own sky draws are drawn twice while path tracing runs: `Sky_Draw_*` (or the physical sky's shader in its place), then
  `tpp3dfw_constant_sky` and `tpp3dfw_generativeClouds` (`GamePass::SkyDome`), each straight after itself into one
  face of a 256 x 256 cube (`R16G16B16A16_FLOAT`), a face a frame, with the depth off and every state put back.
  Their shaders read everything of the camera from constants, so a face takes copies with the camera turned to it:
  `b2` (`m_view`, `m_projection` a right angle across without the jitter, `m_projectionParam`, the size in
  `m_viewportSize`), `b0` (`m_renderInfo`, the fog's screen position), `b3` (`viewFar`, which only scales, and
  `clipPlaneOfView` off), `b5` (`m_viewWorld` taken from the game's view to the face's) and `b7`, `cVSWork`
  (`m_matrix[0]` clip to view, `m_matrix[1]` view to world). View space is x right, y up, z forward. Faces are
  turned as Direct3D's cube faces are, so a ray's direction samples the cube as it is. At the next kick the last
  frame's face is decoded (the scene's values are sRGB encoded, past 1 too), capped at 4 and divided by the exposure of
  its frame into the rays' units, in a shared cube. Reflections read it (`SkySeen`); the diffuse rays keep the sky's
  light, the level the game's ambient is tuned to. The fog these shaders read is the main view's, sampled at a
  face's screen position: a small error far from the view. Until all six faces are drawn, and two seconds after the game
  last drew a sky, reflections take the sky's light. It costs a few sky-sized draws at 256 x 256 a frame.
- **Rain.** In rain the sun pass has no sky reflection (`SunLight_DL_CS`, `SunLight_DL`): the resolve
  (`DR_TonemapRainFilter`, `DR_TonemapRainFilter_NoIR`, from their disassembly, 2026-10-30) adds one on wet
  surfaces instead, after `occlusion x (diffuse x albedo + specular)`: a cube map (`t1`) along the
  reflection, blended towards its alpha by the rain's floor normal map (`t0`), squared and scaled
  (`cPSMaterial` `c1`), times `(1 - |NV|)^2 + 0.25`, the fade, the sky-facing screen (`t2`) and the
  specular intensity (`inSpecular`, `t3`'s y, its only read). With the traced reflections in the specular
  light, `t3` is unbound for the draw (it reads 0), which takes that reflection alone out
  (`GameShader::hasRainReflection`, `indirect_light_pass.cpp`).
- **The sun** (`src/passes/shaders/sun_light_path_traced.ps.hlsl`, with `sun_light_path_traced_cloud.ps.hlsl`): the sun pass's own shader, lit by the rays'
  shadow alone, without the shadow map or the contact shadows, which it does not trace (and the rays leave
  nothing to the map: no shadow range for untextured cut-out meshes), inside the game's shadow range with
  its clouds' shadow and height fade (`CLOUD_SHADOW`), and without the game's specular shadow floor and sky
  reflection. Its specular stays the game's tables (`g_lut2` by the halfway vector's angle, the roughness and
  the anisotropy, `g_lut1` for Fresnel), not GGX: measured against the frames of 2026-10-30 on Snake's suit
  (roughness 0.5 to 0.9), the game's lobe at the same roughness is up to 1.8 times GGX's at its peak and a tenth
  of it on the flank, so GGX spread the highlights into a haze: the fine creases and fabric went, and the
  sortie screen's floor took three times the specular light. The sun's rays are traced while path tracing
  runs, whether or not the ray-traced shadows are on.
- **Point and spot lights** (`TraceLampLight`, `direct_light.hlsl`), in place of the game's light shaders:
  each light's light as they work it out (`LocalLightReaching`: its falloff, a spot's cone, the game's
  volume for it; a masked spot's mask; the light through leaves, the game's `LN_trans`; its diffuse and
  specular scales, `cPSLight` `c8.y` and `c8.x`, 1 for the latter where its shader has none, as the
  ray-traced lights draw them), times the exposure as theirs (`falloff x c4 x m_exposure.z`), with their
  specular as the sun's: the game's tables, towards the light as a disc of its size (`c4.w`). Until the first sun
  pass has given those tables, the game's shaders draw the lights, as a session can start where no sun shines. A
  pixel picks `g_Frame.rayCounts.z` lights (**Lamp rays**, 1, 2 or 4, two by default) in proportion to their light there without shadows (weighted
  reservoir sampling over the lights that can reach it, see "Light bins", white noise) and traces a shadow ray to a point on each
  one's disc, as the ray-traced lights' rays leave (hair's share, the faces that cast); every light is
  shadowed in full, as the ray-traced lights shadow them. At the draw point (`direct_lighting::addLampLight`,
  from `local_lights.cpp`) one full-screen draw adds their diffuse and specular light to the light
  targets, so the skin filter, the resolve and the exposure see it, in place of each light the kick traced
  drawn again. Path tracing takes the lights' records whether or not the ray-traced lights are on; on its
  own it takes the game's lights only while it runs.
- **ReSTIR DI**, tried on 2026-10-30 (Bitterli et al. 2020: 8 random candidates, a visibility ray, the last
  frame's reservoir where the pixel was, 4 neighbours, the biased 1/M weights): shadows lagged in game. A
  light its ray found blocked went on to the next frames with no weight but up to 20 samples, so where a
  blocker moved away its light came back over about 20 frames. Removed.
- **What it does not trace.** Beams stay the game's, drawn with their shadow map (see "Ray-traced lights",
  "Beams"). A light the kick did not take (recorded after it, left for another frame's camera, or past the
  128 the rays take) is drawn again as before, unshadowed: in the sessions of 2026-10-30, 195 ten-second
  counts had none but one (17 left for another frame's camera at a cut).
- **Masks.** A masked spot's mask (the game's `t4`) goes into a tile of an atlas of
  `GI_LAMP_MASK_TILES` x 256 x 256 (`direct_lighting::packMasks`, `MaskCopy`, sampled as the game samples it,
  bilinear and wrapped), each mask once a frame; past the atlas's tiles a spot is lit unmasked, which the
  log says. The projection is the shader's (`cPSScene` `c16`, `c17`, `c19` on the light pass's view
  position, `uv = xy / w x 0.5 + 0.5`, v flipped), taken into the world through that view
  (`light_choice::maskRowsInWorld`).
- **Guides.** Besides Ray Reconstruction's, the kick writes the specular colour with the translucency, and
  the light through leaves' floor (the translucency times the material's) with F0 and the anisotropy (both
  `R8G8B8A8_UNORM`). `g_lut2`, 64 x 16 x 16, goes to Direct3D 12 as 64 x 256, its slices one below the other
  (`SpecularTableAt`, `direct_light.hlsl`).
- **What stays the game's.** Its shadow maps: 85 of its pixel shaders sample them (its lit particles,
  glass, rivers and liquids, decals, forward models, the terrain's self-shadow), and the volumetric fog the
  sun's for its light shafts. Its screen-space reflections' march, for water. Its probe light in
  the diffuse light target, which its exposure measures.
- **Cost** (2026-10-30, 2228x1254 rendered for 3840x2160): the light's line in the log,
  which holds the reflections and the lights, 4 to 5.7 ms, against about 2.4 ms with Ray Reconstruction
  alone. The budget has its own line: the reflections and adding their light. The lamps' rays run alongside the
  global illumination's and count in its line (see "Overlapping traces").

### Making it cheaper

The plan of 2026-11-25 for the cost of path tracing itself, each without changing what the rays find, in the order
to try. Measure each with `perf.py ab` on a frozen frame (or the MCP's `capture` with `kind: perf`), and check the look
with `fx.py scenarios`.

The light cache of options 4 to 7 is GI-1.2's hash grid, which NVIDIA's SHaRC replaced on 2026-12-27 (see "Global
illumination", "The cache"): their numbers and the functions they name (`HashGridCache_*`) are the old cache's.

1. **Overlapping traces** (done; see "Overlapping traces"). The traces no longer wait for each other's last waves.
   A small gain, under the drift between sessions at DLAA and Balanced (0.2 to 0.3 ms of 42 to 58 ms at DLAA). The
   frame's cost is `TraceLight` (27 ms of 58 at night), so start there: options 5 and 2.
2. **Tile classification for the reflections.** A wave of `TraceReflections` mixes rough pixels (a ray and a cache
   lookup) with glossy ones (up to three specular rays, each with the sun's, a lamp's and a self-lit mesh's shadow
   rays and a bounce), and runs as long as its slowest pixel. A cheap pass would list the glossy pixels, compacted,
   for an indirect dispatch of their own (`Recorder::indirect`), and the rough ones take a light kernel. The same
   split fits `TraceLight`, whose foliage pixels take twice the rays.
3. **Shader Execution Reordering.** The glossy hits' material reads and shading are the frame's most divergent work.
   Shader model 6.9 reorders threads by a hint (`MaybeReorderThread`, with `HitObject::FromRayQuery` keeping the
   inline `RayQuery` code), but only in a ray generation shader: the reflections would move from a compute kernel to
   one. Needs an Agility SDK with shader model 6.9.
4. **The cache past a ray's footprint.** Only a rough surface's first hit takes the cache's light today
   (`CachedLight`); a glossy path's second and third hits are shaded afresh. Where a hit's cone
   (`cone.x + travelled * cone.y`) is at least a cache cell wide (`HashGridCache_CellSize`), the cell's light is as
   sharp as the ray can show, as NVIDIA's SHaRC ends its paths.
5. **The cache for distant diffuse hits** (done 2026-11-25; Developer page, "Light cache", 10 m). Each hit of
   `TraceLight` traced the sun's, a lamp's and a self-lit mesh's shadow rays and a bounce, about four rays a pixel. A
   first hit 10 m or more away now takes its cell's light (`HashGridCache_FilteredRadiance` and `FilteredIndirect`),
   and keeps the cell lit by queueing itself as a sample (`HashGridCache_KeepForLight`, at most
   `HASH_CELL_SAMPLES_PER_FRAME` a cell a frame, into a third region of the hit buffers). A self-lit mesh, and a cell
   without samples yet, trace as before. About 36% of the first hits take it (`firstHitsFromCache`).
    The saving depends on the spot. Most places, measured in Africa with the Developer page's Light cache comparison (the
    cache off and on in turn, in one session), show about 0.3 ms. Africa's heaviest areas show about 3 ms: two builds
    compared at DLAA in the automation copy gave night 58.4 to 55.1 ms and noon 43.6 to 41.2 ms (not a live toggle).
    The
   scenarios `africa-roof` and `acc-cabin` stay fine and `mother-base-helipad` reads as before (1.08x); the other two
   did not run (map transitions).
   The light lags a step change, the worst case, which goes against a choice made for it ("Nothing of the hit's own
   light comes from a history", see "Global illumination"). Africa at night, the clock jumped from 12:00 to 22:00 with
   the camera held, 14 frames captured a build: the traced build settles in 3 frames, the cached one is still moving
   at frame 8 (2.5% of the frame's range from its settled image, the far lamp-lit geometry most of it), half way at
   12 and there by 24, about 1.3 s at 55 ms. That is the cache's own average (`AccumulateCell`: a sixteenth a frame
   at most, 16 samples), which the existing cells already had; a first hit's own light did not. A lamp switched
   on, or headlights driving past, lag by that much beyond 10 m; the sun's own drift is far slower.
6. **The cache by the hit's cells, and one light ray a hit** (2026-11-27). A first hit takes its cell's light when it is
   at least `lightRays.z` of its own cells away (`HashGridCache_CellSize`, 4 by default; Developer page, "Light cache"),
   not past a fixed 10 m: the cell blurs the light by about a cell over the ray's length, so a hit a few cells off loses
   nothing the ray would show, and near the eye, where cells are small, far more hits qualify. A shaded hit also
   picked one of a lamp and a self-lit mesh by its light there without the shadow and traced that one shadow ray over
   the chance it was picked, in place of one to each, the sun keeping its own ray (with it among the choice, a hit in
   the shade spent its one ray on a sun it could not see and the shade flickered under Ray Reconstruction). Taken out
   on 2026-12-03: the global illumination boiled on a still frame under Ray Reconstruction, at Mother Base's
   stairwells at 22:00 and in the prologue's hospital, from this commit on (bisected by eye from `3c2e51e`, the cache's
   reach at 0 boiling still, a ray each steady). A lamp and a self-lit mesh have their own rays again
   (`SampledLocalLightReaching`, `SampledEmitterLight`); the cache by cells stays. Africa's
   spawn at 22:00, frozen, 1440x810 with Ray Reconstruction, 180 frames a run, the rays' phase: about 19.5 to 20 ms
   before, 16.5 with the cells alone (21 with the cache off; 71% of first hits from the cache, 36% before). The one
   shared ray with the sun among the choice took 2 ms more off, but flickered; the version without the sun is not timed
   yet. The two overlap: a hit the cache takes traces no light rays either way. Tried the same day and left out, all
   measured there: Russian roulette on the bounces after the first (Ray Reconstruction traces one ray a pixel, so none
   were left to skip; no change without it), and, for NRD only, half the
   light pixels a frame (NRD's checkerboard, 1.95 to 1.1 ms) and foliage's doubled rays only under 8 frames of history
   (1.95 to 1.6 ms on a frozen frame).
7. **The light's hits in full waves** (2026-12-10, the `TraceLight` half of option 2). About two thirds of the light
   pixels find nothing within the rays' reach, so a wave of `TraceLight` lit its few hits (`ShadeLightHit`: the sun's and
   a lamp's shadow rays, a self-lit mesh's, and the bounce) with most of its lanes idle. Each light pixel now hands its
   first hit to light afresh to `ShadeLightHits` (`g_Light_Hits`, `g_Light_HitPixels`, `GI_COUNTER_SHADED_HITS`, one a
   light pixel at most), an indirect dispatch that lights them in full waves and adds each into its pixel's
   `g_Light_Partial` and `g_Light_Path`; a pixel's later hits (foliage's second ray) are lit in place. Afghanistan's
   spawn at noon, 2560x1440 DLAA with Ray Reconstruction, two replays of one case on each build (the same view, the
   same hits and bounces, the light ratio 1.16 to 1.17): the rays' phase 11.32 to 8.13 ms, the GPU frame 51.6 to
   48.4 ms. At 1280x720 (DLSS Performance) on an older baseline it was 2.60 to 2.04 ms. Splitting the phase first
   on the same frame: the bounces were 0.70 ms of it and the hits' shadow rays 0.60 ms, and taking more hits from the
   cache (its reach from 4 cells to 1) saved 0.05 ms, as each wave still waited for its slowest hit.

## HDR

With `hdr=1` in `PhantomFX.ini` the game outputs HDR10 (`src/features/hdr/`). With `hdr_hot=1`
(**Switch without a restart**) the float scene starts whatever HDR says, and 16-bit color precision
is kept on, so HDR output turns on and off from the next frame; the display is asked again at each
switch, so HDR turned on in Windows since the game started is followed. Without `hdr_hot`, HDR output
takes a restart. SDR runs the float scene while 16-bit color precision is on (`color_precision=1`, on
by default); off, SDR is the game's own 8-bit scene.
The game tonemaps early, in the deferred resolve (`TppTonemap`, `cPSMaterial` c0 = a, b, c, usually
4.87, 0.6, 0.453: x up to b, then b + c - 1 / (a (x - b + c)), which an 8-bit target clamps at 1,
reached at x = 4) and inline in 23 forward shaders (sky, clouds, oceans, wormholes, sand wind), and
everything after worked on that image in 8 bits. With HDR the scene keeps its light up to the
grading, as RenoDX's mods do, and the grading and output follow RenoDX's and Luma's defaults.

**The float scene in SDR.** On a supported build the scene keeps its light in SDR too (since
2026-10-30, issue #54) while 16-bit color precision is on (Image, `color_precision=1` by default, a
restart applies it; HDR output and `hdr_hot=1` keep it on): all of the below but the light the
grading gives back and the HDR output. With the switch off, SDR keeps the game's own 8-bit scene and
dither. In 8 bits, smooth fog showed steps of one and two levels, a few of three (measured in a
screenshot at 3840x2160, DLSS Quality); the game hid them with an 8x8 dither before the upscaler,
which the upscaler made a grid (issue #28, see "Dither"). The grading is the game's own
and the sky keeps its light (see "TppTonemap out"), so below the tonemap's knee the image is the
game's but for the steps; above it, glass, particles and the reflections blend over the light before
the tonemap rather than after it, as with HDR. The image is rounded once, by GammaControl's write
to the back buffer: the game's `R8G8B8A8_UNORM_SRGB`, with up to half a level either way of white
noise (PCG of the pixel, one value for the three channels), which turns the steps left into grain
too fine to see. With HDR output or HDR switching the back buffer is `R10G10B10A2_UNORM` (see
"Swap chain") and the dither is a quarter as wide. The HDR path costs what HDR's scene costs: about 0.3 ms at 4K on an RTX 5080
(0.03 ms encoding the scene, 0.27 ms decoding its copies). DLSS and FSR run in their HDR modes on
it. If the GPU cannot read `R16G16B16A16_FLOAT` through unordered access views, or precision is off,
the scene stays the game's 8-bit one.

- **Swap chain** (when HDR output is on or `hdr_hot=1`). The format and the swap effect are fixed
  when the swap chain is made, and a resize needs the game's views of the back buffer released, so
  the swap chain is made for HDR from the start and turning HDR output on or off changes only its
  colour space and the output shader's encoding. Plain SDR keeps the game's 8-bit swap chain, as
  DLSS Frame Generation expects R8G8B8A8 for SDR and UINT10 with HDR10 for HDR. `create_swapchain`:
  `R10G10B10A2_UNORM`, flip model (`FLIP_DISCARD`, at least 2 buffers). At `init_swapchain`, and
  at the next `present` after HDR output was turned on or off, the colour space is set on the
  native swap chain (ReShade's proxy skips `SetColorSpace1` once an add-on changed the format):
  `G2084_NONE_P2020` with HDR output when the output's `DXGI_OUTPUT_DESC1` says Windows shows HDR,
  otherwise `G22_NONE_P709`. The display is asked again at each change. ReShade's runtime is told
  the same with `set_color_space`, in 10-bit SDR too, as it takes a 10-bit back buffer of unknown
  colour space for HDR10. The game's `R8G8B8A8_UNORM_SRGB` views of the back buffer become
  `R10G10B10A2_UNORM`. With frame generation the presenter makes its swap chain from the changed
  description, and the hudless texture is `R10G10B10A2_UNORM`; in plain SDR both are 8-bit.
- **Scene targets.** The scene target and its copy are the renderer's first two size-dependent
  targets (renderer `+0x1E8`, `+0x1F4`), made through `0x242620` at start-up (return addresses
  `0x2BA676`, `0x2BA6DF`) and `0x242AC0` in each rebuild (`0x24B2C1`, `0x24B2D9`). `create_resource`
  recognises them by those return addresses on the stack and makes them `R16G16B16A16_FLOAT` with
  unordered access; their views take that format. They keep sRGB-encoded values, now beyond 1.
- **sRGB views.** An 8-bit target's `_SRGB` view encodes on writing and decodes on reading; a float
  one cannot. The resolve draws through such a view, blend off, so after it (whoever draws it) a
  compute pass encodes the target in place; a clear through one gets its colour encoded. The
  reflections read the copy through such views: each `CopyResource` into the copy is followed by a
  decode into a linear twin, which those views are swapped for when bound (`push_descriptors`).
  `CopyDepthBuffer` binds the scene's sRGB view with no colour writes and is left alone.
- **TppTonemap out.** At `create_pipeline`, every pixel shader with TppTonemap's block, as the game
  compiled it unoptimised (14 instructions: `ge, movc, mul, mov, add, add, mov, add, mul, div, add,
  add, mul, add`, the movc's literals 1/0 and 0, the div's -1), is patched: the movc's second
  literal takes the first's, so the linear part is always kept, and the curve's multiply becomes an
  `and` with the zero beside it (a multiply would keep the curve's pole as NaN). With HDR output the
  three sky draws keep their clamp to 1 after it (`min` with a literal of ones; no other shader has
  one): above it the sun's sprite shows as a ring around a dimmer centre (issue #47), and the
  physical sky clamps the same way for the sprite it draws. In SDR both are lifted to 65504: the
  grading's TppTonemap and clamp to 1 then make the game's image, where a clamp to 1 in light would
  show all of the sky's light from 1 to 4 as TppTonemap(1) = 0.81, never white. The sky shaders
  are made in both variants: the game makes its shader from the one for the setting at start, and
  at `bind_pipeline` the other binds in its place while HDR output is the other way (registered
  with `game_shaders` under the game's code, so it is the same shader to the rest of the add-on);
  the physical sky keeps its four shaders by sprite and HDR output. 27 shaders: the 4
  resolves and the 23 forward ones. The patched code gets its checksum again (`resign`), and
  Direct3D must take it before the game does, or the game keeps its own. `init_pipeline` hands every
  part of the add-on the game's own code, so shaders are still known by their checksum.
- **What expects TppTonemap's image.** `CopyReductionX4` from the scene, the quarter-size copy bloom
  and the lens flares start from, draws with a shader that puts each of its four taps through
  TppTonemap and the clamp to 1, so bloom is as the game had it. The depth of field's
  `CopyRenderBuffer` from the scene into its 8-bit copy is followed by a copy of the scene into a
  float texture, which `DOF_ScatterCompositeFinal` reads in its place.
  The reflections' twin is not clamped: `LocalReflectionAddBuffer` rewrites the whole scene from it.
  The game's depth of field takes its highlights' luminance from the resolve's alpha (`a^2 x 32`),
  which is unchanged.
- **The 2D pass.** Its pixel shaders (`\Draw2D*_ps.hlsl` in their debug data, 67) write alpha above 1,
  which the 8-bit target clamped and a float one does not (black boxes behind subtitles): every write
  to `o0` gets the saturate modifier.
- **Grading.** `Tonemap` (the LUT pass) draws with the add-on's shader: the scene's light through
  TppTonemap (the resolve's curve, captured into a buffer at each resolve) and the clamp to 1, then the
  game's grading as its shader does it (bloom screened in gamma 2, the 16x16x16 LUT), then, with HDR
  output, RenoDX's `UpgradeToneMap`: the luminance the tonemap took is added to the graded luminance,
  and the graded colour scaled to it. Below the knee (0.6) the image is the game's. Alpha keeps the
  game's luma. Both shaders are made at start; each draw takes the one HDR output wants.
- **DLSS** runs with `IsHDR` on the linear light, after the depth of field and before the grading;
  RCAS sharpens through x / (1 + x).
- **Output.** `GammaControl` draws with the add-on's shader: the game's brightness setting as it
  applies it, the 0 to 1 range decoded with gamma 2.2 (the SDR look on 2.2 displays, Luma's and
  RenoDX's default) and above it with sRGB, then RenoDX's Neutwo on the brightest channel, which puts
  100 times the game's white at the display's peak (`hdr_peak_nits`, 0 for the peak the display
  reports) and leaves values well below it nearly unchanged, BT.709 to BT.2020, the game's white at
  `hdr_paper_white_nits` (203), and PQ. In SDR, or without HDR on the display: the brightness, then
  sRGB clipped at 1, with the dither above at an 8-bit step through the game's sRGB view, or at a
  10-bit step in the `R10G10B10A2_UNORM` back buffer when HDR output or switching needs it.

Not handled:

- Particles or glass that blend with alpha above 1 would darken their background, as the 2D pass did;
  none were seen.
- The reflections' own targets are 8-bit, so reflected highlights stop at the game's white.
- Motion blur blurs through the add-on's float targets in place of the game's 8-bit ones (see "The
  UI at the output size"), so moving highlights keep their brightness.
- The HUD has the scene's paper white; it is not separate.

## Soft shadows

With **Soft shadows (PCSS)** on, the sun pass inside the shadow range filters the shadow map with
contact-hardening soft shadows (Randima Fernando, "Percentage-Closer Soft Shadows", 2005) in place
of the game's four comparisons. It runs in the replacement shaders of "Screen-space shadows", with
the options in `b6`. Beyond the shadow range there is no shadow map, so the game's far shader
draws there unless sun contact shadows are on too.

- **Cascade units.** A cascade's x, y and z share one scale: the rows of `m_shadowProjection` have
  the same length (0.152 per metre for the 13 m first cascade; `m_shadowProjection2` row 3 scales
  it for cascades 1 to 3), and row 2 is the direction towards the sun at that scale. So the search,
  the penumbra and the receiver's slope are all in cascade units: an atlas uv is a quarter unit, and
  depth is `shadowDepth x (z + 1)`, larger towards the sun, with `shadowDepth` in `c16.w`.
- **Receiver plane.** The receiver's tangents come from the depth of its four neighbours, each axis
  taking the neighbour nearer in depth so a pixel at an edge keeps its side. Through the cascade
  matrix they give the plane's rise towards the sun per unit across, clamped to 4. Each sample
  compares against the plane at its offset plus a bias: (1 + |slope.x| + |slope.y|) texels, as the
  four texels a gather or a comparison reads lie up to a texel from the plane's point, and 0.1 per
  unit of offset for curved receivers.
- **Blocker search.** 16 `Gather`s (64 depths) on a Vogel disc whose radius is 20 m of occluder
  height at the sun's angular radius (`tan(sun size / 2)`), from 1 to 128 texels. No blocker
  returns lit; 64 blockers return shadow.
- **Filter.** 24 bilinear comparisons on a Vogel disc whose radius is the blockers' mean height
  above the plane times that tangent, from 1 texel up to the search radius. The result is the
  share of the sun that reaches the receiver, not squared like the game's `(1 - s)^2` for its fixed
  two-texel filter. The distance fade, the offset, the clouds and the height fade follow as in the
  game.
- **Noise.** Each pixel turns the discs by interleaved gradient noise. While DLSS replaces FXAA the
  turn also moves with the frame, repeating after 64 frames, so DLSS averages the pattern; without
  DLSS it stays still.
- **Sun size.** The angular diameter in the overlay, from 0.1 to 4 degrees, 0.53 (the real sun) by
  default. The game's specular sun disc is far larger (`cPSLight` `c1.w`, about 2.5 degrees of
  radius).

Checked on WARP with a synthetic scene, a tilted sun over flat ground and plates 1 m and 8 m above
it: no self-shadowing with the sun at 36 and 72 degrees from the ground's normal, a sharp shadow
under the 1 m plate and a wide penumbra under the 8 m one. With both options off the replacement
still matches the game bit for bit.

Not handled:

- Occluders more than 20 m above the receiver: the penumbra stops widening at that height.
- Penumbrae narrower than a texel stay a texel wide: at the real sun size, occluders closer than
  about 5 m above the receiver in the last cascade (2.4 cm texels), 0.7 m in the first (3 mm).

## Screen-space shadows

With **Sun contact shadows** on, the sun's shadow is multiplied by Bend Studio's screen-space
shadows (`bend_sss_gpu.h` and `bend_sss_cpu.h` from "Inside Bend: Screen Space Shadows", Apache
License 2.0): contact shadows traced through the depth buffer, which the shadow map is too coarse
to give. The game has no shadow mask to multiply (see "Sun light and shadows"), so the sun pass
draws with replacement shaders. With soft shadows off too, the game's own shaders draw; the add-on
then only checks a flag on each full-screen draw. **Lamp contact shadows** give every point and spot
light a short shadow of its own, marched through the depth buffer inside the light's own draw
(`drawMarking` in `src/features/lamp_contact_shadows/lamp_contact_shadows.cpp`, from the local light
pass), so they are a feature of their own, on the sun's switch: the sun's is one Bend trace a frame, the
lamps' a march per light, in the light's own volume draw.

- **Replacement shaders** (`src/passes/shaders/sun_light*.ps.hlsl`). `SunLight_DL_CS_ES` and
  `SunLight_DL_ES`, and their rain pair without the sky reflection (`SKY_REFLECTION 0`),
  rebuilt in HLSL from their disassembly, with the same bindings, plus the
  options in `b6` (soft shadows, the sun's tangent, the noise frame, screen-space shadows) and the
  screen-space shadow in `t7`: inside the shadow range it multiplies the shadow map's shadow before
  the specular floors; beyond it, it is the shadow. With both options off all four give the game's
  output bit for bit, checked on WARP over 65,536 pixels of random G-buffer, shadow map and lookup
  texture data, with cascade blend on and off. They are identified by checksum at
  `init_pipeline`; `SunLight_ES` keeps the game's shadows.
- **Trace.** At the first sun draw on a deferred context since its last `FinishCommandList` (or
  present), Bend's compute shader traces from the depth the pass binds (`t2`) into an `R8_UNORM`
  texture at the depth's size, cleared to 1 first (the trace skips the sky). Bend's GPU code is
  ported to FXC: the early-out votes through groupshared memory, as shader model 5 has no wave
  intrinsics. `Bend::BuildDispatchList` (`third_party/bend_sss`, unchanged) lays out its 1 to 8
  dispatches from the light's position: `(direction, 0)` through the pass's own projection, built
  from `cPSScene` `c21` (`1 / P00`, `1 / P11`, B, A) and `c28` (the jitter, while DLSS jitters), so
  it matches the depth. The direction is `cPSLight` `c0`. Both buffers are kept per thread as the
  game writes them (Map, memcpy, Unmap on the recording thread, after the upscaler has added the
  jitter; the constant capture keeps them, as for the ray tracing) and looked up by the buffers the draw
  binds. Depth is reversed (near 1, far 0, the border colour). Bend's starting values: 60 samples,
  surface thickness 0.5%, bilinear threshold 2%, contrast 4, early-out on.
- **Foliage casts like everything else.** The trace reads its casters from the depth buffer alone,
  as Bend's does, so grass, bushes and tree leaves both cast and receive. Its own measured effect
  is the reason it is worth having: a clump's blades shade each other, which the sun's shadow map
  resolves only in cascade 0 (3 mm texels) and the rest of the range does not. An earlier build
  skipped the foliage material (43 in the specular target's `z`, as in "GTVBAO") to keep clumps out
  of it; the skip is gone so the term matches the screen-space shadows in `renodx-mgsv`. If a
  clump darkens too far, **Contact shadow thickness** and **Contact shadow contrast** set how deep a
  sample casts and how hard the transition is.
- **Draw.** The game's compute bindings in the slots the trace uses are saved and restored around
  it; the replacement pixel shader, `t7` and `b6` are bound for the game's draw, made by the
  add-on, and the game's shader, `t7` and `b6` restored. The options apply from the frame after
  the next present, so both parts of a frame's sun pass see the same. A sun pass without its depth or constants, or an error, keeps
  the game's draw and logs the reason once.
- **The lamps march instead.** Bend's compute shader costs a dispatch over the light's whole screen
  rectangle at the render size, 120 samples a pixel, and a second draw of the light's volume to put
  the result in the light targets' alpha: ten lamps in a night base turn that into a frame-rate drop.
  The lamps' marking draw now marches the depth buffer itself, the shape `renodx-mgsv`'s screen-space
  term has (`src/features/lamp_contact_shadows/shaders/light_shadow.ps.hlsl`): the ray leaves the
  surface the pixel shows, steps towards the light, and counts the depth reads with a nearer surface
  in front of it. The reach is `Contact shadow reach` in pixels of the render size, capped at 6 m
  and at the light (`min(reach, 6 m, light distance)`: nothing past a light shadows it), with a step
  every two pixels and the steps crowded near the receiver; a caster
  counts within `max(0.25 m, 1 cm a metre of depth)` of the ray, which keeps layered gear and
  overlapping terrain patches from reading as a wall in front of their own surface, and the march
  stops once the shadow is as dark as `Contact shadow contrast` allows. A pixel outside the light's
  reach (one depth read and a distance) or past the fade is lit without marching, and a lamp wholly
  past the fade keeps the game's draws. The sun keeps Bend's trace, which costs one to eight dispatches
  for each recording of the depth it reads, and its look is the reference the lamps' march was matched
  to.
- **Far faces only.** The game's marking draw culls none and its lighting draw culls front faces
  (frame logs, 2026-10-29: every one of 1,166 lights). The shadow draw drew with culling off too, so a
  closed volume ran the march on both faces and threw one result away; the game's own marking state
  would do the same. It draws the far faces instead, as the lighting draw does: it covers the pixels
  that read the alpha, with the camera inside the volume too, at half the pixels.
- **Four texels a gather.** The march took one depth a step. A `Gather` returns the four texels inside
  a two-pixel square for one instruction - the ground two steps cover - so a pair of steps is one
  request and four comparisons: half the memory instructions, twice the samples. The window a caster
  may sit in is compared in the buffer's own depth, `A + B / z` from `cPSScene` `c21`, so the two
  conversions a pair costs are shared by its four texels instead of one a texel. The sampler it reads
  through is the add-on's, bound at `s0` for the draw and put back after.
- **Pixels the light cannot light are not marched.** A surface facing away from a lamp takes none of
  it: the game's shaders clamp `dot(normal, light)` at zero and scale both the diffuse and the
  specular by it, so the light adds nothing there and the alpha the march writes is never read. The
  march returns after one read of the G-buffer's normals (`t0`, decoded as `point_light.ps.hlsl` and `spot_light.ps.hlsl`
  decode it) when that dot is zero or less. Where the marking draw leaves `t0` unbound the shader
  marches as before, and the options say which it is. A lamp whose reach cannot touch the screen - its
  sphere off it, or wholly behind the camera - keeps the game's draws, which is `reachesScreen` in
  `lamp_contact_shadows.cpp`.
- **A lamp's reach comes from its falloff** in `cPSLight` `c6` (from the disassembly, `d` the distance
  plus `c6.x` for points): `SSLighting2_*` light `1 / d^2 - d^2 c6.w`, zero at `c6.w^(-1/4)`;
  `Lighting_*_NA` light `(1 - d^16 c6.z) / d^2`, zero at `c6.z^(-1/16)`. The march takes it as the
  distance past which a pixel is lit without a step.
- **Diagnostics.** "Sun contact shadows only" draws both parts with the far shader: the sun is then
  shadowed by the trace alone.

Checked in game at 3840x2160 with DLAA and frame generation, in Afghanistan at dusk and in
daylight: the shaders compiled and both sun shaders were identified at start-up, the trace ran for
each frame's recording (a single dispatch, with the sun off screen), the lit image looked as before,
and contact shadows showed under Snake's boots, in grass and around rocks. With the trace alone,
characters close to the camera keep only the shadow near their feet.

- **Contrast and reach.** Two settings shape both, under **Contact shadows** with their
  switches: **Contact shadow contrast** (0.5 to 4, 1 by default) scales the trace's distance-to-shadow
  window, so higher is darker and harder and lower is a soft grey wash, 1 being the trace itself;
  and **Contact shadow reach** (8 to 120 pixels of the render size, 80 by default) is how far along the ray the march runs. The sun's reach costs one depth read group when the
  shader's `SAMPLE_COUNT` went from 60 to 120, and the march stops at the setting, so a shorter reach
  is cheap; the last eight samples of it fade out as Bend's last eight do. The lamps take the reach as
  their march's step count, a step every two pixels. It is in pixels, so at 4K
  the same reach covers half the world distance it does at 1080p.
- **Thickness.** Bend's 0.5% window was a constant. It is a setting now (`SurfaceThickness`, 0.2% to
  2.5% of the depth between a sample and the far plane): how deep a surface may sit behind the
  receiver and still count as a contact. RenoDX exposes the same dial per light type for the sun. The
  lamps' march keeps RenoDX's own, a fixed 5 mm (`ThicknessMetres` in `lamp_contact_shadows.cpp`): the
  share grows with the distance until, past 1%, it reaches the bound a caster may sit in and leaves no
  window at all, so the term died silently for receivers past 10 m, and below that raising it narrowed
  the march where it widens the sun's trace. The setting now shapes the sun's contact shadows alone.
- **Distance fade.** Bend's shader has no fade, so a contact shadow at 100 m was as sharp as one
  underfoot. The trace now fades its result with view depth (B and A from `cPSScene` c21 give the view
  Z from the depth it already reads), full strength out to 60% of the setting and nothing past it.
  RenoDX fades for the same reason: past that range the shadow map has the detail and the trace only
  has guesses.

Not handled:

- The trace reaches 120 pixels at most: near characters fill much of the screen, so only
  the start of their shadow is found. The shadow map gives the rest.
- Forward and transparent objects, drawn after the sun, neither cast nor receive the trace.

## Lamp soft shadows

With **Soft shadows (PCSS)** on, a point light whose shader is `SSLighting2_Point` draws with the
add-on's replacement (`src/features/lamp_soft_shadows/shaders/point_light.ps.hlsl`, `spot_light.ps.hlsl`) instead of the game's, and its own shadow map is
filtered with contact-hardening soft shadows: sharp where the object meets the light, wider the
further the shadow falls, as a real bulb's is.

- **Why the shader and not the blend.** The add-on's other local-light work (the screen-space shadow,
  the ray-traced lights) only *scales* the game's light through the targets' alpha. A soft shadow
  cannot be added that way: the game's four comparisons have already decided the pixel is in shadow,
  and scaling a zero leaves zero. The filter has to replace the comparison, so it replaces the shader.
- **The body is the decompiled one** (renodx-mgsv's `SSLighting2_Point` port, itself from 3Dmigoto),
  kept in its register form: rewriting 500 lines of register code into named variables risks a
  transcription error that no test here would catch, and FXC folds the redundant moves away.
- **Dual-paraboloid atlas.** The point light's shadow map is two hemispheres side by side; a texel
  covers a different world size at a hemisphere's centre than at its rim, so the penumbra uses a
  compromise scale, `3 x distance / hemisphereRes`, as renodx-mgsv does. The search radius is
  `g_lampSearchTexels`, the penumbra's growth `g_lampHardening`, its widest `g_lampSoftness` (10 cm),
  and how dark its core gets `g_lampDarkness`.
- **Point and spot.** Two shaders are rebuilt: `SSLighting2_Point`, whose dual-paraboloid atlas needs
  the compromise scale above, and `SSLighting2_Spot`, whose map is a plain projection, so its penumbra
  follows `m_shadowProjection` the way the sun's cascades do. Both are the quartic, specular,
  shadow-mapped variants; the others (no specular, no shadow map) keep the game's shader, and a light
  the game draws *without* a shadow map -- most of its point lights -- has no shadow to soften at all.
- **Identified by checksum.** The local light pass (`src/passes/local_light_pass.cpp`) knows every
  point and spot light shader by its checksum (`game_lights.hpp`), and the soft shadows replace the
  two kinds above at the lighting draw (`SSLighting2_Point`, `afbc12167037e4e0d653da184c7e3e82`;
  `SSLighting2_Spot`, `ac0947110cb0f17f4ffe930a6a11617d`). With the lamps' contact shadows on as well, that draw also takes
  their blend. The log says "the game draws a ... with the soft shadows" once for each shader that
  draws.

Not handled yet: the same lights without specular, and the masked spots, which have their own shaders.

## Ground relief

Parallax occlusion mapping on the terrain (`src/features/terrain_parallax`), with the sun's shadow through the same heights. On by
default (`pom`, which switches the buildings' relief too; **Depth** is `pom_depth`, default 1, shared with the buildings, and **Distance** is `pom_distance`, shared with the buildings; the Diagnostics page's
**Ground relief** view shows Ground, Heights, Offset or Repeat, not saved). Up close the stones and cracks of the ground's materials
stand out of it and hide what lies behind them as the eye moves. The relief stands out of the mesh, the mesh its bottom: the march
enters it a relief's depth back towards the eye.

- **What is replaced.** The game's two terrain G-buffer pixel shaders, `NewTerrain_PackedMaterial_ps` and its `_Near_ps` (no world
  texture), found by DXBC checksum when the game creates them (`pixelShaderCreated`) and redrawn in `draw` with ours: the same inputs,
  the same G-buffer outputs, so with the relief faded out the result is the game's own. Ours are the game's disassembly rewritten in
  HLSL (`terrain_material.hlsli`), each step in its order; only the march and the shadow are added. Slots the game's shaders leave free
  carry ours: `t3` the heights, `b8` the constants; both are put back after the draw. In the main view (the G-buffer's three
  targets, the viewport filling them) a fourth target of ours is bound beside them for the stones' shadow (see "The shadow takes the sun alone").
- **Heights.** One R8_UNORM atlas a map (`PhantomFX/assets/height-maps/terrains/<map>.dds`, Afghanistan and Africa), laid out as the game's packed
  material atlas: 16 tiles of 1024 texels, each a 960-texel repeat inside a 32-texel wrapped gutter, every mip. 1 is the top of a
  material's relief, 0 its bottom. A trailer after the mips (`PFXR`, 16 floats) gives each material's relief in metres (12 cm
  at most by `deepest_metres`' default; a tile's own setting may go up to the metre `layoutOf` accepts), so the depths travel
  with the heights they were measured from; `layoutOf` rejects a file without it. A terrain draw's map
  comes from its world scale and offset (`cPSObject` c10 and c11, `mapOf`); one without an atlas is drawn by the game and logged
  once. The atlases are made offline by `tools/terrain_height` (see its README) from the game's own normal atlases, and a
  dev build reloads them, and the shaders, as they are written. A material's relief is what its normals measure, times its
  `scale` in `materials.json`, up to `deepest_metres`: Afghanistan's dune ripples (1 and 9) measure 2.5 cm and read flat, so
  they are scaled by 2.
- **The march.** At each pixel the two heaviest materials' reliefs are weighted and the eye's ray is marched through them: up to 24
  steps at a grazing view, a third of them looking straight down, then five halvings and a straight line between the last two
  for the crossing, so a stone's edge is sharp. Every fetch of the material (albedo, normal, SRM) then reads at the point the ray
  met. The ray's slope in the texture comes from the game's tangent frame (tangent along +u, bitangent along -v) and the repeat's
  size over the terrain's size (`WorldMetres`), never from `ddx` and `ddy` of the repeat: the terrain's coordinates span the map, so
  up close at 4K those are a float's last bits and the march scatters from pixel to pixel, which an upscaler then blurs. The
  height is read `HeightBlur` (1.5) mips coarser than the colour for the same reason: a hit jumping between neighbouring texels
  flickers with the upscaler's jitter.
- **The fade.** Full to material LOD 2.5 (about 6 texels a pixel), gone by LOD 4 (16), each moved by log2 of the menu's
  **Distance** (`LodBias`): at the default 1 nothing reaches the packed atlas's LODs (5 and up), above 2 the relief does,
  under the game's own fade to the world texture (`lodParam`), and on ground seen edge on (`facing` under 0.02). The ray's slope is capped at about 2.7 times the depth (70 degrees from straight down): further, the texture smears.
- **The shadow.** The sun's shadow is marched through the heights, not through the screen: the relief is not in the depth buffer,
  so the contact shadows' trace cannot see it. From where the eye met the relief, `ReliefShadow` takes `ShadowSteps` (10) steps
  along the sun's ray over the repeat, as far as the relief's own depth over how high the sun is above the ground, and blocks where
  the ground ahead is less deep than the ray has risen. Stones cast as if `ShadowGain` (1.6) times as proud, because 12 cm of
  gravel's real shadow is a faint smudge; the edge is a tenth of the relief wide. The shadow reaches further than the relief
  (gone by material LOD 4.5, moved by the same log2 of **Distance**): past where the texture visibly moves, a dune's ripples still cast shadows a ripple long.
- **The shadow takes the sun alone.** It was first multiplied into the albedo; that dimmed the sky's light too, and in the game's
  own shadows (a cliff at 15:00 in Afghanistan) the stones cast sun shadows where no sun reached. Now the terrain writes it to a
  fourth target of ours, `R32G32B32A32_FLOAT` at the G-buffer's size: x how much of the sun the stones take, y the depth drawn at,
  z the sky the stones leave, w the mesh's own depth (see "Ambient occlusion on the relief"); walls and roads write theirs negated,
  so the ground's depth put-back (`relief_flatten.ps.hlsl`, which takes `w > 0` alone) leaves their bricks standing. The
  sun pass (`sun_light_pass`, its replacement shaders, `t13`, `g_reliefShadow`) multiplies the sun's diffuse and specular shadow
  by it where that depth is the pixel's own (within 1e-4 of it), or the mesh's once the depth is put back, so anything drawn over
  the terrain later is left alone. A ground decal draws no depth, and the ground under it may lie a little behind it: it writes
  its own mesh's depth negated in `y`, and the readers take its record where the pixel is not nearer than that
  (`shaders/relief.hlsli`), so a plant or a character drawn over it later does not take its stones' shadow. A ground decal without
  heights, drawn over a relief this frame, is drawn through the decal shader with no relief (`model_parallax`, `flatParallax`):
  it is then the game's own decal, keeps the game's depth state, and writes over the relief target that it has no stones, so it
  does not take the shadow of the stones it covers. Decals of other shaders (blood, footprints) do not, and still can. A decal's
  record would match a later frame's ground as well, so `relief_target::executing` clears the target once a frame, before its
  first command list, and a target made later in the frame is cleared as it is made (`forDraw`). Ground relief running makes the sun pass draw with its replacement shaders. `relief_target::drawn` gives
  the target when the main view drew it this frame or the last: the game records the sun pass and the terrain on threads of their
  own, so the sun pass can be recorded first. A blend state that would blend or mask the fourth target is logged and the stones
  cast nothing. The first build took only this frame's, and the sun pass never took the shadow at all.
- **Ambient occlusion on the relief.** The depth buffer holds the flat mesh beneath the stones, so GTVBAO saw the ground flat.
  The terrain writes the depth the march met to the fourth target's y and the mesh's own to w. GTVBAO's depth
  prefilter (`visibility_prefilter.cs.hlsl`, `t2`) stands on y where w is the pixel's own depth, and the march reads its receiver
  from the prefiltered distances too, so the receiver and its samples both stand on
  the relief and crevices between stones occlude. The normal was already the marched point's. VB-SSGI's own prefilter binds no
  relief and still sees the ground flat.
- **The sun.** The direction the sun pass (`sun_light_pass`) carries in its light constants, turned to the world by that pass's
  view as the ray tracing's `noteSun` turns it (`sunDirectionWorld`), recorded before the pass's early returns; ground relief
  keeps the sun pass running, so it is there with no other sun effect on. The world, not view space: the main camera and the
  shadow cascades each draw the terrain with their own view matrix, so the shader turns it with its own (`cPSScene` rows 8 to 10). It is read once a tenth of a second on a recording
  thread and logged when it moves by over a degree (`Ground relief: the sun at ... in the world.`); with no sun pass yet, the
  shader's `SunWorld` is zero and the ground has no relief shadow rather than a wrong one. The surface normal is turned to the
  world's up in that view (not toward the eye: it would turn from pixel to pixel at a grazing view).
- **The constants.** `b8` is an immutable buffer made whole (`makeParallax`) when the depth, the view or the sun changes
  (`ensureParallax`): a buffer written while a command list is recorded carries whichever write came last when it is drawn, and
  the sun's shadows came out in the wrong directions that way. `Parallax`'s layout is asserted against the shader's: a `float3`
  may not straddle a register, so `Padding0` fills c4 and `SunWorld` is at offset 80, 96 bytes in all. fxc's reflection (`/Fc`)
  confirms it.
- **Checking it.** `tests/terrain_parallax_tests.cpp`: the atlas layout, its trailer, the maps. The rest is in the game: a dev
  build's **View** (Heights, white the tops; Offset, red and green the direction the texture moved, full at a centimetre; Repeat,
  the repeat's size) and `tools/terrain_height/contact_sheet.py`, which puts captures named `<map>-<view>-<setting>` side by side
  (`views.json` lists the views). To check the shadow: the log's lines (`Ground relief: its stones' shadow on the sun drawn at`,
  `Shadows: the sun pass takes the ground relief's stones' shadow`), the stones' shadows against the grass's (same side), in and
  out of the game's own shadow, and the terrain shader writing a full shadow (x 1) everywhere: the sunlit ground should go to
  the sky's light alone. A capture is best taken with the automation's `image <name>` run line, which writes a DDS, not
  through the MCP's image: at 4K that crashed it.

## Global illumination

The indirect light that replaces the game's baked probe light (`src/features/global_illumination/gi_light.cpp`,
`gi_light.hlsl`, `gi_denoiser.cpp`, `src/passes/ray_tracing/shaders/gi_hit_light.hlsli`), rebuilt on 2026-10-24 the way path tracers with a
radiance cache work it out. Until then it was AMD's GI-1.2 (screen probes into the same hash grid, and
Capsaicin's denoiser); a review that day found its lag and blotches built in:

- **Three slow histories in a row.** A cache cell takes 1/16 of a frame's light; three in four probes
  traced no rays a frame and kept theirs, and the blurred probes became the next frame's history; the
  denoiser kept up to 64 frames and its change check moved 1/8 a frame. From the code, a light 100 times
  dimmer took the denoiser alone 32 frames to come within 2x, cache and denoiser 90 (1.5 s), the probes
  more; the logs of the flashlight tests that morning agreed (3 s, then 0.85 s with the flashlights lit
  afresh). The anti-lag tried in 1.5.0 compared one noisy frame with the history, so noise tripped it.
- **Brightening damped too.** A probe cell more than twice as bright kept up to 90% of its old light,
  and three rays in four went where a probe had been bright, so a dark cell was looked at about every
  16 frames.
- **Blotches when moving.** A cell's size follows its distance from the camera, so moving made new,
  empty cells, which read their tile's coarse average until they had 16 samples; one probe tile in four
  was traced a frame, and new ones took 64 rays once or borrowed far probes, while the denoiser blurred
  8 pixels over probe-sized noise; the reprojection followed only the camera, so moving characters lost
  their history every frame.

Now, each frame:

- **Rays** (`TraceLight`). 1, 2 or 4 (the global illumination's **Ray count**; 2 by default) from
  each pixel of a grid half the render size each way, cosine-weighted from the depth buffer's surface,
  past copies of it. A ray that gets away takes the sky's light (`SkyRadiance`). A light pixel samples one
  render pixel of its 2 x 2, by depth (`DepthPickOf`): the nearest on one checkerboard colour, the
  farthest on the other, as half-resolution effects downsample depth. With the top left, as first built,
  a wire, a fence or a grass blade under a pixel wide had it one frame and what lay behind the next as the
  jitter moved them, and the denoiser started their light over every frame with the camera still. The
  depth pick holds where its surface is the one the light grid held there last frame (`PickOf`: within 3%
  of the view depth, through the camera's motion); elsewhere the render pixel of the 2 x 2 whose surface is
  takes its place, if one is, so a light pixel stays on its surface as the jitter moves an edge across its
  2 x 2. With the depth pick alone the denoiser started the light over along edges every frame, about five
  times the young history in grass (2026-10-29, NRD's validation layer). The choice goes to `g_Light_Pick`
  for the frame's later passes (`RenderPixelOf`). Checked against the 2 x 2 light pixels around where it
  was, as NRD's own test takes them, it looked worse in game. The
  rays' light is averaged; their
  directions, weighed by it, go to the denoiser's spherical harmonics, shorter than 1 where they spread.
  At 1 ray a light pixel, shaded surfaces lit by a few bright openings crawled with leftover noise after
  a full history ("underwater"); 4 rays cleared most of it (2026-10-25), at about four times the rays' cost.
  Foliage (material 1, below) takes twice the rays: swaying and thin, it restarts its history every few
  frames, so its light is mostly the frame's rays, and shaded grass boiled as the player walked by it.
  Twice the rays wherever the history was under ten frames, in place of on foliage, made no difference
  seen (2026-10-25).
  Rays guided by the last frame's light (half of them in a cone around its denoised direction, weighed by
  one-sample MIS, as GI-1.2 guided its probes' rays) were tried the same day and left out: no steadier in
  the end, and the light looked darker.
- **The hit, lit afresh.** A shadow ray to a point of the sun's disc (of the **Sun size**, as the
  shadows' rays; a leaf lets half through from its far side) and one to a point or spot light picked in
  proportion to its light there (weighted reservoir sampling over the frame's lights, flashlights among
  them), times the hit's albedo (`HitAlbedo`).
  Nothing of the hit's own light comes from a history.
- **Its bounce.** A cosine-weighted ray from the hit (a leaf's to its far side a third of the time,
  counting 1.5): the sky's light where it gets away, else the light cache's where it lands (`BounceHitLight`), or
  that hit's own light, worked out there, where the cache has none.
- **The cache** (`light_cache.hlsli`): NVIDIA's SHaRC 1.8.3, its headers unchanged, in place of GI-1.2's two-level hash
  grid since 2026-12-27. Before the light's rays, `UpdateLightCache` traces a path from one light pixel of each block (4 x 4
  render pixels), lights each hit as the light's rays light theirs, and gives it to its cell with what the path finds
  after it; `ResolveLightCache` then takes the frame's light into each cell's average. Only these paths write the
  cache; the light's rays and the reflections read it (`CachedLight`). What differs from NVIDIA's samples, and why:
  - **Compact keys** (`HASH_GRID_COMPACT`): the 64-bit ones need 64-bit atomics (shader model 6.6), which Windows 10's own
    Direct3D 12 lacks, or a lock a cell. A compact key has 8 bits of a cell's position an axis, which tell all the
    cells of a level apart up to a scene scale of 64 (`CacheMaxSceneScale`). After the eye jumps over 5 m in a recorded
    frame (`CacheMaxEyeJump`) a cell kept from before could pass for one here, so the cache starts over: that frame fills
    no paths and its resolve clears every cell. They rule out SHaRC's responsive lighting, and its blend with the level
    above on camera movement, which finds that level's cell from the key's position: off (`SHARC_BLEND_ADJACENT_LEVELS`).
  - **Radiance scale** 1e5, not 1e3: SHaRC rounds each sample down to a whole step, and the light, in the game's units
    over 1024, can be about a step of 1e-3. A hit's light is capped at 200 (`LIGHT_CACHE_BRIGHTEST`) to keep the
    32-bit sums from wrapping.
  - **The cell size** keeps the old cache's: up to 32 render pixels across, 10 cm at the least (the level bias).
  - **The normal** in the key is the triangle's, towards where the ray came from, so a wall's two sides are apart.
  - A cell averages 16 frames (Developer page, "Light cache"; NVIDIA's sample: 64), and goes after 50 without a path.
  - It needs 16-bit shader types (`-enable-16bit-types`); the shared ray-traced renderer checks for them as it starts,
    so every ray-traced effect needs them.
- **Foliage's light by world position** (`RememberFoliageLight`, `UpdateFoliageMemory`). Grass and
  leaves sway and the denoiser starts their light over every few frames, so a cell in the world keeps it
  instead: cells about 16 render pixels across where they lie (power-of-two sizes, 6.25 cm at the least)
  in a hash table of 2^19 slots in buckets of 8. Each frame a foliage light pixel adds its light to its
  cell, found at a point jittered by up to half a cell each way (blending neighbours over the frames), and
  takes 80% of its light from the cell as the last frame left it once the cell has 8 frames; the cell
  blends each frame's light in over half a second, and goes after 2 seconds without foliage. With it,
  shaded foliage no longer boiled (2026-10-25). The rays log counts foliage light pixels without room.
- **Denoiser.** NVIDIA's NRD 4.18 (`RELAX_DIFFUSE_SH`), at the rays' grid, integrated natively
  (`gi_denoiser.cpp`): one root signature for its pipelines (the constants at the root, its textures and
  storage textures in one table, its two samplers static), its own shader-visible heap, a texture per
  pool entry, each texture's state tracked between its dispatches. Its guides (`PrepareGuides`): the view
  depth (the sky's beyond the denoising range), the normal (`NRD_FrontEnd_PackNormalAndRoughness`,
  R10G10B10A2) with material 1 on the game's foliage (the specular target's material 43, which the
  G-buffer pack puts in the normals' alpha), and 2.5D motion: the camera's (`CameraMotionOf`: the pixel's
  unjittered clip position through the last frame's clip from this one's, built in double from the
  projections and views apart, `camera::previousFromCurrentByParts`; through its world position and the
  game's float projection-views it was off by up to 0.19 render pixels near the camera on a still frame,
  changing with each jitter, their translation holding the camera's place in the world, 2026-10-29), or a
  moving mesh's from the game's velocity where it drew one, and the view depth's change: the camera's, and
  a moving mesh's from the last frame's view depth where it was when that lies within 10% of its own (as
  if it stood still, the change was off by the camera's movement where the camera follows it, and the
  player's light started over every frame). The camera goes in with the engine's x
  mirror moved from the projection into the view (as for Streamline), and, as NRD requires, without the
  upscaler's jitter (c28 taken out of the projections, the motion without the jitter's change, the jitter
  apart as `cameraJitter`): with it in, grass and fine detail shimmered as the jitter moved them, most
  visibly with DLSS preset M. Foliage is NRD's strands (`strandMaterialID`, 1 cm
  thick), whose history survives far more depth change: the game sways its grass and bushes without
  velocity. History: half a second at the real frame rate (smoothed as NRD asks), a fast history of a
  tenth of a second that the long one is clamped to, three frames rebuilt after a reset, anti-firefly on;
  a camera cut (`camera::cameraCut`) restarts it. Tried on 2026-10-25 and left out: REBLUR in place of
  RELAX (blurrier), a wider disocclusion threshold, and the render pixels' light without their own normal
  (neither steadier). The light goes in in the game's units over 1024 (`LightScale`), about 0.001 on
  screen by day, far under the 0 to 250 NRD's README asks for. Scaled into that range (x256) it blotched
  in the shade (2026-10-29): at x1, RELAX's fixed floor of 1e-4 on its a-trous luminance sigma
  (`RELAX_Atrous.cs.hlsl`) takes over in the dark and blurs more there, and a looser
  `diffusePhiLuminance` (4 or 8) at x256 did not make up for it. Kept at x1. NRD's validation layer
  (`OUT_VALIDATION`, its checks of the guides and motion and the frames of history) is the **Global
  illumination denoiser (NRD)** debug view; its texture is always made, at the light's size.
- **The render size** (`CompositeLight`). The four light pixels around each render pixel, weighed as a
  bilinear filter would times how alike their view depth (within 5%) and normal (cosine to the 8th) are,
  else the one nearest in depth; each resolved against the render pixel's normal
  (`NRD_SH_ResolveDiffuse`), scaled to keep the light it has at its own normal. Irradiance over pi times
  the exposure, as before. NRD's own resolves in its place (2026-10-29; its spherical harmonics upsampled
  to the render pixel, then `NRD_SH_ResolveDiffuse` or `NRD_SG_ResolveDiffuse`, with and without
  `NRD_SG_ReJitter`): more of the normal maps' detail (+15 to +53%), the light 10 to 20% brighter or
  darker by the scene, harsh on faces; left out for the smoother look.
- **Albedo learning** (`LearnAlbedo`): one light pixel of each 16 x 16 a frame.

ReSTIR GI's spatial reuse was tried on 2026-10-24 (each light pixel resampling its own ray's light and
six neighbours' on its surface, with the Jacobian and a visibility ray for a chosen neighbour's sample,
this frame's samples only): in game the light was far less stable than without it. Picking one of seven
samples makes the noise come in clumps that move every frame, which the denoiser smooths far worse than
noise a pixel at a time (Epic's MegaLights left ReSTIR out for the same reason). Removed.

Next step planned, once measured as needed: a history confidence for the denoiser from samples traced
again with the last frame's random numbers (NRD's `IN_DIFF_CONFIDENCE`).

With DLSS Ray Reconstruction denoising, the light takes a sample a render pixel and goes out without
NRD (see "Ray Reconstruction").

### SHaRC performance (WIP)

**WIP measurement, limited to commit `42ba427` only.** Dev build on an Intel Arc B390 under Proton Experimental, frozen
frames, 120 frames a capture, laptop kept awake with `systemd-inhibit`. Not retested on later commits.

**Mother Base, global illumination only:** 1440x900 without upscaling, GI 2 rays, clock 52781 (day) or 83000 (night),
weather 0. GPU frame, master with #268 vs SHaRC:

| View | Master | SHaRC | Delta |
| --- | ---: | ---: | ---: |
| Helipad, day | 31.53 ms | 29.67 ms | −5.90% |
| Deck, day | 34.48 ms | 31.62 ms | −8.30% |
| Side, day | 23.22 ms | 22.34 ms | −3.80% |
| Helipad, night | 35.33 ms | 33.87 ms | −4.12% |
| Deck, night | 35.87 ms | 33.13 ms | −7.63% |
| Side, night | 24.91 ms | 23.45 ms | −5.87% |
| **Mean** | **30.89 ms** | **29.01 ms** | **−6.07%** |

Cameras: helipad `8.816 1.5 -47.53 0 0`, deck `5.67 1.756 -24.261 0.105 -0.05`, side
`22.486 0.6 -100.236 -0.785 0`, 21 mm.

**Africa, every ray-traced effect on:** 1440x900 FSR Quality (960x600 render), clock 43200, weather 0, Ray
Reconstruction off. GI rays are the GI pass' `GiRays` time.

| View | Master | SHaRC | Delta | GI rays, master → SHaRC |
| --- | ---: | ---: | ---: | ---: |
| Cliff | 49.06 ms | 42.37 ms | −13.64% | 6.67 → 5.43 ms |
| Dense vegetation | 61.09 ms | 58.01 ms | −5.05% | 9.86 → 7.52 ms |
| Grass | 52.07 ms | 50.53 ms | −2.96% | 5.90 → 4.67 ms |
| **Mean** | **54.07 ms** | **50.30 ms** | **−6.98%** | −21.0% average |

Cameras: cliff `-497.31146 4.9810104 1154.8894 -0.88 0.24`, dense vegetation
`-506.24237 5.1840987 1212.4742 -2.741607 -0.47824648`, grass
`-515.745 -5.6275764 1130.2451 -1.8277851 -0.20863122`, 21 mm.

### What a kick traces

A kick can run six traces on the ray-traced scene: the lamps' shadow rays, the lamps' light, the sun's rays,
the light, the reflections and, later in the frame, the glass's reflections. An effect's state does not say
which: under path tracing the sun's rays run while the ray-traced shadows are replaced, and the lamps' shadow
rays run until the game's tables arrive, while the ray-traced lights are replaced.

`kick_traces.*` holds the one answer, in two pure steps. `askedBy` takes what the effect plan asks of the rays
for a frame. `tracesOf` adds what the kick finds: whether Ray Reconstruction denoised, a sun, lights, the
game's tables and the glass's targets. The kick makes the textures of what it traces, `gi_renderer` runs
`Frame::traces`, and the threads recording the next frame read the last kick's answer
(`ray_tracing::isPathTracing`). Only the path-traced question comes earlier (`isPathTraced`), because the
kick takes the lights and sets up the glass for it.

A trace owns what it needs on both Direct3D sides, behind `trace::Trace`, and `trace::inOrder` lists them in
the frame's order. The kick calls `gather` on each, on Direct3D 11: it makes the trace's results. The frame
then calls `prepare` on each, for its memory and last probe, and `bind` and `record` on those the kick runs.
`release` gives its Direct3D 12 memory back when the rays stop, and `detach` the rest.

A trace declares each texture it shares in a `SharedRow`: its format and slot, whose kind says read or write. `SharedBindings` opens it
in Direct3D 12, puts it in the frame's tables, moves it out of the common state for the frame's passes and back,
and marks a `SharedOutput` written once the frame is submitted. A `SharedOutput` keeps its own lock, since the kick
and the threads recording the next frame use it at the same time.

So far the lamps' shadow rays are a trace (`lamp_shadow_rays.*`), and so is a dev build's record of a debug case (`src/dev/inspect_trace.*`); the others are recorded by `gi_renderer` itself.

### Overlapping traces

Every pass on the Direct3D 12 queue ended in a full UAV barrier (`Recorder::barrier`), so the traces ran one after
the other: the lamps' light, then the sun's rays, then the light's rays, then the reflections. A trace's last waves,
the slowest incoherent rays, leave most of the GPU idle until they finish, and with a barrier after each trace
nothing else could fill that time.

With Ray Reconstruction (always, under path tracing), the lamps' light (`TraceLampLight`) and the sun's rays
(`TraceSunShadows` for one ray or `TraceSunShadowsMulti` for two or four, which then have no denoiser after them) read nothing the light's passes write, and the light reads
nothing of theirs. So `gi_renderer` hands them to `gi_light::Light::record` as `alongsideRays`, which dispatches them
right after `TraceLight` and before the barrier after it: three traces share one wait. Everything else is as it was:
the albedos the light's hits read are still learned after its rays (`LearnAlbedo`, after the barrier), and each trace
writes its own outputs. What a ray finds does not change, so the image does not either. The one change outside the
frame is a diagnostic: the sun's and lamps' rays now run after `ClearCounters`, so the copies they skip count in
`GI_COUNTER_COPIES` ("copiesSkipped").

They stay apart, each with its own barrier, where something reads their result before the light runs: the shadow
debug view and probe, the scene view (no light passes) and without Ray Reconstruction (the sun's denoiser follows
its rays).

Timing follows the work. Timestamps between dispatches that overlap would split their time arbitrarily, so the
group has one mark, the light's "rays and their hits' light" (`Pass::GiRays`): with Ray Reconstruction the budget's
global illumination line holds the sun's and lamps' rays, and path tracing's line has no row of its own for the lamps.
The total, and the hand-over computed from it, are unchanged.

The reflections stay after the light's cache update: they read its cells (`CachedLight`), which `UpdateTiles` writes.

**Measured 2026-11-25: a small gain, under what one frame-time capture can resolve at native resolution.** The three
grouped traces read 0.25 to 0.9 ms shorter in each of the first two runs, but the whole frame's gain is within the drift
between sessions (below). A first run at Ultra Performance (640x360) with the copy's
vsync on read 17.5 ms against 18.5 ms, but the GPU was not running flat out, so it does not count; two more runs under
the 60 fps cap (the copy took `"vsync": "Enable"` from the player's display config; `unlock_fps` alone does not lift
it) pinned the frame at 16.67 ms and measured nothing. Measure GPU-bound: DLAA at 1920x1080, `unlock_fps=1`, vsync
disabled in the copy's `DevKit/local/TPP_GRAPHICS_CONFIG` only.

Africa free roam, clear, frozen at the boot's spot, three captures of 240 frames a session, four fresh sessions
(without, with, without, with). GPU frame by session:

| | Without | With |
| --- | --- | --- |
| 22:00 | 58.98, 57.90 ms | 57.81, 58.40 ms |
| 12:00 | 42.32, 42.94 ms | 42.40, 42.38 ms |

The means differ by 0.3 ms at night and 0.2 ms at noon (0.6%), less than the spread between two sessions of the same
build (1.1 ms and 0.6 ms). At this size each trace is long enough that the idle end of one is a small share of it.
Timestamps next to overlapped work split their time differently, so read the phases there as approximate.

At Balanced (1114x626 rendered for 1920x1080), the same four sessions read, mean of three captures a spot: 22:00 25.8
and 27.1 ms without, 28.1 and 27.0 with; 12:00 19.8 and 21.0 without, 21.9 and 21.1 with. Two sessions of one build
differ by up to 1.3 ms there, more than the change accounts for, and the first session was the quickest at both spots.

Where a DLAA frame goes (without it, 22:00 / 12:00): "rays and their hits' light" (`TraceLight`) 27.3 / 15.0 ms,
the reflections 6.6 / 5.4, the sun's rays 3.7 / 4.2, the cache's hit lighting 3.5 / 2.3, the cache update 1.1 / 1.0,
and DLSS Ray Reconstruction about 7.7 ms.

The scenarios the same day read alike with and without it: `afghanistan-ruins` 1.19x and 1.21x the game's light,
`mother-base-helipad` 1.08x both, `africa-roof` fine. Both are over what they expect (1.03x and 0.86x, set on
2026-11-08), but without it too: that drift came earlier, and is not this.

### Kernels and their slots

A kernel's HLSL is the one home of its slots: the `register()` lines, each in the file of the trace that owns it. A
kernel's one home is its `add_gi_kernels` line in `CMakeLists.txt` (`src/dev/dev.cmake` for a dev build's). The build reads the rest from the compiled kernels,
so nothing is typed twice.

`tools/kernel_bindings` reflects each kernel's DXIL with DXC's own reflection (`dxcompiler.dll`, beside `dxc.exe`) and
writes three headers into `build/<preset>/gi_shaders`:

| Header | What it holds | Who includes it |
| --- | --- | --- |
| `gi_bindings.h` | Each slot by its HLSL name without `g_`, in `namespace binding`: `binding::Depth`, `binding::Light_Noisy.at(1)` | `gi_d3d12.hpp` |
| `gi_kernel_list.h` | The `Kernel` enum, in `add_gi_kernels` order | `gi_d3d12.hpp` |
| `gi_kernel_bytecode.h` | `Bytecode`, every kernel's DXIL in that order (about 8 MB of headers) | `gi_renderer.cpp` |

To add a resource: declare it in the HLSL, use it in a kernel, then bind `binding::Name`. DXC drops what no kernel
uses, so until then the name does not exist. To add a kernel: add it to `add_gi_kernels`.

The build stops when a slot has two names, a name has two shapes across kernels, or a kernel has no bindings. Each kind of
binding has a type of its own (`gi_slots.hpp`), so `Descriptors::texture` does not compile with an output's slot, and `at()` past the
end of an array does not compile either.

Not checked: a view's format against the HLSL (a write-only `RWTexture2D<float4>` on a UNORM texture is fine, a typed
load needs `unorm`), and a slot left null at run time, which the optional inputs are on purpose.

The tool reads DXC's reflection and not the binding table DXC prints in each kernel's `.h`: that table is for people,
and runs its columns together (`UAVunorm_f32`).

### Smaller views

The rays trace the main view only, one kick a frame. The intro's mirror is a camera of its own, drawn
whole before the main view into a corner of the same targets (1080x608 in 2560x1440, `frame-22272`,
2026-10-26): its own sky light, upscale, lights, `SunLight_ES` and resolve (`DeferredRendering_VolFog`).
Until then its upscale kicked the rays too, so they ran twice a frame there, and each kick's denoiser
history was the other camera's. A pass whose viewport does not cover its render target
(`viewportFillsTarget`) is now such a view and keeps the game's light: no kick, wait or draw point; its
lights drawn by the game, unshadowed; no ray-traced sun shadow in its sun pass; and its resolve the
game's probe light with white in place of the occlusion, as the game's SSAO is skipped while the global
illumination runs (both cameras' SSAO passes fill their half-size target, so they cannot be told apart).
The rays still trace from the camera of the first main-camera draw in the last list run before the
kick (`gi_inputs`), not the frame's largest as the upscaler's main view: the diagnostic log counts the
kicks whose camera's viewport is smaller than the depth they pack, which a smaller view's camera would be.

## Ray-traced scene

What the global illumination and the ray-traced shadows trace (`src/passes/ray_tracing/gi_scene.cpp`, filled by the scene
contents in `scene_contents.cpp`), laid out as DXR scenes are. Rebuilt 2026-10-23 from one structure per
captured draw or model part with every triangle expanded; since stage 5 of that rewrite (the same day)
it is the game's own scene throughout (see "Draw capture (removed)" below).

- **Geometry pool.** One 384 MB buffer: vertices of 16 bytes (position, then the texture coordinates
  as two halves where a mesh has them) and 16-bit indices, from 16-byte boundaries. A model's meshes
  keep the game's own index buffers (the FMDL's most detailed face range), so its vertices are stored
  once. The terrain rings (unindexed) and the characters' poses are written there by kernels
  (`TerrainGrid`, `Skin`).
- **Bottom levels.** A model's structure has one geometry per mesh the scene takes; opaque meshes
  carry `D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE`, so the hardware runs no candidate code for them, and
  only cut-out meshes reach the alpha test. Static structures are built `PREFER_FAST_TRACE |
  ALLOW_COMPACTION` within a budget a frame (128 builds, 300k triangles, 64 MB of scratch), emit their
  compacted size with the build, and are copied into that room when the frame slot comes round
  (`COPY_MODE_COMPACT`); the old room returns once the GPU is past that frame. Offline they compact to
  34 to 40% of their size. The terrain rings and the characters are built in place or refitted
  (`ALLOW_UPDATE`).
- **Geometry table** (`GIGeometry`, `t16`). A row per geometry, a structure's rows contiguous and in its
  order: the vertices' and indices' offsets, `GI_GEOMETRY_CUT_OUT`, `GI_GEOMETRY_UV`, its base texture
  (1 + its index in `g_SceneTextures`) and, for cut-out geometry with one (`GI_GEOMETRY_ALPHA_TEXTURE`),
  the alpha below which light passes and the texels of its texture along a metre of it. The CPU keeps the table and copies the rows changed each frame.
  The learnt mean albedo (`LearnAlbedo`) is kept by row, for geometry without a texture, and starts
  over for each new row (`ClearNewGeometries`).
- **Textures** (added 2026-10-23; draws no longer involved). A model mesh's base texture is its material
  instance's texture parameter named `Base_Tex_SRGB` (FMDL: mesh `+4` material instance; block 4 texture
  count `+6`, first parameter `+8`; block 7 parameters, name and texture; block 6 textures, path index;
  block 21 path hashes; block 22 name hashes); a mesh without one (a shadow-only decal) has its
  `Mask_Tex_LIN` (`0x3ED9B75CD480`), cut by its alpha as the game's shadow pass does (`ModelForward_Shadow`'s
  pixel shader samples `t0.w`; checked 2026-10-24: a billboard tree's and a roof's stand-ins have the visible
  mesh's own colour texture as their mask, whose red let the rays through). The names are Fox Engine's StrCode64: CityHash64 version
  1.0.3 of the name and its terminating zero, seeds `0x9AE16A3B2F90404F` and (first character << 16) +
  length, 48 bits kept (`Base_Tex_SRGB` = `0x41EA7BE81B61`). The game's loaded textures are in its
  texture manager ("Scene objects"); `gi_textures.cpp` copies each wanted one's levels of detail from the
  first no larger than 512 pixels (a cut-out mesh's) or 256 (the others') into a shared texture of the
  typeless format, viewed as sRGB on Direct3D 12, and looks again every 300 frames for the game's
  replacement as finer levels stream in. Checked in game against the G-buffer's `t0`: 370 of 377 meshes'
  base textures were the very texture the game drew with; 6 were missing from the manager's streaming
  list (the array is walked since), 1 mesh's shader samples another texture at `t0`. On Direct3D 12 each
  texture has a slot, a descriptor in a range after the frame tables (`t0` on in `space2`, 4096), written when it
  arrives, a new one for a replacement, the old one free again once the GPU is past the frame; a texture no
  model uses is let go. They stay in the common state: the shaders' reads promote them. The copies are made
  before the frame's inputs are signalled to Direct3D 12. Before, the slice copies and the terrain's came
  after the signal, so a terrain ring made again could read the heightmap's copy while Direct3D 11 still
  wrote it: in game the shadow probe showed one pixel's sun ray blocked by the terrain, then by nothing,
  flipping every two seconds or so with the camera still, the rings' refresh.
- **Layers** (2026-11-01). The base texture is not always a mesh's colour: 52 of the game's pixel shaders lay a second
  texture over it, cloth (`fox3ddf_cloth*`) among them. `HitAlbedo` read the base alone, so Kaz Miller's beige coat was
  white in a pane's reflection, where the rays see his front and no G-buffer pixel: its base (`156862373e7f0bd0`)
  averages 251, 251, 251, and all its beige is its layer's, whose 134, 117, 97 is the G-buffer's 134, 116, 97. Read from
  the frame and the textures (F10 frame-116245, the textures from the game's archives): the reflection's blue-white is
  the blue lamp before him at 1:1.3:2, on a surface that took nothing from it; every mesh of his model was drawn, so no
  hidden mesh is at work, and his row's F0 of 0.016 rules out a highlight.

  From the shaders' disassembly, `coverage` being the mask x the layer's alpha: `MulLayerTexture` gives lerp(base,
  base x layer, coverage), `BlendLayerTexture` lerp(base, layer, coverage) in linear light, and `SRGBBlendLayerTexture`
  the same on the encoded values; the multiply is on the encoded values too, as these shaders read the textures
  unconverted. `LayeredAlbedo` does each as its shader does: the scene's copies are viewed as sRGB, so it encodes them
  first. Done in linear light the multiply was up to 1.82 times too bright, a material's mean on a dark layer under a
  soft mask; the encoded blend's worst was 1.1%. The layer's coordinates are (second coordinates + (`UShift_UV`,
  `VShift_UV`)) x (`URepeat_UV`, `VRepeat_UV`) in every one of them (cloth's vertex shaders have no shift, and no cloth
  material names one). The mask (`LayerMask_Tex_LIN`) is not read alike:

  | Shaders | Channel | Coordinates |
  |---|---|---|
  | Most | Red | The first, the base's |
  | `ly_mul_2subnorm`, `layer_bl_2snm` | Blue | The first |
  | `*_mu` | Red | The third |
  | `*_2snm_nu` | Blue | The third |
  | `layer_bl_mu_nu` | Red | The fourth |
  | `layersb_snm_nlmu` | Red | The second, unmapped |

  No parameter says what a technique does with its layer: `LayerTechniques` has a row for each of 32, from 59 F10
  records, each mesh's technique by its pixel shader in the frame's G-buffer draws, each row from that shader's
  disassembly. The game's files agree: the meshes of the techniques needing third coordinates have them (but one of 92
  on `layer_bl_mu`, which keeps its base texture), and only `layer_bl_mu_nu`'s have fourth ones. Any other technique
  keeps its base texture, though its material may name a layer: 86 of the 1,468 layered meshes in the game's packs,
  of 16 techniques in no record. Of 104 layered meshes loaded in one session 29 had one of two such techniques, one
  of them with a white base under a black layer, which multiplied would turn black in the rays.

  A mesh waits for its layer's mask as for its layer: until the copy comes the layer would lie on all of it. The second
  coordinates are in the file as `HitAlbedo` needs them (104 of 104 meshes read from the game, two halves each). The
  shaders' sheen (`Incidence_Color`, a tenth of the colour at most on the coat, at grazing angles) and dirt (by the
  vertices' colours, which the scene does not keep) are left out. The second coordinates, and a mask's where they are
  its own, are in the pool after the mesh's other bytes (`GIGeometry::layerUvOffset`, `layerMaskUvOffset`), and a
  character keeps them there as its posed vertices move: they do not change.
- **Alpha test.** The game's shadow pass (`ModelForward_Shadow`) discards where the base texture's alpha is
  below `m_param.w x 0.5`, `m_param` being the pixel shaders' per-draw system constants (`cPSSystem`, `b0`,
  mapped per draw); the G-buffer below `m_param.w` times a dither averaging a half. Measured at the draws
  (the 64-byte buffer's Map): `m_param` is (0, 0, 0, 1) on cut-out meshes' shadow draws and (0, 0, 0, 0)
  where nothing is tested. The rays test a cut-out geometry's alpha
  against `CutOutThreshold` (0.5) at the level of detail its ray cone meets (Akenine-Moller
  et al., Ray Tracing Gems chapter 20; the cone a pixel wide at the receiver, not spreading: rays to the
  sun run parallel, and its disc comes from the rays' spread over it). Spreading the cone as the sun's
  disc as well, as first built, read coarse levels of detail far from the receiver: at the default
  0.53 degrees a pylon's thin bars 20 to 40 m up fell under the threshold and its shadow broke into the
  bars' joints (2026-10-23).
  The level comes from the mesh's average texels a metre (`GIGeometry::texelsPerMetre`, worked out when its texture
  arrives), not its triangle's: a jungle frame runs about 20 million of these tests, and reading each candidate's vertices and
  transform for it took 2 ms there, 0.8 to 1.1 ms elsewhere (2026-11-02). A placement's scale is left out too: it cost 0.3 ms more and
  changed nothing. On one frozen frame the stored level and the worked-out one differ by no more than two frames of either.
  Compare such things within one run: plants sway on the wind, so frames from two runs differ in their leaves and in the
  moonlight through them, 2% of the jungle's frame by over 10%, with nothing changed.
  Reading `b0` back at the kick, as the first alpha copies did, gave the last draw's constants (0, so every
  texel blocked: the pylon's solid shadow).
- **Opacity micromaps** (2026-11-02). Each triangle of a cut-out mesh carries 4^6 micro-triangles, each solid, clear or part of
  both, baked from its texture's alpha at full detail (`BakeMicromaps`, the curve in `gi_micromap.hlsli`). A ray that lands on a
  known one is settled by the hardware, with no alpha test. A mesh of over 3,900 triangles goes coarser, as each is baked whole in
  one frame (`micromapLevelOf`); the largest seen has 1,990.
  - **Runtime.** They need DXR 1.2 and Shader Model 6.9, and the system's Direct3D 12 stops at 6.8, so a device factory loads the
    Agility SDK 1.620.1 runtime from `PhantomFX\D3D12` (`createAgilityDevice`). The kernels stay `cs_6_5` under the pipeline flag
    `RAYQUERY_ALLOW_OPACITY_MICROMAPS_ON_PRE_SM69_SHADERS`. Without the DLL, or on a GPU that lacks them, the rays stay on the
    system's runtime and test alpha as before. Only an RTX 5080 has run this.
  - **The setting.** **Opacity micromaps** under Global illumination (`opacity_micromaps`, off by default) is read when the
    renderer starts, as it picks the runtime. Off, the Agility SDK runtime never loads. It is a setting because no query tells
    hardware from emulation: Microsoft's Agility SDK 1.619 table has RTX 40 and newer in hardware and older RTX cards emulating,
    and both report the same raytracing tier. A test build on an RTX 3090 only lost time, so nobody gets it unasked.
  - **One a mesh.** `Scene::micromaps` holds one for all that show a mesh, static or moving: a pose does not change how a texture
    lies on a triangle. The key is its index buffer's address and its texture's slot. Moving meshes matter most: the jungle's 258
    plants are characters. Refits read the indices, so they stay in the geometry pool, copied out of the frame's bake buffer.
  - **Not hair or glass.** Hair must see each hit (`PassHair`). Glass carries `GI_GEOMETRY_CUT_OUT` and often an alpha that is no
    hole: a micromap would let its solid parts stop sun rays that pass it (`CutOutBlocks`).
  - **All or none.** A structure has room for no micromaps or all of them (`createBlas`), and `linkMicromaps` gives it one or the
    other. With only some, it needed up to 19 kB more than either case, and its build wrote into the next structure. The GPU
    hung with no page fault, on whichever operation met the damage, in about half of the launches where a texture came late.
    `GetRaytracingAccelerationStructurePrebuildInfo` on the structure as built shows it.
  - **The wait.** A static structure waits up to 90 frames for its textures (`MicromapWaitFrames`), then builds without: 45 at the
    jungle's start against 126 with them. It never gets them later. A wait of 300 frames left none out in the one scene tried.
  - **Two states.** Closest-hit rays (`TraceClosest`: bounces, reflections, the near stretch of rays to lights) take a part-solid
    micro-triangle as what most of it is, and test no alpha (`closestRayFlags`). Rays past the near stretch to the sun or a lamp
    keep testing it: that shadow is what a pixel shows directly.

    | Jungle, one frozen frame, 1920 x 1080 | Saved | Frame moved over 10% |
    | --- | --- | --- |
    | Doing nothing | 0 | 0.5% |
    | Four states | 2.1 ms | 0.5% |
    | Two states on closest hits | 3.8 ms | 0.6% |
    | Two states on every ray | 4.3 ms | 0.6%, south view 0.3% against 0 |

    That is at the level used, 6. Levels 2, 4 and 5 moved 5.1, 4.7 and 1.8% of the frame with two states on every ray, and four
    states saved less at each. Level 6 costs 16 MB in the jungle.
  - **Baselines.** Compare with the setting off and the game restarted. `D3D12_RAYTRACING_INSTANCE_FLAG_DISABLE_OMMS` is no
    baseline: it cost 0.35 ms over no micromaps at all.
- **Instances.** The frame's `D3D12_RAYTRACING_INSTANCE_DESC`s (up to 131,072) are both the top
  level's input and what the kernels read (`t5`): one per placement of a model and per character, with
  its transform; the terrain rings with identity. `InstanceID` holds the kind (`GI_INSTANCE_*`, low 8
  bits); `InstanceContributionToHitGroupIndex`
  holds the first row of its structure, so a ray's geometry is `CandidateInstanceContributionToHitGroupIndex()
  + CandidateGeometryIndex()`. Kernels reach a hit's triangle through `LoadTriangle` (`gi_common.hlsli`):
  instance, row, indices, vertices, transform. A hit the global illumination keeps packs its instance (20
  bits) and its geometry within the structure (12 bits) into one word.
- **Recording order.** The pool's uploads and the table's rows; `ClearNewGeometries`, `TerrainGrid`,
  `Skin`; `BakeMicromaps` and the micromap arrays; the bottom levels and compactions; the instances' copy; the top level. Between frames the pool, the table and the instances are in the non-pixel shader resource state.
- **Hidden mesh groups** (2026-10-26). A rigid model has its mesh groups' states too, as a character
  does (`hiddenGroupsOf` in `engine_scene.cpp`: the same count and state bytes on the model object, a
  group hidden while any of bits 0x33 is set), and a placement carries the groups its model hides
  (`ModelInstance::hiddenGroups`, the first 64). One that hides any takes a structure of its model's
  other meshes (`ModelRecord::Variant`, a structure a set of hidden groups, made once the model's is, let
  go when no placement asked for it in the models' retention time), and the probes find a hit's mesh
  through it (`partOfGeometry`). Before, the hospital's entrance (`84a224c8a02fc625`) put all its meshes
  in the scene: the game drew its group 1 (meshes 0 to 11) and never its group 2 (12 to 30), rubble slabs
  that floated over its porch in the rays and cast blots on it from a lamp the game draws unshadowed (the
  lamp probe and the scene view). In two captures there, 11 placements hid groups and the game drew none
  of their 29 hidden meshes. F10's `models.txt` prints each mesh's group and each placement's hidden
  groups.
- **Characters** (2026-10-23). The snapshot also walks the object registry's model list (see "Scene
  objects", "Every model") for the skinned models the game shows, each with its world matrix, its
  skinning palette and its mesh groups' states, and the files' parse takes skinned models too: each
  vertex's four bones (through its mesh's bone group to the model's bone numbers) and weights, and each
  mesh's group. In the pool a skinned model lays out its bind pose, indices and skin (16 bytes a
  vertex: four 16-bit bones, four 8-bit weights) and has no structure of its own; each character gets
  its own room for its posed vertices and a refittable structure of the meshes it shows (a mesh group
  drawn while none of bits 0x33 of its state is set; a character showing other meshes is made again).
  Each frame with a new snapshot the palettes go up with the frame's other uploads and `Skin`
  (`gi_scene.hlsl`) poses every character's meshes into their rooms, a thread a vertex, as the game's
  skinning shaders do (each weight's bone's 3x4 matrix, the weights scaled to add up to one); the
  structures are refitted, and built again every 30 frames. Characters within 25 m of the eye are posed and refitted
  every frame; farther ones take turns every other frame (`CharacterRefitFrames`), their last pose standing
  between them, a turn missed without a newer snapshot taken at the next. The palettes are not the snapshot's: it reads them at the
  frame's first visibility test, before the game animates the bones for the frame it draws (2026-10-24:
  in the helicopter a lamp's shadow of Snake trailed his moving arms and face; at the kick 10 to 15% of
  the palettes had moved on, every kick in the next game frame). Each main-camera draw of a skinned mesh
  (`m_useWeightCount`, `b5` `c8.x`, set) gives its bones instead (`VSBones` `g_vsBone`, `b6`: 32 3x4
  rows, a mesh's palette through its bone group), its model found by its place (the view's inverse
  times `m_viewWorld`'s translation, within 2 cm of the character's matrix) and its mesh by its index
  range (the FMDL's most detailed faces: first face plus the level's first, and its count); bones no
  draw had are read again at the kick; the log counts the draws placed. A character whose refit finds no scratch
  is left out of that frame. Its instances carry `GI_INSTANCE_MODEL | GI_INSTANCE_CHARACTER`. The props
  and weapons a character holds are skinned models of their own; the player's rifle and pistol were
  missing until 2026-10-23, left out for their rounded matrices (see "Characters"): found by logging the
  skinned draws no character showed, while draw capture still ran. Marked soldiers' silhouettes
  (layer bit 0x20, see "Characters") are left out: the game draws them in the main view only.
  A character's meshes are taken as the main view shows them, not as its shadow maps do (2026-10-24):
  its meshes with shadow bit 1 (drawn into the shadow maps only: stand-ins) are left out, those with
  shadow bit 0 (main view only) and see-through ones (alpha bit 6) taken, the see-through ones cut out
  by their alpha; its other forward meshes the main view alone shows (alpha bit 4 with shadow bit 0) stay out, and its
  glass is glass (see "Ray-traced reflections and direct lighting", "Glass and mirrors"). The helicopter's
  windows (model `84a12883d81ea5e3`, meshes 12, 13, 17, 21, 22 and 25) were taken until 2026-10-25 and
  shaded its cabin: the shadow probe found the cabin's sunward surfaces blocked by mesh 13 0.2 to 1.8 m
  away, and the camera's ray meeting it at the window, 2.7 m before the game's surface. Before, the shadow probe on a woman in the sun found her hair missing (every mesh of
  its model left out: the rays saw her bald, 1,270-triangle head, and its outline crossed her hair as a
  jagged shadow) and a 40-triangle stand-in of her outfit lying on her skin, blocking her neck's and
  chest's sun rays within a centimetre. Rigid models keep the shadow maps' meshes (a pylon's lattice is
  a stand-in, its visible mesh is not cast), and since 2026-10-25 also take the opaque meshes the main
  view alone shows (shadow bit 0, no alpha bits 4, 5 or 7): a building casts its shadows with an outer
  shell, and a room's inner walls, floor and ceiling have shadow bit 0. Without them a shelf's shadow
  hung below it, a lit line between, and a dark line crossed the wall above a door frame: the debug view
  "Shadow ray starts" showed the room's walls farther than the game's by 3 cm or more, its floor and
  ceiling with no surface near, and the shadow probe found the start on the back of the shell (model
  `84a120f9301becbe`, mesh 21) 7 cm behind the wall, with 61 of the wall's 64 global illumination rays on
  back faces. Main-view cut-out meshes and decals stay out: taken, crossed cards (model
  `84a1da1c1308e887`, mesh 3) 44 cm above a road, where the game showed nothing, cast a moon shadow.
  Since 2026-10-26 a rigid model's solid stand-ins (shadow bit 1 without alpha bits 5 or 7) stay out
  too: with the main view's own meshes in the scene they are offset, simpler copies the camera never
  sees, and blocked light where nothing was drawn. In the prologue's hospital a building's 25-triangle
  stand-in (model `84a1b19dea6952c1`, mesh 9) kept 80 to 100% of a room's main lamp, an unshadowed spot,
  off its wall 0.9 m from it (the lamp probe), and the scene view went red over the room: the camera's
  rays met stand-ins short of what the game drew. Cut-out stand-ins stay in, for the main-view cut-out
  meshes left out (the pylon's lattice). Since 2026-11-07 only rays towards lights meet them
  (`MeshRole::CutOutStandIn`: `GI_GEOMETRY_CUT_OUT | GI_GEOMETRY_SHADOW_ONLY`). In Africa's jungle each tree
  fern's fronds (model `84a1f5deb4c61e59`, mesh 0, alpha 0x80 shadow 0x01) are drawn in the main view alone,
  and the game casts them through a canopy card (model `84a3bde77c6368f3`, 10 triangles, about 22 x 22 m,
  alpha 0xa0 shadow 0x42) 14 to 20 m up, one a tree. Met by every ray, the cards were a lid over the forest:
  the camera's ray met one at 36 m where the game drew ground at 105 m, they stood in front of 14% of the
  frame, and the floor under them lost the sky's light while the sun's shadow matched the game's.
  Their fronds are cut out and are in the scene only beside a solid stand-in, as since 2026-11-09: alone they
  are dropped, and the card casts for them. In, the fronds cost every global illumination and reflection ray
  4.5 ms of the case's 6.7 ms frame (1280x720, 240 frames), the card 2 ms, for the same shade. Since 2026-12-13 a
  main-view cut-out mesh is also kept beside a cut-out stand-in with half to all of its indices, a copy of it whole
  or of one side of a two-sided sheet: an Africa hut's roof sheets (model `84a27e67b9d55369`, meshes 2 and 3, alpha
  0x80 shadow 0x41, 94 triangles each, copied by mesh 7, alpha 0xa0 shadow 0x42; `84a2337a5207b6a4`, 216 triangles,
  copied by 108; `84a13ef212224ab2`, alpha 0x20, 64 triangles, copied by 61). Dropped, the sheets left the rays to
  start on the roof under them, and their copy, 0.2 m above, shaded 14.8% of the frame the game lit (case
  `rt-shadow-africa`). A canopy card has a hundredth of its fronds' triangles, so the fronds stay out; a small tree's
  leaves beside a copy of near their size (`84a1611a5be66031`, 377 triangles and 345) come in as the sheets do. A
  structure whose
  meshes all let a light's rays through is
  `GI_MASK_VIEW_ONLY`, which those rays skip whole, so its fronds may take an opacity micromap. A jungle tree
  with a canopy card is skinned, and so was taken for a character until 2026-11-09, its card dropped with its other
  stand-ins: the sun then reached the floor the game's map shades (`84a0fe379b794365`, no shadow over 12.5% of the
  frame at the case's rock). A character's stand-in with the decal alpha bit is now kept as a rigid model's cut-out
  stand-in, for rays towards lights alone; those without it stay dropped, as a woman's outfit's was (2026-10-24).
  Since 2026-10-27 a solid stand-in is kept again where its model's main view shows cut-out meshes the
  scene leaves out (shadow bit 0 with alpha bit 5 or 7), as the only thing the rays have of them, and
  only for rays towards lights (`GI_GEOMETRY_SHADOW_ONLY`, `StopsRay`): every other ray passes it, and
  the eye's ray does not take it for a pixel's own surface. Mother Base's scaffolds' white tarps cast no
  ray-traced shadow: their sheets (model `84a07d3c8f5c1982`, meshes 3 to 8, alpha 32, shadow 1) were
  drawn in the main view only, their 72-triangle stand-in (mesh 12, shadow 2) into all four sun
  cascades, and neither was in the scene (an F10 frame, matched by the meshes' index ranges). The
  stand-in is a 33 cm slab around each sheet, its faces 16.3 cm off it: met by every ray, a sheet's
  global illumination rays would meet its inside, as a wall's met the faded-out shell (see "Model",
  `+0x1B8`). Of 110 shown rigid model files there, 4 had solid stand-ins and 3 of them, all scaffolds,
  main-view cut-outs; the hospital building has none (its left-out meshes are glass), so its stand-in
  stays out.
  Since 2026-10-27 every other rigid solid stand-in is kept too, for the sun's rays alone
  (`GI_GEOMETRY_SUN_ONLY`, `StopsShadowRay`). At Serak Power Plant a room's walls (model
  `84a3e8003e2406b0`, meshes 2, 4 and 11, shadow bit 0) and a cave's rock overhang (model
  `84a2b02d4835dd8b`, mesh 0) are drawn in the main view only, and their stand-ins (meshes 3, 5 and 12;
  mesh 1) into the sun's shadow maps: mesh 12's 180 indices from 1122 were drawn four times into the
  8192x8192 atlas, once a cascade (an F10 frame, matched by index range). With both out of the rays, the
  sun lit the room's lockers and the cave's walls where the game kept them dark. A lamp's rays pass
  these stand-ins only from a lamp within the stand-in's box (`StandInHolds`, `GIGeometry::standInBox`), as
  the hospital's, an offset copy of the wall, kept a room's lamp off it. Passed whole until 2026-12-03, they
  let lamps through buildings whose walls and roof are main-view-only: in an Afghan cabin (model
  `84a1cd8650a1dc02`, meshes 1 and 7 shadow bit 0, stand-in mesh 2) a lamp outside lit the floor through the
  roof, 0.046 of lamp light against 0.00007 with the stand-in blocking it (`lamp-diffuse`, the same frozen
  frame at 20:00). A reach along the ray instead (passed within 50 cm of where the rays leave) left a wall
  strip by the cabin's opening lit, 0.0075 against 0, and in the prologue's hospital, whose lamps sit in the
  ceiling against the stand-in, the lamp light on a face changed by a median 200% from frame to frame against
  4.5% passed whole (two captures 7 frames apart). The diagnostic `stand_in_lamps` (Comparisons, "Lamps pass
  building shells") switches to passing them always (1) or never (2). Should the sun-only rule
  mislead too, the exact rule is the game's per-draw pass masks: which shadow maps each mesh is drawn
  into.
  Open: a tarp on a fence (model `84a1bc5b4702c16b`) is a
  main-view cut-out (mesh 2) cast in the game by a flat 4-triangle stand-in (mesh 3, shadow bit 1) up
  to 25 cm off it, so its shadow rays start on the stand-in or meet it, in patches that change with the
  distance; taking a rigid model as its main view shows it, as a character is, would fix it, untried
  as it may drop a building's shell. The shadow probe lists every model at a character's place
  with all its meshes: each one's group and state, alpha and shadow bytes, whether it is shown and drawn
  (posed by a draw this frame), and the meshes left out.
- **Model files read once.** A model the game has not placed for 600 frames is let go and its file
  read again when the game places it again. The 600 frames count from the model's arrival: counted from
  frame 0, a model the frame's lists did not place went as it came, and the walk of the model list
  queued every listed model's file, rigid ones too, before its other tests. In one session that read
  105,181 files for about 1,600 models.
- **Vegetation.** The object brush's placements join the game's models in the snapshot
  (`engine_brush.cpp` reads a block once, when first seen). The bushes' and grass's meshes are flagged alpha 0xA0 (a
  cut-out decal) and shadow 0x41 or 0x40 (bit 0: no shadow; the game draws none for its vegetation), which
  the models' rule leaves out: models from the brush's plugins take them as cut out. In the first session
  with the brush (Afghanistan, 25 blocks) the captured meshes fell from 1,800 to 167 and the geometry pool
  from 91% to 16%. Placements come grouped by model, so the renderer looks a
  model up once a run.
- **Mesh roles** (2026-10-27). `scene_description.cpp` gives each mesh of a model file its role from
  its material where that says (glass, a mirror, a self-lit mesh), else from its alpha and shadow bytes, whether the file
  has bones and its model source, by the rules above ("Characters", "Vegetation"): solid, cut-out, leaf, hair, main view
  only, shadow only, or dropped. The
  role alone sets its row's flags. `tests/scene_description_tests.cpp` keeps the cases measured in the
  game as rows. Checked against the code before it for every alpha and shadow byte, rigid and skinned
  and from each source, every mesh had the same flags but two kinds. A rigid model's solid stand-in the
  main view draws too (shadow bits 0 and 1), beside main-view cut-outs, was kept as both main view only
  and shadow only, which no ray stops on (`StopsRay`): it is dropped. The 15 F10 `models.txt` dumps of
  2026-10-26 and 27 had none (one mesh with shadow 0x03, in a model without main-view cut-outs, was
  dropped already). And a skinned file the object brush asked for first gave its see-through meshes
  both leaf and hair: they are hair now. The brush never places a skinned file, so only a character of
  the same file could show it.
  A model file is read once, by its path hash, with the roles of the source that asked for it first;
  the object brush's differ from the others'. The log counts the files the brush and another source
  both asked for ("asked for by the object brush and another source"), to see whether it happens.
- **Leaves let light through** (2026-10-24). The brush's cut-out meshes are leaves (`GI_GEOMETRY_LEAF`;
  its props stay opaque): a thin surface that reflects and lets through light diffusely, as pbrt's
  `DiffuseTransmissionMaterial`. Where the global illumination's rays hit one (`HitDirectLight`), it adds
  half of what its albedo would reflect from its far side (`LeafTransmittance`; green leaves let through
  a half to two thirds as much light as they reflect, by leaf optics measurements such as PROSPECT): the
  sun, through a shadow ray from that side when the sun is behind it, and the sky, whose one ray goes to
  the far side in proportion to what it gives there (a chance of 1/3), each side's ray counting 1.5.
  Before, a bush was black inside with the global illumination on: the shadow probe found every one of
  a bush pixel's 64 rays meeting leaves within a metre, each lit on its outer side alone. The sun's
  shadow rays still stop at a leaf: the light it lets through is scattered, and its glow carries it to
  what is around. Trees placed as models are not flagged yet.
- **The sea** (`GI_INSTANCE_SEA`, 2026-10-30): a plane at the sea's level under the eye, one-sided as the
  terrain; see "Sea".
- **Draw capture (removed).** Until stage 5 (2026-10-23) what the scene lacked was captured from the
  game's draws: each draw made again through stream output into a ring, turned into world positions at
  the kick, scattered into the pool by entry, kept while the game drew it and culled against a depth
  pyramid when it stopped, with the frame's skinned meshes in one structure built every frame. Once the
  visibility managers were read in full (see "Scene objects", the chunk tags), a second of every draw in
  Africa found the main view's and the shadow passes' rigid draws all in the scene but the sky dome and
  spare soldiers' gear parked about 200 m under the map, and the helicopter's interior added nothing.
  The capture went, with its kernels (`Scatter`, `ClearBounds`, `BuildDepthPyramid`, `CullCaptured`), the
  transfer texture, the per-frame structure, the captured instances' masks and the coverage checks. The
  camera and the terrain's inputs still come from the draws (`gi_inputs.cpp`).
- **Offline checks** (`%TEMP%\phantom-rts\harness`): every earlier mode gives the same numbers, with the
  D3D12 debug layer quiet; mode `multipart` puts the post (eight corners shared through indices, opaque)
  and the alpha card (cut-out) in one model, one structure, and gives the same shadows as `alphacard`.

## Ray-traced shadows

With **Ray-traced shadows** on, the sun's shadow comes from rays traced through the ray-traced scene
(see "Ray-traced scene"), in place of the game's
shadow map, soft shadows and sun contact shadows. The scene runs for them with the global
illumination's light on or off; `kick_traces::Asked::runsRayTracedShadows` turns them on, and the
light passes run only with `runsLight`. Lamp contact shadows stay as they are: lamps are not ray
traced here (see "Ray-traced lights"). With DLSS Ray Reconstruction denoising, the rays go out without the
denoiser (see "Ray Reconstruction").

- **Rays** (`TraceSunShadows` for one ray and `TraceSunShadowsMulti` for two or four, in
  `src/features/ray_traced_shadows/shaders/gi_shadow.hlsl`). `g_Frame.rayCounts.x` rays a pixel (**Sun shadow
  rays**, 1, 2 or 4 at the render size; one by default), each from the depth's world
  position towards a point on the sun's disc (uniform over the disc of the sun size's angular radius, a new point
  each frame), up to 5 km, their visibility averaged. Ray Reconstruction gets that average light directly; SIGMA's
  penumbra input takes the nearest blocker (or the cloud layer), and a coin toss against the average light past
  hair, glass and clouds. The sun's direction is the sun
  pass's (`cPSLight` `c0`), noted the frame before, as the scene is traced before that frame's sun
  pass is recorded. With traced reflections, no ray where the G-buffer's normal faces away from the sun (its cosine under
  -0.05) on a pixel without translucency, which the sun pass leaves without sun whatever its shadow: it takes a blocked
  ray's shadow, for the denoiser too. Not without them: the sun passes with the sky reflection light that
  by the same shadow. The G-buffer pack marks those pixels in the normals' alpha (1; 2/3 where the specular
  target's translucency is set, on the sea, or without that target; 1/3 on foliage; 0 on the strand hair).
- **Which faces cast** (`StopsShadowRay`, 2026-10-26). The game draws its shadow maps with front faces
  culled (1,227 of 1,267 shadow map draws in a capture of the prologue's hospital; the main view culls
  back faces), so an opaque surface casts from its back alone, as the light sees it. Rays towards the
  sun and the lamps do the same: an opaque surface they meet on its back lets them through, past copies
  of the surface and in the closest stretch by the next hit, further on by tracing the ray again with
  every triangle looked at, only when the first hit found was such a surface. Cut-out geometry, which
  the game mostly draws two-sided (most of the 40 two-sided shadow draws), casts from both sides. The
  global illumination's light and sun rays at its hits do the same; its sky rays and bounces see both
  sides. Before, the hospital corridor's windows, one-sided cards facing out (seen from outside, culled
  from inside), kept an outside searchlight out where the game lets it in through them. A rigid model's
  meshes the game never draws into its shadow maps (shadow bit 0, `GI_GEOMETRY_NO_SHADOW`), which the scene
  takes for where rays leave a room's walls and for the global illumination, do not stop these rays at all:
  one in a stairwell's windows (model `84a083c0196e01e1`, mesh 0) kept the moonlight, a shadow-mapped spot,
  off the wall it lights in the game. A character's main-view meshes still cast (its hair), but its
  see-through ones the game never casts with (cut-out with shadow bit 0, or alpha bit 6:
  `GI_GEOMETRY_HAIR`) only in part, since 2026-10-26: every ray towards a light, the sky's included,
  keeps half its light past each layer it crosses (`HairTransmittance`, `PassHair`), the idea of deep
  opacity maps (Yuksel and Keyser, 2008). Taken as solid, hair cards (Snake's: model `84a0c8705a4a98ca`,
  meshes 18 and 19, alpha 0xa0 shadow 0x01) cast hard, fully dark shadows the game never shows. The lamp shadows
  count the share that gets through, and the hair's distance for the filter's penumbra; the sun's rays,
  whose denoiser takes a pixel as lit or not, are lit with that share as their chance. So the rays
  towards lights take what the game's shadow maps hold, but for the solid stand-ins left out. Diagnostics,
  "Shadows from every surface (old)" (`shadowDiagnostics.x`), goes back to every surface casting from both
  sides.
- **Where a ray leaves** (`PixelSurfaceAt`, for the sun's rays, the lights', the debug view's, and the
  global illumination's and path-traced reflections' first rays; what the game draws in front of the
  rest, glass, mirrors and rivers, keeps its own start, as its surface is not in the opaque depth). The
  sea's pixels (the pack's albedo alpha 0, where the sea's own depth is the G-buffer's) leave from the depth's
  point: the scene holds only a flat plane in place of the waves (see "Sea"). Searched for, the plane was the
  surface where a wave came within reach of it and the wave's point was elsewhere, so the sun's shadow on the
  water jumped between the two as the waves moved, and the water beside a hull took the hull's wall behind it
  (a debug case at Mother Base, 2026-11-05, the shadow-start debug view). Nor is the plane any other pixel's
  surface: it is passed as a stand-in. Nor is the terrain's top where the game drew a surface facing the other way
  (`IsTerrainFacingAway`): the terrain stands up to 3 cm off the ground the game draws, above it there, so a prone
  Snake's arm dipped under it, the search took the terrain 4 cm before the arm's underside as its surface, and the rays left
  upwards into the sky, a pale band along the arm at 2.4x the arm's light (a debug case, 2026-11-05). From the
  arm itself, the rays heading down passed under the one-sided terrain and met the sky too (58 of 64 escaped), so
  the global illumination's and the opaque reflections' first rays from a model or character sunk under the
  terrain by less than a quarter metre (`SunkUnderTerrain`) that head down and meet nothing take no light: they
  meet the game's ground just below, which the scene lacks. The arm's underside's light fell from 0.35 to 0.12, the
  open ground's being 0.30; the rest of the frame stayed within 2%. The gap is the game's own: its terrain shader
  (`NewTerrain_Depth`) samples the same heightmap as `TerrainHeight` with no morph or displacement, but at the vertices
  of its patches, whose grid coarsens with distance (32, 16, 8 or 4 cells a patch, a patch 1/128 of the heightmap and
  up), where the scene's ring cells are 1 m; between the vertices each draws a straight line, so the two part by up to
  3 cm, the game's ground above the scene's in one place and below in the next (the probe, 2026-11-05: within 0.3 cm
  under a metre from the camera, 1 to 2.5 cm below 1.4 to 2.3 m away on a slope). Along a camera ray grazing the
  ground that gap is about 10 cm, past the search's reach, and pixels by a boot resting on a slope left from the
  depth's point, lifted 2.3 cm into the boot: their ground was black, 7x darker than the game's. Where the search
  misses, a second one takes the terrain alone (`TerrainUnderPixel`, instance mask `GI_MASK_TERRAIN`) within 3 cm of
  the depth's point along the terrain's own normal (not the G-buffer's, whose bumps read 3.6 cm for a 1.8 cm gap),
  where the G-buffer's normal is within 60 degrees of the terrain's, and only for pixels within 6 cm of the scene's
  terrain height: traced for every missed pixel, it cost 0.3 ms at 4K on a tin roof the scene leaves out. A ray from the eye through the pixel looks for
  the scene's own surface near the depth's point (within 3 cm plus 2% of the distance; cut-out geometry
  by its alpha, stand-ins passed), searching that stretch alone: the game hides what comes between the
  camera and the player (a bush the camera backs into) and the scene keeps it. Searched from the eye,
  the ray stopped on its leaves and those pixels left from the depth's point, inside the coarser rock
  behind for some, so the hidden bush's leaves showed as shadows on what lay
  behind (the shadow probe, 2026-10-24: the camera's ray met leaves 0.1 to 1.4 m away, the game's
  surface 2.4 to 5.9 m). A hit whose triangle, as the scene's table has it, does not hold the hit (farther from it than
  1 cm plus 0.1% of its distance, well past float error) is taken as not found: on Intel Arc under Proton some hits
  name another triangle of their geometry (a terrain patch's hit named the triangle 480 before its own, 60 m away),
  and the rays left from under a cliff in triangles of shadow on the road. A dark triangle on a rock went with the
  same check, most likely the same fault (debug cases, 2026-12-21). Found, the ray leaves its exact
  point on the triangle, a shadow ray from the side facing the light (an opaque surface whose own face turns
  away from it keeps the eye's side, so its triangle stops the ray instead of the ray passing the backs of
  the wall and lighting its bumps), lifted off it along the normal by 16 float
  steps of the point's largest coordinate (`LiftOffTriangle`; coordinates under 128 m count as 128),
  and nothing near it is skipped. That is about 2 mm at 1,200 m from the map's origin, where the game's
  maps reach. The point comes from the triangle's corners and the ray is traced in the instance's own
  space, each a few steps of the largest coordinate off in any direction, as a character's transform
  turns the error of one large coordinate into the others. Wachter and Binder's offset
  (Ray Tracing Gems chapter 6: 256 steps of each coordinate on its own, which rays leaving a hit kept
  until 2026-11-06) failed both ways, found by the shadow probe on 2026-10-24. In the
  field it lifted the start about 3 cm: Snake's chest was shadowed in strips along the folds of his
  suit, the start inside the next fold, 5 to 6 mm under its surface, the ray blocked at 0.00 m leaving
  it. In the helicopter, whose floor lies near the map's origin across but 1,200 m up, it lifted next
  to nothing off a face turned sideways (0.0 mm): the ray hit its own triangle from inside in every
  other frame, black blotches flickering on his face. Where the game
  drew something the scene lacks, or holds at another level of detail too far off, it leaves from
  the depth's point along the G-buffer's normal, offset by 2 cm plus 0.2% of the distance, skipping
  copies of the surface just above it ("Copies of a surface" in `gi_common.hlsli`). Until 2026-10-24
  every ray left that way: a lamp's hard shadow showed the skip taking a character pressed to a wall
  for a copy of the wall, light through his back in patches ragged along the wall's bumpy normals.
  The global illumination's and the opaque reflections' first rays all left that way until 2026-11-02,
  and do now only where the scene has no surface near the depth's point. In a room's inside corner the
  lift, 4 cm at 10 m, followed a bumpy normal through the next wall; from inside a wall a ray towards
  the sun passes the backs of its faces, so whatever those rays met was sunlit, and the
  corners lit up in bright seams (a debug case: 0 of 64 rays reached the room from those pixels, 60 to
  64 from their neighbours), and that room's back wall took about half its light that way. A bumpy
  normal also tilts some rays under the triangle they leave. They are mirrored back above it
  (`MirrorAboveSurface`): left there, the reflections' showed as white veins along the bumps of a dark
  wall, whether copies of the surface were skipped or not.
  They went on skipping copies from their new start until 2026-11-03, as their rays stop on any face
  where a shadow ray passes undersides. That risked what it had done to the shadow rays: a wall's next
  facet in a shallow crease, or a character against a wall, taken for a copy and passed. Without the
  skip no fault was measured gone and no dark undersides appeared: in that debug case's room the skips
  a frame fell from 280,000 to 211,000 while its light and cost stayed within two runs' noise, and the
  ruins' and Snake's boots on a deck read the same. The stretch passes stand-ins since then too: a pixel
  behind one left from the depth's point, though only 48 of 134 recorded debug cases had any there, the
  worst 0.47% of its frame.
- **Rays leaving a hit.** They leave by `LiftOffTriangle` too, and skip copies of the hit's surface
  within its copy tolerance, a copy being a parallel surface whose back they meet (on a model, DXR's
  front face), or cut-out geometry from either side. Until 2026-11-06 they left by Wachter and Binder's
  offset and took any parallel surface for a copy. In a dark room (a debug case) a pipe 1 to 2 cm off
  the wall glowed orange along its length, as did a poster's frame, a bed's head and a cabinet's edge:
  half the bounce rays from the pipe's back went past 9 m and lit the sunlit walls outside. Either
  fault alone kept the leak: the 3 cm lift started them inside the wall, past the wall's sun-only
  stand-in, and from a 3 mm lift the wall facing them counted as a copy of the pipe. With path tracing
  (720p render) the band beside the pipe was 5.8 times the wall's light, 5.4 with the lift alone, 5.7
  with the copy rule alone and 1.1 with both, its light from the rays 83 times the wall's before and
  half of it after. At 4K the frame cost 0.25 ms less (19.52 to 19.27 ms, two runs each in turn): the
  bounce rays no longer reach cache cells far outside.
- **Cut-out meshes.** A model mesh the game alpha-tests (FMDL alpha bits 5 and 7, see "Scene objects",
  mesh flags) is cut-out geometry: non-opaque in its structure, so only it reaches the rays' candidate
  code. In the captured-mesh era the shadow rays' alpha test on the captured grass and bushes' cards (5
  to 8 million triangles) took 8 to 47 ms; the brush's vegetation meshes with their textures cost 1.5 to
  2.6 ms.
- **The game's alpha on cut-out meshes.** A loaded model's cut-out mesh (its alpha bits other than
  translucent, or a shadow-only lattice) is cut-out geometry with its texture coordinates (the FMDL's
  UV0, two halves) in the fourth float of each pool vertex and its base texture (see "Ray-traced
  scene", textures and alpha test). The sun's shadow rays and the shadow debug rays sample its alpha
  where they cross a triangle (`CutOutBlocks`) and pass where it is below the threshold, inside the
  shadow map's range and beyond it. The global illumination's rays test it too (2026-10-23), with a cone
  a pixel wide where they start that spreads as a pixel's angle does (`LightCone`), and let cut-out
  geometry without its texture through: taking every triangle as opaque, as they did since the
  captured-mesh era (when testing alpha made them about five times as costly, 8 to 43 ms), a bank of
  grass was a heap of solid cards to them and went dark. Before, in the same spot, the global
  illumination's ray passes took 0.85 ms (probe rays 0.41, second bounces 0.19, hit lighting 0.24) of
  5.1 ms. Cut-out meshes without their alpha yet are left to the shadow map by the sun's rays.
  Offline harness mode `alphacard`: a card clear on one half shadows exactly with the other.
- **The game's terrain from its heightmap.** The terrain shaders (`NewTerrain_Depth`, `_Shadow`)
  read a virtual heightmap: `virtualUv = v0.xy x c9.xy + c9.zw` (b5, per patch), the page table at
  `t0` (`B8G8R8A8`, 128 x 128: tile x, y and level of detail as texel x 255.4, floored), the height
  atlas at `t1` (`R16_UNORM`, 1024 x 2048), `physicalUv = (frac(virtualUv x b4.c0.xy x 2^-level) +
  tile.xy) x b4.c0.zw + b4.c1.xy`, and world = `(u, height, v) x c10.xyz + c11.xyz`. The draw hooks
  (`gi_inputs.cpp`) note these at the main view's first terrain draw a frame (`engine_scene::noteTerrain`); the kick copies
  both textures' most detailed level into shared textures (`t14`, `t15`) and reads `b4` back now and
  then. `TerrainGrid` (gi_scene.hlsl) makes four rings of 256 x 256 cells around the camera, 1, 4,
  16 and 64 m cells (256 m to 16 km), two triangles a cell sampled as the game's shader samples, the
  cells an inner ring covers inactive (NaN). A ring's corner moves in steps of eight of its cells; a
  ring that moves, or whose inner ring moves, is made again and its structure built again
  (`ALLOW_UPDATE`); every 120 frames, staggered, it is made again and refitted as finer pages stream
  in. A ring whose build finds no scratch left that frame is left out until it is built. Their
  instances carry `GI_INSTANCE_TERRAIN` (brown in the shadow debug view). Harness modes `terrain` (flat heightmap at
  the ground: the same shadows as `beyond`) and `terrainhigh` (a metre up: everything shadowed).
- **The game's own terrain patches** (2026-11-06). The game draws its terrain as patches of the virtual heightmap:
  `NewTerrain_Depth` and the G-buffer's `NewTerrain_PackedMaterial*` place each vertex alike, `virtualUv = v0.xy x c9.xy +
  c9.zw`, clamped to 0.999756, the height read there, `(u, h, v) x c10 + c11`, with no morph or displacement. `v0` comes
  from one static patch mesh (1,501 vertices of two halves, `R16G16_FLOAT`, uv 0 to 1; 130,980 16-bit indices), its index
  buffer holding grids of 32, 16, 8 and 4 cells across with their stitched edges; a patch near the eye is 1/128 of the
  heightmap (64 m, 2 m cells), coarser away from it. The 1 m ring cells sampled the same heights at other points, so the
  two grounds parted by up to 3 cm either way: the glow under a prone arm and the black ground by a boot above. The draw
  hooks (`gi_inputs.cpp`) note each main-camera terrain draw's `c9`, `c10`, `c11` and index range, and the mesh's
  buffers, their vertex format from the input layout (`game_shaders::positionFormatOf`, from ReShade's `init_pipeline`);
  the kick reads the mesh back once (`ray_tracing.cpp`). The scene (`scene_contents.cpp`) gives each ring the patches wholly
  inside it and clear of the ring inside it, nearest first, up to `GI_TERRAIN_PATCHES` and `GI_TERRAIN_PATCH_TRIANGLES`
  a ring; a patch across a ring's edge stays the rings'. `TerrainPatches` (gi_scene.hlsl), once a ring, writes their
  triangles as the game places them, and `TerrainGrid` collapses the ring's cells under them to a point. They are each
  ring structure's second geometry: as a structure of their own, every ray near the ground crossed two, and the sun's
  rays cost 0.35 ms more at 4K than with the ring alone; merged, 0.03 to 0.08 ms in all, 0.07 ms with 168 patches in a
  view over the ruins to the horizon. Other patches than the
  last build the ring's structure again, as which triangles are active changes (+0.34 ms in a frame forced to every
  frame), decided before the ring's own build: a frame that both refitted and built it removed the device. Measured
  against the game's depth: within 0.06 mm on a slope; at the ruins and the first debug case's spot some triangles lie
  3.0 mm under the game's, the game never below; not explained by the textures bound, the samplers, the page-table
  constants, the draws' transforms, a second index buffer, pixel-shader depth or fused arithmetic. In that view over the
  ruins, on the same pixels: past 2 km 53% of the rings' ground stood over 0.3% of its distance off the game's, the
  patches' 0.5%; 512 m to 2 km about half stays off with or without them (median 0.17% to 0.06%), the game's depth there
  nearer than both; not looked into.
- **Inside and beyond the shadow map.** Each ray works out how far its pixel lies past the game's
  shadow map range, as `SunLight_DL_CS_ES` fades its shadow to lit there (`cPSLight` `c8.x`, `c8.y`
  and `c6.x`, noted from the shadow-mapped sun shaders): 0 inside, 1 past the fade. Cut-out geometry
  with the game's alpha is tested by it everywhere. Cut-out geometry without it (its texture not copied
  yet, or a mesh without texture coordinates) lets the rays through inside, where the game's shadow map
  has its shadow; beyond, each such triangle a ray passes blocks it with chance 0.5 times that share, so
  it casts a half-transparent shadow that the denoiser averages. With the rays alone (the default, see
  "Sun pass") there is no range: such geometry blocks with chance 0.5 everywhere.
- **Denoiser.** NVIDIA's NRD 4.18 (`SIGMA_SHADOW`), at the render size, integrated natively
  (`shadow_denoiser.cpp`; the camera, format and texture-pool helpers it shares with the global
  illumination's denoiser are in `nrd_common.hpp`): its own root signature, pipelines, shader-visible
  heap, a texture per pool entry, each texture's state tracked between its dispatches. Its guides and
  input are written by `TraceSunShadows` (one ray) or `TraceSunShadowsMulti` (two or four; `gi_shadow.hlsl`): `IN_PENUMBRA` (R16_FLOAT) is
  `SIGMA_FrontEnd_PackPenumbra(occluderDistance, g_Frame.shadowParams.x)`, the blocker's distance times
  the sun's angular radius, `NRD_FP16_MAX` where the pixel is lit, and 0 on a surface NRD takes as
  backfaced (the path-traced opaque pixels whose normal faces away); a shadow cast only by the clouds
  uses the cloud layer's height as its occluder distance. Past hair, glass and clouds, the pixel is lit
  with the chance the rays' average light gets through. `IN_VIEWZ` is the linear view depth (the sky's beyond
  `GI_SHADOW_DENOISING_RANGE`), `IN_NORMAL_ROUGHNESS` is
  `NRD_FrontEnd_PackNormalAndRoughness(normal, 1, 0)` (R10G10B10A2) and `IN_MV` is 2.5D motion: the
  camera's (`CameraMotionOf`), or the game's moving-mesh velocity where it drew one (see "Velocity"),
  de-jittered as the light's; a moving mesh's depth change comes from the last frame's view depth where
  it was when that lies within 10% of its own. `SigmaSettings.lightDirection` is the sun's direction;
  the history is NRD's default five frames (`maxStabilizedFrameNum`), cleared on the first frame and
  restarted on a camera cut or after Ray Reconstruction. NRD writes its packed shadow (square root) to
  `OUT_SHADOW_TRANSLUCENCY` (R16_FLOAT); `UnpackShadow` squares it into the shared shadow the sun pass
  reads. For DLSS Ray Reconstruction the rays write the shadow directly and the denoiser is left out,
  then restarts.
- **Sun pass** (`src/passes/sun_light_pass.cpp`, `src/passes/shaders/sun_light*.ps.hlsl`). The shared R16_FLOAT shadow goes to
  `t6` of the replacement sun shaders, with `g_rayTraced` in `b6`. By default (2026-10-23) the rays
  alone shadow the sun: the far shader lights everything, with the rays' shadow. With **Show vanilla
  shadows with RT** (`vanilla_shadows_with_ray_tracing`), inside the shadow map's range the shadow is
  the darker of the shadow map's soft shadow (PCSS, whatever its checkbox) and the rays', and it fades
  to the rays' alone where the game faded to lit; the shadow offset, clouds and height fade follow as
  before. Beyond the range the rays' shadow is the shadow. Until 2026-10-23 that mix was the only way,
  and the rays alone a diagnostic ("Ray-traced shadows only"). With every option
  off the shaders still match the game bit for bit on WARP (cascade blend on and off).
- **Timing.** The shadow is traced in the global illumination's Direct3D 12 frame, before its
  light passes. The sun pass and the resolve were in the same command list in every frame record
  checked (`frame-5289`, `frame-236525`), and that list already waits for the frame's signal; the
  sun pass's list is marked to wait as well, in case it is not. Until Direct3D 12 has traced a
  shadow at the render size, the sun pass keeps the game's shadows.
- **Diagnostics.** The cost table's
  measurement leaves them out first, so with the global illumination on that step is their own
  cost; the Direct3D 12 times are in the cost table, the log ("shadow rays", "shadow denoiser") and the scene
  status (Diagnostics, "Global illumination scene").
- **Shadow rays debug view and probe** (Diagnostics, Debug view "Ray-traced shadow rays"; needs
  the ray-traced shadows and an upscaler, as the upscaler's composite blends it over the image).
  `DebugShadows` traces each pixel's ray as the shadow rays do but towards the sun's centre, without
  chance, once as the shadow rays see the scene and once over the whole ray with cut-out geometry
  without its texture letting it through, and colours what blocks it: yellow cut-out geometry,
  lavender the game's models and characters ("Scene objects"), brown the terrain, olive cut-out geometry
  without its texture the rays let through inside the shadow map, magenta anything else only the whole
  ray finds; clear where the sun reaches. `ProbeShadows` does the same for the screen's centre pixel
  (the cross), with its global illumination rays, and the CPU adds the game's models whose bounds the
  ray crosses with each one's state and meshes. The probe is read back when the frame's slot comes round
  again, shown in the overlay with the denoised shadow, this frame's ray, the geometry pool and the
  structures waiting to be built, and logged ("Shadow probe:") whenever what blocks its ray
  changes, at most five times a second. When the terrain blocks it, the probe adds the hit triangle's
  highest corner as its ring was made, the heightmap's height there now and the level of detail resident
  there; every probe has its frame and the frames each terrain ring was last made. Checked offline on the
  four harness scenes, before the captured meshes went: each scene's shadow takes the expected colour.
  The probe also shows where the rays start: the scene's triangle they leave (or the depth's point), its
  normal and the sun's cosine to it and to the G-buffer's normal, which side they leave, the lift off it
  (`LiftOffTriangle`, or `OffsetFromScreenSurface` at the depth's point) and whatever that
  lift passes through, and whether the blocker is the start's own triangle or mesh. Added 2026-10-24 when
  Snake's chest was shadowed in strips along its folds, each ray blocked at 0.00 m by his own suit's mesh
  from inside. Each model it lists shows its meshes' alpha and shadow bytes and the meshes left out.
- **Shadow ray starts debug view** (Diagnostics, Debug view "Shadow ray starts"; needs the ray-traced
  shadows and an upscaler, with the probe). `ShadowStartColor` colours where each pixel's shadow rays
  leave (`PixelSurfaceAt`) against the depth's point and the G-buffer's normal: grey from the depth's
  point (no scene surface near), blue on a scene surface facing over 60 degrees away from the game's
  normal, red where the scene's surface lies nearer the eye than the game's, cyan where farther (clear
  up to 5 mm, full from 3 cm); clear on the game's surface. Built 2026-10-25 for the detached shelf
  shadow ("Ray-traced scene", "Characters").
- **Open: terrain blocking for one refresh** (2026-10-23, after the copy race was fixed). With the camera
  still, the probe showed a pixel's sun ray blocked by the terrain 140 m away (66 m above the pixel) for
  about 2.3 s, twice, lit otherwise: one ring made with a wrong height, the next refresh right again. The
  game's terrain vertex shader samples as `TerrainHeight` does, so either the game's page table and
  atlas disagree at the kick (streaming between the terrain draw and the copy) or a coarser level is
  resident there for a while. The probe's terrain fields tell the two apart.

Not handled:

- Lamps: they keep their shadow maps or none. Their draws come right after the kick, so a ray-traced
  lamp shadow would stall the game's GPU work for the trace. "Ray-traced lights" avoids that by drawing
  them again later.
- What the scene lacks: translucent meshes (alpha bit 6), the sky dome, and anything the game places
  outside its visibility managers, the object brush and the model list.
- Decals all cast as cut-out geometry until the game's own per-mesh pass masks are read (see "Scene
  objects", mesh flags): some decals the game never casts may shadow the surface under them.

## Ray-traced lights

With **Ray-traced lights** on, the game's point and spot lights (lamps, floodlights, the player's and
the soldiers' flashlights) cast shadows from rays traced through the ray-traced scene, in place of
their shadow maps or of none, and lights without specular get the game's. The scene runs for them on
its own if neither the light nor the sun's shadows run. Lamp contact shadows are off while it is on.
With DLSS Ray Reconstruction denoising, the rays go out without the filter (see "Ray Reconstruction").

- **The game's lights** (24 pixel shaders, `SSLighting2_*` and `Lighting_*_NA`, point or spot, with or
  without a mask, specular and a shadow map; their checksums in `game_lights.hpp`). Two draws a light
  in the light pass: the light's volume marks the stencil (colour writes off), then lights where it
  marked (ONE, ONE into both light targets). Their vertex shaders are one and the same: the volume
  comes in clip space. Every one reads `cPSLight` (`b3`, the light passes' view space) alike: `c3` the
  light, `c4` its colour and size (which only widens the specular), `c5` the way a spot points, `c6`
  the falloff (see "Screen-space shadows": `SSLighting2_*` `1 / d^2 - d^2 c6.w`, `Lighting_*_NA`
  `(1 - d^16 c6.z) / d^2`, a point's distance plus `c6.x`), `c7.x` the cosine past which a spot's cone
  cuts its light off, `c8` the specular's scale, the diffuse's and the shadow's strength. A mask (`t4`)
  is projected by `cPSScene` `c16`, `c17` and `c19`.
- **Flashlights**, read from frame dumps at night (2026-10-23): `Lighting_Spot_NA_Mask_NSpec_NShdw`
  (`fd570742642f09e699d193ffb02bf0df`), a 13 degree cone (`c7.x` 0.976) reaching about 30 m, colour
  (2101, 2254, 1537), size 0, `c8` (0, 1, 0): no shadow and no specular. The shadowed spot lights in the
  same frames (`Lighting_Spot_NA`, a 4096 x 4096 shadow map each, in command lists of their own after
  their shadow maps') were the bases' floodlights (60 degrees, size 0.24 m).
- **Flashlight brightness** (`flashlight_brightness`, 1 to 16, 8 by default). The game's flashlight gives
  2254 at 1 m (green, before exposure), 22 at 10 m, against moonlight's direct light of about 4 (the
  global illumination's log, `sun`, times 1024), and cuts off at about 30 m: barely brighter than the
  moon at 20 m, where a real 1980s incandescent weapon light (about 1,000 to 2,000 cd) is many times
  full moonlight at 30 m. The game's night is brighter than a real one, so its units are no measure of a
  real light; 8x is about such a light against the game's night. A flashlight's colour is multiplied by
  the brightness and its falloff's `c6.z` divided by its 8th power, which moves the end of its reach
  (`c6.z^(-1/16)`) the brightness's square root further, where the brighter light falls to the same
  dimness. Set when the light is noted, so its redrawn light, its shadow rays and its bounce all have
  it. Only the look: the game's guards see as before.
- **The jitter on the game's light volumes** (`src/game_light_volumes.cpp`, 2026-11-09). The volumes come
  in clip space, worked out on the CPU from the game's own camera, so the upscaler's jitter, which only
  goes into the scene constants, reached the depth they test but not them: a lamp's volume lying on a
  wall passed or failed the marking draw's `greater_equal` by that frame's jitter. Africa's villa lamps
  flickered with the camera still, `0.24%` of the pixels at DLSS Ultra Performance and `0.000%` with the
  jitter off, at 40 frames; the smaller the render scale, the larger the jitter in render pixels, the
  worse. All 24 of the game's light vertex shaders are one code under a name each (2026-11-09), so each
  is made from `game_light_volumes`' own, which adds `cPSScene`'s `c28` (the jitter in NDC) times `w` to
  the clip position and then works out the sampling position as the game's does: `m_renderInfo` times
  `m_renderBuffer.zwzw` from `cVSSystem` for the viewport within the targets. At the villa lamps after
  it, `0.000%` with the effects on or off. The lights drawn again add it to their copies of the volumes,
  and their bounds come from the volume through the unjittered `m_projectionView`. The shift is in NDC
  times `w`, so it holds for any projection: a perspective pass scales it with depth, and an orthographic
  one (`w` 1) moves by the jitter itself. It is read from the scene constants the draw binds, not from a
  camera of the add-on's: a light's draws bind the main camera's, which is why the jitter reaches them; a
  pass whose `c28` is zero gets no shift, so the shader is a no-op there rather than a wrong shift â€” the
  game without the upscaler, or a view the add-on did not jitter, such as the intro mirror's smaller one
  when the frames it starts on are not the main camera's. The redraw's jitter went missing from its constants on
  2026-11-27 (#145): the volume shader read it past the buffer's end, 0 on Windows, leftover memory under DXVK, where
  the lamps' volumes moved every frame and a floodlight's light came and went (Africa at night, 2026-12-21: 2.8% of
  the pixels changed by over 30% between frozen frames, 0.07% with it back). `PassConstants` is checked against the
  shader's four registers.
- **Drawn with.** Each kind of light (point or spot, mask or not, `SSLighting2` or `NA`) is drawn again
  with the game's own shader for it with specular and without a shadow map, which reads `c8.x` and the
  specular tables at `t8` and `t9`; a light whose own shader has no specular gets a scale of 1, as the
  game's other lights have. A kind whose shader the game has not loaded keeps the game's draws.
- **Recording** (`features/ray_traced_lights/local_lights.cpp`). A light's marking draw is made as the game makes it; its lighting
  draw is made without a pixel shader, so the stencil is left as the game leaves it, and noted:
  `cPSScene`, `cPSLight`, `cPSMaterial` (as the constant capture keeps them), `t0` to `t10`, `s8` to `s11`,
  the light targets and the viewport. Both draws are taken before the lamp contact shadows see them.
- **Which lights.** At the kick, the lights of the lists recorded and not run yet whose `cPSScene` eye
  is the kick camera's (within a millimetre) go to Direct3D 12 in world space (`cPSScene` `c8` to `c10`
  take the light passes' view space there), up to 128, those reaching the most pixels on screen first,
  so that past 128 the smallest go without, the same ones frame after frame; those reaching none are
  never drawn again. Among as many pixels the nearest come first, and exact ties go by the light's key
  (its kind, its place to the centimetre, its colour), so which lights go without depends on the lights
  alone, not on the order the game drew them in (since 2026-10-28; `light_choice.cpp`). (On 2026-10-23, with a bit a light, they were taken in the order of a hash map of
  command lists, which changes every frame: in a base at night with about 100 lights and 64 bits, a
  different 45 went without each frame and a spotlight flickered between its shadow and none.)
- **Soft shadows** (`TraceLocalLightShadows` in `src/features/ray_traced_lights/shaders/light_shadows.hlsl`, 2026-10-24). One value a
  pixel for all the lights together, the share of their light that reaches it: the ratio estimator of
  Heitz, Hill and McGuire ("Combining Analytic Direct Illumination and Stochastic Shadows", I3D 2018).
  Each light's diffuse light there without shadows (`LocalLightAt`, the game's own formula, with the
  G-buffer's normal) weighs it; **Shadow rays** rays a pixel (1, 2, 4 or 8; four by default) go to the lights in
  proportion (systematic sampling), each to a point on a disc of the light's radius facing the pixel,
  leaving the surface as the sun's do (see "Ray-traced shadows", where a ray leaves; cut-out geometry by
  its alpha, cut-out geometry without its texture letting light through) and ending short of the light
  by its size or 10 cm, whichever is more, as it sits inside its lamp's model. The share is the rays
  that get through over those traced. The game gives many of its lights no size (`c4.w` 0: every
  flashlight, the hall's spots; the floodlights 0.24 m, most lamps indoors 0.42 to 0.45 m); those take a
  bulb's 3 cm, as do the lights the game shadows with a shadow map (2026-10-24): their shader uses the
  size only to widen the specular (`AdjustLightSizeFromDistance`, size over distance), and its shadow is
  a fixed four-sample filter of the map, sharp whatever the size.
  Every traced light's light times the share is each light's own shadow where lights do
  not overlap, and the right diffuse light in total where they do; specular takes the same share. Each
  blocked ray also gives the penumbra its blocker casts from the light, `2 r t / (d - t)`, in pixels.
- **Filter** (`FilterLocalLightShadows`). Three edge-avoiding a-trous passes (Dammertz et al., 2010),
  1, 2 and 4 pixels apart, a 3 x 3 B-spline weighted by how near the neighbours' depth (2% plus 1 cm)
  and normal (cosine to the 8th) are; a pass blurs a pixel where the widest penumbra among its
  neighbours on the same surface is at least its step, so contact shadows stay as sharp as the rays
  found them while wide penumbrae are smoothed. Until 2026-10-24 the gate was the pixel's own penumbra:
  a pixel inside a soft shadow whose rays all got through found no blocker, so no penumbra, and kept its
  full light amid its smoothed neighbours (19% of a wall's soft shadow in `frame-159975`: speckles new
  every frame). The rays' starts on the lights' total and on each light's disc come from interleaved
  gradient noise (Jimenez 2014) and the R2 sequence from there, so neighbours sample unlike points and a
  pixel's rays cover a disc evenly; they were white noise. No history: nothing trails behind moving
  casters. Before 2026-10-24 each light took one ray to its centre
  and a bit, and its hard edge showed every pixel's difference.
- **Bounce.** With the global illumination on, the same lights light the surfaces its rays hit
  (`ChooseLocalLight` and `SampledLocalLightReaching` in `src/passes/ray_tracing/shaders/gi_hit_light.hlsli`), first and later
  bounces, besides the sun and the sky: every light's diffuse light there without shadows, as the game's shaders work it out
  (`LocalLightAt`: the falloff, a point's least and added distance, a spot's cap and cone, the colour
  in the sun's units), picks one in proportion (weighted reservoir sampling, a candidate a light), and
  a shadow ray to it, ending short of the light as the shadow rays do, adds its light over the chance
  it was picked. Since 2026-10-24 (see "Global illumination") a ray's first hit is lit afresh every
  frame, so a flashlight's bounce follows the beam; only the light past a bounce comes from the hash
  grid's cells, which average the picks over frames. Before, the first hits read their light from the
  cells too, and a cell takes 1/16 of a frame's light: a flashlight's bounce took one to three seconds
  to go after the beam moved on (logged four times a second: the brightest lit hit fell from 1.03 to
  0.036 within a quarter second, what the probes read from the cache took 1.3 s and the final light
  3 s). Indoors the game's probe light, which the global illumination replaces, held the lamps' baked
  bounce; without this an indoor hall lit by 47 lamps was dark but for their direct light (2026-10-24).
- **Drawn again.** At each list with a draw point, which waits for Direct3D 12, the immediate
  context draws the lights of the lists run so far before the list runs: each its volume as the game drew it (below), cut
  by a scissor to the light's sphere (a spot's: the bounding sphere of its cone) on screen, in the light
  vertex shaders' form (the clip-space position twice, then where it samples the light targets). On the
  volume's far faces the share (1 for a light not traced) goes into both light targets' alpha, 0 where
  the surface lies past them; on its near faces 0 where the surface lies short of them; then on the far
  faces its shader with specular, with the noted bindings and constants, adds its light scaled by that
  alpha (`DEST_ALPHA`, `ONE`), as the lamp contact shadows do. Never at once, before its own list has
  run: the copy of its volume (below) is on that list, and a later kick's rays are not waited for until
  the next draw point. Until 2026-10-26 a light in a list run after the frame's first draw point was
  drawn at once, which broke the intro: its mirror is a second camera drawn whole first (1080x608 in the
  2560x1440 targets, its own kick, lights and `SunLight_ES`), so all the main view's lights were drawn
  before their lists ran, inside stale volumes (`frame-22272`: the main view's six lights added at most
  0.0003 and left 0 in the targets' alpha everywhere).
  A draw point is a pass after the game's lights and before anything
  reads them: the sun pass; indoors, where no sun shines, the sky's specular alone in its place
  (`SunLight_ES`, `367e8f6128befd48f2840ab3d6ed19b4`: `cPSLight` `c2.x` and `c3`, the sky reflection at
  `t15`; its list waits as the sun pass's does, `ray_tracing::noteSkySpecular`); or the
  resolve, whose list also runs the skin filter, after the list starts. Outdoors the sun pass and the
  resolve share one list; some scenes draw no sun pass at all (three captures on 2026-10-24, lamps lit
  through everything), and only the resolve is there. Until then the sun pass was the only draw point:
  in such a scene the first frame's lights were lost and the game's drew from then on. Only after a
  frame with a draw point are the game's lights taken over, so menus and loading screens keep theirs.
- **Within the game's volume** (2026-10-24). The game lights only inside each light's volume, however
  far its falloff reaches: a box along the world's axes for a point light, for a spot its cone within
  one, as if each light were bounded to its room. In a capture of a room (`frame-17555`), 96% of two red
  lamps' 8 m spheres lay outside their 3.7 m high boxes, and a 100 m fill light's box lay wholly behind
  the camera, so the game drew none of it. Until then the lights were drawn again over all their reach
  and lit wherever no ray was stopped: a padded cell's upper walls in red, a lit wedge on a hall's
  floor. As a lighting draw is noted, its indices and vertices (at most 138 and 46 in the captures) are
  copied on its list (`CopySubresourceRegion`, into a 4 KB buffer used again once its light is drawn),
  and a vertex shader reads them back. Their faces face out clockwise, Direct3D's front faces, so the
  far faces are the back faces. A surface is inside where it lies short of the far faces and not short
  of the near ones (ties inside), the test the game's two stencil draws make; the pixel shaders compare
  against the light shaders' depth (`t2`, reversed). A volume that does not fit leaves its light drawn
  over its reach as before; the log counts those. A spot's volume is not always along the world's axes:
  the cells' moonlight has its cone within a box turned along the beam, which meets the floor only where
  the light through the vent falls. Where a box cuts across an open floor its light stops in a straight
  line along the tiles (the prologue's hospital, `frame-71823`, 2026-10-26). Diagnostics, "Light
  volumes", draws the lights over all their reach instead, those with a shadow map or every one: with
  every one, the room's fill lights showed as pools on its floor and round a picture on its wall, where
  the game's boxes keep them; a rule that frees only real lamps is still to be found.
- **Where the rays end** (2026-10-26). A light's shadow rays end 10 cm short of it (or its size), the lamp
  around it; a spot the game shadows with a shadow map's end where that map starts, its near plane:
  `m_shadowProjection` (`cPSScene` `c12` to `c15`, view space to the map, the depth reversed: cleared to 0,
  tested greater-equal) gives depth 1 that far along the axis, and along a ray it lies that over the ray's
  cosine to the axis. Nothing nearer is in the game's map. The prologue hospital's corridor lamps sit 13 cm
  above its ceiling in a box (a building mesh the game does cast with, `shadow 0x00`) that every ray met 0.3
  to 0.6 m short of the light, so the corridor stayed dark (the lamp probe). The global illumination's
  bounce and the lamp probe end theirs the same way.
- **Beams** (2026-10-24). A spot with a shadow map and a hard-edged cone (`c7.y`, 1 / its penumbra, at
  least 1000) stays the game's, drawn with its shadow map, and is not traced: the padded cells'
  moonlight through the vent (colour (16712, 23442, 41553), a 7 degree cone, `c7.y` 100000; every other
  light in 13 captures had at most 66). Its light stands 3 m beyond the wall and 5.5 m up; in a capture
  (`frame-125493`, the redraw's inputs saved, below) the share on the floor where the light through the
  vent falls was 0.02, the same as where the wall stops it: something past the vent that the game's
  shadow map leaves out blocked every ray. And at 20 to 40 times the room's lamps it drew nearly all of
  the floor's rays across its 3.5 m wide cone, so the share there stayed near 0 and the lamps' light
  went with it: a dark disc round a patch without slats, where the game draws the slats in a lit room.
- **Developer.** "Log global illumination often" logs the light and each step's largest value every
  few frames (as each readback returns), to see which step holds light after a light goes away.
  Every ten seconds the log counts the lights drawn with their shadow and without it
  (recorded after the kick, or not traced), those left at the kicks for another frame's camera or over
  the 128 bits, and those lost; and how many lights' volume bounds are kept. Those are kept by light
  until the device goes, so a count that grows every frame is a light whose key (its place to the
  centimetre, its colour) keeps changing: a lamp that moves or flickers (a flashlight's are never kept). The cost table times the drawing and the Direct3D 12 rays ("Ray-traced
  lights") and measures the whole by leaving it out; the log has the rays too ("shadow rays for lights"). The flashlights alone took 0.18 ms of rays at 2560 x 1440 in their first session,
  every one traced at the kick.
- **Lamp probe** (`ProbeLocalLights`, 2026-10-26). With the shadow rays' debug view chosen, one thread
  at the centre pixel works out every light there without shadows and traces a ray to each one's centre
  as the shadow rays leave (`PixelSurfaceAt`, `SurfaceRayBlocked`, short of the lamp): the share those
  rays let through, the filtered share the lights are drawn with, and the six strongest lights, each with
  its part of the light, its distance and what blocks it. It shows under the debug view and goes to the
  log as it changes ("Lamp probe"), sun or none: the sun's probe needs a sun pass, which rooms lack.

Not handled:

- Lights recorded after the kick are drawn without their shadow; the log tells how often.
- The rays know each light's volume by its bounds in the world, a frame or two late (since
  2026-10-26): as a light is drawn again, a compute pass takes its volume's vertices (clip space, as
  copied from its draw) through the inverse of its pass's `m_projectionView` into their lowest and
  highest corners, read back three frames later and kept by light (its kind, its place to the
  centimetre, its colour; the game's lights hold still). A light whose key is already kept is not
  measured again, so a frame of still lights costs no bounds passes. A light not drawn for 60 frames
  loses its bounds: a map change passes through a loading screen that draws no lights, so the new map's
  lights never take the old map's boxes where a key repeats. `LocalLightAt` gives no light outside them (2 cm
  spare), so the bounce, the share's picks and the lamp probe keep each light within its box, as the
  game and the light drawn again do. Before, the global illumination's bounce lit every surface within a
  light's reach: in the prologue's hospital three bluish fill lights 200 m wide and a 250 m spot
  standing in for the moon (colours about 1 : 1.3 : 2) lit the rooms they are boxed out of, and the
  light came out blue (its mean 1 : 1.4 : 2, the night sky's 1 : 1.8 : 3.5) where the game's is warm. A
  box is not turned with a spot's beam, so a spot's bounds are those of its turned box and cone, a
  little more than the game's. A flashlight's volume moves with it and is not kept; nor is a light
  whose bounds have not come back, which lights over all its reach.
- One share for all the lights: where a far brighter light is blocked, it draws most of a pixel's rays
  and the share falls for the lights that reach it too (the beams above, until they were left out).
- A light's specular takes the share its diffuse light gives; where lights overlap with different
  shadows, the specular's split between them is the diffuse light's.
- Leaves lit from behind (the game's translucency) weigh nothing, so where only that light falls the
  share is 1: no shadow.
- The game still draws the shadow maps of the lights that have them.
- A spot's mask (a flashlight's pattern) is left out of its bounce, which is a little brighter for it.
- The bounce comes with the ray-traced lights: with them off, the global illumination has the sun and
  the sky only.

### Light bins

Path tracing's lamps at every pixel and the rays' hits at every bounce pick among the frame's lights (`TraceLampLight`,
`ChooseLocalLight`). Walking all of them cost more than the rays that followed: at Mother Base at night a frame
asks 6.5 million places, and of the 128 lights only 3.2 can reach one on average.

`src/passes/ray_tracing/light_bins.cpp` keeps three tables in the frame's constants, one for each world axis: 2 m bins around
the eye, 128 along x and z and 64 along y, each with a bit for every light whose bounding box crosses it. `LightsNear`
ANDs the three bins of a place. A box is a run of bins along each axis, so this is as sharp as a grid of every cell, which would
take 16 MB a frame where these take 5 KB. A light's box is its reach, cut to the game's volume for it where that is known, and
5 cm more each way: the 2 cm a light gives past its volume, and room for rounding.

Places and lights past the bins take the last bin at that end, so a far light is still found at its place, only with less
culling. The bins only ever hold too much: a light left out gives that place no light, and the walk (`NextLight`) keeps the
lights' order, so the light, and the random numbers it draws, stay as they were. A test run with a count of every light that
reached a place outside its bins read 0 over 6.5 million places a frame.

| Frozen frame, 2228 x 1254, night | Lights | Walked a place | GPU frame |
| --- | --- | --- | --- |
| Mother Base walkway | 128, 205 past the cap | 128 to 3.2 | 32.2 to 27.8 ms |
| Mother Base deck | 79 | 79 to 1.95 | 26.2 to 24.3 ms |

The self-lit meshes the rays aim at have no bins. Their reach is long, so a place at Mother Base would still walk 19 of the 64, and
walking the bits costs about what skipping saves: a build with them saved no more than its dim sun rays do alone, at four spots (2026-11-02).

The lamp shadows of the non-path-traced lights (`light_shadows.hlsl`) still walk them all.

## GTVBAO

With **Ambient occlusion (GTVBAO)** on, ground-truth visibility bitmask ambient occlusion replaces
the game's SSAO, whatever the game's SSAO setting, and darkens only the indirect light.
The occlusion is ported from three-gtvbao (norio, MIT), which follows SSRT3 (Therrien, Levesque and
Gilet, "Screen Space Indirect Lighting with Visibility Bitmask") with Mirko Salm's GT-VBAO
corrections; the noise and the denoiser are XeGTAO's (Intel, MIT). Off, the add-on only checks a
flag on each full-screen draw.

- **Recognition.** By checksum at `init_pipeline`: the sky light, the upscale, the ten resolves, the
  two SSAO passes (see "Ambient occlusion") and the two sun passes (`SunLight_DL_CS_ES`,
  `SunLight_DL_ES`). At the sky light's draw the add-on keeps the normals it binds for that deferred
  context. Each time the game binds the G-buffer it keeps a view of the third target, the specular
  target, whose `z` is the material. The sun pass reads it too (`t1`, `g_SpecularTexture`) but cannot
  give it: not every scene has one (mission 10010's hospital room has none), and a
  view kept from it would outlive the target. The game makes new targets at a new render size, so
  back at the first size the old view fits and shows that moment's picture for good, as a ghost in
  everything path tracing reads from the specular target. `onDraw` calls GTVBAO before the sun
  shadows, which draw the sun pass themselves.
- **Depth prefilter** (`shaders::PrefilterDepths`, XeGTAO's depth MIPs), first: the view distance
  at the render size and four smaller copies in one `R32_FLOAT` texture, each 8x8 group covering
  16x16 pixels. Each copy is XeGTAO's `DepthMIPFilter` of the 2x2 below: the weighted mean, fading
  out distances more than `0.29 x radius` in front of the farthest, to zero at `0.75 x radius`. The
  sign holds the foliage material (negative), taken by weight at the smaller sizes; the sky is
  `1e6` m. The march reads each sample from the copy `round(log2(offset in pixels) - 3.3)`, so
  samples from 14 pixels away read smaller copies, at the full-size pixel's centre. Reading the
  `R32G8X24` depth and the specular target at full size, a close-up wall and floor (every pixel
  marching ~200 pixels) cost 3.3 ms at 2560 x 1440 against 1.3 ms in a scene with sky and distant
  buildings: the march was bound by cache misses. Where the ground relief drew, its depth
  (`relief_target::drawn`, see "Ground relief") replaces the distance, and the march's
  receiver and depth edges read the full-size copy rather than the depth, so they stand on it too.
- **Occlusion** (`shaders::March` with `LIGHT` 0), recorded at the upscale's draw on its deferred
  context, with the game's compute bindings saved and restored: one pass at the render size, from
  the upscale's depth, the kept normals and the game's `cPSScene` as bound, so `c21` and `c28`
  reconstruct positions as the engine's passes do, jitter included. A buffer whose `c7` is not the
  main view's perspective leaves everything unoccluded. Fox's view space looks down +z with x
  mirrored; the shader flips both into the usual view space the GT-VBAO maths assume. Two slices
  spread around the view vector and projected (GT-VBAO); 8 steps each way, spaced quadratically over
  the radius (1 m by default, at most 15% of the render height on screen, at least a pixel a step);
  32 sectors a slice, the horizons through the cosine-weighted CDF; occluders taken as
  `clamp(0.12 d, 0.05 m, radius)` deep, foliage as `clamp(0.02 d, 0.02 m, radius)`; samples
  farther than the radius ignored. Foliage is material 43 in the specular target (`z` x 255): grass,
  bushes and tree leaves, nothing else in two Afghanistan frames. Its `w`, the translucency, covers
  leaves and skin but not grass. As deep as solid occluders, a grass clump read as a solid block and
  its base went nearly black at night, when the sky light is most of the light. The visibility is
  raised to the strength. XeGTAO's Hilbert curve R2 noise is fixed per pixel, so nothing relies on accumulation
  over frames and the result is the same with DLSS off. The pass also writes XeGTAO's packed depth
  edges.
- **Denoise** (`shaders::Denoise`): XeGTAO's edge-aware 3x3 filter, two passes (beta 1.2 / 5, then
  1.2).
- **Apply.** The add-on draws the game's upscale, then draws it again with `shaders::Apply` in place
  of its pixel shader (the visibility in its `t0`) and a blend that multiplies the diffuse light's
  RGB by it, leaving alpha and the specular target alone; the game's shader, `t0` and blend state are
  restored.
- **Resolve.** Drawn by the add-on with a 1x1 white texture in `t13`, which is then restored. The
  game's `SSAOLineIntegrals` and `AmbientObscuranceSSAO` draws are skipped; their blur, upsample and
  combine passes still run, on cleared targets nothing reads.
- **Options** apply from the frame recorded after the next present, so all passes of a frame agree.
  An upscale without the normals, with sizes that differ or without `cPSScene` keeps the game's draw
  (no occlusion that frame) and logs the reason once. Without a specular target of the render size
  (the first frame, or after a resize) nothing counts as foliage.
- **Diagnostics.** "GTVBAO only" draws the resolve with `shaders::Show`: the visibility alone,
  linearised for the resolve's sRGB view.

Checked in game at 3840x2160 with DLAA and frame generation, in Afghanistan in daylight: all 14
shaders were identified at start-up and GTVBAO ran every frame. The diffuse light divided by the
game's own showed contact occlusion under the jeep, around Snake's legs, in the tyre treads, at the
base of bushes and in rock crevices, with the sky at 1, and the sunlit image kept its brightness.
The frame rate did not change in that CPU-limited scene; the GPU cost was not measured.

Not handled:

- The sky reflection (indirect specular) is added in the sun pass, so GTVBAO leaves it bright in
  creases the game's SSAO darkened.
- Point and spot lights are taken to add to the diffuse light after the upscale, which overwrites
  it; no night or interior scene was recorded.
- A terrain tile seam with a 1 cm step in the depth buffer gets a one-pixel line of occlusion at its
  base. It did not show in the final image at 1:1.
- Forward and transparent objects, drawn after the lighting, get no occlusion, as with the game's
  SSAO.

## VB-SSGI

With **Bounce light (VB-SSGI)** on, screen-space global illumination with a visibility test
adds one bounce of light
between the surfaces on screen. The chain is ported from the RenoDX MGSV add-on's indirect lighting
(`renodx-mgsv` `src/games/mgsv/il`), which reads better than the visibility-bitmask gather SSILVB
used. Off, the add-on only checks a flag on each full-screen draw.

- **Shader files.** The passes are `src/features/indirect_light/shaders/ssgi_*.cs.hlsl` with
  `shaders/ssgi_common.hlsli` (the constants and helpers), registered in `PHANTOM_FX_SHADERS`
  (`CMakeLists.txt`) and precompiled by fxc at build time like every Direct3D 11 shader, then made
  in `ssgi.cpp` from `ssgi_shaders.hpp`. A dev build (`PHANTOM_DEV_SHADERS`) compiles the `.hlsl`
  from the checkout at run time instead, so a saved edit shows after a restart of the game, with
  no rebuild. A change to the constant buffer's layout (`Parameters` in `ssgi.cpp`) or to a pass's
  bindings needs a rebuild.
- **Where.** At the resolve, which already has the frame's finished diffuse light: the probes and
  sky (occluded by GTVBAO when it is on), the sun with its shadows, the local lights and the skin
  filter. The resolve and the sky light pass are in different command lists, so the passes take the
  normals any sky light pass bound last (the G-buffer's, one texture for the session).
- **Velocity.** The temporal accumulation reprojects with the game's velocity buffer (camera and
  object motion in `.ba`), which `MotionBlurCameraVelocity` draws right after the G-buffer. The
  indirect light pass notes that draw's render target and makes a view of it; the engine draws the
  velocity passes only with motion blur or an upscaler, so while VB-SSGI runs the add-on forces them on
  (`velocity_request::want`). Without the buffer the history blend collapses to zero and
  the raw gather shows. Measured in the RenoDX add-on: the TAA jitter cancels inside the buffer (the
  velocity pass runs with the jittered projection), so no jitter term is subtracted.
- **Gather** (`ssgi_gather.cs.hlsl`), recorded at the resolve's draw on its deferred
  context, with the game's compute bindings saved and restored: from the resolve's depth (`t11`),
  diffuse light (`t9`), albedo (`t8`, its sRGB view, so linear), the specular light (`t10`) and
  `cPSScene`. A visibility-bitmask gather (Therrien et al.): per pixel, a few slices through the view
  vector (the **Samples** setting, one slice per four, up to 4) are marched in both directions for
  **Visibility** steps (2 to 8, 5 by default), spaced quadratically out to the radius (a fixed radius in
  metres, 2.5 m by default, 0.25 to 8; `indirect_light_radius` was a share of the height before, and an old
  value just reads as metres, clamped; projected to pixels per pixel from its view depth and the projection
  scale, `2 z invP11 / height` metres a pixel, and clamped to 6 pixels at least and 30% of the height at
  most, the thickness and fade using the clamped reach). Each
  slice keeps a 32-sector bitmask of its hemisphere, with GT-VBAO's horizon remap, so every sector
  has the same cosine weight. A sample covers the sectors between the horizons of its front and of its
  back, taken `Thickness` (12% of its view depth, clamped to 0.05 and the radius; a sixth of that on
  foliage) behind the depth buffer, with a per-pixel dither on the sector edges. It lights only the
  sectors it covers that no nearer sample covered already, `popcount(new) x radiance`, with `albedo x diffuse + specular` as the radiance and a fade over
  the outer quarter of the radius so a source does not pop in at its edge; samples beyond the radius
  neither occlude nor light. The slices are weighted by their projected cosine integral and the sum
  is the light the hemisphere receives over pi, in the units of the game's diffuse light: an open,
  dark surrounding gives little, which the earlier per-tap mean did not. Alpha is 1 for any pixel a
  slice could weigh; zero light is a result. Into an `R16G16B16A16_FLOAT` bounce target at the
  gather's size (full, half or quarter, rounded up). Before it, `visibility_bitmask::prefilterDistances`
  fills this add-on's own copy of the distance mips at the render size (timed as `SsgiPrefilter`, the
  "Depth prefilter" row of Indirect light, not GTVBAO's `OcclusionPrefilter`), which the march reads
  (smaller copies the farther the sample, negative on foliage); if the prefilter is unavailable the
  march reads the depth at full size and has no foliage. The slice angle, the step jitter and the dither come from the R2 low-discrepancy sequence in 32-bit
  fixed point (pixel x, y and the frame index as its three terms; `noiseBits` in `shaders/ssgi_common.hlsli`),
  so a pixel's values over frames are evenly spread, and the frame index (`Random`, modulo 65536)
  wraps without a seam. Below full resolution each frame takes a different pixel of the 2x2 or 4x4
  block (all of them once per 4 or 16 frames, in a per-pixel order) for depth, normal and colour, so
  the accumulation converges on the full-resolution result; the history reset is unaffected. The accumulation averages them.
- **Accumulate** (`ssgi_accumulate.cs.hlsl`): reprojects with the velocity and validates each of the
  four bilinear history taps on its own (plane distance to the current pixel's tangent plane, normal,
  screen bounds; a separate aux target carries the history's depth and normal), renormalising the
  weights over the valid taps, so a silhouette tap no longer bleeds in or vetoes the good ones. The
  history is then variance-clipped in YCoCg (mean +- 1.5 sigma of this frame's 3x3, clipped toward
  the mean) instead of min/max clamped. The blend is an adaptive ramp capped by the History setting,
  and the history's length rides in alpha; a pixel with neither a gather sample nor valid history is
  written invalid (length 0), and one with history but no sample keeps it. The history's reprojection
  starts from the texel's block centre, so a zero velocity lands exactly on the texel, and the aux
  target stores the sign of the normal's z in the sign of its depth. Running luminance moments go into
  an `R32G32_FLOAT` target (half precision cannot hold a squared luminance), fetched over the same
  valid taps, which the denoiser reads as its noise estimate. The denoiser takes a sample's validity
  from the alpha, so a sampled black pixel still counts; the accumulate debug views (signed probes)
  pass through it unfiltered, and the resolve never mixes sky taps with geometry taps.
  Non-finite values are guarded everywhere: one bad value would be carried forward by the temporal
  blend, squared into infinity by the moments, and render black forever.
- **Denoise** (`shaders::Filter`): an a-trous edge-aware filter, 1-3 dispatches of 5x5 taps with
  B3-spline weights (1/16, 1/4, 3/8, 1/4, 1/16) whose stride doubles each step (1, 2, 4), weighted
  by normal, depth and the measured per-pixel noise. The variance is pre-blurred with a 3x3 tent
  before it sets the luminance edge-stop, and the depth weight's tolerance scales with the local depth
  gradient times the tap offset, so tilted surfaces are not mistaken for edges.
  Never-sampled pixels are skipped, not averaged in. The targets alternate so no dispatch reads what
  it writes.
- **Resolve** (`shaders::Resolve`) at the render size: a depth-joint bilateral upsample of the
  filtered gather, times Strength, written as `diffuse + bounce` into an `R16G16B16A16_FLOAT` copy of
  the diffuse light (alpha kept).
- **Resolve draw.** Drawn by the add-on with that copy in `t9` (and white in `t13` with GTVBAO on);
  the game's `t9` is restored. The game's occlusion, with GTVBAO off, multiplies the bounce like the
  rest of the light.
- **Options** apply from the frame after the next present. A resolve without normals, with sizes
  that differ or without `cPSScene` keeps the game's diffuse light and logs the reason once.
- **Diagnostics.** "VB-SSGI only" writes the light without the game's diffuse light and draws the
  resolve with `shaders::Show`: the bounce alone, as light before the albedo. The **Debug view**
  setting shows the gather alone, the history delta, the history length, the reprojection offset
  (its jitter channels shifted by half a pixel, so mid grey is none; the display is unsigned) or
  the measured variance, and it draws through `shaders::Show` too: the game's resolve would multiply
  the light by the albedo, and the gathered light is what is being judged. Both views write the
  resolve's alpha, `sqrt(luminance / 32)`, which exposure, bloom and depth of field read from the
  scene target (`CopyReductionX4`, `DOF_ScatterBakeFirst`); with 1 there, they blurred the view.

Not handled:

- One bounce, from what is on screen: light from off-screen or hidden surfaces is missing, and the
  bounce fades towards the screen's edges.
- The probe lighting may already hold some bounce from static scenery, which VB-SSGI adds again.
- Forward and transparent objects neither give nor receive the bounce.
- The gather's plane test rejects samples on the receiver's own surface, which starves flat ground
  of valid samples (26-73% of them); the denoiser fills the holes, so the ground reads slightly
  flat rather than broken. A fix needs real radiance (a hemisphere ambient term), not merely more
  accepted samples.

## Volumetric fog

The game's fog has no shadows, so it has no light shafts. The add-on keeps its formula and its
weather, and shadows the sun in it. Two switches under World share this code
(`src/features/volumetric_fog/`), each its own effect:

| Switch | Key | Effect | What it changes |
| --- | --- | --- | --- |
| **Light shafts** | `volumetric_fog` | `Effect::VolumetricFog` | The fill shadows the sun in each froxel (the visibility pass below) |
| **Physical sky** | `physical_sky`, `atmosphere_haze` | `Effect::PhysicalSky` | The fill takes Earth's air and a height fog in place of the game's formula, and the sky draws are replaced ("Physical look") |

The fill runs while either runs; only Light shafts binds the shadow map, and Physical sky still needs a
sun pass in the frame for its constants. The larger fog texture runs with both off. Until 2026-11-27
both were one switch, Volumetric fog, with `atmosphere_look=mgsv|physical`; `loadSettings` reads an old
`atmosphere_look=physical` with the fog on as both on, while the file has no `physical_sky`.

- **The game's fog.** `VolFog_TppVolFog` (the frame's first draw, 768 vertices, two triangles per
  slice) fills a 512x256 `R16G16B16A16_FLOAT` texture: 128 slices of view depth in 32 x 4 tiles of
  16x64 texels. Slice `s` holds the fog from the camera to view depth `2^(s / 127 / m_fogParam[1].x)`
  (1 m to about 46 km), rgb divided by `m_fogParam[1].y` and alpha the transmittance, both
  saturated. Its formula (Hoffman and Preetham's analytic scattering): optical depth
  `od = max(d - near, 0)^power` at the distance `d` from its camera (`cPSObject` `c9`), colour
  `(Mie + Rayleigh phase x sun + skyLum x betaU) / (betaM + betaR + betaU) x (1 - e^(-(betaM + betaR + betaU) od))`
  plus `(1 - alpha) x selfLum`, alpha `e^(-representativeDensity x od)`. `cPSMaterial`: `c0`
  representativeDensity, mieRatio, near, sunIntensity; `c1` skyLum, power; `c2` betaM, mieK (a
  Schlick phase); `c3` betaR, betaU; `c7` selfLum; `cPSObject` `c10` is towards the sun. A top-down
  rain cover (`t0`, sampled at the camera) scales mieK. No shadow map is read and the density does
  not change with height.
- **Readers.** 136 game shaders declare `g_tex_fog` (`t12`): the resolves, the sky, the clouds,
  glass, particles. All sample it with `uv = clip x (0.014648, 0.123047) + (0.015625, 0.125)` plus
  the slice's tile, normalised, so a larger texture in the same layout is read the same way.
- **Larger texture.** At `create_resource` the 512x256 `R16G16B16A16` render target becomes
  7680x544 (tiles of 240x136, a froxel about 16 pixels wide at 4K) with
  unordered access. At the fog pass the add-on draws the game's own
  draw with a viewport over the whole texture: its vertices place each slice's tile in clip space,
  and its froxel positions interpolate across the tile, so the game's fog fills the larger tiles
  exactly as the readers sample them. This runs with both switches off.
- **Shadowed fill.** With Light shafts or Physical sky on, the fog pass's `cPSSystem`, `cPSScene`,
  `cPSMaterial` and `cPSObject` are copied on the GPU in its command list, and the sun pass's
  (`SunLight_DL_CS_ES`, or `SunLight_DL_CS` in rain) `cPSScene` and `cPSLight` with its shadow
  atlas. Before the first resolve (`DR_VolFog_TppTonemap*`, `DR_TonemapRainFilter*`) three compute
  passes run on its context, one thread per froxel (240x136x128) in the first two.
  1. The sun's share in the froxel this frame: the mean of two comparisons spread through the slice
     in the cascade the sun pass would pick, faded to lit at the end of the shadow range as the sun
     pass fades. The comparisons move to a new place in the froxel each frame, the same along the
     whole view ray (the Halton sequence in bases 2 and 3 across the view, 5 through the slice, 64
     frames long).
  2. The share over frames: 95 % of the last one, reprojected through the last sun pass's `m_view`
     (view to world, the camera's position in `w`; so in the sun pass and the fog pass) from an `R16_UNORM` volume, held within the lowest and highest share of the
     3x3x3 froxels around it this frame (neighbourhood clamping, Karis 2014), so it follows a moving
     shadow at once and holds the share over the whole froxel where nothing moves: smooth shaft
     edges. Then what the slice adds to the game's colour,
     `(sun x visibility + ambient) / extinction x (e^(-extinction od(near)) - e^(-extinction od(far)))`,
     and its alpha. Without a shadow the slices add up to the game's formula.
  3. One thread per column adds the slices front to back into the game's texture.

  This follows Frostbite's volumetric fog (Hillaire, "Physically Based and Unified Volumetric
  Rendering in Frostbite", SIGGRAPH 2015: Halton jitter shared along the ray, 5 % of the current
  frame, history skipped outside the view, the same energy-conserving integration), with two
  comparisons per froxel and frame where it takes one, and the neighbourhood clamping it names as
  the fix for trails. The resolve's `t12` is unbound for the fill and bound again. The sun pass and
  the resolve are recorded in the same command list, so the fill takes the shadow map from its own
  context's sun pass; without one it has no shadow. (A frame counter by presents does not work: the
  game records the next frame while it presents the last.)

### Physical look

With **Physical sky** on the fill builds Earth's atmosphere as Hillaire's reference for "A
Scalable and Production Ready Sky and Atmosphere Rendering Technique" (Epic Games, 2020, MIT; the
same as Unreal Engine's sky atmosphere) does, and draws the sky from it. In its frame z is up and the
planet's centre is the origin, in km; the game's world has y up in metres.

- **Tables.** Once: transmittance to the atmosphere's top (256x64) and multiple scattering (32x32),
  with Earth's Rayleigh, Mie and ozone as the reference sets them. Each fill: the sky parameters (one
  thread, `R32G32B32A32_FLOAT` 6x1), the sky-view table (192x108) for the camera's height and the sun,
  and the sky's mean light over the upper half (64 directions).
- **Sunlight.** The sun pass's `cPSLight` `c0` (towards the sun, view space) through `m_view` gives
  the sun in the world; `c1` times `m_exposure.z` is the game's sunlight at the camera (in Afghanistan
  at noon `c1` about 25000, 22000, 17000 and `m_exposure.z` 7.1e-5: about 1.6). The game lights a
  surface with albedo times that, without the 1 / pi of a physical diffuse surface. The game's sky
  is lit by a sun of its own, about four times brighter: the sky draws' `cPSMaterial` `c3.w` times
  `m_exposure.z`, at most 1000, which multiplies its scattering table as Hillaire's multiplies his.
  Physical takes the sun's direction from a GPU copy of the last sky draw's `cPSMaterial` (the sky
  in a weather with the sun's sprite: `Sky_Draw_TppBaked`, `Sky_Draw_Tpp`), `c3.xyz` in the world,
  but not its light: as the sunlight above the air, `c3.w` blew the sky out to white (17 against the
  ground's 0.96 at 17:07 on Mother Base, sun 9 degrees up). The sun pass
  lights the ground with the sun at least about 26 degrees up (`y` 0.436), while the sky's sun sets.
  The game raises `c3.w` as the sun sets (157080 at noon, 283554 one degree up) to make up for the
  longer way through the air, so with the sun pass's direction the evening sky came out about five
  times brighter than at noon and at the HDR peak. The fog is lit as the game lights the ground: its
  phase and shadow take the sun pass's sun (with the sky's, a low sun's glow showed on the sunlit
  ground in front of the hills that hid it), its light the sky's sun through the air, which the
  planet hides below the horizon. The sunlight above the air is always the ground's: pi times the
  game's sunlight over the air's transmittance to the sky's sun at the camera (luminance), 6 to 7
  in that evening frame, where the clouds keep their shape and the sea its colour; half of it was too
  dark. The camera's height is `m_eyepos.y`. Every ten seconds of the physical look the sky's
  values go to the log ("Physical sky: ..."), read back a frame late at present.
- **Without a sun pass.** Only a fill whose command list had a sun pass before its resolve is physical,
  and only after one does the sky draw take the physical sky; indoors, without one, the game's look
  stays. Until 2026-10-26 the first sun pass's constants stood for the sun from then on: the main
  menu's daytime sun (towards 0.49, 0.75, 0.44) lit the sky outside the prologue's hospital at night,
  which has no sun pass (`frame-73986`: only `SunLight_ES`). The global illumination's sun went the
  same way; it now has none after a frame without a sun pass.
- **Fog.** Per froxel: the air at its height, lit by the sun through the air above it (transmittance
  table) and the air's multiple scattering, and a height fog: albedo 0.9 tinted by the fog pass's
  `betaM`, Cornette-Shanks phase with the `g` the fog pass's Schlick `mieK` stands for (`k = 1.55 g -
  0.55 g^3`: 0.96 is 0.8; taken as `g` it drew the low sun's glow as a disc over the hills), lit by the sun and the mean light from
  all around (the sky above; below, the ground at albedo 0.3, lit by the sun and the sky; the
  multiple scattering table also takes that ground), falling off with height over 300 m (up to 1 km with Haze; at most 4x
  below the camera). Its extinction at the camera comes from the game's fog over a kilometre,
  `e = representativeDensity x od(1 km) / 1000` (about 1.5e-3 / m on a clear day in Afghanistan:
  `representativeDensity` 0.003, `power` 0.9, `near` 0): `e x min(e / 0.015, 1)` less the air's,
  a tenth of it on a clear day (about 26 km visibility) up to all of it in dense weather. As a
  medium the game's own density greys the whole sky: the game uses it to fade distant ground, and
  its sky leaves most of it out. **Haze** (`atmosphere_haze`, 0 to 1, the `Fog` constants' `Haze`)
  raises that share towards all of it in any weather and deepens the layer from 300 m to 1 km, as
  deep as dust: at 1 the distance fades about as the game's does (on a thin-fog day in Afghanistan
  6.3e-4 / m, about 6 km of view against the game's 8; at 0 about 120 km, at the default 0.1 about 30 km), and the sky pales with it. The height fog
  also dims the sunlight that reaches the air and itself: `e^(-density x scale height / sin(elevation))`,
  the sine at least 0.01 (a 1 km layer is about 100 km long at the horizon); without it, 100 % haze at
  sunset glowed at the display's peak towards the sun (frame 8938: 700 nits). Both shadowed and integrated over the slice as in the game's look; the slices are added
  front to back with their transmittance. The last slice holds the height fog alone, from a second
  volume: the sky and the game's clouds read it, and the sky's light already holds the air.
- **Overcast.** The game greys its sky by weather: `Sky_Draw_TppBaked` and `Sky_Draw_Tpp` swap
  their Rayleigh light for a flat "cloudy" term by `cPSObject` `c10.x` (0 on a clear day, 1 in
  rain; in rain also `betaR` grey 0.04, Mie `g` 0.08, and the fog's furthest slice laid over most of
  the sky: `influenceOfFogVar` 1 against 0.3). Its rain sky is a flat grey of about 0.18 (40 to 60
  nits with HDR at dusk), where the physical one stayed a clear, darker blue. Physical takes that
  share from a GPU copy of the last sprite sky draw's `cPSObject` (0 after `Sky_Draw_TppNoSky`) as a
  cloud deck: it takes that share of the sun from the sky, the air and the fog, its light replaces
  it in the sky, the fog's mean light and the air's, the moon fades behind it, and the height fog
  takes all of the game's density (rain and mist, not haze the air already makes). The deck's light
  is what the game's fog adds up to far away, `(sunIntensity x mean phase x betaM + skyLuminance x
  betaU) / (betaM + betaR + betaU) + selfLuminance` with the mean phase `(1 - mieRatio) / 4 pi +
  mieRatio`: the game's own light for that weather (frame-59279, rain at dusk: 0.175, 0.184, 0.196).
  The fill reads the last frame's sky draw, a frame late.
- **Sky.** `Sky_Draw_TppBaked`, `Sky_Draw_Tpp` (with the sun's or moon's sprite) and
  `Sky_Draw_TppNoSky` (fog and sandstorms) draw with the add-on's pixel shader and their own vertex
  shader (all three pass the world-space view ray in `TEXCOORD0`, the sprite's place in `TEXCOORD1`
  and colour in `TEXCOORD2`): the sky-view table times the sunlight (below the horizon, its horizon
  row, as the game's sky does: the sea at Mother Base ends short of the planet's horizon, and the
  dark air in front of the planet showed between them as a grey band), the game's sprite over it, the
  last slice's fog in front, then the game's TppTonemap (`cPSMaterial` `c1`) and sRGB encoding, or
  the encoding alone in the float scene, which takes TppTonemap out of it, clamped to 1 with HDR
  output (see "HDR", "TppTonemap out"). No dither (see "Dither").
  Its two textures go to `t6` and `t7` for the draw; the game's are bound again after it.
- Checked on WARP with made-up constants: blue sky with a pale horizon at noon, orange towards the sun
  at 1 degree, the pink band and the Earth's shadow at -2 degrees.

## Clouds

With **Clouds** (`clouds=1`, under World) the game's cloud draw is replaced by the
add-on's deck: a raymarch of its own 3D noise that keeps the game's weather, coverage and wind, so the
shapes hold together and light at the edges instead of the game's own four-step march. Off leaves the
game's clouds untouched.

- **The game's draw.** `tpp3dfw_generativeClouds` (`4e081ddecae4b78e7229ae6dec61d2ee`, `GamePass::SkyDome`,
  indexed) draws the dome with the game's cloud material in `cPSMaterial` (`b4`): `c0.xyz` towards the sun,
  `c0.w` the phase's `g`, `c1.xy` the first offset, `c1.z` the density's scale, `c1.w` the coverage,
  `c2.xyz` the ambient, `c2.w` the sun's scale, `c3` the density's exponent and cross sections, `c5.x` the
  depth, `c5.zw` the second offset and `c6.x` the density's base. `cPSObject` `c10.xyz` is the sun's light,
  `cPSScene` `c20.xyz` the eye, `c23.z` the exposure and `c25` the fog's slice and colour scales. The
  add-on's pixel shader draws in its place with the game's vertex shader and render target, and puts every
  state it changes back.
- **The noise.** A 64-cube (`R8G8B8A8_UNORM`, with its full mip chain, `cloud_noise::bakeShape`). R is
  gradient-noise fbm, periods 4, 8, 16 and 32, its lookup bent by a domain warp (a twentieth of the cube),
  turned into billows (`0.75 n + 0.25 (1 - |2 n - 1|)`) and gained around its own median; the group and
  presence lookups read it. G, B and A give the cloud's shape, after kotivas/skygl: G the Perlin-Worley
  (a softer fbm lifted by an inverted Worley cell), B and A inverted Worley at 8 and 16 cells, which the
  density sums into the base's low erosion and, scaled up, its fine erosion. It is made once at attach
  (`cloud_noise.hpp`) and bound at `t14` with the add-on's own trilinear, wrapping sampler (`s12`) for the
  draw. The gradients are Perlin's twelve, to the middles of the cube's edges: an earlier set left z out of
  every corner, stretched each feature along z, and a deck seen edge-on turned that into streaks running to
  the horizon. `tools/noise-preview` still calls `bake`, so it draws only the R fbm (cuts, a top-down map
  and a horizon view) and cannot show the G, B and A shape the clouds now take; the shape is judged in the
  game. Its defaults are value noise without the warp, not the game's R: run it with
  `--generator gradient --warp 0.05 --median auto` for the field the game bakes.
- **No repeat.** The cube repeats every unit, about 4.5 km of sky at the default Size, and over a 100 km deck
  the repeats lined the clouds up in rows. Each lookup reads the cube turned about the vertical and scaled
  (`Turned`): the group and the shape each sum two lookups whose lattices never meet again (the sum's spread
  is put back with `x 0.7`), and the finer octave and the erosion take turns of their own.
- **The density** (`cloud_density.hlsli`, the one density the sky and the ground shadow both read). The
  layer is 900 to 6000 m of height above the curved Earth. Weather coverage is the weather's own (`CoverOf`
  in `clouds.cpp`: Sunny 0.6, Cloudy 0.85, Rainy 1, Sandstorm 0.7, Foggy 0.9, eased over about 30 s when the
  weather changes) times the dome's alpha, steepened (`pow 1.5`). The game's cloud material's `c1.w` was
  used before; the game fades it to 0 as the sun sets, as its painted clouds did, and the sky emptied at
  dusk. The menu's Coverage below 100% takes a share of it, above adds towards overcast
  (`(coverage - 1) x (1 - weather) x 0.6`). A group lookup (`1 / 20 km`) says where a cloud group is and how
  high its column ends. The coverage is the share of the sky that has cloud: the shape's own 10th and 90th
  (`lerp(0.72, 0.28, fill)`) are the marks a column must clear, and the group lifts or sinks that mark by
  up to 0.3, so a clear day has cloud in clumps with open sky between them; below a quarter's cover the mark
  rises out of reach, so the slider still clears the sky. The cloud's own fbm (`1 / 4.5 km`, y x 1.6) gives
  the base and the column's top; the top rises with the cloud's core (towers at the core, low at the rim),
  as a flat slab seen from below squashed into rows parallel to the horizon. The fill tightens with height
  to 0.55, so a cumulus is a dome over a broad base. Two octaves of erosion (6x and 17x) wear only the rim,
  ragged low down and rounded above. A sample whose broad shape cannot pass the lowest mark stops after four
  lookups, before the finer ones: most samples of a fair sky end there. Each lookup reads the mip its
  footprint covers (`footprint` metres, across its pixel and along its step), so a far sample reads the mean
  of what it stands for and not one speck of it, which grained the far deck; a fixed fade with distance did
  the same job before and drew rings around the eye, which read as rows. The march samples
  `saturate(density x 4)`.
- **The curve of the Earth.** The layer follows it (radius 6360 km): a ray's height above the ground grows by
  `t^2 / 2R`, the march enters and leaves the layer where that curve crosses its base and top
  (`CurvedCrossing`), and every sample is read at its height above the curve (`Curved`). A flat slab ran a
  level ray through 150 km of cloud and packed the horizon into a wall; curved, a level ray from the deck
  meets the base about 105 km out.
- **The march** (`clouds.hlsl`). For the main view the draw becomes a full-screen triangle: the ray is built
  from `cPSScene`'s projection and view axes, and the scene's own depth (`t13`, reversed: 0 is the far
  plane) ends it at the nearest surface, so terrain and aircraft stand in front of a cloud. The steps are
  the layer's chord over the quality's count (64, 128, 192 or 256), but never shorter than 25.6 km over that
  count (100 m on Ultra, 400 on Low): a fixed count took every pixel 256 times through the layer, 20 m
  apart looking up, and cost as much over a clear sky as over a cloudy one. A dither (`t15`), turned by the
  golden ratio each frame, picks where the first step lands; coarse steps cross clear air, and a coarse step
  that lands in density goes back and comes in at a quarter step for eight steps, so an edge is found at
  the same place in every pixel. Each step's length is stretched by its own turn of the dither (0.65 to
  1.35), or a cloud's slabs read as rings around it. Towards the sun four steps grow (`1 + 1.9 k`) x 350 m,
  about 5.4 km, through the cloud's bulk (`coarse`: the erosion left at its mean), which is what the light
  sees; six full lookups there, every fine step, were most of the cost. Extinction is 0.012 / m at density
  1. Multiple scattering is three octaves of ever-softer extinction (Wrenninge's,
  `0.55 e^-od + 0.3 e^(-0.25 od) + 0.15 e^(-0.06 od)`), so the lit side stands out and a shaded side goes
  grey, not black; a flat floor of 0.7 lit every side alike and the clouds read as paint. The phase is the
  two-lobe one, `0.7 HG(g = 0.6) + 0.2 HG(g = -0.2) + 0.1`. Each slab adds
  `T x (1 - e^(-density x extinction x dt)) x scatter`, and the result is divided by `1 - T` so the sun is
  not multiplied twice; alpha is `(1 - T) x` the dome's alpha, premultiplied after sRGB encoding.
- **Half size and a history.** The march runs at half the render size (`LowScale` 2, `clouds.cpp`
  `drawAtHalfSize`), or at full size with Full resolution (`FullScale` 1; the three shaders read it from
  `cCloudSettings` as `g_cloudScale`): each of its pixels stands for a 2 x 2 block, marches to the farthest surface in it,
  and writes the cloud (`R16G16B16A16_FLOAT`) and where it first took light (`R32_FLOAT`). Its dither turns
  every frame, so alone each frame flickered in 2 x 2 blocks; `clouds_resolve.hlsl` blends it into the
  history at the same size (one tenth a frame), clamped to the range of its 3 x 3 neighbours so a moving
  cloud or a turn does not smear. The clouds are kilometres away, so the camera's turn alone says where a
  cloud was: the ray is taken into last frame's view, which a one-thread compute shader copies from
  `cPSScene` (`c4`, `c5`, `c8` to `c10`) into a structured buffer after each frame. `clouds_composite.hlsl`
  then brings the history over the scene at full size with the game's blend: each pixel blends its four
  nearest, leaving out any whose cloud begins behind this pixel's own surface, so a ridge keeps a sharp edge.
  The history also carries each pixel's cloud near edge (`R32_FLOAT`, resolved beside the colour), so the composite
  tests every half-size tap against the distance that belongs to its own colour, not its 2 x 2 interleave block's.
  At full size the clouds cost 5 to 9 ms at a 1080p render on Ultra.
- **One pixel in four a frame** (Low and Medium at half size; `g_cloudInterleave` 2). After Horizon Zero Dawn's one in
  sixteen: the march draws a target half as wide and high again, a different pixel of each 2 x 2 each frame
  (`CloudInterleaveOffset`), and `clouds_resolve.hlsl` keeps the other three from the history, clamped to the range of the
  3 x 3 marched around them. A marched pixel takes `1 - 0.9^4` of the new frame, so it settles in the time it did. A
  pixel without a history (a turn's leading edge) blends the marched ones around it. The phase counts main-view draws
  only, so a mirror draw does not skip one. Changing quality keeps the history textures; changing size remakes them and
  clears the view history, so the first frame starts from the march. High, Ultra and Full resolution march every pixel.
- **Edges against the sky.** A pixel covered by a surface marched to nothing, and that clear pixel bled into the sky beside
  it through the history, its neighbourhood clamp and the composite's blend: an outline along every edge, plainest with one
  pixel in four. A covered pixel with open sky within two of the march's target's pixels now marches on past its surface, when that
  surface is nearer than the layer (`isNearSky`), and the composite hides the cloud behind the surface as before.
- **The light's lookups.** The group is the same at every height (`CloudGroup`), so the lookups straight up reuse the
  sample's own, and so does the one 120 m towards the sun, a hundredth of a group away. Past half the ray's light
  the light is read every four lit steps, not two.
- **The light.** With Physical sky on, the clouds take its sun and sky (its parameters at `t18`, read through
  `atmosphere::skyParametersView`): a texel of its own (`CloudSunTexel`) holds the sunlight through the air
  down to the deck's middle (2 km), so a cloud reddens with the sky at dusk, and the sky's mean light lights
  the shaded side. The game's cloud light stays white as the sun sets, which left the clouds white against an
  orange sky. Without Physical sky the game's own cloud material lights them, as before.
- **The air in front.** With Physical sky, the air between the eye and the cloud's mean depth (its Rayleigh
  and Mie and its height fog, eight samples along the curved ray) dims and reddens the cloud, and its alpha
  falls by as much, so the sky behind, which already holds the light the air scatters in, shows through: a
  cloud 80 km out was as white and as sharp as one overhead, pasted on. Without Physical sky the game's fog
  does the same, always: its fog volume (`t12`, the 128-slice log2 atlas the readers in
  "Volumetric fog" describe) is read at the cloud's mean depth (`fog.rgb x scale + colour x fog.a`).
- **The ground's shadow** (`cloud_shadow.hlsl`). A 1024 x 1024 `R8_UNORM` square of 30 km around the eye,
  its centre snapped to a texel so it does not shimmer; 32 steps from the layer's base towards the sun read
  the same density's bulk (`coarse`), and the transmittance is floored at 0.3: a cloud's shadow is never black, the sky's
  light still reaches. The menu's Ground shadow (0 to 150%) scales the optical depth. The map is drawn once
  a frame just before the cloud draw, only while the ray-traced scene runs, as nothing else reads it. It is shared with Direct3D 12 (`SharedWithD3D12`) and read by the
  ray-traced sun's shadows (`CloudShadowAt`, `gi_common.hlsli`, used by `gi_shadow.hlsl`) and path
  tracing's sun (`gi_hit_light.hlsli`). While the rays carry it, the sun pass leaves the game's own cloud
  texture (`t4`) out (`g_ownCloudShadow`), so the ground is not shaded twice; without rays the game's own
  cloud shadow stands.
- **The wind and a pause.** The game's cloud offset (`cPSMaterial` `c5.zw`) moves only with game time, so a
  stopped clock froze the clouds. Their drift is now the weather's own wind (the sea's table, 4 to 14 m/s)
  times 5, over the real time since the last draw (the ACC, whose clock does not advance, uses real time directly
  too); the direction is fixed to the game's own, (-0.530, 0.848), and the scale matches the game's drift across the
  sky in sun, running about a third faster in rain (its offset moves 1.7 times faster in rain than in sun, measured at
  Mother Base on 2026-12-30). A
  one-thread compute shader adds each draw's step to a structured buffer (`t17`); its x and y offset the group lookup
  (x 0.00005) and the 3D noise (x 0.00022). The game's pause (`weather::isGamePaused`, the sea's own check) stops
  the step, so a pause menu, photo mode or a frozen frame holds them, and 0% freezes them.
- **The painted dome.** `tpp3dfw_constant_sky`, drawn just before the game's cloud draw, paints its own
  wisps of cloud; with the deck on, that draw is left out, or the sky showed two layers, the soft one
  showing through the deck. Two skies draw the dome without a cloud draw after it. The ACC's gets the deck in
  the dome's place. Fog's (`Sky_Draw_TppNoSky`, frame-14349, Mother Base) keeps the game's dome, with no deck
  and no ground shadow: taken for the ACC, it had a dark deck in front of the fog.
- **Mirrors.** The full-screen draw runs only when the viewport and the bound scene depth are the render
  target's own, single-sampled. A mirror's smaller camera keeps the game's dome draw, without depth, so a
  reflection does not show the main view's deck twice.
- **Settings.** World > Clouds: on/off, Quality (Low 64, Medium 128, High 192, Ultra 256 steps; High by
  default), Coverage 20 to 200% (40), Size 50 to 200% (150), Ground shadow 0 to 150% (100) and Full
  resolution (off). All are live; the INI keys are `clouds_quality`, `clouds_coverage`,
  `clouds_size`, `clouds_shadow` and `clouds_full_resolution`. The clouds drift at the weather's
  own wind. A dev build reloads `clouds.hlsl` and
  `cloud_shadow.hlsl` on save (`hot_shader`); a release build precompiles them, and the composite and the
  history, with fxc (`cmake/phantom_shaders.cmake`). The noise is baked in C++ and needs a restart.
- **Budget.** Clouds are an effect (`Effect::Clouds`): the F1 switch and the effect plan run them, the Budget
  has their line with two timed passes (`CloudShadow`, the ground's map; `Clouds`, the march, the history and
  the composite), and a measurement leaves them out in turn.
- **Based on** Andrew Schneider's SIGGRAPH talks, "The Real-time Volumetric Cloudscapes of Horizon: Zero
  Dawn" (2015) and "Nubis: Authoring Realtime Volumetric Cloudscapes with the Decima Engine" (2017). The
  weather-and-shape density model and the two-lobe phase follow the 2015 talk; the 2017 one set the group
  scale and the contrast it was tuned to. The multiple scattering's octaves follow Magnus Wrenninge's
  "Oz: The Great and Volumetric" (SIGGRAPH 2013 talk). The fog, the ground shadow and the wind are the game's own.

## Sea

With **Sea** (`sea=1`, under World; `Effect::Sea`, first in a cost measurement's order) the sea around
Mother Base is the add-on's (`src/features/sea/`), drawn into the G-buffer, so the game's lighting, fog and
screen-space reflections, the global illumination and path tracing take it as any surface.

- **The game's sea** (2026-10-30, frame 29300 and the shader dump). `Primitive_TppFourierOceanHQ` and `LQ`,
  the near patches (`draw 256`), and `Fill`, the far sea (indexed, no depth write), drawn after the sky over
  the lit scene (blend ONE / INV_SRC_ALPHA); `Tpp24hOcean` and `TppBaseOcean` exist and no capture drew
  them, so the add-on leaves them alone. Its waves are a 64 x 64 field the CPU makes each frame, copied at the frame's start into two
  `R32G32B32A32_FLOAT` textures (displacement, gradient). Its sky reflection is two fixed colours,
  (0.06, 0.105, 0.195) to (0.135, 0.22, 0.28), times its Fresnel, with the sun's highlight, foam textures and
  a depth tint: no reflection map, no screen-space reflections. It is in neither the G-buffer nor the
  ray-traced scene. Its pixel shaders as the game makes them: HQ `799e8c706b42d3aa642843f8e73fdaf9`, LQ
  `536ed28c18bb66d2828795bdcf5fc3d5`, Fill `9291bd0ac69ab6cdeae6244f778c4ddb`, 24h
  `15813be2f09855201bece13ee4ad0ee4`, Base `fa14008376499401986af5774bccce68`; the float scene takes TppTonemap
  out of them (see "HDR"), and the frame log names them after the patched code (`0b289738...`, `10ece44e...`,
  `51218f2d...`, `bbc39752...`, `28488df6...`). Another release of the game's data (2026-12-23) has HQ `075de7da...`, LQ
  `bc43dc0a...` and Fill `ae7fd74f...`, patched `8cd79784...`, `572d068f...` and `676c4955...`. `game_shaders.hpp` has all
  of HQ, LQ and Fill (`GamePass::Sea`).
- **Its level and wind.** The near patches' material constants (`cVSMaterial`, `b4`): `c0.z` the level, `c1.xy`
  the wind's direction, `c1.w` a tile's size, `c0.xy` a scroll that moves with the wind. Read back at Mother
  Base: `c0.z` -23.4, as the patches' world matrices place them (`cVSObject` `c5.w`), the wind towards
  (0.8, 0.6). The far sea's `c0.z`, its `waterHeight` (its vertex shader clips at the plane y = waterHeight),
  is 5 m lower, -28.4: taken first, it put the sea 5 m below the pillars' waterline. Through the constant
  capture these buffers read as other draws' constants (levels from -62 m to 2000 m within a second), so
  the add-on copies the near patches' `b4` on the GPU once between two presents (`CopyResource`): the frames
  recorded after it read the copy. The copy's list hands it over as the immediate context runs it; only
  then does the sea draw, and the CPU reads the copy back once a second for the ray-traced scene
  (`sea::level`), the readback after the copy on the GPU (read before it, the first readback was zeros: the
  sea 23 m too high). The sea waits for the near patches: a frame with only the far sea gives no level.
- **The waves** (`src/features/sea/shaders/`): Tessendorf's FFT ocean ("Simulating Ocean Water", 2001) on three tiles
  of 256 x 256 texels, 400 m, 59 m and 8.7 m across, each with the wavenumbers from 6 of the next tile across
  down to its own: 400 m to 9.8 m, 9.8 m to 1.45 m, 1.45 m to 7 cm. The spectrum is JONSWAP with Donelan and
  Banner's spreading, as Horvath gives them ("Empirical directional wave spectra for computer graphics",
  2015). Past the fetch at which the wind fully develops the sea (a dimensionless fetch of 1.58e4, where
  JONSWAP's peak meets Pierson and Moskowitz's, 0.877 g / U) it grows no more, with Mitsuyasu's peak boost
  (1980): JONSWAP's fetch formulas for the 300 km of open ocean gave 1.75 m waves at 4 m/s. Summed offline
  over the tiles' texels, the significant heights came within 15% of Pierson and Moskowitz's: 0.39 m at
  4 m/s, 0.89 at 6, 1.58 at 8, 4.68 at 14. Each frame on the GPU: the spectrum at the frame's time (its
  Gaussian amplitudes from a hash of the texel, so nothing is kept), four complex fields a tile (two real
  fields in each: heights, sideways displacement, slopes, the displacement's derivatives), Stockham's
  radix-2 inverse FFT (Govindaraju et al. 2008) along the rows and then the columns in group-shared memory,
  then the maps with their levels of detail: the displacement; the slopes with the displacement's stretch;
  and the slopes' squares with the foam, whose levels give the spread of slopes a pixel covers (LEAN mapping,
  Olano and Baker 2010; for the sea, Bruneton et al. 2010). Foam gathers where the displacement's Jacobian
  falls below 0.55 and fades over 2.5 s. The wind is the weather's, 6 m/s in sun, 8 cloudy, 14 in rain, 10 in
  sandstorms, 4 in fog, turning over about 20 s; its direction the game's. A **Waves** slider scaled that wind,
  and it never agreed with the sea it drew, so it is gone (2026-11-05).
  A wave moves at the deep-water speed of its length, faster than the game's sea showed (2026-11-05), so the
  waves' clock runs at **Wave speed** (`sea_speed`) of real time (0.5, half), the foam fading on it too. Beside
  it, `sea_albedo_r`, `_g` and `_b` set the water's albedo in the ini alone.
  The waves' shape against the weather's sea has a slider each, applied at the next present:
  `sea_height` (1.1) scales the geometry's heights alone, in the vertex shader, the spectrum's energy and so the
  slopes (and the normals, the roughness and the foam built from them) left as they are: scaling the energy too
  made every crest's shading sharpen with the slider (2026-11-05); `sea_peak` (0.7)
  multiplies the peak frequency, below 1 giving longer, slower waves; `sea_ripples` (2) scales the slope
  variance of the ripples too short for the tiles; `sea_chop` (0.9) the sideways displacement's sharpness;
  and `sea_split` (4) the wavenumber where one tile's waves end and the next's begin, larger leaving the
  longer waves with more of the spectrum. The defaults came from the game's own sea looking taller and
  lower-frequency than the add-on's (2026-11-05, Mother Base, the same view). **Foam** (`sea_foam_coverage`, 1.25)
  widens the squeeze foam shows over: the longest waves fold less than the short steep ones it was set for, and in
  the measured view 1.2 matched the game's foam to within its 0.06% of the near sea's pixels (1.6 gave 1.56%).
- **The surface**, into the G-buffer at the frame's first draw of the main view's G-buffer: the add-on
  watches the render target binds for three 8-bit targets of one size with depth, and the viewport filling
  them (the intro's mirror draws into a corner). It draws with the game's own camera constants (`b2`, the
  jitter in them). Twelve rings around the eye (Losasso and Hoppe's geometry clipmaps, 2004), 128 cells
  across, the finest 0.25 m apart and each twice as coarse, the twelfth 65 km across; one instanced draw,
  no vertex buffer. A ring's vertices inside the finer ring are NaN, which drops their triangles; towards its
  edge a ring's odd vertices slide onto the next ring's grid (Strugar's CDLOD morph, 2009), their
  displacement's level of detail the same on both sides. The Earth's curve, and past the game's 4 km far
  plane the depth 1e-7, so the sea meets the sky at the horizon. As the game's objects write it: the albedo
  (sRGB values) from water's, linear (0.012, 0.066, 0.123) (`GI_SEA_ALBEDO`), to foam's 0.7. The water's was
  (0.002, 0.012, 0.03), a deep clear sea's, and the sea came out 2 to 3 times darker than the game's (2026-11-05,
  Mother Base at noon, the same view with the enhancements off and on). The light looking down rises linearly
  with the albedo, so two runs (1x and 3x) gave the albedo per channel at which it matches the game's: 0.025
  against the game's 0.024 in luminance. Towards the horizon, where the reflection decides, it is 82% of the
  game's at 15 to 35% of the frame's height and 57% at the top; the normal in
  view space (`EncodeViewSpaceNormal`) from the slopes, tilted back where it faces away from the eye; the
  roughness from the slopes' spread with Cox and Munk's slope variance the tiles leave out; specular
  intensity 1; material 106 (white, F0 0.027, the table's nearest to water's 0.02). The foam is the game's own
  (its shader's source is in the dump's debug data: `shader\Primitive_TppFourierOcean.shdr`, `NCalculate`): the
  near patches' `inFoamTexture` (`t3`, a noise, at `uv x 0.2` plus the scroll `c0.xy`) and `inFoamTexture2`
  (`t5`, three patterns, light to dense, at `uv` plus the scroll times `c1.z` x 2), `uv` the world's xz over the
  tile size (`c1.w`), and the pixel material's foam amount `c4.w`. The game weighs the patterns by its CPU's
  whitecap mask (`grad.w`, `w`, `w^2`, `w^4`); here by the folds above plus where the surface is squeezed, its
  Jacobian from 0.9 down to 0.55 (`moments.z`): weighed by the folds alone, about 1% of the sea at 12 m/s, no
  foam showed (2026-11-05, Mother Base at noon). They fade between 100 m and 1.6 km as the game's. The draw that
  copies the level also takes the two textures (BC1, 512 x 512 noise and 1024 x 1024 patterns once streamed in;
  while a map loads a render target can sit in those slots, so only textures with levels are taken) and copies
  the pixel material (`cPSMaterial`, `b4`) to the surface's `b11`; until it has, the foam is the folds alone.
  Read back at Mother Base: tile 32 m, speed 1, amount from 0 to 0.95, changing over seconds. The game's foam
  where the sea meets the pillars (its `foamPilars`, from the scene's depth) is not drawn. Its own depth goes to a
  fourth target (`sea::surfaceDepth`). The game's sea draws are skipped while the add-on's is drawn: while the
  game drew its sea in the last 60 s, decided at present for the frames recorded after it; a second without
  the main view's G-buffer (a loading screen) forgets it. Sea on or off takes effect at a present too, so the
  add-on's sea and the game's change together. A frame recorded across that present can have both or
  neither. A draw that fails gives the game's sea back, and the budget says the sea is unavailable.
- **The G-buffer** (`fox3ddf_blin` and the sun pass): `rt0` the albedo, sRGB values, alpha 1; `rt1` the
  view-space normal (`xy x 0.5 + 0.5`, `sqrt(z x 0.5 + 0.5)`), alpha the material's `CalcedReflectionTh` (0 on
  most pixels); `rt2` the roughness, the specular rate, the material (`/ 255`) and the translucency. The
  material table (`g_MaterialTexture`, 256 x 2): row 0 a colour and a translucency scale, row 1 F0 in red and
  the anisotropy in alpha; materials 0 to 67 and 100 to 167 are filled, alike. The screen-space reflections'
  mask takes smooth surfaces within 100 m, so they reach the sea without path tracing.
- **Reflections.** With path tracing, the traced reflections land on it as on any surface. Ray Reconstruction's
  specular albedo guide (see "Ray Reconstruction") gives it water's own reflectance where the sea's depth is
  the G-buffer's, Karis' fit of GGX's split sum for F0 0.02 ("Physically Based Shading on Mobile", 2014), in
  place of the game's weighting, floored at the sun pass's `c2.z` (0.21 on the decks) and halved: the sea
  reflects almost all of the sky at grazing angles, and 2% looking down.
- **In the ray-traced scene**: a plane under the eye, 100 km across, two triangles in a static structure
  (`GI_INSTANCE_SEA`), one-sided with its front up, as the terrain is: the decks' rays meet its top. It lies
  under the waves' deepest trough (`sea::planeLevel`): the wave maps' pass keeps each tile's deepest height,
  read back with the level, and the tiles' together are as deep as the surface goes. At the level itself, a
  hull a trough showed lay under the plane: its rays passed the plane's back and found open sky below, 45 of
  a probe's 64 rays, and it lit up as a pale band at the waterline (2026-11-05, in about half the shots a
  second apart at Mother Base; in none of ten after). Its hits
  take water's albedo (`HitAlbedo`). Before, the rays down from the decks met nothing and took the sky's light.
  The plane and the guide's water are in a kick only when the list that drew the sea into the frame's
  G-buffer ran before it (handed over, see "Command lists"): a frame counter by presents does not tell, as
  the game records the next frame while it runs the last. A path-traced reflection's hit on the plane is lit
  like any other hit, diffuse: no reflection of its own.
- **The game's look** (2026-11-27, `surface.hlsl`). The body is the albedo times `BodyScale` (0.4, 0.65, 0.4),
  the game's darker teal. The turquoise is the game's own map of it, `inWhitecapTexture1` (its PS `t2`, which
  `NCalculate` reads as the water's depth), bound at the surface's `t5` and weighed by the game's Fresnel, blurred
  and gated low: a smooth wash in the upper sea, no spots.
- **Sparkles.** `Sparkle` reads the waves' slopes at a facet size in the world, set by the distance and the angle
  the sea is seen at, so a facet spans about a pixel both ways; seen low, smaller facets were a different one under
  each frame's jitter and Ray Reconstruction smeared them. It lights them where the facet mirrors the sun
  (`pow(L.R, 120)`), the sun's direction the game's sea's `cVSObject` `c9` (copied to `b12`), and fades them at
  grazing angles. A facet reads the waves where they came from, drifting downwind at the deep-water speed of four
  facets' wavelength: the motion vectors follow only the eye, and the pattern travelling with the wind smeared
  under Ray Reconstruction. Night dims them as the game's do (`NCalculate`'s `dayAndNightTransition`, from the
  atmosphere's sun in `cPSMaterial` `c3`: a quarter under the moon). The value goes to the G-buffer's
  translucency with material 106; the sun pass lights it in the sun's colour and shadow past 250 m, and Ray
  Reconstruction's guides and path tracing take the sea's translucency as none. Added after the upscaler instead,
  out of its history, they shimmered heavily.
- **Time.** The waves' clock stops while the game's pause manager (`0x2B65D40`, bits at `+8`) has any bit set:
  the pause menu, photo mode and the automation's held camera.
- **Cost** (2026-10-30, 4K output): 0.27 ms for the waves and the surface (the budget's timed passes). The
  lighting and the rays the sea's pixels then take are in the cost measurement's step for it.

## Forward surfaces: rivers, liquids and glass

They are drawn forward, over the lit scene, after the G-buffer and so after the kick: the rays know nothing of
them, and the game's own shaders sample its shadow map alone, so a character's shadow stood on a river where the
ground had the rays'.

Three modules share the second trace: `forward_surfaces` owns the targets, the surfaces' shaders, the trace and the
composite; `glass` and `water` own what their draws leave out. The rivers' draw is a game pass two features change, so
it belongs to `forward_water_pass` (`src/passes/`), which composes them: the river without what the rays replaced
(`water::drawRiver`), its caustics (`water_caustics::draw`), then the surface (`forward_surfaces::record`). What the
shaders over those draws read of the game's is in `src/shaders/forward_scene_common.hlsli`.

All twelve river shaders are rows of the table (`Prim_TppPrimRiver*`, `Prim_TppRiverModel*`), each twice: some installs of
the same game build hold other compiles of the rivers and the oceans (2026-12-23), with the same slots, constants and inputs.
No "Identified" line for a water shader in `PhantomFX.log` means a third release. From their disassembly:
the cube map at `t2`, the scene's copy at `t3`, the ripples at `t6` (`t4` in `Prim_TppRiverModelSh*Rpl`), the fog at `t12`, the depth at `t13`, the shadow map
at `t14` with `s15`; `cPSMaterial` at `b4`, whose `[0]` holds the normal map's two scrolled offsets, and `cPSObject` at
`b5`, whose `m_localParam[1]` is the sun's colour and `[2].x` the shore's fade. `b6` and up and `t7` to `t11` are free.

- **Shadow.** Where the rays took the shadow's place on the ground, the river's draw takes a 1x1 white shadow map and a
  sampler that always passes, so the map's shadow, which no longer matches the rays' scene, does not darken the
  surface. The water takes no sun shadow of its own: its reflection is what the eye reads, and the bed's shadow stays
  in the deferred lighting under it. Glass takes the rays' shadow too, a sun ray for each of its pixels (the forward
  surfaces' composite).
- **Reflection.** While the reflections are traced, the river's draw leaves its cube map out and records the water as a
  surface: its depth, its ripples' normal and, in the normal's `w`, negative, the share of what it reflects that
  shows. The sign marks water. The share is there and not in the weights because those blend: a pane drawn over a river
  must stand alone, not on top of the water's share. It is 0.3 x the water's cover (the base texture's alpha, the
  vertex's and the shore's fade, as `NComputeDepthBlendFactor` gives them) x the fog in front of it.

  The normal is the game's own (`WaterSurface`, from the disassembly): the normal map `t1` (`s10`) sampled twice at the
  mesh UV times a material scale plus the material's offset, the second layer at 0.97 of its scale, each `2t - 1`,
  summed, normalized and taken out of the vertex shader's tangent frame. The rows say where: layered rivers (`Tl`,
  `Ol`) keep the scales at `cPSMaterial[6]` and the frame at `TEXCOORD6-8`, the others at `[3]` and `TEXCOORD5-7`;
  `Hnm` maps hold x and y in w and y, z rebuilt; `Rpl` shaders add the rain's rings (`NAddRippleNormal`): from `t6` in the
  layered ones, from `t4` in `Prim_TppRiverModelSh*Rpl`, at the screen position over `cPSSystem`'s `m_renderInfo.xy`, turned
  by the view's first column. Reading `t6` there took whatever an earlier draw left in it for the rings, and the ground's
  grain showed in the river's reflection (2026-11-01).

  The second trace (`TraceSurfaceReflections`, reflections.hlsl) runs after the scene, so it reflects from where the
  water is now: no lag, and no reprojection to undo one. What it reflects is scaled by water's reflectance at the eye's
  angle (`WaterReflectance`, Karis' split-sum fit, F0 0.02, the same as the sea's guides on Direct3D 11), and added over the
  scene at the exposure by the composite. Its roughness is fixed at 0.05, near a mirror: the game's shader samples its cube
  map without one, and the ripples' normal carries the variation.
- **Caustics** (`src/features/water_caustics/`). Over each river, right after its draw, the same geometry draws once more:
  `shaders::Caustics` gives `o`, and the blend makes the scene `scene x (1 + o)`, which brightens on the game's 8-bit
  scene too, where a colour past 1 would not reach the blend. Over the water and not under it: the river shows the bed
  through a copy of the scene taken before it (`t3`), so anything drawn before the river is lost where the water is
  opaque. An overlay river (`Ol`) lies on another, whose caustics show through, so it takes none.

  Everything is read from what the river's draw left bound, so the pass needs neither the rays nor the upscaler, and draws
  nothing into the shared core. The bed is the game's depth at `t13`; on the eye's ray a point's distance goes with its view
  z, so the bed's place is the eye and the water's `TEXCOORD4` scaled by their view z's. Its web is `makeCausticsMap`, made at
  start-up: a tiling web of cells, whose edges gather the light, sampled twice at different scales. The two layers drift
  against each other in real seconds, as the sea's waves keep time, so the webs move at any frame rate and go on through
  a pause. On a river's own scroll (`cPSMaterial[0]`) they stood still through one: the same webs 9 s apart matched 0.996,
  against 0.42 on the clock (2026-11-01).

  The webs ramp in over the first 25 cm of water (nothing focuses where it meets the shore or anything standing in it),
  fade exponentially with the column and blur with its depth. The sun's colour at the exposure sets their strength: about 1.5 at noon, 0.9 in the
  morning, 0.3 in the rain and none at dusk and night (measured at the Africa river, 2026-11-01), so they are full by day and go
  with it. The rays' sun shadow on the bed
  (`ray_tracing::sunShadow`) takes them off whatever stands in the sun's way, and without the rays nothing does. The fog in
  front of the bed takes them too, as it hides the bed. `World > Water caustics` holds the switch and the **Intensity**.

The surfaces take one ray a pixel. Ray Reconstruction sees what the composite added, as the composite runs before the
exposure, and its guides are told where a surface dominates (`forward_surfaces::guideReconstruction`). Without Ray
Reconstruction the upscaler gets that depth and a history mask instead (`forward_surfaces::upscalerGuides`).

## Depth of field

How Fox Engine blurs, read from the shaders' debug names and the camera plugin's code. Every frame
with the game's Depth of Field option on runs the `DOF_Scatter*` passes; `DOF_0_*` and
`DOF_OnlyNear_*` are in the shader set, but no recorded frame ran them.

- **Camera.** The depth of field plugin (`0x1DD1F0`) reads the render view's `GrCamera`
  (`[view + 0x570]`): focal length `+0x110` (millimetres), f-number `+0x124`, focus distance
  `+0x108`. f/0 and f/100 and up skip it (no passes that frame); unless the camera allows any
  aperture, the f-number is raised to a minimum for the focal length. It hands its renderer the
  thin-lens blur radius `0.5 x 53333.3 x f^2 / (N (focus - f))` per unit of `(z - focus) / z`:
  53333.3 is 1920 / 0.036, so a 36 mm-wide sensor in pixels of a 1920-wide image.
- **`DOF_ScatterBakeFirst`** (half size, three targets) reads the scene target at four points per
  pixel through an sRGB decode, raises bright pixels to the HDR luminance in alpha (`a^2 x 32`,
  capped at `cPSObject` c11.y), and takes each pixel's blur radius from depth as
  `c12.z x (z - c12.w) / z` (`ReconstructViewZ`), clamped to c11.w in front and c11.z behind. Near
  and far split at device depth c11.x. It gathers the four depths under each half-size pixel: the near
  layer's radius comes from the nearest, the far layer's from the farthest, and the far colour from
  the four behind c11.x alone. One background pixel of four makes all four blurred.
- **Scatter.** `DOF_ScatterBakeSecond` makes 1/4, 1/8 and 1/16 size levels. `DOF_ScatterSprite`
  (indexed, 2048 quads a draw) draws a quad per pixel of a level, sized by its blur, shaped by a
  64x64 bokeh texture and divided by its area, with additive blending; big blurs go to the small
  levels. Near, then far. Small blurs are gathered with a few taps (`DOF_ScatterGather1`,
  `CompositeNear`, `CompositeFar`). `CompositeNear` draws into the half-size result and `CompositeFar`
  blends under it (one minus the target's alpha, plus the target). The far layer's cover is at least
  `saturate(2 (r - c12.x) / (c12.y - c12.x))`, `r` the half-size pixel's radius.
- **`DOF_ScatterCompositeFinal`** writes `blur + (1 - coverage) x scene` from the half-size result
  and a copy of the scene (`CopyRenderBuffer`) into the scene target, sRGB-encoded, alpha kept.
- Weak points: everything is half size or less, so slight blur turns blocky and shimmers at focus
  edges; one depth splits near from far; the HDR lights are not tonemapped back, so they clip.

The add-on keeps the game's depth of field before DLSS (see "What the add-on changes"), with its
focus edges at the render size (`features/depth_of_field`).

- **Why.** The farthest of four depths lays the blur over the rim of whatever is in focus, in steps
  of a half-size pixel. Those steps stay where they are as the jitter moves the image, so DLSS and Ray
  Reconstruction keep them, and they widen as the render size falls: 2 output pixels at native 4K, 3.4
  at Balanced. In frame 32570 (Balanced, 4K), the steps along a photo's edge fell every 48 render
  columns, on the columns the block rule gives from that frame's depth (29, 76, 123), not on the
  geometry's (every 24).
- **The pass.** At `DOF_ScatterBakeFirst`, while the game's constants are bound, a draw at the render
  size works out each pixel's own far cover by the formulas above. `DOF_ScatterCompositeFar` draws
  into a layer of its own, unblended, which leaves the near layer alone in the game's target. The
  composite is then `near + (1 - near.a) x lerp(scene, far.rgb / far.a, own cover)`. The half-size far
  layer gives the blur's colour, and each render pixel's depth says how much shows. That edge is the
  geometry's, which moves with the jitter and which DLSS resolves as any other. Where the two covers
  agree this is the game's blend; the game's shaders and these on WARP agree to under an 8-bit step
  over four lenses, and to the last digit in the composite. The near layer stays as the game drew it,
  because near blur rightly spreads over what is in focus behind it.
- **What it leaves.** A far blur's bokeh no longer spreads over what is in focus in front of it, which
  a lens would not do either. Far cover under 5% fades out, as a colour from so little of a pixel
  stands for nothing.
- **The background's blur** (Camera, **Depth of field**, `depth_of_field_far_blur`). **MGSV** keeps the
  game's far layer in the composite above. It is a soft smear, not a lens's disc: built from layers
  down to 1/16 size, it falls off like a Gaussian. **Lens**, the default, skips the game's
  `CompositeFar` draw and makes its own layer at half the render size, at the composite:
  - The prefilter leaves out what is in focus and weighs each pixel down by how bright it is (Karis),
    so one noisy ray cannot turn into a disc. Its colour is multiplied by the radius, so a bilinear tap
    beside an in-focus texel keeps its colour.
  - A disc gather of up to 96 taps on a golden-angle spiral, where a tap counts if its own blur reaches
    this far (Jimenez 2014, "scatter as you gather"), then two 8-tap fills between the taps. Past 96
    taps, from about 11 render pixels of radius, the taps spread out and a small lamp's disc breaks
    into them. One fill as wide as the taps are apart lands on the neighbouring taps, so the first ring
    is 0.105 of the radius and the second 0.05. Offline, the gather's maths at 60 render pixels: a lamp's
    ripple 0.65 with one fill, 0.42 with 192 taps, 0.12 with two fills; frame 32570's scene against a
    true disc, rms 1.12, 0.98, 0.61 of 255. Mips the width of the gap were worse than either, at 1.97.
  - The composite stretches the layer with a cubic B-spline in four bilinear taps (Sigg and Hadwiger
    2005). A pixel's cover is its own radius: sharp under half a render pixel, all blur over one and a
    half. The radius follows the game's formula, starting at its smallest size (c12.x), and comes from
    a second channel of the cover draw.
  - Measured on the copy (4K, Quality, Ray Reconstruction, f/1.4), against a true disc blur of the
    no-blur frame: detail, rms 8.80 (game) to 7.75; a flat wall, 2.05 to 1.78. Lamps at strong blurs
    were checked offline alone, and the cost is unmeasured.

  The near layer stays the game's with either.

Photo mode blurs with it: it sets the active camera's focus distance (`+0x38`), f-number (`+0x44`,
the overlay's **f-stop**, or f/64 with the blur off) and the byte that allows any aperture
(`+0xEA`) for the selector's update, which copies them into `GrCamera` (see "Photo mode").

## Draw distance

How far the game draws and loads its world, measured 2026-10-23 in Afghanistan from the outside
(`ReadProcessMemory`, and Frida hooks for the limits; scripts in `%TEMP%\mgsv-lod`).

- **Streaming.** A location's `StageBlockControllerData` entity (vtable `0x20E2F90`; `afgh` in
  Afghanistan) loads the world in square windows of blocks around the camera: full detail in 5 x 5
  blocks of 128 m (`blockSizeX`, `blockSizeZ` at `+0xAC`, `+0xB0`; `countX`, `countZ` at `+0xB4`,
  `+0xB8`; 577,746 bytes a block at `+0xC4`), and two coarser copies of the world, `small_lod0` and
  `small_lod1` (`/Assets/tpp/pack/environ/stagelow/afgh/`), in 5 x 5 blocks of 2 and 4 full-detail
  blocks (sizes and counts as bytes at `+0x134` to `+0x137` and `+0x150` to `+0x153`). One large
  block, a base, loads at a time (`largeBlockCount0` at `+0xE8`). A window of n blocks of size s ends
  between (n - 1) / 2 and (n + 1) / 2 times s from the camera, by where the camera is in its block: full
  detail 256 to 384 m, `small_lod0` 512 to 768 m, `small_lod1` 1 to 1.5 km. Past them only the
  terrain.
- **What full detail holds.** The props, the object brush's vegetation (exactly 25 `ObjectBrushBlock`s
  loaded, all within 412 m) and the `StaticModelArray`s, with their collision. The coarser copies'
  content is not in the visibility managers; it is not identified yet.
- **The setup.** `0x165BD0` runs when a location loads (Continue from the title screen; restarting
  from a checkpoint did not run it). It copies the entity's fields into a description on its stack and
  passes it to `0x15F010` (nothing else calls it), which builds the controller (constructor `0x15CCC0`). In the
  description: full detail's block size at `+0x64`, `+0x68` and count at `+0xB0`, `+0xB4`;
  `small_lod0`'s at `+0x16C`, `+0x170` and `+0x174`, `+0x178`; `small_lod1`'s at `+0x1E4`, `+0x1E8` and
  `+0x1EC`, `+0x1F0`; all 32-bit.
- **Limits.** Widened by a hook on the setup: 7 x 7 for all three loads and plays (49 brush blocks; the
  ray-traced scene held 66,000 instances in 8% of its geometry pool), and so does full detail at 7 x 7
  with the coarser copies at 9 x 9. 9 x 9 for all three crashes while loading, in a `StaticModelArray`'s
  set-up (`0x44429F`, `0x4458A7`, `0x1B935B3`, `0x1B971BC`, `0x1B94816`): `0x1BCCF50` reads a null entry
  of a fixed array of 168 pointers (`+0x9C0`, the count at `+0xF00`) in the object `[0x2C79710]`
  (vtable `0x24F01D8`). `0x1BD0070` copies a list into that array with no bounds check. What the array
  holds, and what fills it while loading, is not decoded: no such copy ran during a 7 x 7 load.
- **Level of detail.** A render view's level of detail factor (`+0x608`, set at `0x1B87B0`) is a
  resolution x the camera's cot(fov / 2) (`+0x10C`) / 200, times `GrTools.SetLodScale` (view `+0x618`;
  `SetVertexLodScale` `+0x61C`, `SetModelLodScale` `+0x620`, `SetModelVertexLodScale` `+0x624`; all 1
  in the game). The resolution is the global `0x2B73434` (`SetLodFactorResolution`) or, at 0 (the
  game's), the view's width (`+0x5D8`): the render width, so upscaling lowers the detail. A LodScale of
  4 changed 254 pixels of a 4K view: the level of detail is not what pops in.
- **Cull lengths.** `Fox/Scripts/Gr/gr_init_dx11.lua` sets a `RejectionLengthBias` for each graphics
  quality, for `PluginModel` (Extra High 128) and `PluginClone`, the vegetation (250). Each is a static
  object (`0x2B74330`, vtable `0x20F4DF8`; `0x2B77FB0`, vtable `0x20FFA20`): the quality names' values
  in a map at `+0x18`, the selected value at `+0x60`, the applied one at `+0x64`, a pending change at
  `+0x68` (`0x205AF0` selects, `0x1C8500` applies or reverts). The draw jobs copy `+0x64` each frame
  (models at `0x1CA8E8`, `0x1CBC0F`, `0x1CD2AF`; vegetation at `0x206A63`, `0x206D46`, `0x206EF3`). How
  the length enters the cull is not decoded; the objects' `drawRejectionLevel`s name sizes (0.5 to
  32 m for models, 400 to 1 pixels for vegetation).
- **The add-on** changes none of this. Its draw distance setting (1.5.0 to 1.7.0) widened the windows
  with a hook on `0x15F010` and raised the resolution and lengths each frame; it was removed.

## Photo mode

F2 freezes the game and flies a free camera through it; F3 hides the UI at any time. Traced
statically and with Frida in game: hardware write watchpoints on the scene constants' `m_eyepos`
and then on `GrCamera`'s position led to the camera selector.

- **Camera.** The scene constants come from the render view's `GrCamera` (`[view + 0x570]`, where
  the motion blur plugin also reads the shutter). The main camera selector's update (`0x437B60`,
  from `0x438470` on the game thread every frame) fills it. The selector (`CameraSelector`, main
  instance at `[0x2BA1668]`) keeps its cameras at `+0x90`, the count at `+0x88`; the first with its
  byte `+0xE0` set is the active one. From the active camera's rotation (`+0x120`, a quaternion
  x, y, z, w) and position (`+0x130`) the update builds `GrCamera`'s world matrix (`+0x30`; rows
  local x, up, forward, position) and view matrix (`+0x70`, the previous one moved to `+0xB0`),
  copies the lens (focal length `+0x3C`, near and far `+0x48` and `+0x4C`, shutter `+0x50`) and
  places the audio listener. Culling, lighting and the scene constants follow `GrCamera`.
- **Axes.** Fox Engine is right-handed with y up. A camera looks along its local +z, the quaternion
  turning x, y and z into `GrCamera`'s rows, so screen right is -x when looking along +z.
- **Pause.** The pause manager (the global `0x2B65D40`, vtable `0x20C56C0`) holds up to 16 requests,
  each a dword of pause bits with bit 31 set while active; their name hashes are at `+0x58`. Create
  (slot 3, `0xF1C80`) takes (manager, bits, name hash, name) and returns a pointer to the request,
  inactive. The game sets and clears bit 31 itself (`or` at `0x5395D1`, `and` at `0x5391D9`);
  release is slot 1 (`0xF1D10`, virtualised). Each frame start (`0x7F840`, through slot 2) ORs the
  active requests into `[manager + 8]`. Game time (`0x816A0`, on the time object
  `[0x2B641C8] + 0x228`) steps by zero while any bit is set, and 107 call sites test bits of their
  own. One session had eight requests, most of them `0x7FFFFFFE`: every bit but bit 0.
  The time object holds the last step at `+8`, its scale at `+0xC` (0.05 in the high speed camera's slow motion) and the sum of
  step x scale in seconds, a double, at `+0x100` (read in game 2026-12-30: it stood still through a freeze and kept real speed otherwise).
- **Weather.** The `WeatherManager` update (`0x537DD0`, on the game thread) returns early under bit 8
  (test at `0x537FBF`): the sky then keeps its weather and time, and the weather menu's changes
  never show. Bit 9 only stops the clock (and is passed on to the requests' update). Besides it,
  only `0x4939A0` tests bit 8 directly; jobs test masks from data (`0xDAF60`).
- **Input.** The game registers raw mouse and keyboard input without `RIDEV_NOLEGACY`. Its window's
  `WM_INPUT` handler (`0x53ADF0`) keeps the cursor centred and calls `0x1A45540`, which reads the
  `RAWINPUT` and hands it to the mouse (`0x1A45860`) or the keyboard (`0x1A45790`, virtualised).

What `src/features/photo_mode/photo_mode.cpp` does. It checks the first bytes of the selector update
(`48 8B C4 55 41 54 41 55 41 56 41 57 48 8D 68 A1`), the raw input reader
(`48 89 5C 24 08 48 89 74 24 20 57 48 81 EC 50 02 00 00`) and Create
(`40 56 57 41 56 48 83 EC 30`), and the manager's vtable. If any check fails, nothing is hooked and
F2 does nothing.

- **Start.** F2 (ReShade's key state at `reshade_present`) asks for photo mode. At the next selector
  update, the free camera takes the active camera's position, yaw and pitch (the roll is dropped),
  and the add-on's pause request turns active. The request is made once per session with
  `0x7FFFFFFE` and kept, so repeated use does not fill the game's 16. Without an active camera
  (loading screens) the request lapses.
- **Flight.** Each selector update, the mouse turns the camera (0.001 rad per raw count; pitch within
  Â±1.55 rad). W and S move along the view, A and D along the horizontal right, Space and Ctrl along
  +y: 5 m/s, 25 m/s with Shift, 0.5 m/s with C, by real time (`QueryPerformanceCounter`, at most 0.1 s
  a step). The active camera's rotation and position are replaced for the original update and put back
  after it, so the game's camera keeps its own.
- **Lens.** The free camera keeps the focal length the game camera had when photo mode began (21 mm
  with the player standing; the game changes it with what the player does, which moved repeated
  automation shots of one pose). A held camera can give its own (`camera ... <mm>`); either way it is
  written to the active camera's `+0x3C` for the update with the rest.
- **Live (dev build only).** After the automation line `live 1`, a held camera leaves the game running
  under it until released, for timelapses: frozen, the sky keeps its time of day even when the clock
  is set (`vars.clock` changes, the light does not). The clock's speed is the game's
  `TppCommand.Weather.SetClockTimeScale` (20 normally).
- **Teleport (dev build only).** Enter leaves photo mode and warps the player to the free camera's
  position, facing the camera's yaw. The game's warp needs game time, so the request is taken at the
  next selector update (which also clears the pause), and a held camera, as a debug case leaves behind,
  is let go so the pause really clears; the warp then runs at the next frame start through the game's
  Lua, from `dev::onFrameStart` (`src/devkit/game_lua.hpp`): `GameObject.SendCommand` with
  `WarpAndWaitBlock` for the player (object 0), or `SetPosition` for the vehicle or walker gear they are
  in; missions and free roam only. It is the call Infinite Heaven's `InfTppUtil.Warp` makes.
- **Near clip plane.** With **No near clip plane** on, the swapped-in camera's near plane (`+0x48`,
  0.069 m in play, copied to `GrCamera + 0x168` and from there into the projection and
  `m_viewportSize.z`) becomes 1 mm for the update and is put back after it. A held camera
  (debug cases) keeps the game's, so its frames match the game's own.
- **Input.** In photo mode the raw input reader takes the mouse's movement for the free camera and
  gives the game only button and key releases, so nothing held when photo mode started stays held
  after it. The keys come from ReShade, and not while its overlay is open.
- **UI.** F3 or photo mode hides the UI: draws with a `Draw2D` vertex shader bound (see "The 2D
  pass") into a `B8G8R8A8_TYPELESS` target at the render size, the scene target, are skipped. The
  lens flares draw into the half-size layer and stay.
- **Weather.** While its request is active, photo mode turns the weather update's `je` at
  `0x537FC8` (`74 0C`) into `jmp` (`EB 0C`), so the update ignores bit 8 and the weather menu works
  with the game frozen; bit 9 still stops the clock. It checks
  `8B 48 08 C1 E9 08 F6 C1 01 74 0C` at `0x537FBF` first; without a match photo mode works and the
  weather menu changes nothing in it.
- **Unload.** `AddonUninit` clears the pause request's active bit before the hooks go, and puts the
  weather update's `je` back.

Checked in game with a Frida prototype, before the add-on code: with the request active, the scaled
frame time stayed 0 while the selector update ran every frame (124 calls in 2 s), and the active
camera raised 3 m for the update rendered the raised view, culled correctly.

## Known limitations of the tools

- **RenderDoc 1.46** captures nothing: with the device check passed (patched in memory through
  Frida during `--opt-delay-for-debugger`), the game stays on frame 1 at about 0.4 FPS. Thread
  stacks show every game thread waiting and none inside `renderdoc.dll`; ReShade with the same
  patch runs normally. Without the patch RenderDoc hits the device check like ReShade. Not pursued;
  the frame log and dumps replace it.
- **Frida must attach at spawn.** Attaching to the running game and scanning its memory crashed it
  in `frida-agent.dll` (`0xC0000409`). Spawning with the game folder as working directory works.
