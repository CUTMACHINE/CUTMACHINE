#!/usr/bin/env python3
"""REFERENCE-2026-11 RF4 -- docs/roadmap/REFERENCE-2026-11.md.

The cut measure (`--measure-cuts`) against the timelines of RF1 and RF6,
whose cuts their documents give. The renders are not in the repository: they
are films of people and of clients. This script finds them in the folder
CUTMACHINE_REFERENCE_CUTS_BENCH names (or --renders), as <film>.mp4 and
<film>_social.mp4, ingests them into a throwaway project, measures each, and
scores the boundaries against truth.json, at one frame for a hard cut and
within its span for a fade.

It fails when the measure finds fewer boundaries, or raises more false ones,
than truth.json expects, beyond a margin of two over the whole bench (a
compiler may move a threshold decision by a frame). It exits 77 (skipped)
when the renders are not there: CTest then says skipped, never passed.

Standard library only."""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
HARD = ('cut', 'jump', 'card', 'to_black', 'from_black', 'cut_in_source')
MARGIN = 2


def window(boundary):
    if boundary['kind'] in HARD:
        return boundary['frame'], boundary['frame']
    first, end = boundary['span']
    return first, end - 1


def match(boundaries, detections, tolerance):
    """Closest pairs first, one detection per boundary."""
    pairs = []
    for i, b in enumerate(boundaries):
        lo, hi = window(b)
        for j, frame in enumerate(detections):
            if lo - tolerance <= frame <= hi + tolerance:
                if b['kind'] in HARD:
                    cost = abs(frame - b['frame'])
                else:
                    cost = 0 if lo <= frame <= hi else min(abs(frame - lo), abs(frame - hi))
                pairs.append((cost, i, j))
    pairs.sort()
    used_b, used_d, found = set(), set(), 0
    for _, i, j in pairs:
        if i not in used_b and j not in used_d:
            used_b.add(i)
            used_d.add(j)
            found += 1
    return found


def call(binary, env, *args):
    out = subprocess.run([binary, *args], capture_output=True, text=True, env=env)
    try:
        return json.loads(out.stdout)
    except json.JSONDecodeError:
        raise SystemExit(f'{args[0]}: unreadable answer: {out.stdout[:300]} {out.stderr[:300]}')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--binary', required=True)
    parser.add_argument('--renders', default=os.environ.get('CUTMACHINE_REFERENCE_CUTS_BENCH', ''))
    args = parser.parse_args()
    truth = json.load(open(os.path.join(HERE, 'truth.json')))
    films = truth['films']
    wanted = [f'{name}{suffix}' for name in films for suffix in ('', '_social')]
    if not args.renders or not all(
            os.path.exists(os.path.join(args.renders, f'{v}.mp4')) for v in wanted):
        print('SKIP: set CUTMACHINE_REFERENCE_CUTS_BENCH to the folder of the bench renders '
              '(<film>.mp4 and <film>_social.mp4 for each film of truth.json)')
        return 77

    work = tempfile.mkdtemp(prefix='reference-cuts-')
    env = dict(os.environ, CUTMACHINE_PROJECT_ARCHIVE='off', CUTMACHINE_LOG_DIR=work)
    try:
        package = os.path.join(work, 'bench.cutmachine-project')
        created = call(args.binary, env, '--create-project', package, 'bench', '--format', '1920x1080@25')
        if not created.get('ok'):
            raise SystemExit(f'unable to create the bench project: {created}')
        project = os.path.join(package, 'project.cutmachine.json')
        for v in wanted:
            added = call(args.binary, env, '--call-tool', project, 'ingest_media',
                         json.dumps({'path': os.path.join(args.renders, f'{v}.mp4')}))
            if not added.get('ok'):
                raise SystemExit(f'unable to ingest {v}: {added}')
        library = {m['filename']: m['id'] for m in json.load(open(project))['library']}
        totals = {'master': [0, 0], 'social': [0, 0]}
        failures = 0
        for name, film in films.items():
            for variant, suffix in (('master', ''), ('social', '_social')):
                report = call(args.binary, env, '--measure-cuts', project, library[f'{name}{suffix}.mp4'])
                if not report.get('ok'):
                    raise SystemExit(f'{name}{suffix}: {report}')
                detections = [s['first_frame'] for s in report['shots'][1:]
                              if not any(abs(s['first_frame'] - f) <= 2 for f in film['ignore'])]
                found = match(film['boundaries'], detections, 1)
                expected = film['expected'][variant]
                totals[variant][0] += len(detections)
                totals[variant][1] += found
                drift = ''
                if found != expected['found'] or len(detections) != expected['detections']:
                    drift = f"  (expected {expected['found']} found of {expected['detections']})"
                print(f'{name + suffix:22} {len(film["boundaries"]):4d} boundaries, '
                      f'{len(detections):4d} detected, {found:4d} found{drift}')
        for variant, (detected, found) in totals.items():
            expected = truth['pooled'][variant]
            false_now = detected - found
            false_then = expected['detections'] - expected['found']
            recall = found / expected['boundaries']
            precision = found / detected if detected else 1.0
            print(f'{variant}: precision {precision:.3f}, recall {recall:.3f} '
                  f'({found} of {expected["boundaries"]}; expected {expected["found"]}, '
                  f'{false_then} false, now {false_now})')
            if found < expected['found'] - MARGIN:
                print(f'FAIL: {variant} finds {expected["found"] - found} boundaries fewer than expected')
                failures += 1
            if false_now > false_then + MARGIN:
                print(f'FAIL: {variant} raises {false_now - false_then} false boundaries more than expected')
                failures += 1
        return 1 if failures else 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
