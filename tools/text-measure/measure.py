#!/usr/bin/env python3
"""TX1 -- the engine's Core Text layout against HarfBuzz, on the same fonts.

For each font of the corpus, one composition stacks every case (a text in a
box of fixed width) and `cutmachine --describe-motion-frame` gives back the
lines and words Core Text set. The same texts are then shaped by HarfBuzz
from the same font files, broken into lines by UAX #14 and compared with
Core Text under several models: where the lines break, their widths, where
the words stand. The line height and the baseline are compared once per
style, for three sources of vertical metrics (hhea, OS/2 typo, OS/2 win).

Nothing here is part of the engine: it measures what a portable text engine
would have to reproduce.
"""

import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile

import logging

import uharfbuzz as hb
from fontTools.ttLib import TTCollection, TTFont
from uniseg.graphemecluster import grapheme_cluster_boundaries
from uniseg.linebreak import line_break_boundaries

# fontTools warns about padding bytes some fonts carry; they change nothing.
logging.getLogger("fontTools").setLevel(logging.ERROR)

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
ALIGNS = ["center", "left", "right"]
# What the engine's word cutting counts as space (IsSpaceCluster), which is
# also what Core Text leaves out of a line's width at its end.
WHITESPACE = {chr(c) for c in (0x20, 0x09, 0x0A, 0x0D, 0xA0, 0x202F, 0x205F,
                               0x3000)} | {chr(c) for c in range(0x2000, 0x200B)}
# What CSS word-spacing widens, as the engine sets it.
WORD_SPACES = {chr(0x20), chr(0xA0)}

# The models compared. "ct" is what the measurement found Core Text doing
# with the attributes the engine gives it since TX2; "kern-spaced" is the
# engine before it (measure an older binary with --engine); the others show
# what each of its rules is worth.
#   kern: "always" -- the font's pair kerning; "spaced" -- only where letter
#         spacing is not zero (kCTKernAttributeName at 0.0 turns kerning
#         off); "never";
#   liga: "spaced-off" -- optional ligatures off under letter spacing (CSS);
#   spacing: "glyph" -- letter spacing added once per glyph, a ligature
#            counting one; "char" -- once per character (CSS);
#   caret: "mid" -- a caret stands in the middle of the spacing and kerning
#          before it, and the line's end without its last spacing and
#          kerning; "edge" -- at the glyph boundary.
MODELS = [
    {"name": "ct", "kern": "always", "liga": "on", "spacing": "glyph",
     "caret": "mid"},
    {"name": "kern-spaced", "kern": "spaced", "liga": "on",
     "spacing": "glyph", "caret": "mid"},
    {"name": "kern-never", "kern": "never", "liga": "on", "spacing": "glyph",
     "caret": "mid"},
    {"name": "css", "kern": "always", "liga": "spaced-off", "spacing": "char",
     "caret": "edge"},
]


def resolve(path):
    path = os.path.expanduser(path)
    return path if os.path.isabs(path) else os.path.join(REPO, path)


class Face:
    """One face of a font file: what CSS matching needs, and HarfBuzz."""

    def __init__(self, path, index, tt):
        self.path = path
        self.index = index
        name = tt["name"]
        self.family = name.getDebugName(16) or name.getDebugName(1)
        self.postscript = name.getDebugName(6)
        os2 = tt["OS/2"]
        self.weight = os2.usWeightClass
        self.width_class = os2.usWidthClass
        self.italic = bool(os2.fsSelection & 1 or tt["head"].macStyle & 2
                           or tt["post"].italicAngle != 0)
        self.axes = {}
        if "fvar" in tt:
            for axis in tt["fvar"].axes:
                self.axes[axis.axisTag] = (axis.minValue, axis.defaultValue,
                                           axis.maxValue)
        self.upem = tt["head"].unitsPerEm
        hhea = tt["hhea"]
        self.metrics = {
            "hhea": (hhea.ascent, -hhea.descent, hhea.lineGap),
            "typo": (os2.sTypoAscender, -os2.sTypoDescender, os2.sTypoLineGap),
            "win": (os2.usWinAscent, os2.usWinDescent, 0),
        }
        self.use_typo = bool(os2.fsSelection & (1 << 7))
        self._blob = None

    def hb_font(self, weight, size, optical):
        if self._blob is None:
            self._blob = hb.Blob.from_file_path(self.path)
        font = hb.Font(hb.Face(self._blob, self.index))
        # A large scale keeps the fractions of variation deltas.
        scale = self.upem * 64
        font.scale = (scale, scale)
        variations = {}
        if "wght" in self.axes:
            low, _, high = self.axes["wght"]
            variations["wght"] = min(max(weight, low), high)
        if optical and "opsz" in self.axes:
            low, _, high = self.axes["opsz"]
            variations["opsz"] = min(max(size, low), high)
        if variations:
            font.set_variations(variations)
        return font, size / scale


