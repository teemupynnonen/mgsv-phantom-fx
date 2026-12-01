"""Puts the ground relief's captures of views.json side by side: a row a view, a column a setting, each the middle of the frame
where the ground is, so a change to the heights or the shader is judged on the same views every time.

    uv run --with numpy --with pillow python tools/terrain_height/contact_sheet.py <captures folder> <sheet.jpg> [--maps afgh mafr]

A capture missing from the folder leaves its cell grey.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

CELL = 480


def open_capture(path):
    """A capture as RGB: a PNG, or the game's back buffer as a DDS, R10G10B10A2 (DXGI 24) or RGBA8 (28), which Pillow reads
    only in part."""
    if path.suffix == ".png":
        return Image.open(path).convert("RGB")
    data = path.read_bytes()
    height, width = np.frombuffer(data, np.uint32, 2, 12)
    texels = np.frombuffer(data, np.uint32, int(width) * int(height), 148).reshape(int(height), int(width))
    if np.frombuffer(data, np.uint32, 1, 128)[0] == 24:
        rgb = np.stack([(texels >> shift) & 1023 for shift in (0, 10, 20)], -1) * (255 / 1023)
    else:
        rgb = np.stack([(texels >> shift) & 255 for shift in (0, 8, 16)], -1)
    return Image.fromarray(rgb.astype(np.uint8))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("captures")
    parser.add_argument("sheet")
    parser.add_argument("--maps", nargs="+", default=["afgh", "mafr"])
    args = parser.parse_args()

    plan = json.loads(Path(__file__).with_name("views.json").read_text())
    rows = [(map_name, view) for map_name in args.maps for view in plan["views"][map_name]]
    settings = plan["settings"]
    sheet = Image.new("RGB", (CELL * len(settings), (CELL + 16) * len(rows)), (64, 64, 64))
    draw = ImageDraw.Draw(sheet)
    for row, (map_name, view) in enumerate(rows):
        for column, setting in enumerate(settings):
            x, y = column * CELL, row * (CELL + 16)
            draw.text((x + 4, y + 2), f"{map_name} {view} {setting}", fill=(255, 255, 0))
            # The capture tool writes a PNG beside its DDS; the automation's image line the DDS alone.
            found = [p for p in (Path(args.captures) / f"{map_name}-{view}-{setting}{e}" for e in (".png", ".dds")) if p.exists()]
            if not found:
                continue
            path = found[0]
            image = open_capture(path)
            w, h = image.size
            # The lower middle, where the ground meets the eye in every view.
            side = min(w, h) // 2
            box = (w // 2 - side // 2, h - side - h // 8, w // 2 + side // 2, h - h // 8)
            sheet.paste(image.crop(box).resize((CELL, CELL), Image.LANCZOS), (x, y + 16))
    sheet.save(args.sheet, quality=88)
    print(f"wrote {args.sheet}")


if __name__ == "__main__":
    main()
