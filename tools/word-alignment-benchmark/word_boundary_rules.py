#!/usr/bin/env python3
"""MS1 -- the engine's word boundary rules against C-PROM, by phone class.

`ResolveWordBoundaries` (src/media/WordBoundaries.h, AGENT-2026-09 A4) moves
each aligned word's start and end onto the speech envelope: a start in
silence advances to the attack less two frames, a voiced end runs on to the
drop, and so on. The rules were written against NeMo and never scored
against a reference. Since ALIGNEMENT-2026-11 the words come from MFA, about
30 ms from a hand-checked reference; and the envelope only hears level, so
a weak consonant (/f/, often /s/) reads as silence. This scores both the
aligner's frames and the rules' frames against C-PROM's hand-checked word
tier, grouped by the class of each word's first and last phone (MFA's phone
tier, which the engine's script drops).

The rules are not ported: `word_boundary_rules.cc`, linked against the
engine's model library, runs the engine's own code on each chunk. The words
go through the engine's own frame quantization (`quantize`,
scripts/mfa_align.py). The audio is decoded with GenerateSpeechOnset's FFmpeg
arguments. Needs a `cprom.py prepare` run with MFA's output under `mfa/`,
and a configured and built engine.

A boundary "clips" a word when it falls inside the reference word by at
least the threshold: an entry after the reference start, an exit before the
reference end. Clips are reported at 20 ms (half a frame at 25 fps, about
the reference's own precision) and 40 ms (a whole frame).
"""

from __future__ import annotations

import argparse
import json
import shlex
import statistics
import subprocess
import sys
import unicodedata
from decimal import Decimal
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import cprom  # noqa: E402

BENCHMARK = cprom.BENCHMARK
MFA_ALIGN = cprom.NEMO_ALIGN
BenchmarkError = BENCHMARK.BenchmarkError

SAMPLE_RATE = 16000
THRESHOLDS_MS = (20, 40)
NOT_WORDS = {"", "<eps>", "<unk>", "spn", "sil"}
# French MFA (french_mfa v3.0.0) phones, by class. /ʁ/ stands alone: it is
# a fricative or an approximant depending on the speaker and the context,
# and often voiceless at the end of a word.
CLASSES = {
    "fricative_sourde": {"f", "s", "ʃ"},
    "fricative_sonore": {"v", "z", "ʒ"},
    "occlusive_sourde": {"p", "t", "k", "c", "tʃ"},
    "occlusive_sonore": {"b", "d", "ɡ", "g", "ɟ"},
    "nasale": {"m", "n", "ɲ", "ŋ", "mʲ"},
    "r": {"ʁ"},
    "laterale": {"l", "ʎ"},
    "glide": {"j", "w", "ɥ"},
}
TEST_TARGET = "cutmachine_word_boundaries_tests"


def phone_class(phone: str | None) -> str:
    if not phone or phone == "spn":
        return "inconnu"
    for name, members in CLASSES.items():
        if phone in members:
            return name
    base = unicodedata.normalize("NFD", phone)[0]
    return "voyelle" if base.isalpha() else "inconnu"


def build_harness(build: Path, work: Path) -> Path:
    """Compiles word_boundary_rules.cc with the flags and libraries of the
    engine's word boundary test, which links the model library alone."""
    target = build / "CMakeFiles" / f"{TEST_TARGET}.dir"
    flags_file, link_file = target / "flags.make", target / "link.txt"
    if not flags_file.exists() or not link_file.exists():
        raise BenchmarkError(f"{build} has no configured {TEST_TARGET}")
    flags: dict[str, str] = {}
    for line in flags_file.read_text(encoding="utf-8").splitlines():
        if " = " in line and not line.startswith("#"):
            key, value = line.split(" = ", 1)
            flags[key] = value
    link = shlex.split(link_file.read_text(encoding="utf-8"))
    # Keep the compiler, the flags and the libraries; drop the test's own
    # objects and output.
    libraries, skip = [], False
    for item in link[1:]:
        if skip:
            skip = False
            continue
        if item == "-o":
            skip = True
            continue
        if item.endswith(".o"):
            continue
        libraries.append(item)
    work.mkdir(parents=True, exist_ok=True)
    source = HERE / "word_boundary_rules.cc"
    obj, binary = work / "word_boundary_rules.o", work / "word_boundary_rules"
    compile_command = (
        [link[0]]
        + shlex.split(flags.get("CXX_FLAGS", ""))
        + shlex.split(flags.get("CXX_DEFINES", ""))
        + shlex.split(flags.get("CXX_INCLUDES", ""))
        + ["-c", str(source), "-o", str(obj)]
    )
    subprocess.run(compile_command, check=True)
    subprocess.run([link[0], str(obj), *libraries, "-o", str(binary)],
                   check=True, cwd=build)
    return binary