def load_faces(files):
    faces = []
    for path in files:
        path = resolve(path)
        if path.lower().endswith(".ttc"):
            for index, tt in enumerate(TTCollection(path).fonts):
                faces.append(Face(path, index, tt))
        else:
            faces.append(Face(path, 0, TTFont(path, lazy=True)))
    return faces


def pick_face(faces, family, weight, italic):
    """The face CSS matching takes when the weight exists exactly, or a
    variable face whose wght axis holds it; None otherwise."""
    # A family's condensed faces share its name in some collections: the
    # normal width first.
    candidates = sorted(
        (f for f in faces
         if f.family.lower() == family.lower() and f.italic == italic),
        key=lambda f: abs(f.width_class - 5))
    for face in candidates:
        if "wght" in face.axes:
            low, _, high = face.axes["wght"]
            if low <= weight <= high:
                return face
    for face in candidates:
        if face.weight == weight:
            return face
    return None


def transform(text, mode):
    if mode == "uppercase":
        return text.upper()
    if mode == "lowercase":
        return text.lower()
    return text


class Shaped:
    """A paragraph shaped once: `offsets[i]` is where character i starts in
    the line of all its glyphs, its spacing included; `spacing[i]` is the
    spacing added after character i, `kerning[i]` what the font's pairs
    added to its advance."""

    def __init__(self, font, unit, text, style, model):
        letter = style.get("letterSpacing", 0.0)
        word = style.get("wordSpacing", 0.0)
        spaced = letter != 0.0
        kern = {"always": True, "never": False, "spaced": spaced}[model["kern"]]
        liga = not (model["liga"] == "spaced-off" and spaced)
        count = len(text)
        advances = [0.0] * count
        self.spacing = [0.0] * count
        self.kerning = [0.0] * count
        if count:
            features = {"kern": kern, "liga": liga, "clig": liga}
            numeric = style.get("fontVariantNumeric", "").split()
            for token, tag in (("lining-nums", "lnum"),
                               ("oldstyle-nums", "onum"),
                               ("tabular-nums", "tnum"),
                               ("proportional-nums", "pnum")):
                if token in numeric:
                    features[tag] = True
            totals, glyphs = self.shape(font, text, features)
            # What the pairs add, cluster by cluster: the same text shaped
            # without them.
            plain = (self.shape(font, text, dict(features, kern=False))[0]
                     if kern else totals)
            starts = sorted(totals)
            for i, start in enumerate(starts):
                end = starts[i + 1] if i + 1 < len(starts) else count
                share = totals[start] * unit / (end - start)
                for index in range(start, end):
                    advances[index] = share
                if plain.get(start) is not None:
                    self.kerning[end - 1] = (totals[start] -
                                             plain[start]) * unit
                if model["spacing"] == "glyph":
                    # Once per glyph, after the cluster's last character.
                    extra = letter * glyphs[start]
                    if any(c in WORD_SPACES for c in text[start:end]):
                        extra += word
                    self.spacing[end - 1] = extra
            if model["spacing"] == "char":
                for index, char in enumerate(text):
                    self.spacing[index] = letter + (
                        word if char in WORD_SPACES else 0.0)
        self.offsets = [0.0]
        for index in range(count):
            self.offsets.append(self.offsets[-1] + advances[index] +
                                self.spacing[index])
        self.caret = model["caret"]

    @staticmethod
    def shape(font, text, features):
        """Advance and glyph count per cluster, in font units."""
        buf = hb.Buffer()
        buf.add_codepoints([ord(c) for c in text])
        buf.guess_segment_properties()
        hb.shape(font, buf, features)
        totals = {}
        glyphs = {}
        for info, pos in zip(buf.glyph_infos, buf.glyph_positions):
            totals[info.cluster] = totals.get(info.cluster, 0) + pos.x_advance
            glyphs[info.cluster] = glyphs.get(info.cluster, 0) + 1
        return totals, glyphs

    def width(self, start, end):
        return self.offsets[end] - self.offsets[start]

    def caret_at(self, start, end, index):
        """Where Core Text's caret for `index` stands in the line
        [start, end), from the line's start."""
        x = self.offsets[index] - self.offsets[start]
        if self.caret == "mid" and index > start:
            # Kerning is spacing to Core Text (TX2): a pair counts as much
            # as letter spacing does.
            before = self.spacing[index - 1] + self.kerning[index - 1]
            x -= before if index == end else before / 2.0
        return x


