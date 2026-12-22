"""Makes the maps' terrain height atlases for the ground relief (src/features/terrain_parallax) from the game's packed normal and
albedo atlases, tuned per material by materials.json beside this script.

    uv run --with numpy --with pillow python tools/terrain_height/make_height_atlas.py --unpacked <game files> --out <folder> [--out <folder>...]
        [--preview <folder>] [--maps afgh mafr]

<game files> is the game unpacked (GzsTool and FtexTool, mgsvmoddingwiki.github.io), with each map's
Assets/tpp/level/location/<map>/block_common/<map>_common_terrain_{nrm,bsm}.ftex converted to .dds beside it. Each --out folder
(PhantomFX/assets/height-maps/terrains beside the add-on) gets afgh.dds and mafr.dds; a dev build reloads them as they are written. --preview writes
a sheet a map, each material's albedo, heights, and its normals lit beside the ones rebuilt from the heights.

The atlas is 4x4 tiles of 1024 texels; the game's shader reads each as a 960-texel repeat inside a 32-texel wrapped gutter, and
tile 15 as a mini-atlas of all of them for far away. Each repeat's normals (x in alpha, y in green, inverted) are integrated into
heights by Frankot and Chellappa's least squares in the frequency domain, which a repeat's wrapping suits exactly.

For each material it prints the relief in centimetres and how well the heights hold the game's normals: their mean angle from
the normals rebuilt from the heights, and the correlation of their slopes, negative when the heights are upside down.
"""
import argparse
import json
import os
import struct
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

GRID, TILE, GUTTER, PERIOD = 4, 1024, 32, 960
FAR_TILE = 15
MATERIALS = GRID * GRID
# Block compression decodes some normals longer than 1, so z = 0 and their slope would explode into a spot with a halo. They
# are shortened to the steepest slope kept, 75 degrees.
MAX_SLOPE = np.tan(np.radians(75.0))
RELIEF_MAGIC = b"PFXR"


def slopes(nx, ny):
    length = np.hypot(nx, ny)
    limit = np.sin(np.arctan(MAX_SLOPE))
    scale = np.where(length > limit, limit / np.maximum(length, 1e-9), 1.0)
    nx, ny = nx * scale, ny * scale
    nz = np.sqrt(1 - nx * nx - ny * ny)
    return -nx / nz, -ny / nz


def integrate(p, q):
    """Heights from slopes on a wrapping grid, in texels, with a mean of 0."""
    h, w = p.shape
    u = np.fft.fftfreq(w)[None, :]
    v = np.fft.fftfreq(h)[:, None]
    denominator = (2 * np.pi) ** 2 * (u ** 2 + v ** 2)
    denominator[0, 0] = 1
    z = (-1j * 2 * np.pi * u * np.fft.fft2(p) - 1j * 2 * np.pi * v * np.fft.fft2(q)) / denominator
    z[0, 0] = 0
    return np.real(np.fft.ifft2(z))


def gradient(z):
    """A wrapping field's slopes, by central differences."""
    return (np.roll(z, -1, 1) - np.roll(z, 1, 1)) / 2, (np.roll(z, -1, 0) - np.roll(z, 1, 0)) / 2


def high_pass(field, longest):
    """`field` without its swells longer than `longest` texels: integrated normals are mostly those, and parallax over a swell
    slides the texture across it, magnifying it into a blur, where stones and cracks are what the eye reads as relief."""
    if longest <= 0:
        return field
    h, w = field.shape
    f2 = np.fft.fftfreq(w)[None, :] ** 2 + np.fft.fftfreq(h)[:, None] ** 2
    return np.real(np.fft.ifft2(np.fft.fft2(field) * (1 - np.exp(-f2 * longest ** 2))))


def plateaus(height, amount):
    """Heights pushed toward flat tops and flat ground with steep edges between, by `amount` (0 none, 1 all): integrated
    normals make every stone a smooth dome, and parallax over a dome is a lens that magnifies the texture on it into a blur,
    where a flat top moves the stone's texture whole."""
    if amount <= 0:
        return height
    middle = np.median(height)
    spread = max(height.std(), 1e-6)
    stepped = 1 / (1 + np.exp(-(height - middle) / (0.25 * spread)))
    stepped = (stepped - stepped.min()) / max(np.ptp(stepped), 1e-6)
    return (1 - amount) * height + amount * stepped