def decode(wav: Path, output: Path, ffmpeg: str) -> None:
    """GenerateSpeechOnset's decode: first audio stream, mono, 16 kHz, s16le."""
    if output.exists() and output.stat().st_mtime >= wav.stat().st_mtime:
        return
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-i",
         str(wav), "-map", "0:a:0", "-vn", "-sn", "-ac", "1", "-ar",
         str(SAMPLE_RATE), "-f", "s16le", "-y", str(output)],
        check=True,
    )


def mfa_words_with_phones(path: Path) -> list[dict[str, Any]]:
    """MFA's words as the engine's script keeps them, each with the phones
    whose middle falls inside it."""
    tiers = json.loads(path.read_text(encoding="utf-8"))["tiers"]
    phones = [(Decimal(str(s)), Decimal(str(e)), label)
              for s, e, label in tiers["phones"]["entries"]]
    words = []
    for start, end, label in tiers["words"]["entries"]:
        if label in NOT_WORDS:
            continue
        s, e = Decimal(str(start)), Decimal(str(end))
        inside = [p for ps, pe, p in phones if s <= (ps + pe) / 2 < e]
        words.append({"text": label, "start": s, "end": e, "phones": inside})
    return words


def quantized_words(raw: list[dict[str, Any]], rate: tuple[int, int],
                    duration_frames: int) -> list[dict[str, Any]]:
    """The engine's frame quantization, with the phones carried across the
    words it merges (a word left without a frame joins the next)."""
    entries = [(w["text"], w["start"], w["end"]) for w in raw]
    words = MFA_ALIGN.quantize(entries, rate, duration_frames, "fr")
    position = 0
    for word in words:
        count = len(word["text"].split(" "))
        members = raw[position:position + count]
        if " ".join(m["text"] for m in members) != word["text"]:
            raise BenchmarkError(f"cannot map quantized word {word['text']!r}")
        position += count
        phones = [p for m in members for p in m["phones"]]
        word["first_phone"] = phones[0] if phones else None
        word["last_phone"] = phones[-1] if phones else None
        # The aligner's own edges on the grid, before `quantize` hands a
        # frame two glued words share to the earlier one: the start the
        # cache keeps as `aligned_frame_start` (MS2), and the end, which the
        # policy never moves.
        word["own_frame_start"] = word.get("aligned_frame_start",
                                           word["frame_start"])
        word["own_frame_end"] = MFA_ALIGN.frame_ceil(members[-1]["end"], rate)
    return words


def run_rules(binary: Path, samples: Path, rate: tuple[int, int],
              words: list[dict[str, Any]], tsv: Path) -> dict[str, Any]:
    tsv.parent.mkdir(parents=True, exist_ok=True)
    tsv.write_text(
        "".join(f"{w['frame_start']}\t{w['frame_end']}\t"
                f"{w['own_frame_start']}\t{w['text']}\n" for w in words),
        encoding="utf-8",
    )
    output = subprocess.run(
        [str(binary), str(samples), str(rate[0]), str(rate[1]), str(tsv)],
        check=True, capture_output=True, text=True,
    ).stdout.splitlines()
    speech_level, noise_floor = (int(v) for v in output[0].split("\t"))
    boundaries = []
    for line in output[1:]:
        index, entry, exit_, entry_rule, exit_rule, voiced = line.split("\t")
        boundaries.append({"entry": int(entry), "exit": int(exit_),
                           "entry_rule": entry_rule, "exit_rule": exit_rule,
                           "voiced": voiced == "1"})
    if len(boundaries) != len(words):
        raise BenchmarkError(f"{tsv}: {len(boundaries)} boundaries for "
                             f"{len(words)} words")
    return {"speech_level": speech_level, "noise_floor": noise_floor,
            "boundaries": boundaries}