def trimmed_end(text, start, end):
    while end > start and text[end - 1] in WHITESPACE:
        end -= 1
    return end


def break_paragraph(text, shaped, max_width):
    """Greedy UAX #14 breaking; a word wider than the line is cut between
    grapheme clusters, at least one per line."""
    if not text:
        return [(0, 0)]
    bounds = list(line_break_boundaries(text))
    graphemes = list(grapheme_cluster_boundaries(text))
    lines = []
    start = 0
    while start < len(text):
        best = None
        for bound in bounds:
            if bound <= start:
                continue
            if (shaped.width(start, trimmed_end(text, start, bound)) <=
                    max_width + 1e-6):
                best = bound
            else:
                break
        if best is None:
            for bound in graphemes:
                if bound <= start:
                    continue
                if best is None or (shaped.width(start, bound) <=
                                    max_width + 1e-6):
                    best = bound
                else:
                    break
        lines.append((start, best))
        start = best
    return lines


def hb_layout(face, style, content, max_width, model, optical):
    font, unit = face.hb_font(style["fontWeight"], style["fontSize"], optical)
    text = transform(content, style.get("textTransform", "none"))
    lines = []
    for paragraph in text.split("\n"):
        shaped = Shaped(font, unit, paragraph, style, model)
        for start, end in break_paragraph(paragraph, shaped, max_width):
            width = shaped.width(start, trimmed_end(paragraph, start, end))
            align = style["textAlign"]
            x = ((max_width - width) / 2.0 if align == "center" else
                 max_width - width if align == "right" else 0.0)
            line = {"text": paragraph[start:end], "width": width, "x": x,
                    "words": []}
            # Words: runs of clusters that are not whitespace, as CutUnits
            # cuts them, between Core Text's carets.
            segment = paragraph[start:end]
            word = None
            previous = 0
            for bound in grapheme_cluster_boundaries(segment):
                cluster = segment[previous:bound]
                if cluster and all(c in WHITESPACE for c in cluster):
                    word = None
                else:
                    left = x + shaped.caret_at(start, end, start + previous)
                    right = x + shaped.caret_at(start, end, start + bound)
                    if word is None:
                        word = {"text": cluster, "x": left,
                                "width": right - left}
                        line["words"].append(word)
                    else:
                        word["text"] += cluster
                        word["width"] = right - word["x"]
                previous = bound
            lines.append(line)
    return lines


def composition(cases):
    children = []
    for case in cases:
        style = case["style"]
        text_style = {"fontFamily": style["family"],
                      "fontWeight": style["fontWeight"],
                      "fontSize": style["fontSize"],
                      "textAlign": style["textAlign"], "color": "#ffffff"}
        for key in ("lineHeight", "letterSpacing", "wordSpacing",
                    "textTransform", "fontStyle", "fontVariantNumeric"):
            if key in style:
                text_style[key] = style[key]
        children.append({
            "type": "box",
            "style": {"position": "absolute", "top": 0, "left": 0,
                      "width": case["width"], "flexDirection": "column"},
            "children": [{"type": "text", "content": case["text"],
                          "style": text_style}]})
    return {"width": 1080, "height": 1920, "fps": 25, "duration": 1,
            "root": {"type": "fill", "children": children}}