def check_integration():
    """A field with a known shape and size must come back as it was, with a few broken normals too."""
    n = 256
    x, y = np.arange(n)[None, :] / n, np.arange(n)[:, None] / n
    truth = 12 * np.sin(2 * np.pi * x) + 6 * np.cos(6 * np.pi * y) + 3 * np.sin(2 * np.pi * (2 * x + y))
    dx, dy = gradient(truth)
    nz = 1 / np.sqrt(1 + dx * dx + dy * dy)
    nx, ny = -dx * nz, -dy * nz
    assert np.abs(integrate(*slopes(nx, ny)) - truth).max() < 0.01 * np.ptp(truth), "a smooth field comes back"
    angle, agreement = fidelity(truth, *slopes(nx, ny))
    assert angle < 1.0 and agreement > 0.99, "a field's own normals agree with it"
    assert fidelity(-truth, *slopes(nx, ny))[1] < -0.99, "an upside-down field is told apart"
    rng = np.random.default_rng(1)
    broken = rng.random(truth.shape) < 0.01
    turn = rng.random(truth.shape) * 2 * np.pi
    nx, ny = np.where(broken, 1.1 * np.cos(turn), nx), np.where(broken, 1.1 * np.sin(turn), ny)
    assert np.abs(integrate(*slopes(nx, ny)) - truth).max() < 0.05 * np.ptp(truth), "broken normals stay local"


def fidelity(z, p, q):
    """How well heights `z` (texels) hold the slopes `p`, `q` they were made from: the mean angle between the normals, in
    degrees, and the slopes' correlation."""
    dx, dy = gradient(z)
    made = np.stack([-dx, -dy, np.ones_like(dx)], -1)
    given = np.stack([-p, -q, np.ones_like(p)], -1)
    made /= np.linalg.norm(made, axis=-1, keepdims=True)
    given /= np.linalg.norm(given, axis=-1, keepdims=True)
    angle = np.degrees(np.arccos(np.clip((made * given).sum(-1), -1, 1))).mean()
    made_slopes, given_slopes = np.concatenate([dx.ravel(), dy.ravel()]), np.concatenate([p.ravel(), q.ravel()])
    # Flat heights or flat normals have no slope to agree with: none, rather than NaN.
    if made_slopes.std() == 0 or given_slopes.std() == 0:
        return float(angle), 0.0
    agreement = np.corrcoef(made_slopes, given_slopes)[0, 1]
    return float(angle), float(agreement)


def mips_of(top):
    """Every mip, each the mean of the four texels above it."""
    mips = [top]
    while mips[-1].shape[0] > 1:
        a = mips[-1]
        mips.append((a[0::2, 0::2] + a[1::2, 0::2] + a[0::2, 1::2] + a[1::2, 1::2]) / 4)
    return mips


def atlas_bytes(mips, relief_metres):
    """R8_UNORM through a DX10 header, every mip, then the reliefs' trailer (height_atlas.cpp's layoutOf)."""
    size = mips[0].shape[0]
    header = bytearray(124)
    struct.pack_into("<IIIIIII", header, 0, 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x8, size, size, size, 0, len(mips))
    struct.pack_into("<II4s", header, 72, 32, 0x4, b"DX10")
    struct.pack_into("<I", header, 104, 0x1000 | 0x400000 | 0x8)
    dx10 = struct.pack("<IIIII", 61, 3, 0, 1, 0)
    texels = b"".join((np.clip(mip, 0, 1) * 255 + 0.5).astype(np.uint8).tobytes() for mip in mips)
    return b"DDS " + bytes(header) + dx10 + texels + RELIEF_MAGIC + struct.pack(f"<{MATERIALS}f", *relief_metres)


def write_whole(path, data):
    """Written beside and moved into place, so a game reloading it never reads half a file."""
    path.parent.mkdir(parents=True, exist_ok=True)
    partial = path.with_suffix(path.suffix + ".partial")
    partial.write_bytes(data)
    os.replace(partial, path)


def tuning(config, map_name, index):
    """A material's settings: the defaults, then the map's own for it."""
    settings = dict(config["default"])
    settings.update(config.get(map_name, {}).get(str(index), {}))
    return settings