def rows_for(run: Path, binary: Path, rate: tuple[int, int], work: Path,
             ffmpeg: str) -> tuple[list[dict[str, Any]], list[str]]:
    gold = json.loads((run / "gold.json").read_text(encoding="utf-8"))
    frame_ms = 1000 * rate[1] / rate[0]
    rows, missing = [], []
    for chunk_id, chunk in gold.items():
        mfa = run / "mfa" / f"{chunk_id}.json"
        wav = run / "chunks" / f"{chunk_id}.wav"
        if not mfa.exists() or not wav.exists():
            missing.append(chunk_id)
            continue
        samples = work / "pcm" / f"{chunk_id}.s16le"
        decode(wav, samples, ffmpeg)
        duration_frames = (samples.stat().st_size // 2) * rate[0] // (
            SAMPLE_RATE * rate[1])
        words = quantized_words(mfa_words_with_phones(mfa), rate,
                                duration_frames)
        resolved = run_rules(binary, samples, rate, words,
                             work / "words" / f"{chunk_id}.tsv")
        reference = chunk["words"]
        pairs = dict(BENCHMARK.matched_word_indices(reference, words))
        for index, word in enumerate(reference):
            if not word["scored"] or index not in pairs:
                continue
            before = reference[index - 1]["end"] if index else 0.0
            after = (reference[index + 1]["start"]
                     if index + 1 < len(reference) else chunk["duration"])
            position = pairs[index]
            mfa_word = words[position]
            boundary = resolved["boundaries"][position]
            start_ms, end_ms = 1000 * word["start"], 1000 * word["end"]
            # The aligner's neighbours, as the rules see them.
            previous_end = (words[position - 1]["frame_end"] * frame_ms
                            - start_ms if position else None)
            next_start = (words[position + 1]["frame_start"] * frame_ms
                          - end_ms if position + 1 < len(words) else None)
            rows.append({
                "chunk": chunk_id,
                "style": chunk["source"][:3],
                "text": word["text"],
                "filler": BENCHMARK.folded_word(word["text"]) in cprom.FILLERS,
                "pause_before": word["start"] - before
                >= cprom.CUT_EDGE_PAUSE_SECONDS,
                "pause_after": after - word["end"]
                >= cprom.CUT_EDGE_PAUSE_SECONDS,
                # The reference's own gaps to the neighbouring words: where
                # a boundary sitting outside the word stops being air and
                # starts being the neighbour.
                "gap_before_ms": 1000 * (word["start"] - before),
                "gap_after_ms": 1000 * (after - word["end"]),
                "first_phone": mfa_word["first_phone"],
                "last_phone": mfa_word["last_phone"],
                "first_class": phone_class(mfa_word["first_phone"]),
                "last_class": phone_class(mfa_word["last_phone"]),
                # Signed, in ms: positive = later than the reference.
                "aligner_start_ms": mfa_word["frame_start"] * frame_ms
                - start_ms,
                "aligner_end_ms": mfa_word["frame_end"] * frame_ms - end_ms,
                "aligner_own_start_ms": mfa_word["own_frame_start"] * frame_ms
                - start_ms,
                "aligner_own_end_ms": mfa_word["own_frame_end"] * frame_ms
                - end_ms,
                "aligner_previous_end_ms": previous_end,
                "aligner_next_start_ms": next_start,
                "entry_ms": boundary["entry"] * frame_ms - start_ms,
                "exit_ms": boundary["exit"] * frame_ms - end_ms,
                "entry_rule": boundary["entry_rule"],
                "exit_rule": boundary["exit_rule"],
                "voiced": boundary["voiced"],
            })
    return rows, missing