def describe(engine, cases, font_dir, scratch):
    path = os.path.join(scratch, "composition.json")
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(composition(cases), handle, ensure_ascii=False)
    command = [engine, "--describe-motion-frame", path, "0"]
    if font_dir:
        command += ["--font-dir", font_dir]
    result = subprocess.run(command, capture_output=True, text=True,
                            check=False)
    try:
        data = json.loads(result.stdout)
    except json.JSONDecodeError:
        return None, (result.stdout + result.stderr).strip()
    if "root" not in data:
        return None, data.get("detail") or data.get("error") or result.stdout
    return [child["children"][0]["text"] for child in
            data["root"]["children"]], None


def core_text(engine, cases, font_dir, scratch):
    """Core Text's layout of every case; a case that fails alone keeps its
    error and does not take the others down."""
    texts, _ = describe(engine, cases, font_dir, scratch)
    if texts is not None:
        return [(t, None) for t in texts]
    results = []
    for case in cases:
        texts, error = describe(engine, [case], font_dir, scratch)
        results.append((texts[0], None) if texts else (None, error))
    return results


def compare(ct, hb_lines):
    ct_lines = ct["lines"]
    same = [l["text"] for l in ct_lines] == [l["text"] for l in hb_lines]
    out = {"breaks_equal": same, "ct_lines": [l["text"] for l in ct_lines],
           "hb_lines": [l["text"] for l in hb_lines]}
    widths = []
    xs = []
    for a, b in zip(ct_lines, hb_lines):
        if a["text"] != b["text"]:
            break
        widths.append(abs(a["box"][2] - b["width"]))
        xs.append(abs(a["box"][0] - b["x"]))
    out["width_delta"] = max(widths) if widths else None
    out["x_delta"] = max(xs) if xs else None
    out["word_delta"] = None
    if same:
        ct_words = ct.get("words", [])
        hb_words = [w for line in hb_lines for w in line["words"]]
        if [w["text"] for w in ct_words] == [w["text"] for w in hb_words]:
            out["word_delta"] = max(
                [max(abs(a["box"][0] - b["x"]), abs(a["box"][2] - b["width"]))
                 for a, b in zip(ct_words, hb_words)] or [0.0])
    else:
        # How far the first differing line was from the box: a break that
        # differs on a hair is a tie, not a rule.
        for a, b in zip(ct_lines, hb_lines):
            if a["text"] != b["text"]:
                out["first_difference"] = {"ct": a["text"], "hb": b["text"],
                                           "ct_width": a["box"][2]}
                break
    return out


def vertical(face, style, ct):
    """Line height and baseline offset of the first line, Core Text's and
    each metrics source's."""
    size = style["fontSize"]
    line = ct["lines"][0]
    measured = {"line_height": line["box"][3],
                "baseline": line["baseline"] - line["box"][1]}
    predicted = {}
    for source, (ascent, descent, gap) in face.metrics.items():
        a = ascent * size / face.upem
        d = descent * size / face.upem
        g = gap * size / face.upem
        height = (style["lineHeight"] * size if style.get("lineHeight")
                  else a + d + g)
        predicted[source] = {"line_height": height,
                             "baseline": (height - (a + d)) / 2.0 + a}
    return measured, predicted


