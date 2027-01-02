# Cross-building the add-on on Linux

Builds the Windows add-on (`PhantomFX.addon64`, and `DevKit.addon64` with the dev preset) in a rootless podman
container, without installing a Windows toolchain on the host. It uses Fedora's clang-cl against the Windows SDK
and MSVC CRT that [xwin](https://github.com/Jake-Shadle/xwin) splats into the `/sdk` volume, the Linux DXC for the
DXIL kernels, a host-shared `ShaderMake` and a host `kernel_bindings` linked against Linux `libdxcompiler`. The
Direct3D 11 shaders are compiled by the Windows SDK's `fxc.exe` with Microsoft's `D3DCOMPILER_47.dll` under Wine
inside the container.

Nothing is installed on the host; the image, SDK/DXC/ShaderMake downloads, build tree and ccache live in podman
storage and named volumes (`phantomfx-cross-sdk`, `phantomfx-cross-build`, `phantomfx-cross-cache`). The repo is
mounted read-only at `/src`; build output is in `/build/<preset>` inside the build volume.

## Build

```
tools/cross/run.sh image
tools/cross/run.sh setup
tools/cross/run.sh configure dev        # or release, tools
tools/cross/run.sh build dev
tools/cross/run.sh test dev             # build and run ctest under Wine
```

`dev` and `tools` turn on the developer tools, the shaders' hot reload and the diagnostic log. `build` writes `PhantomFX.addon64`, `DevKit.addon64`, the
DLSS/Streamline/FidelityFX DLLs, `d3dcompiler_47.dll` (`dev` and `tools`) and `PhantomFX/D3D12/D3D12Core.dll` into `/build/dev`. Stage them on the host with:

```
podman run --rm --security-opt label=disable -v phantomfx-cross-build:/build -v "$PWD:/out" localhost/phantomfx-cross:latest \
    bash -lc 'cp -r /build/dev/PhantomFX.addon64 /build/dev/DevKit.addon64 /build/dev/nvngx_dlss.dll /build/dev/nvngx_dlssd.dll \
       /build/dev/nvngx_dlssg.dll /build/dev/sl.common.dll /build/dev/sl.dlss_g.dll /build/dev/sl.interposer.dll \
       /build/dev/sl.pcl.dll /build/dev/sl.reflex.dll /build/dev/amd_fidelityfx_*.dll /build/dev/libxess.dll /build/dev/d3dcompiler_47.dll /build/dev/PhantomFX /out/'
```

`run.sh` takes the repo root from its own location.

### Hot reload

A `dev` build recompiles the Direct3D 12 kernels as their `.hlsl` files are saved, with the game running
(`src/dev/hot_kernels.hpp`). The game starts a Windows `dxc.exe` of the same release as the build's and reads this
checkout and the volumes through Wine's `Z:` drive, so keep both where they were at `configure`. `PhantomFX.log` says
what was compiled, or why it was not.

The Direct3D 11 shaders are compiled in the game, from this checkout, at its start and as they are saved; another branch checked out
here is what the next start draws. Proton's own `d3dcompiler_47.dll` is not Microsoft's and cannot be relied on for them, so the build
puts Microsoft's beside the add-on: install it beside `mgsvtpp.exe` with the other DLLs. Releases neither need nor carry it.

### Requirements and notes

- Podman, network, and a host `wine` (11.x) to seed the Wine prefix the first time: Wine's first-run prefix setup
  hangs inside rootless podman on the test host, so `setup` copies a fresh prefix from host Wine if `/sdk/wine` is
  missing.
- The Windows SDK's `fxc.exe` and `D3DCOMPILER_47.dll` are taken from the Windows 11 SDK ISO (the 2010 stand-alone
  SDK's `fxc.exe` rejects `hdr_encode.cs.hlsl`'s typed UAV load with error X3676). `setup` downloads that ISO
  (about 1.2 GB) when `/sdk/win` is empty.
- clang-cl's `/W4` is stricter than MSVC's; `tools/cross/clang-cl` wraps it with the warnings MSVC does not raise
  (`-Wno-missing-field-initializers`, `-Wno-missing-designated-field-initializers`,
  `-Wno-unneeded-internal-declaration`, `-Wno-sign-compare`, `-Wno-unused-const-variable`, `-Wno-unused-variable`,
  `-Wno-reorder-ctor`, `-Wno-microsoft-exception-spec`, `-Wno-microsoft-cast`) and `-msse4.1` for MathLib's SSE3
  intrinsics. The source tweaks needed for a non-MSVC compiler are the named array bounds in `src/ui_redirect.hpp`
  and `src/ui_redirect.cpp`, and the 0x80 `D3D12_PIPELINE_STATE_FLAGS` cast in `gi_renderer.cpp`.
- The cross-build branch of `CMakeLists.txt` prebuilds NRD's `ShaderMake` and `kernel_bindings` on the host and
  skips the PowerShell `phantom_forbid_runtime_compile` check (cross builds have no PowerShell). `setup` creates
  the `version.h` symlink NRD's resource script includes from `Version.h` (case-sensitive filesystem).
- `test` runs the CTest suite under Wine with `CMAKE_CROSSCOMPILING_EMULATOR` (`tools/cross/wine`), using Xvfb and
  Mesa's software driver so Wine can create its Direct3D 11 WARP device. `d3d12_host` is left out: Wine does not
  implement `ID3D11Device::CreateFence`, which it opens its shared fence with.
- The cross-build works because `src/core` is copied from the checked-out submodule at the pin (git archive leaves
  submodules out).
