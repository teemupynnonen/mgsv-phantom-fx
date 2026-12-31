<p align="center">
  <img src="docs/images/header.webp" alt="Phantom FX">
</p>

<p align="center">
  AIO visual enhancement ReShade add-on for <b>Metal Gear Solid V: The Phantom Pain</b>
</p>

<p align="center">
  <a href="https://github.com/teemupynnonen/mgsv-phantom-fx/releases/latest"><img src="https://img.shields.io/github/v/release/teemupynnonen/mgsv-phantom-fx?label=release&color=d4ff00&labelColor=1f1f1f" alt="Latest release"></a>
  <a href="https://github.com/teemupynnonen/mgsv-phantom-fx/releases"><img src="https://img.shields.io/github/downloads/teemupynnonen/mgsv-phantom-fx/total?color=d4ff00&labelColor=1f1f1f" alt="Downloads"></a>
  <a href="https://www.nexusmods.com/metalgearsolidvtpp/mods/2672"><img src="https://img.shields.io/badge/Nexus%20Mods-2672-d98f40?labelColor=1f1f1f" alt="Nexus Mods"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/teemupynnonen/mgsv-phantom-fx?color=d4ff00&labelColor=1f1f1f" alt="License"></a>
</p>

<p align="center">
  <a href="https://github.com/teemupynnonen/mgsv-phantom-fx/releases/latest"><b>Download</b></a>
  &nbsp;·&nbsp;
  <a href="https://www.nexusmods.com/metalgearsolidvtpp/mods/2672"><b>Nexus Mods</b></a>
  &nbsp;·&nbsp;
  <a href="docs/PREVIEWS.md"><b>Previews</b></a>
</p>

> [!WARNING]
> Very experimental! Features are still being implemented. Expect issues with performance and visual artifacts.

> [!CAUTION]
> Playing online with this mod may get you banned.

![Gate: vanilla and Phantom FX (ray-traced), flipping](docs/images/gate-flip-4k.webp)

*Gate: morning, sunny.*

![Canyon: vanilla and Phantom FX (ray-traced), flipping](docs/images/canyon-flip-4k.webp)

*Canyon: noon, sunny.*

More comparisons: [Previews](docs/PREVIEWS.md)

## Features

### Upscaling and frame rate

- **DLSS and DLAA:** NVIDIA's upscaler, or anti-aliasing at native resolution.
- **DLSS Ray Reconstruction:** denoises the ray-traced lighting while it upscales.
- **FSR:** AMD's upscaler and Native AA for any GPU. FSR 4 on Radeon RX 7000 and 9000, FSR 3.1 elsewhere.
- **XeSS:** Intel's upscaler and Native AA for any recent GPU, best on Intel Arc.
- **Frame generation:** DLSS Frame Generation from 2x to 6x on RTX 40 and 50, with NVIDIA Reflex, or FSR frame
  generation at 2x on any GPU.
- **Unlocked frame rate:** lifts the game's 60 fps cap.
- **16-bit color precision:** the scene stays in 16-bit float until the game's grading, so smooth fog and sky
  don't band; on by default, off saves about 0.3 ms at 4K.

### Lighting

Pick a level under **Lighting > Mode** on the **Graphics** tab.

#### Raster and screen space

Any GPU.

- **Soft shadows (PCSS):** contact-hardening shadows from the sun's and the lamps' shadow maps, sharp where an object
  meets the ground and softer the farther they fall.
- **Contact shadows:** Bend Studio's screen-space shadows fill in the small shadows the shadow maps miss.
- **Ambient occlusion (GTVBAO):** corners, crevices and the ground under objects darken.
- **Bounce light (VB-SSGI):** lit surfaces spill their light and colour onto what is near them.

#### Ray traced

A GPU that traces rays: NVIDIA RTX, AMD Radeon RX 6000 and newer, or Intel Arc.

- **Sun and lamp light:** one item and one choice: **Off**; **Shadows only**, where the sun and lamps cast traced shadows in place of the game's shadow map (which still shades leaves and grass) and for every lamp, spotlight and flashlight, with the game's shaders still shading them and **Sun** and **Lamps** each to untick; or **Traced light**, where the sun and every lamp shade surfaces from the rays, with each material's roughness and shine, and is denoised by DLSS Ray Reconstruction when it is on and by NVIDIA NRD otherwise. **Lamp rays** and **Flashlight brightness** sit under both traced choices; **Self-lit surfaces** is Traced light's switch for glowing bulbs and signs lighting what is around them.
- **Global illumination:** traced bounce light, denoised with NVIDIA NRD.
- **Reflections:** on every surface, sharp on smooth ones and spread on rough ones, with the game's sky, denoised by DLSS Ray Reconstruction when it is on and by NVIDIA NRD otherwise. **Ray-traced** quality casts one ray a pixel and shades its hit from the bounce light's cache, glowing surfaces or the sky; **Path-traced** continues the ray for reflections in reflections and bounced light. Glass, mirrors and water's reflections use the same qualities, with or without Ray Reconstruction.

