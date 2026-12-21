# Sun shadow denoisers, on the GPU

A visible comparison of the sun shadow's two denoisers on Linux or Windows, without the game or Direct3D:

- **FFX**: `master`'s FidelityFX shaders (`gi_shadow.hlsl`, `gi_shadow_filter.hlsl` and `third_party/ffx_denoiser_shadows`), extracted from git at configure time and compiled to SPIR-V with DXC.
- **SIGMA**: NRD 4.18's `SIGMA_SHADOW` shaders, the same NRD revision the add-on fetches, built with its SPIR-V embedded.
- The G-buffer and sun rays come from the CPU ray tracer in `tools/denoiser_compare` (the ground, boxes, fence, sphere and moving sun). Truth is 64 stratified rays a pixel.

Both run as Vulkan compute shaders on the machine's Vulkan device. For each scenario (`static`, `pan`, `moving_occluder`, `moving_sun`, `camera_cut`, `open_ground`) the tool writes, per frame, a 2x2 picture (truth | one ray; FFX | SIGMA) and a CSV of the error.

## Run

```
cmake -S tools/denoiser_gpu -B build/denoiser_gpu -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/denoiser_gpu
build/denoiser_gpu/denoiser_gpu --out build/denoiser_gpu/out
python3 tools/denoiser_gpu/make_view.py build/denoiser_gpu/out
```

Open `build/denoiser_gpu/out/index.html`: the labelled videos (`<scenario>.mp4`, `<scenario>.gif`), the last frames (`<scenario>_labeled.png`), the per-scenario CSVs and the summary table. `make_view.py` needs Pillow and, for the videos and GIFs, `ffmpeg`; the raw pictures are written either way under `out/frames/<scenario>/`.

Needs a Vulkan device with compute, `git` (to read master's FidelityFX shaders), and network at configure time (NRD's build downloads MathLib, ShaderMake and DXC). Pass `-DFFX_REF=<ref>` to take the FidelityFX shaders from another commit, or `-DDXC_EXECUTABLE=<path>` if DXC is not found.

Options: `--scenario NAME|all` (default `all`), `--out DIR`, `--width W`, `--height H` (default 256x144), `--frames N` (40), `--warmup N` (8), `--truth-samples N` (64; 0 skips the truth rays for timing runs), `--sun-size TAN` (the sun's angular radius tangent; default 0.004625, the game's 0.53 degree sun), `--device NAME` (a substring of the Vulkan device name; by default the fastest type, so llvmpipe is not picked over a real GPU), `--no-images` (skip the frame PNGs for timing runs).

The tool prints the Vulkan devices it sees and the one it selected (for example `Intel(R) Arc(tm) B390 (PTL) (integrated)`), and whether GPU timestamps are on.

## Performance

When the device supports timestamps, the report has a table of the GPU dispatch time per frame for FFX and SIGMA (Vulkan timestamp queries around each denoiser's dispatches, average of the measured frames); the CSV has each frame's `ffx_gpu_ms`, `sigma_gpu_ms` and the CPU ray tracing time. Uploads, readbacks and the CPU ray tracing are outside the GPU figures: the ray tracer is about 0.3 to 0.6 s a frame at 1080p and is not what the game would spend.

A useful benchmark (1080p, 30 frames, no truth rays or pictures):

```
build/denoiser_gpu/denoiser_gpu --width 1920 --height 1080 --frames 30 --warmup 5 --truth-samples 0 --no-images --out /tmp/dg_perf
```

On the Intel Arc B390 here, SIGMA took about 0.6 to 0.75 times FFX's GPU time on the shadowed scenes (FFX about 4 to 5 ms, SIGMA about 2.5 to 3.2 ms a frame at 1080p); on `open_ground`, where FFX skips almost every tile, FFX is faster (about 1.4 ms against 2.0 ms). On an integrated GPU absolute times drift tens of percent between runs with the GPU clock; compare the two denoisers within one run (the ratio column) rather than across runs. At 256x144 the work is tiny (FFX about 0.23 ms, SIGMA about 0.11 ms a frame) and dispatch overhead dominates.

## What it is and is not

- The denoisers are their real shaders: master's HLSL and NRD's SPIR-V. What differs from the game is the scene, the inputs and the plumbing: the G-buffer is the ray tracer's, the sun rays are CPU-traced, and a few external textures are float formats where the add-on uses half (penumbra, motion, view depth, output) with R10G10B10A2_UNORM normals and NRD's own pool formats (promoting a half format to float only if the device cannot write it).
- FFX is given the game's object-velocity encoding for the moving sphere (from the ray tracer's motion), and the sun's tangent in `shadowParams.x`.
- FFX has no camera-cut restart (master's shader keeps its history), so `camera_cut` shows that. FFX can also leave a few non-finite pixels on fast motion or the cut; they are counted in the report and shown black.
- Before the NRD swap the add-on's FidelityFX temporal pass was its own modified copy (in the neighbourhood and history taps); this tool runs that copy from `master`, not AMD's original.

## Requirements checked

Built and run on Fedora with an Intel Arc B390 (Mesa Vulkan), NRD 4.18, DXC 1.9 from NRD's ShaderMake, on 2026-12-20.
