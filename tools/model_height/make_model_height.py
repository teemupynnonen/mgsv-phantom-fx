"""Makes a model material's height map for the building relief (src/features/model_parallax) from its normal map, as the DevKit's
save_texture writes it: the game's texture decoded to RGBA8, its first mip.

    uv run --with numpy --with pillow python tools/model_height/make_model_height.py <path hash>=<normal.dds> [...] --out <folder>
        [--out <folder>...] [--preview <folder>]

The probe names each mesh's normal map by its path hash (DevKit: probe <x> <y>, then probe_text), and save_texture <hash> <name>
saves it. Each --out folder (PhantomFX/Models beside the add-on) gets <path hash>.dds; a dev build reloads it as it is written.

The normals (x in alpha, y in green, inverted, as the ground's) are integrated into heights as tools/terrain_height does. The
relief is kept in repeats, a fraction of the texture's width: a model's texture has no size of its own in metres, and the shader
measures a repeat on the surface it draws.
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


def height_bytes(mips, relief_repeats):
    """R8_UNORM through a DX10 header, every mip, then the relief's trailer (height_map.cpp's layoutOf)."""
    size = mips[0].shape[0]
    header = bytearray(124)
    struct.pack_into("<IIIIIII", header, 0, 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x8, size, size, size, 0, len(mips))
    struct.pack_into("<II4s", header, 72, 32, 0x4, b"DX10")
    struct.pack_into("<I", header, 104, 0x1000 | 0x400000 | 0x8)
    dx10 = struct.pack("<IIIII", 61, 3, 0, 1, 0)
    texels = b"".join((np.clip(mip, 0, 1) * 255 + 0.5).astype(np.uint8).tobytes() for mip in mips)
    return b"DDS " + bytes(header) + dx10 + texels + RELIEF_MAGIC + struct.pack("<f", relief_repeats)


def make_height(normal, longest, plateau, scale):
    """Heights from 1 the top to 0 the bottom, the relief in repeats, and how well they hold the normals."""
    size = normal.shape[0]
    assert normal.shape[:2] == (size, size) and size & (size - 1) == 0, "the normal map is square, a power of two"
    p, q = terrain.slopes(normal[..., 3] * 2 - 1, -(normal[..., 1] * 2 - 1))
    z = terrain.high_pass(terrain.integrate(p, q), longest * size)
    low, high = np.percentile(z, 0.1), np.percentile(z, 99.9)
    span = max(float(high - low), 1e-6)
    height = terrain.plateaus(np.clip((z - low) / span, 0, 1), plateau)
    angle, agreement = terrain.fidelity(height * span, p, q)
    return height, min(span / size * scale, DEEPEST_REPEATS), angle, agreement, (p, q)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("maps", nargs="+", help="<path hash, hex>=<normal map saved by save_texture>")
    parser.add_argument("--out", action="append", required=True, help="a PhantomFX/Models folder; repeat for several")
    parser.add_argument("--preview", help="a folder for each map's preview: its heights, its normals lit, and those rebuilt lit")
    parser.add_argument("--longest", type=float, default=1.0, help="the longest swell kept, in repeats")
    parser.add_argument("--plateau", type=float, default=0.0, help="flat tops and steep edges, 0 none to 1 all")
    parser.add_argument("--scale", type=float, default=1.0, help="the relief times this")
    args = parser.parse_args()

    terrain.check_integration()
    for entry in args.maps:
        name, _, file = entry.partition("=")
        path_hash = int(name, 16)
        height, relief, angle, agreement, (p, q) = make_height(read_rgba(file), args.longest, args.plateau, args.scale)
        data = height_bytes(terrain.mips_of(height), relief)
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