Each ray-traced effect stays a switch of its own under **Ray traced**.

### World

- **Volumetric clouds:** follow the weather and drift with its wind. With a ray-traced Lighting Mode they cast
  shadows on the ground.
- **Light shafts and physical sky:** sunbeams through the game's fog, and a sky and air with haze over far hills.
- **Parallax Occlusion Mapping:** stones, bricks and cracks on the ground and walls stand out of the surface and
  shift as you move.
- **Sea:** ocean waves around Mother Base that follow the wind and weather.
- **Water caustics:** rippling sunlight on riverbeds.

### Output and tools

- **HDR10 output**
- **Photo mode**
- **Weather and time of day controls**
- **Character swapper:** Snake, the avatar, soldiers, Ocelot or Quiet, in any outfit.

## Requirements

- MGSV: TPP, Steam version 1.0.15.4 (title screen "Ver. 1.15")
- DLSS: NVIDIA RTX GPU. FSR: any GPU with Direct3D 12. XeSS: any GPU with Shader Model 6.4 and the
  [Visual C++ Redistributable](https://aka.ms/vs/17/release/vc_redist.x64.exe)
- DLSS Frame Generation: RTX 40 (2x) or RTX 50 (up to 6x), and hardware-accelerated GPU scheduling on
- HDR: HDR on in Windows display settings
- [ReShade 6.8+ with full add-on support](https://reshade.me/#download)

## Install

1. Install ReShade for `mgsvtpp.exe` with DirectX 10/11/12. Skip the effects.
2. Extract the ZIP into the game folder.
3. In game, press <kbd>Home</kbd> and open **Phantom FX**. The screen-space effects are on, upscaled at Quality: DLSS on NVIDIA, FSR on other GPUs. With a ray-tracing GPU, set **Lighting > Mode** on the **Graphics** tab to **Ray traced**.

> [!IMPORTANT]
> ReShade alone crashes the game at start-up. Phantom FX fixes that, so keep both installed.

## Hotkeys

| Key | Action |
| --- | --- |
| <kbd>F1</kbd> | Visual enhancements on/off |
| <kbd>F2</kbd> | Photo mode |
| <kbd>F3</kbd> | Hide HUD |
| <kbd>F4</kbd> | Photo mode blur on/off |
| <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> | Photo mode: move |
| Mouse | Photo mode: look |
| <kbd>Space</kbd> / <kbd>Ctrl</kbd> | Photo mode: up / down |
| <kbd>Shift</kbd> | Photo mode: faster |
| <kbd>C</kbd> | Photo mode: slower |

## Notes

- Enabling frame generation, switching it between DLSS and FSR, or changing **16-bit color precision** requires a game restart. HDR output takes a restart unless **Switch without a restart** is on.

## Uninstall

Delete `PhantomFX.*`, the `PhantomFX` folder, `nvngx_dlss.dll`, `nvngx_dlssd.dll`, `nvngx_dlssg.dll`, `sl.*.dll` `amd_fidelityfx_*.dll` and `libxess.dll`. Uninstall ReShade.

## Bugs

Attach `PhantomFX.log`, `ReShade.log` and `sl.log` from the game folder.

## Development

See [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## Credits

- Clouds: based on Andrew Schneider's SIGGRAPH talks [The Real-time Volumetric Cloudscapes of Horizon: Zero Dawn](https://advances.realtimerendering.com/s2015/The%20Real-time%20Volumetric%20Cloudscapes%20of%20Horizon%20-%20Zero%20Dawn%20-%20ARTR.pdf) (2015) and [Nubis: Authoring Realtime Volumetric Cloudscapes with the Decima Engine](https://advances.realtimerendering.com/s2017/Nubis%20-%20Authoring%20Realtime%20Volumetric%20Cloudscapes%20with%20the%20Decima%20Engine%20-%20Final%20.pdf) (2017). Their noise is adapted from [kotivas/skygl](https://github.com/kotivas/skygl) (MIT).

## License

MIT.

Third-party licenses are in the ZIP's `PhantomFX` folder.