def side_summary(rows: list[dict[str, Any]], side: str) -> dict[str, Any]:
    """Clip shares for one side: 'start' (aligner start, rule entry) or
    'end' (aligner end, rule exit)."""
    aligner, rule = (("aligner_start_ms", "entry_ms") if side == "start"
                     else ("aligner_end_ms", "exit_ms"))
    sign = 1 if side == "start" else -1  # clipping direction

    def clipped(value: float, threshold: int) -> bool:
        return sign * value >= threshold

    if not rows:
        return {"words": 0}
    result: dict[str, Any] = {"words": len(rows)}
    for threshold in THRESHOLDS_MS:
        a = sum(clipped(r[aligner], threshold) for r in rows)
        b = sum(clipped(r[rule], threshold) for r in rows)
        result[f"aligner_clips_{threshold}ms_percent"] = round(
            100 * a / len(rows), 1)
        result[f"rules_clip_{threshold}ms_percent"] = round(
            100 * b / len(rows), 1)
    worse = sum(clipped(r[rule], 40) and not clipped(r[aligner], 40)
                for r in rows)
    better = sum(clipped(r[aligner], 40) and not clipped(r[rule], 40)
                 for r in rows)
    result["rules_clip_where_aligner_did_not_40ms"] = worse
    result["rules_repair_aligner_clip_40ms"] = better
    result["aligner_median_ms"] = round(
        statistics.median(r[aligner] for r in rows), 1)
    result["rules_median_ms"] = round(statistics.median(r[rule] for r in rows),
                                      1)
    # Air: how far outside the reference word the boundary sits, where it
    # does not clip.
    air = [-sign * r[rule] for r in rows if not clipped(r[rule], 1)]
    result["rules_air_median_ms"] = round(statistics.median(air), 1) if air \
        else None
    return result


def grouped(rows: list[dict[str, Any]], key: str, side: str,
            minimum: int) -> dict[str, Any]:
    groups: dict[str, list[dict[str, Any]]] = {}
    for row in rows:
        groups.setdefault(row[key], []).append(row)
    return {name: side_summary(members, side)
            for name, members in sorted(groups.items(),
                                        key=lambda item: -len(item[1]))
            if len(members) >= minimum}


# Candidate boundaries computed from the same rows, without the engine: what
# the aligner gives, what the rules give, the two combined so that a word is
# never narrower than the aligner has it (what WidenWordRemovalToVoice
# already does for a removal), and that again kept off the aligner's
# neighbouring word.
def _start_variants(row: dict[str, Any]) -> dict[str, float]:
    aligner, rules = row["aligner_start_ms"], row["entry_ms"]
    wider = min(aligner, rules)
    bounded = wider if row["aligner_previous_end_ms"] is None else max(
        wider, min(aligner, row["aligner_previous_end_ms"]))
    own = row["aligner_own_start_ms"]
    return {"aligner": aligner, "aligner_own_frames": own, "rules": rules,
            "never_narrower": wider,
            "never_narrower_nor_into_neighbour": bounded,
            "own_frames_never_narrower_nor_into_neighbour": min(own, bounded)}


def _end_variants(row: dict[str, Any]) -> dict[str, float]:
    aligner, rules = row["aligner_end_ms"], row["exit_ms"]
    wider = max(aligner, rules)
    bounded = wider if row["aligner_next_start_ms"] is None else min(
        wider, max(aligner, row["aligner_next_start_ms"]))
    own = row["aligner_own_end_ms"]
    return {"aligner": aligner, "aligner_own_frames": own, "rules": rules,
            "never_narrower": wider,
            "never_narrower_nor_into_neighbour": bounded,
            "own_frames_never_narrower_nor_into_neighbour": max(own, bounded)}


