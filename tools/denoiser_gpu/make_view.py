#!/usr/bin/env python3
"""Builds the visible comparison from denoiser_gpu's frames: labelled PNGs, MP4s, GIFs and an HTML page.

    python3 tools/denoiser_gpu/make_view.py build/denoiser_gpu/out

Needs Pillow; ffmpeg for the videos and GIFs (the labelled PNGs are made either way).
"""
import html
import shutil
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

LABELS = ["Truth (64 rays)", "Input: 1 sun ray", "FFX (master's shaders)", "SIGMA (NRD 4.18's shaders)"]


def font(size):
    for p in ("/usr/share/fonts/abattis-cantarell-fonts/Cantarell-Bold.otf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"):
        if Path(p).exists():
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def label_frame(src: Path, dst: Path, title: str, frame: int):
    im = Image.open(src).convert("RGB")
    w, h = im.size
    pw, ph = w // 2, h // 2
    fnt = font(max(14, ph // 16))
    small = font(max(12, ph // 22))
    draw = ImageDraw.Draw(im, "RGBA")
    for i, text in enumerate(LABELS):
        cx, cy = (i % 2) * pw, (i // 2) * ph
        box = draw.textbbox((cx + 8, cy + 8), text, font=fnt)
        draw.rounded_rectangle((box[0] - 5, box[1] - 4, box[2] + 5, box[3] + 4), radius=5, fill=(0, 0, 0, 170))
        draw.text((cx + 8, cy + 8), text, font=fnt, fill=(255, 255, 255, 255))
    tag = f"{title} - frame {frame}"
    box = draw.textbbox((w - 8, 8), tag, font=small, anchor="ra")
    draw.rounded_rectangle((box[0] - 5, box[1] - 4, box[2] + 5, box[3] + 4), radius=5, fill=(0, 0, 0, 170))
    draw.text((w - 8, 8), tag, font=small, fill=(255, 255, 255, 255), anchor="ra")
    im.save(dst)


def run(cmd):
    return subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0


def report_html(text: str):
    lines = text.splitlines()
    out = []
    i = 0
    while i < len(lines):
        line = lines[i]
        if line.startswith("## "):
            out.append(f"<h3>{html.escape(line[3:])}</h3>")
            i += 1
            continue
        if line.startswith("|"):
            rows = []
            while i < len(lines) and lines[i].startswith("|"):
                cells = [c.strip() for c in lines[i].strip().strip("|").split("|")]
                if not all(set(c) <= set("-: ") for c in cells):
                    rows.append(cells)
                i += 1
            out.append("<table><tr>" + "".join(f"<th>{html.escape(c)}</th>" for c in rows[0]) + "</tr>")
            for r in rows[1:]:
                out.append("<tr>" + "".join(f"<td>{html.escape(c)}</td>" for c in r) + "</tr>")
            out.append("</table>")
            continue
        if line.startswith("- **"):
            parts = line[2:].split("**: ", 1)
            if len(parts) == 2:
                out.append(f"<p><b>{html.escape(parts[0][2:])}</b>: {html.escape(parts[1])}</p>")
            i += 1
            continue
        i += 1
    return "\n".join(out)


def main():
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "denoiser_gpu_out")
    frames_root = out / "frames"
    if not frames_root.is_dir():
        sys.exit(f"No frames under {frames_root}; run denoiser_gpu --out {out} first.")
    report = (out / "report.md").read_text() if (out / "report.md").exists() else ""
    have_ffmpeg = shutil.which("ffmpeg") is not None
    sections = []

    for scenario_dir in sorted(p for p in frames_root.iterdir() if p.is_dir()):
        name = scenario_dir.name
        frames = sorted(scenario_dir.glob("f*.png"))
        labelled = out / "labeled" / name
        labelled.mkdir(parents=True, exist_ok=True)
        for k, src in enumerate(frames):
            label_frame(src, labelled / src.name, name, k)
        if (out / f"{name}.png").exists():
            label_frame(out / f"{name}.png", out / f"{name}_labeled.png", name, len(frames) - 1)

        mp4, gif = out / f"{name}.mp4", out / f"{name}.gif"
        if have_ffmpeg and frames:
            run(["ffmpeg", "-y", "-framerate", "12", "-i", str(labelled / "f%03d.png"), "-c:v", "libx264", "-pix_fmt", "yuv420p",
                 "-crf", "15", "-movflags", "+faststart", str(mp4)])
            if mp4.exists():
                run(["ffmpeg", "-y", "-i", str(mp4), "-vf", "fps=12,scale=768:-1:flags=neighbor,split[s0][s1];[s0]palettegen=stats_mode=diff[p];[s1][p]paletteuse=dither=bayer",
                     str(gif)])
        media = f'<video src="{name}.mp4" controls loop muted playsinline preload="metadata"></video>' if mp4.exists() else \
                f'<img src="{name}.gif">' if gif.exists() else f'<img src="{name}_labeled.png">'
        links = [f'<a href="{name}.mp4">MP4</a>' if mp4.exists() else "", f'<a href="{name}.gif">GIF</a>' if gif.exists() else "",
                 f'<a href="{name}_labeled.png">PNG</a>', f'<a href="{name}.csv">CSV</a>']
        sections.append(f'<section><h2>{html.escape(name)}</h2>{media}<p>{" &middot; ".join(l for l in links if l)}</p></section>')

    page = f"""<!doctype html>
<meta charset="utf-8">
<title>Sun shadow denoisers: FFX vs NRD SIGMA</title>
<style>
body {{ background: #14161a; color: #e6e6e6; font-family: system-ui, sans-serif; max-width: 1100px; margin: 24px auto; padding: 0 16px; }}
h1 {{ font-size: 22px; }} h2 {{ font-size: 16px; margin: 24px 0 8px; color: #9fc4ff; }}
video, img {{ width: 100%; image-rendering: pixelated; display: block; border-radius: 6px; background: #000; }}
a {{ color: #8ab4ff; margin-right: 12px; }}
table {{ border-collapse: collapse; margin: 12px 0; font-variant-numeric: tabular-nums; }}
th, td {{ border: 1px solid #333; padding: 4px 10px; text-align: right; }} th {{ background: #1f242c; }}
p {{ margin: 6px 0; line-height: 1.4; }}
</style>
<h1>Sun shadow denoisers on the GPU: FidelityFX (master's shaders) vs NRD SIGMA (NRD 4.18's shaders)</h1>
<p>Each video shows four panels of the same frame: the 64-ray truth, the sun ray both denoisers get, FFX and SIGMA.</p>
{chr(10).join(sections)}
<h2>Numbers and notes</h2>
{report_html(report)}
"""
    (out / "index.html").write_text(page)
    print(f"Wrote {out / 'index.html'}" + ("" if have_ffmpeg else " (no ffmpeg: PNGs only)"))


if __name__ == "__main__":
    main()