def lit(p, q):
    """Slopes shaded by a low light from the upper left, for the preview."""
    n = np.stack([-p, -q, np.ones_like(p)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    light = np.array([-0.5, -0.5, 0.7])
    return np.clip(n @ (light / np.linalg.norm(light)), 0, 1)


def make_map(map_name, unpacked, config):
    folder = Path(unpacked) / "Assets/tpp/level/location" / map_name / "block_common"
    rgba = np.asarray(Image.open(folder / f"{map_name}_common_terrain_nrm.dds").convert("RGBA"), dtype=np.float32) / 255
    rgb = np.asarray(Image.open(folder / f"{map_name}_common_terrain_bsm.dds").convert("RGB"), dtype=np.float32) / 255
    assert rgba.shape[:2] == (GRID * TILE, GRID * TILE), "the packed normal atlas is 4096 texels"
    assert rgb.shape[:2] == rgba.shape[:2], "the albedo atlas is laid out as the normal one"
    luminance = rgb @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    repeat_metres = config["repeat_metres"]

    atlas = np.full(rgba.shape[:2], 1.0, np.float32)
    relief, report, previews = [], [], []
    for index in range(MATERIALS):
        row, column = divmod(index, GRID)
        tile = np.s_[row * TILE:(row + 1) * TILE, column * TILE:(column + 1) * TILE]
        if index == FAR_TILE:
            relief.append(0.0)
            continue

        settings = tuning(config, map_name, index)
        inside = np.s_[GUTTER:GUTTER + PERIOD, GUTTER:GUTTER + PERIOD]
        repeat = rgba[tile][inside]
        # The sign that makes y agree with x is the one whose slopes have the least curl. Up is where the light stones
        # are: integrated so, the heights follow the albedo's brightness on every tile.
        p, q = slopes(repeat[..., 3] * 2 - 1, -(repeat[..., 1] * 2 - 1))
        longest = settings["longest_repeats"] * PERIOD
        z = high_pass(integrate(p, q), longest)
        # A material's colour as more height, light up and dark down, where its stones' colour follows their shape. Off by
        # default: on most it does not (afgh's rock, 3, holds its normals within 10 degrees without it, 59 with).
        shade = high_pass(luminance[tile][inside], longest)
        z = z + settings["albedo"] * z.std() / max(shade.std(), 1e-6) * shade
        if settings["invert"]:
            z = -z

        low, high = np.percentile(z, 0.1), np.percentile(z, 99.9)
        span = max(float(high - low), 1e-6)  # A flat tile: all its heights at the bottom, not NaN
        height = np.clip((z - low) / span, 0, 1) ** settings["gamma"]
        height = plateaus(height, settings["plateau"])
        atlas[tile] = np.pad(height, GUTTER, mode="wrap")
        # `scale` exaggerates a shallow material past what its normals measure: a dune's ripples measure 2 cm and read flat.
        relief.append(min(float(high - low) * repeat_metres / PERIOD * settings["scale"], settings["deepest_metres"]))

        angle, agreement = fidelity(height * span, p, q)
        report.append(f"  {index:2}  relief {relief[-1] * 100:5.1f} cm  normals off by {angle:4.1f} deg  slopes agree {agreement:+.2f}")
        previews.append((index, rgb[tile][inside], height, lit(p, q), lit(*gradient(height * span))))

    return atlas, relief, report, previews


def preview_sheet(previews):
    """Per material: its albedo, heights, its normals lit, and the normals rebuilt from its heights lit the same."""
    cell, columns = 160, 3
    block = (cell * 4 + 8, cell + 8)
    sheet = Image.new("RGB", (block[0] * columns, block[1] * ((len(previews) + columns - 1) // columns)), (32, 32, 32))
    for slot, (index, albedo, height, given, made) in enumerate(previews):
        x, y = (slot % columns) * block[0], (slot // columns) * block[1]
        images = [albedo, height, given, made]
        for k, image in enumerate(images):
            pixels = (np.clip(image, 0, 1) * 255).astype(np.uint8)
            sheet.paste(Image.fromarray(pixels).convert("RGB").resize((cell, cell), Image.LANCZOS), (x + k * cell, y))
        sheet.paste(Image.new("RGB", (18, 12), (0, 0, 0)), (x, y))
        ImageDraw.Draw(sheet).text((x + 2, y), str(index), fill=(255, 255, 0))
    return sheet


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--unpacked", required=True, help="the game's files, unpacked and converted to DDS")
    parser.add_argument("--out", action="append", required=True, help="a PhantomFX/assets/height-maps/terrains folder; repeat for several")
    parser.add_argument("--preview", help="a folder for each map's preview sheet")
    parser.add_argument("--maps", nargs="+", default=["afgh", "mafr"])
    args = parser.parse_args()

    check_integration()
    config = json.loads((Path(__file__).with_name("materials.json")).read_text())
    for map_name in args.maps:
        atlas, relief, report, previews = make_map(map_name, args.unpacked, config)
        data = atlas_bytes(mips_of(atlas), relief)
        for out in args.out:
            write_whole(Path(out) / f"{map_name}.dds", data)
        print(f"{map_name}: wrote {len(args.out)} atlas(es)")
        print("\n".join(report))
        if args.preview:
            path = Path(args.preview) / f"{map_name}_preview.png"
            path.parent.mkdir(parents=True, exist_ok=True)
            preview_sheet(previews).save(path)
            print(f"  preview: {path}")


if __name__ == "__main__":
    main()