def variant_summary(rows: list[dict[str, Any]], side: str) -> dict[str, Any]:
    """For each candidate: clips, air outside the word, and how often it
    reaches 80 ms into the neighbouring word as the reference has it."""
    if not rows:
        return {}
    sign = 1 if side == "start" else -1
    gap = "gap_before_ms" if side == "start" else "gap_after_ms"
    variants = _start_variants if side == "start" else _end_variants
    values: dict[str, list[tuple[float, float]]] = {}
    for row in rows:
        for name, value in variants(row).items():
            values.setdefault(name, []).append((value, row[gap]))
    result: dict[str, Any] = {"words": len(rows)}
    for name, pairs in values.items():
        clips = {t: sum(sign * v >= t for v, _ in pairs) for t in THRESHOLDS_MS}
        air = [-sign * v for v, _ in pairs if sign * v < 1]
        into = sum(-sign * v - g >= 80 for v, g in pairs)
        result[name] = {
            **{f"clips_{t}ms_percent": round(100 * c / len(pairs), 1)
               for t, c in clips.items()},
            "air_median_ms": round(statistics.median(air), 1) if air else None,
            "air_120ms_or_more_percent": round(
                100 * sum(a >= 120 for a in air) / len(pairs), 1),
            "into_neighbour_80ms_percent": round(100 * into / len(pairs), 1),
        }
    return result


def score(run: Path, build: Path, work: Path, rate: tuple[int, int],
          ffmpeg: str, rows_path: Path | None) -> dict[str, Any]:
    binary = build_harness(build, work)
    rows, missing = rows_for(run, binary, rate, work, ffmpeg)
    if rows_path:
        rows_path.write_text(
            "".join(json.dumps(r, ensure_ascii=False) + "\n" for r in rows),
            encoding="utf-8")
    entries = [r for r in rows if r["pause_before"] and not r["filler"]]
    exits = [r for r in rows if r["pause_after"] and not r["filler"]]
    # Inside a phrase: the reference has the neighbour within 30 ms.
    glued_before = [r for r in rows
                    if r["gap_before_ms"] < 30 and not r["filler"]]
    glued_after = [r for r in rows
                   if r["gap_after_ms"] < 30 and not r["filler"]]
    return {
        "rate": f"{rate[0]}/{rate[1]}",
        "chunks_missing": missing,
        "paired_words": len(rows),
        "all_words": {"start": side_summary(rows, "start"),
                      "end": side_summary(rows, "end")},
        "entry_after_pause": {
            "all": side_summary(entries, "start"),
            "by_first_phone_class": grouped(entries, "first_class", "start",
                                            30),
            "by_entry_rule": grouped(entries, "entry_rule", "start", 10),
        },
        "exit_before_pause": {
            "all": side_summary(exits, "end"),
            "by_last_phone_class": grouped(exits, "last_class", "end", 30),
            "by_exit_rule": grouped(exits, "exit_rule", "end", 10),
        },
        "candidates": {
            "entry_after_pause": variant_summary(entries, "start"),
            "exit_before_pause": variant_summary(exits, "end"),
            "entry_inside_phrase": variant_summary(glued_before, "start"),
            "exit_inside_phrase": variant_summary(glued_after, "end"),
        },
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run-dir", type=Path, required=True,
                        help="a `cprom.py prepare` run with MFA under mfa/")
    parser.add_argument("--build-dir", type=Path, required=True,
                        help="a configured and built engine")
    parser.add_argument("--work-dir", type=Path,
                        help="default: <run-dir>/word-boundary-rules")
    parser.add_argument("--rate", default="25/1")
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--rows", type=Path, help="one JSON line per word")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args(argv)
    num, _, den = args.rate.partition("/")
    rate = (int(num), int(den or 1))
    work = args.work_dir or args.run_dir / "word-boundary-rules"
    try:
        result = score(args.run_dir, args.build_dir.resolve(), work, rate,
                       args.ffmpeg, args.rows)
    except (BenchmarkError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    if args.output:
        BENCHMARK.write_json(args.output, result)
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