def run_font(args, key, font, corpus, scratch, results):
    missing = [p for p in font["files"] if not os.path.exists(resolve(p))]
    if missing:
        print("skipped %s: %s is not installed" % (key, missing[0]),
              file=sys.stderr)
        return
    faces = load_faces(font["files"])
    font_dir = None
    if font.get("register"):
        font_dir = os.path.join(scratch, key)
        os.makedirs(font_dir, exist_ok=True)
        for path in font["files"]:
            shutil.copy(resolve(path), font_dir)
    cases = []
    for style in corpus["styles"]:
        if style["font"] != key:
            continue
        for text in corpus["texts"]:
            for width in corpus["widths"]:
                merged = dict(style, family=font["family"],
                              textAlign=ALIGNS[len(cases) % 3])
                cases.append({"style": merged, "text": text, "width": width})
    layouts = core_text(args.engine, cases, font_dir, scratch)
    seen = set()
    for case, (ct, error) in zip(cases, layouts):
        style = case["style"]
        face = pick_face(faces, font["family"], style["fontWeight"],
                         style.get("fontStyle") == "italic")
        entry = {"font": key, "style": style, "text": case["text"],
                 "width": case["width"]}
        results["cases"].append(entry)
        if face is None:
            entry["error"] = "no face for this weight in the files"
            continue
        entry["face"] = face.postscript
        if ct is None:
            entry["error"] = "Core Text: " + str(error)
            continue
        entry["models"] = {
            model["name"]: compare(ct, hb_layout(
                face, style, case["text"], case["width"], model,
                not args.no_optical))
            for model in MODELS}
        style_key = json.dumps(
            {k: v for k, v in style.items() if k != "textAlign"},
            sort_keys=True)
        if style_key not in seen:
            seen.add(style_key)
            measured, predicted = vertical(face, style, ct)
            results["vertical"].append({
                "font": key, "face": face.postscript, "style": style,
                "use_typo_metrics": face.use_typo, "core_text": measured,
                "predicted": predicted})
    results["fonts"][key] = {"family": font["family"],
                             "note": font.get("note", "")}


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--engine",
                        default=os.path.join(REPO, "build", "cutmachine"))
    parser.add_argument("--corpus", default=os.path.join(HERE, "corpus.json"))
    parser.add_argument("--out", required=True, help="results, as JSON")
    parser.add_argument("--only", help="one font key of the corpus")
    parser.add_argument("--no-optical", action="store_true",
                        help="leave a variable font's opsz axis at its "
                             "default instead of the size")
    args = parser.parse_args()
    with open(args.corpus, encoding="utf-8") as handle:
        corpus = json.load(handle)

    results = {"hb": hb.version_string(), "cases": [], "vertical": [],
               "fonts": {}}
    scratch = tempfile.mkdtemp(prefix="text-measure-")
    try:
        for key, font in corpus["fonts"].items():
            if not args.only or key == args.only:
                run_font(args, key, font, corpus, scratch, results)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    with open(args.out, "w", encoding="utf-8") as handle:
        json.dump(results, handle, ensure_ascii=False, indent=1)
    summarize(results)


def fmt(values, how):
    return "%.3f" % how(values) if values else "-"


def summarize(results):
    print("HarfBuzz", results["hb"])
    print("\n## Horizontal, per font and model\n")
    print("| font | model | cases | same breaks | width delta median | "
          "width delta max | word delta max |")
    print("|---|---|---|---|---|---|---|")
    for font in sorted({c["font"] for c in results["cases"]}):
        cases = [c for c in results["cases"] if c["font"] == font]
        measured = [c for c in cases if "models" in c]
        errors = [c for c in cases if "error" in c]
        for model in MODELS:
            rows = [c["models"][model["name"]] for c in measured]
            widths = [r["width_delta"] for r in rows
                      if r["width_delta"] is not None]
            words = [r["word_delta"] for r in rows
                     if r["word_delta"] is not None]
            print("| {} | {} | {} | {} | {} | {} | {} |".format(
                font, model["name"], len(rows),
                sum(1 for r in rows if r["breaks_equal"]),
                fmt(widths, statistics.median), fmt(widths, max),
                fmt(words, max)))
        if errors:
            print("| {} | errors | {} | {} |  |  |  |".format(
                font, len(errors), errors[0]["error"][:80].replace("|", "/")))
    print("\n## Vertical, per style: Core Text, then each source's delta "
          "(height / baseline)\n")
    print("| face | size | lineHeight | CT height | CT baseline | hhea | "
          "typo | win | USE_TYPO |")
    print("|---|---|---|---|---|---|---|---|---|")
    for row in results["vertical"]:
        ct = row["core_text"]
        cells = []
        for source in ("hhea", "typo", "win"):
            p = row["predicted"][source]
            cells.append("%.3f / %.3f" % (p["line_height"] - ct["line_height"],
                                          p["baseline"] - ct["baseline"]))
        print("| {} | {} | {} | {:.3f} | {:.3f} | {} | {} |".format(
            row["face"], row["style"]["fontSize"],
            row["style"].get("lineHeight", "normal"), ct["line_height"],
            ct["baseline"], " | ".join(cells),
            "yes" if row["use_typo_metrics"] else "no"))


if __name__ == "__main__":
    sys.exit(main())
