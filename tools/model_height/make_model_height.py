"""Makes a model material's height map for the building relief (src/features/model_parallax) from its normal map, as the DevKit's
save_texture writes it: the game's texture decoded to RGBA8, its first mip.

    uv run --with numpy --with pillow python tools/model_height/make_model_height.py <path hash>=<normal.dds> [...] --out <folder>
        [--out <folder>...] [--preview <folder>] [--invert] [--longest <repeats>] [--scale <times>] [--despike <texels>]
        [--mirror] [--level] [--sunk]

The whole process, from finding a surface's normal map to checking its relief in the game, is in README.md beside this file.

The probe names each mesh's normal map by its path hash (DevKit: probe <x> <y>, then probe_text), and save_texture <hash> <name>
saves it. Each --out folder (PhantomFX/assets/height-maps/decals beside the add-on) gets <path hash>.dds; a dev build reloads it as it is written.

The normals (x in alpha, y in green, inverted, as the ground's) are integrated into heights as tools/terrain_height does. The
relief is kept in repeats, a fraction of the texture's width: a model's texture has no size of its own in metres, and the shader
turns a repeat into metres through the geometric mean of the surface's two axes (parallax.hlsli's repeatsPerMetre), so a texture
a surface stretches is drawn deeper or shallower by the square root of the stretch.
"""
import argparse
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "terrain_height"))
import make_height_atlas as terrain  # noqa: E402

RELIEF_MAGIC = b"PFXM"
# Deeper than this, a repeat's relief smears the texture across the surface at a glance.
DEEPEST_REPEATS = 0.05


def read_rgba(path):
    """An uncompressed RGBA8 DDS (resource_dump's saveTexture), its first mip, as floats from 0 to 1."""
    data = Path(path).read_bytes()
    assert data[:4] == b"DDS ", f"{path} is not a DDS"
    height, width = struct.unpack_from("<II", data, 12)
    offset = 148 if data[84:88] == b"DX10" else 128
    texels = np.frombuffer(data, np.uint8, width * height * 4, offset).reshape(height, width, 4)
    return texels.astype(np.float32) / 255


def height_bytes(mips, relief_repeats, proud=None):
    """R8_UNORM through a DX10 header, every mip, then the relief's trailer (height_map.cpp's layoutOf): with `proud`, how much of
    the relief stands out of the surface after it; without, the add-on stands half of it out."""
    size = mips[0].shape[0]
    header = bytearray(124)
    struct.pack_into("<IIIIIII", header, 0, 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x8, size, size, size, 0, len(mips))
    struct.pack_into("<II4s", header, 72, 32, 0x4, b"DX10")
    struct.pack_into("<I", header, 104, 0x1000 | 0x400000 | 0x8)
    dx10 = struct.pack("<IIIII", 61, 3, 0, 1, 0)
    texels = b"".join((np.clip(mip, 0, 1) * 255 + 0.5).astype(np.uint8).tobytes() for mip in mips)
    trailer = RELIEF_MAGIC + struct.pack("<f", relief_repeats) + (b"" if proud is None else struct.pack("<f", proud))
    return b"DDS " + bytes(header) + dx10 + texels + trailer


def despiked(z, radius, keep=95.0):
    """`z` with its peaks over the ground around them (a Gaussian of `radius` texels, wrapping as the texture repeats) eased
    down to the height most rises reach (the `keep` percentile), and its dents as they were. A rivet or pebble in the normal
    map integrates into a spike the parallax stretches into a needle, while a crack is a dent and is never touched."""
    h, w = z.shape
    f2 = np.fft.fftfreq(w)[None, :] ** 2 + np.fft.fftfreq(h)[:, None] ** 2
    ground = np.real(np.fft.ifft2(np.fft.fft2(z) * np.exp(-2 * np.pi ** 2 * radius ** 2 * f2)))
    rise = z - ground
    cap = max(float(np.percentile(rise[rise > 0], keep)), 1e-6) if (rise > 0).any() else 1e-6
    return np.where(rise > 0, ground + cap * np.tanh(rise / cap), z)


