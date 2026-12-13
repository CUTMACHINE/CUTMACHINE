#!/usr/bin/env python3
"""TX1 -- the pixels: one line drawn by the engine (Core Graphics) against
the same line drawn by FreeType at HarfBuzz's positions.

Each case is a single line of white text on black. The engine renders it
with `--render-motion-frame` and describes it with `--describe-motion-frame`
(where the line and its baseline stand). FreeType then draws the glyphs
HarfBuzz placed, unhinted, at the same subpixel positions, and the two
coverages are compared: the mean and largest difference per pixel, the ink
ratio, and how far the centre of the ink moved. FreeType's coverage is also
compared once encoded with a 2.2 gamma, in case Core Graphics blends text
in linear light.
"""

import argparse
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile

import freetype
import numpy as np
from PIL import Image

# Run with -I, the script's folder is not on the path.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import measure  # noqa: E402

CASES = [
    ("fira", 500, 64, "Une idée qui prend forme, un mot après l'autre."),
    ("fira", 600, 24, "Le texte défile et se cale sur le temps."),
    ("inter", 400, 52, "What we let them do, and what they did with it."),
    ("inter", 700, 120, "Toujours plus."),
    ("montserrat", 700, 88, "ÉCOLE · 2027"),
    ("playfair", 400, 80, "Œuvre, cœur, naïve"),
    ("outfit", 300, 72, "Une idée qui prend forme"),
    ("spacemono", 400, 40, "11/06/2027 18:30"),
    ("helvetica", 700, 96, "Prénom Nom"),
    ("helvetica", 400, 18, "Une phrase de sous-titre, en petit corps."),
]


def engine_frame(engine, composition, font_dir, scratch):
    path = os.path.join(scratch, "line.json")
    image = os.path.join(scratch, "line.png")
    if os.path.exists(image):
        os.remove(image)
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(composition, handle, ensure_ascii=False)
    extra = ["--font-dir", font_dir] if font_dir else []
    described = subprocess.run(
        [engine, "--describe-motion-frame", path, "0"] + extra,
        capture_output=True, text=True, check=True)
    subprocess.run([engine, "--render-motion-frame", path, "0", image] + extra,
                   capture_output=True, text=True, check=True)
    data = json.loads(described.stdout)
    box = data["root"]["children"][0]
    text = box["children"][0]["text"]
    pixels = np.asarray(Image.open(image).convert("RGB"), dtype=np.float64)
    return text, pixels[:, :, 0] / 255.0


def freetype_line(face, style, content, origin_x, baseline, shape_size):
    """FreeType's coverage of `content`, glyphs at HarfBuzz's positions."""
    height, width = shape_size
    canvas = np.zeros((height, width))
    font, unit = face.hb_font(style["fontWeight"], style["fontSize"], True)
    buf = measure.hb.Buffer()
    buf.add_str(content)
    buf.guess_segment_properties()
    spaced = style.get("letterSpacing", 0.0) != 0.0
    measure.hb.shape(font, buf, {"kern": spaced})
    ft = freetype.Face(face.path, index=face.index)
    variations = {}
    if face.axes:
        info = ft.get_variation_info()
        coords = []
        for axis in info.axes:
            value = axis.default
            if axis.tag == "wght":
                value = min(max(style["fontWeight"], axis.minimum),
                            axis.maximum)
            if axis.tag == "opsz":
                value = min(max(style["fontSize"], axis.minimum),
                            axis.maximum)
            coords.append(value)
            variations[axis.tag] = value
        ft.set_var_design_coords(coords)
    ft.set_char_size(int(round(style["fontSize"] * 64)))
    pen = origin_x
    for info, pos in zip(buf.glyph_infos, buf.glyph_positions):
        x = pen + pos.x_offset * unit
        y = baseline - pos.y_offset * unit
        whole_x, whole_y = math.floor(x), math.floor(y)
        delta = freetype.FT_Vector(int(round((x - whole_x) * 64)),
                                   int(round(-(y - whole_y) * 64)))
        ft.set_transform(freetype.Matrix(0x10000, 0, 0, 0x10000), delta)
        ft.load_glyph(info.codepoint, freetype.FT_LOAD_NO_HINTING |
                      freetype.FT_LOAD_NO_BITMAP | freetype.FT_LOAD_RENDER)
        bitmap = ft.glyph.bitmap
        rows, cols = bitmap.rows, bitmap.width
        if rows and cols:
            glyph = np.array(bitmap.buffer, dtype=np.float64).reshape(
                rows, bitmap.pitch)[:, :cols] / 255.0
            top = whole_y - ft.glyph.bitmap_top
            left = whole_x + ft.glyph.bitmap_left
            r0, c0 = max(top, 0), max(left, 0)
            r1, c1 = min(top + rows, height), min(left + cols, width)
            if r1 > r0 and c1 > c0:
                piece = glyph[r0 - top:r1 - top, c0 - left:c1 - left]
                region = canvas[r0:r1, c0:c1]
                # Source over, as glyphs overlap.
                canvas[r0:r1, c0:c1] = region + piece * (1.0 - region)
        pen += pos.x_advance * unit
    return canvas


