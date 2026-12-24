#!/usr/bin/env bash
# Runs a command in the Linux container that cross-builds the Windows add-on (nothing is installed on the host).
#
#   tools/cross/run.sh image                      build the toolchain image
#   tools/cross/run.sh setup                      download Windows SDK/MSVC (xwin), Linux DXC and the Windows SDK's fxc.exe/D3DCOMPILER_47 under /sdk
#   tools/cross/run.sh configure [preset] [args...]  configure /build/<preset> (default: dev)
#   tools/cross/run.sh build [preset] [args...]      build it
#   tools/cross/run.sh test [preset] [args...]       build it and run its tests under Wine (ctest)
#   tools/cross/run.sh shell                      a shell in the container
#
# The repo is mounted at /src, the toolchain downloads live in the named volume phantomfx-cross-sdk and the build tree
# in phantomfx-cross-build.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
image="${PHANTOM_CROSS_IMAGE:-localhost/phantomfx-cross:latest}"

run() {
    local tty=()
    if [ -t 0 ] && [ -t 1 ]; then tty=(-it); fi
    podman run --rm "${tty[@]}" --security-opt label=disable \
        -v "$root:/src:ro" \
        -v phantomfx-cross-sdk:/sdk \
        -v phantomfx-cross-build:/build \
        -v phantomfx-cross-cache:/cache \
        -e XWIN=/sdk/xwin \
        -e DXC=/sdk/dxc/bin/dxc \
        -e CCACHE_DIR=/cache/ccache \
        -e WINEPREFIX=/sdk/wine \
        -e WINEDEBUG=-all \
        -w /src \
        "$image" "$@"
}

case "${1-}" in
image)
    podman build -t "$image" -f "$here/Containerfile" "$here"
    ;;
setup)
    shift
    # Wine's first-run prefix setup hangs inside rootless podman on this host: seed /sdk/wine from the host's
    # preinstalled Wine when present (same 11.x prefix format), then fill /sdk with the toolchain files.
    if ! podman run --rm --security-opt label=disable -v phantomfx-cross-sdk:/sdk "$image" \
        test -f /sdk/wine/system.reg -a -d /sdk/wine/drive_c/windows/system32; then
        if ! command -v wine >/dev/null 2>&1; then
            echo "setup: /sdk/wine is missing and host wine is not installed; install wine (11.x)" >&2
            exit 1
        fi
        tmp="$(mktemp -d)"
        trap 'rm -rf "$tmp"' EXIT
        if ! WINEPREFIX="$tmp/w" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" timeout 90 wine cmd /c exit >/dev/null 2>&1; then
            echo "setup: host wine did not finish creating the Wine prefix" >&2
            exit 1
        fi
        # Wine returns before its first-run prefix finishes initializing.
        for _ in {1..60}; do
            [ -f "$tmp/w/system.reg" ] && [ -d "$tmp/w/drive_c/windows/system32" ] && break
            sleep 1
        done
        if [ ! -f "$tmp/w/system.reg" ] || [ ! -d "$tmp/w/drive_c/windows/system32" ]; then
            echo "setup: host wine did not create a usable Wine prefix" >&2
            exit 1
        fi
        if ! podman run --rm --security-opt label=disable -v "$tmp/w:/from:ro" -v phantomfx-cross-sdk:/sdk "$image" \
            bash -lc 'rm -rf /sdk/wine && cp -a /from /sdk/wine'; then
            echo "setup: failed to copy the Wine prefix into the SDK volume" >&2
            exit 1
        fi
        rm -rf "$tmp"
        trap - EXIT
    fi
    "$0" shell bash -l /src/tools/cross/setup.sh "$@"
    ;;
configure)
    shift
    preset="${1:-dev}"
    if [ $# -gt 0 ]; then shift; fi
    extra=()
    case "$preset" in
        dev|tools)
            # Dev tools (DevKit, F9, Developer page) without runtime shader compiles: the precompiled bytecode needs no
            # source tree present at run time.
            extra+=(-DPHANTOM_FX_DIAGNOSTIC_LOG=ON -DPHANTOM_FX_DEV_TOOLS=ON -DPHANTOM_DEV_SHADERS=OFF)
            [ "$preset" = tools ] && extra+=(-DPHANTOM_FX_TOOLS_ONLY=ON)
            ;;
    esac
    # The kernels' hot reload runs in the game, which finds the host's files on Wine's Z: drive.
    volume() { podman volume inspect "$1" --format '{{.Mountpoint}}'; }
    extra+=("-DPHANTOM_HOT_SOURCE_DIR=Z:$root" "-DPHANTOM_HOT_BINARY_DIR=Z:$(volume phantomfx-cross-build)/$preset"
        "-DPHANTOM_HOT_DXC=Z:$(volume phantomfx-cross-sdk)/dxc-windows/dxc.exe")
    "$0" shell bash -lc 'set -euo pipefail; /src/tools/cross/setup.sh >/dev/null
        preset="$1"; shift
        cmake -S /src -B "/build/$preset" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE=/src/tools/cross/toolchain-windows.cmake \
            -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON \
            -DDXC_EXECUTABLE=/sdk/dxc/bin/dxc -DSHADERMAKE_DXC_PATH=/sdk/dxc/bin/dxc -DPHANTOM_FXC=/src/tools/cross/fxc \
            "$@"' _ "$preset" "${extra[@]}" "$@"
    ;;
build)
    shift
    preset="${1:-dev}"
    if [ $# -gt 0 ]; then shift; fi
    "$0" shell bash -lc 'set -euo pipefail; preset="$1"; shift
        cmake --build "/build/$preset" "$@"' _ "$preset" "$@"
    ;;
test)
    shift
    preset="${1:-dev}"
    if [ $# -gt 0 ]; then shift; fi
    "$0" shell bash -lc 'set -euo pipefail; preset="$1"; shift
        cmake --build "/build/$preset" "$@"
        # Wine lacks ID3D11Device::CreateFence, which d3d12_host opens its shared fence with.
        ctest --test-dir "/build/$preset" --output-on-failure --no-tests=error -E "^d3d12_host$"' _ "$preset" "$@"
    ;;
shell)
    shift
    run "$@"
    ;;
*)
    sed -n '2,13p' "$0"
    exit 2
    ;;
esac