def make_height(normal, longest, plateau, scale, invert=False, despike=0, mirror=False, level=False):
    """Heights from 1 the top to 0 the bottom, the relief in repeats, and how well they hold the normals."""
    rows, width = normal.shape[:2]
    assert all(n and n & (n - 1) == 0 for n in (rows, width)), "the normal map's sides are powers of two"
    p, q = terrain.slopes(normal[..., 3] * 2 - 1, -(normal[..., 1] * 2 - 1))
    if mirror:
        # A texture that does not repeat across (a road's width): integrated wrapping, its two sides would be one seam, and
        # the slope between them a ramp down to each edge. Beside its mirror image each side meets itself, so it lies flat.
        z = terrain.integrate(np.concatenate([p, -p[:, ::-1]], 1), np.concatenate([q, q[:, ::-1]], 1))
        z = terrain.high_pass(z, longest * max(rows, width))[:, :width]
    else:
        z = terrain.high_pass(terrain.integrate(p, q), longest * max(rows, width))
    if level:
        # A road's profile across its width (a bevel at its edge, the mean of each column) runs its whole length, and the
        # parallax makes it a trench; a crack changes along the road and stays.
        z = z - z.mean(0, keepdims=True)
    if invert:
        p, q, z = -p, -q, -z  # The slopes too, so the report still compares like with like
    if despike > 0:
        z = despiked(z, despike)
    low, high = np.percentile(z, 0.1), np.percentile(z, 99.9)
    span = max(float(high - low), 1e-6)
    height = terrain.plateaus(np.clip((z - low) / span, 0, 1), plateau)
    # In repeats of the texture's width, the UV's u, scaled and capped as exported: the fidelity measures the relief written.
    relief = min(span / width * scale, DEEPEST_REPEATS)
    angle, agreement = terrain.fidelity(height * relief * width, p, q)
    if rows != width:
        # The add-on's height maps are square (height_map.cpp's layoutOf); the shader samples them by the decal's UV, so a
        # rectangular map's heights stretched to a square still land on its texels.
        side = max(rows, width)
        height = np.asarray(Image.fromarray(height.astype(np.float32), "F").resize((side, side), Image.BICUBIC))
    # In repeats of the texture's width, the UV's u: the shader measures the repeat on the surface as the geometric mean of its
    # two axes, so a texture the surface stretches there is drawn deeper or shallower by the square root of the stretch.
    return height, relief, angle, agreement, (p, q)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("maps", nargs="+", help="<path hash, hex>=<normal map saved by save_texture>")
    parser.add_argument("--out", action="append", required=True, help="a PhantomFX/assets/height-maps/decals folder; repeat for several")
    parser.add_argument("--preview", help="a folder for each map's preview: its heights, its normals lit, and those rebuilt lit")
    parser.add_argument("--longest", type=float, default=1.0, help="the longest swell kept, in repeats")
    parser.add_argument("--plateau", type=float, default=0.0, help="flat tops and steep edges, 0 none to 1 all")
    parser.add_argument("--scale", type=float, default=1.0, help="the relief times this")
    parser.add_argument("--invert", action="store_true", help="the heights upside down: the normals' bumps become dents")
    parser.add_argument("--despike", type=int, default=0, help="ease down peaks over the ground within this many texels, keeping the dents")
    parser.add_argument("--mirror", action="store_true", help="the texture does not repeat across its width (a road): no slope from side to side")
    parser.add_argument("--level", action="store_true", help="no profile across the width (a road's edge bevel), only what changes along it")
    parser.add_argument("--sunk", action="store_true", help="the relief wholly below the surface: a floor that things lie on, such as a carpet")
    args = parser.parse_args()

    terrain.check_integration()
    for entry in args.maps:
        name, _, file = entry.partition("=")
        path_hash = int(name, 16)
        height, relief, angle, agreement, (p, q) = make_height(read_rgba(file), args.longest, args.plateau, args.scale, args.invert, args.despike, args.mirror, args.level)
        data = height_bytes(terrain.mips_of(height), relief, 0.0 if args.sunk else None)
        for out in args.out:
            terrain.write_whole(Path(out) / f"{path_hash:016x}.dds", data)
        print(f"{path_hash:016x}: relief {relief * 100:.2f}% of a repeat, normals off by {angle:.1f} deg, slopes agree {agreement:+.2f}")
        if args.preview:
            images = [height, terrain.lit(p, q), terrain.lit(*terrain.gradient(height * relief * height.shape[0]))]
            sheet = Image.new("L", (512 * len(images), 512))
            for k, image in enumerate(images):
                sheet.paste(Image.fromarray((np.clip(image, 0, 1) * 255).astype(np.uint8)).resize((512, 512), Image.LANCZOS), (k * 512, 0))
            Path(args.preview).mkdir(parents=True, exist_ok=True)
            sheet.save(Path(args.preview) / f"{path_hash:016x}_preview.png")


if __name__ == "__main__":
    main()