def centre(coverage):
    total = coverage.sum()
    rows, cols = np.indices(coverage.shape)
    return ((cols * coverage).sum() / total, (rows * coverage).sum() / total)


def compare(engine_cov, ft_cov):
    mask = (engine_cov > 0) | (ft_cov > 0)
    diff = np.abs(engine_cov - ft_cov)[mask]
    ex, ey = centre(engine_cov)
    fx, fy = centre(ft_cov)
    return {"mean": float(diff.mean()), "max": float(diff.max()),
            "p99": float(np.percentile(diff, 99)),
            "ink": float(engine_cov.sum() / ft_cov.sum()),
            "shift": [float(ex - fx), float(ey - fy)]}


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--engine", default=os.path.join(measure.REPO, "build",
                                                         "cutmachine"))
    parser.add_argument("--out", required=True, help="results, as JSON")
    parser.add_argument("--images", help="a folder for both renders and "
                        "their difference, per case")
    args = parser.parse_args()
    with open(os.path.join(measure.HERE, "corpus.json"),
              encoding="utf-8") as handle:
        corpus = json.load(handle)
    scratch = tempfile.mkdtemp(prefix="text-render-")
    results = []
    try:
        for number, (key, weight, size, content) in enumerate(CASES):
            font = corpus["fonts"][key]
            if not all(os.path.exists(measure.resolve(p))
                       for p in font["files"]):
                print("skipped %s: a font file is not installed" % key,
                      file=sys.stderr)
                continue
            font_dir = None
            if font.get("register"):
                font_dir = os.path.join(scratch, key)
                os.makedirs(font_dir, exist_ok=True)
                for path in font["files"]:
                    shutil.copy(measure.resolve(path), font_dir)
            height = int(size * 2.5)
            style = {"fontFamily": font["family"], "fontWeight": weight,
                     "fontSize": size, "textAlign": "left",
                     "color": "#ffffff"}
            composition = {
                "width": 1600, "height": height, "fps": 25, "duration": 1,
                "root": {"type": "fill",
                         "style": {"backgroundColor": "#000000"},
                         "children": [{
                             "type": "box",
                             "style": {"position": "absolute",
                                       "top": size * 0.5, "left": 40.25,
                                       "width": 1500,
                                       "flexDirection": "column"},
                             "children": [{"type": "text", "content": content,
                                           "style": style}]}]}}
            text, engine_cov = engine_frame(args.engine, composition, font_dir,
                                            scratch)
            line = text["lines"][0]
            face = measure.pick_face(measure.load_faces(font["files"]),
                                     font["family"], weight, False)
            origin_x = 40.25 + line["box"][0]
            baseline = size * 0.5 + line["baseline"]
            ft_cov = freetype_line(face, dict(style, fontWeight=weight),
                                   content, origin_x, baseline,
                                   engine_cov.shape)
            row = {"font": key, "face": face.postscript, "size": size,
                   "text": content, "linear": compare(engine_cov, ft_cov),
                   "gamma22": compare(engine_cov, ft_cov ** (1 / 2.2))}
            results.append(row)
            if args.images:
                os.makedirs(args.images, exist_ok=True)
                stack = np.vstack([engine_cov, ft_cov,
                                   np.clip(np.abs(engine_cov - ft_cov) * 4,
                                           0, 1)])
                Image.fromarray((stack * 255).astype(np.uint8)).save(
                    os.path.join(args.images, "%02d-%s-%d.png" %
                                 (number, key, size)))
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    with open(args.out, "w", encoding="utf-8") as handle:
        json.dump(results, handle, ensure_ascii=False, indent=1)
    print("| face | size | mean | p99 | max | ink | shift x, y | "
          "mean (2.2) | ink (2.2) |")
    print("|---|---|---|---|---|---|---|---|---|")
    for row in results:
        lin, gam = row["linear"], row["gamma22"]
        print("| {} | {} | {:.4f} | {:.3f} | {:.3f} | {:.3f} | "
              "{:+.3f}, {:+.3f} | {:.4f} | {:.3f} |".format(
                  row["face"], row["size"], lin["mean"], lin["p99"],
                  lin["max"], lin["ink"], lin["shift"][0], lin["shift"][1],
                  gam["mean"], gam["ink"]))


if __name__ == "__main__":
    sys.exit(main())
