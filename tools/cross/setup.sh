#!/usr/bin/env bash
# Fills the /sdk volume the cross-build uses: the Windows SDK and MSVC CRT (xwin), Linux DXC for DXIL, DXC's
# Linux headers/libs, and the Windows SDK's fxc.exe with Microsoft's D3DCOMPILER_47.dll for Wine.
set -euo pipefail

export WINEDEBUG=-all
dxc_url="https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.10.2611/linux_dxc_2026_11_25.x86_x64.tar.gz"
dxc_windows_url="https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.10.2611/dxc_2026_11_26.zip"
dxc_windows_sha256=c3a3a2ae487b80907671eb2b141749a875fe316f50de228d1bf20eb96374f113

if [ ! -f /sdk/wine/system.reg ] || [ ! -d /sdk/wine/drive_c/windows/system32 ]; then
    echo "setup: no /sdk/wine prefix; prepare one (tools/cross/run.sh setup seeds it from host wine when present)" >&2
    exit 1
fi
mkdir -p /sdk/dxc/bin /sdk/bin

# One setup at a time: every configure runs this, and the containers share the volume.
exec 9>/sdk/.setup.lock
flock 9

# stdio.h is the Windows SDK's (ucrt), not the CRT's; windows.h is one of the case symlinks xwin makes last.
xwin_include=/sdk/xwin/sdk/include/10.0.26100
if [ ! -f /sdk/xwin/crt/include/vcruntime.h ] || [ ! -f "$xwin_include/ucrt/stdio.h" ] || [ ! -f "$xwin_include/um/windows.h" ]; then
    echo "setup: xwin splat (Windows SDK and MSVC CRT)"
    # Unpacked aside and published whole: xwin cannot unpack over an interrupted splat.
    rm -rf /sdk/xwin.new
    xwin --accept-license --cache-dir /sdk/xwin-cache splat --output /sdk/xwin.new >/sdk/xwin.log 2>&1 || { tail -20 /sdk/xwin.log >&2; exit 1; }
    # xwin adds case symlinks from observed names; headers such as Streamline's <Softpub.h> miss a mixed-case variant.
    [ -e /sdk/xwin.new/sdk/include/um/Softpub.h ] || ln -s SoftPub.h /sdk/xwin.new/sdk/include/um/Softpub.h
    rm -rf /sdk/xwin
    mv /sdk/xwin.new /sdk/xwin
fi

if [ ! -x /sdk/dxc/bin/dxc ]; then
    echo "setup: Linux DXC"
    tmp=$(mktemp -d)
    curl -fsSL "$dxc_url" -o "$tmp/dxc.tar.gz"
    mkdir -p /sdk/dxc
    tar xzf "$tmp/dxc.tar.gz" -C /sdk/dxc
    rm -rf "$tmp"
fi

dxc_windows=/sdk/dxc-windows
if [ ! -f "$dxc_windows/.complete" ] || [ "$(cat "$dxc_windows/.complete")" != "$dxc_windows_sha256" ]; then
    echo "setup: Windows DXC of the same release, for the kernels' hot reload in the game"
    tmp=$(mktemp -d)
    curl -fsSL "$dxc_windows_url" -o "$tmp/dxc.zip"
    echo "$dxc_windows_sha256  $tmp/dxc.zip" | sha256sum -c --quiet
    # The archive has backslashes in its paths, which unzip warns of with an exit code of 1.
    unzip -q "$tmp/dxc.zip" -d "$tmp/x" || [ $? -eq 1 ]
    # Publish the complete bundle at once; an interrupted copy never leaves a usable-looking compiler.
    stage=$(mktemp -d /sdk/.dxc-windows.XXXXXX)
    cp "$tmp/x/bin/x64/dxcompiler.dll" "$tmp/x/bin/x64/dxil.dll" "$tmp/x/bin/x64/dxc.exe" "$stage/"
    printf '%s\n' "$dxc_windows_sha256" > "$stage/.complete"
    rm -rf "$dxc_windows"
    mv "$stage" "$dxc_windows"
    rm -rf "$tmp"
fi

if [ ! -f /sdk/win/fxc.exe ] || [ ! -f /sdk/win/D3DCOMPILER_47.dll ]; then
    echo "setup: fxc.exe and D3DCOMPILER_47.dll from the Windows SDK 10.0.26100 ISO (about 1.2 GB)"
    mkdir -p /sdk/win
    tmp=$(mktemp -d)
    # Windows SDK for Windows 11 10.0.26100.9457: the x64 fxc.exe cab and D3DCOMPILER_47.dll's cab.
    curl -fsSL "https://go.microsoft.com/fwlink/?linkid=2382417" -o "$tmp/wsdk.iso"
    7z e -y -o"$tmp" "$tmp/wsdk.iso" "Installers/69661e20556b3ca9456b946c2c881ddd.cab" \
        "Installers/61d57a7a82309cd161a854a6f4619e52.cab" >/dev/null
    cabextract -q -d "$tmp/x" "$tmp/69661e20556b3ca9456b946c2c881ddd.cab"
    cabextract -q -d "$tmp/x" "$tmp/61d57a7a82309cd161a854a6f4619e52.cab"
    cp "$tmp/x/fil6dfaf6bbf56939fbab75b569ffa0fd41" /sdk/win/fxc.exe
    cp "$tmp/x/fil3585cb2ea5db13cc0838f8d06b5c9679" /sdk/win/D3DCOMPILER_47.dll
    rm -rf "$tmp"
fi

if [ ! -x /sdk/bin/ShaderMake ] || [ ! -f /sdk/shadermake/ShaderMake/ShaderBlob.cpp ]; then
    echo "setup: ShaderMake (host tool and ShaderBlob source)"
    tmp=$(mktemp -d)
    curl -fsSL "https://github.com/NVIDIA-RTX/ShaderMake/archive/3f01623a76b092ac127d2debd79a672f55d77665.zip" -o "$tmp/sm.zip"
    unzip -q "$tmp/sm.zip" -d "$tmp/sm"
    rm -rf /sdk/shadermake
    mv "$tmp/sm/ShaderMake-3f01623a76b092ac127d2debd79a672f55d77665" /sdk/shadermake
    src=/sdk/shadermake/ShaderMake
    mkdir -p /sdk/bin
    g++ -std=c++17 -O2 -I "$src" "$src/ShaderMake.cpp" "$src/ShaderBlob.cpp" "$src/argparse.c" -pthread -o /sdk/bin/ShaderMake
    rm -rf "$tmp"
fi

cp /sdk/win/D3DCOMPILER_47.dll /sdk/wine/drive_c/windows/system32/d3dcompiler_47.dll

echo "setup: ready"
