"""Reads a SmokeProbeCapture folder (src/smokecap.cpp: <game>/Captures/smokeprobe_<time>/, hide<H>_<rel>.png and meta.txt)
and measures, for each SmokeProbeHide step, how bright the RocketBullet01's smoke strip is on each picture from 5
Presents before its first dead frame to 29 after it: the pixels along the strip's screen line against the pixels beside
it. A strip that goes out in one frame shows its contrast falling from one row to the next; one that ages away shows
the lit share of the line shrinking over many rows.

  python tests/autopilot/smokecap_analyze.py DIR [--crops]

Two lines are sampled on each picture:
  fixed  the strip's screen line at its first dead Present (rel 0), the same on every picture (the camera does not move)
  own    the strip's line as submitted for that Present (fresh=0: none submitted, the newest before it)
Columns: line = mean luminance (0..255, Rec.709) on the line, bg = mean 24 px to either side, contrast = line - bg,
lit = share of the line's samples more than 12 above their own sides. --crops writes crop_hide<H>_<rel>.png (the strip's
box at rel 0 with 64 px around it, the fixed line drawn on a copy) beside the pictures.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import math
import os
import re
import sys

LIT = 12.0      # a sample brighter than its sides by this much counts as lit
SIDE = 24.0     # px to either side for the background
STEP = 2.0      # px between samples along the line


def parse_meta(path: str) -> list[dict]:
    shots = []
    with open(path, encoding='utf-8', errors='replace') as f:
        for row in f:
            if not row.startswith('shot '):
                continue
            head, _, pts = row.rstrip('\n').partition(' pts ')
            words = head.split()
            shot = {'file': words[1]}
            i = 2
            while i + 1 < len(words):
                if words[i] == 'screen':
                    shot['w'], shot['h'] = int(words[i + 1]), int(words[i + 2])
                    i += 3
                    continue
                shot[words[i]] = int(words[i + 1])
                i += 2
            points = []
            for p in filter(None, pts.split(';')):
                x, y, a = p.split(',')
                points.append((float(x), float(y), float(a)))
            shot['pts'] = points
            shots.append(shot)
    return shots


def segments(points: list[tuple[float, float, float]], w: int, h: int):
    """The on-screen runs of the line (consecutive finite points), as lists of (x, y)."""
    run: list[tuple[float, float]] = []
    for x, y, _ in points:
        if math.isfinite(x) and math.isfinite(y) and -w <= x <= 2 * w and -h <= y <= 2 * h:
            run.append((x, y))
        else:
            if len(run) > 1:
                yield run
            run = []
    if len(run) > 1:
        yield run


def luminance(px, x: float, y: float, w: int, h: int) -> float | None:
    xi, yi = int(round(x)), int(round(y))
    if not (0 <= xi < w and 0 <= yi < h):
        return None
    r, g, b = px[xi, yi][:3]
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def sample(img, points, w: int, h: int) -> dict:
    """Mean luminance on the line and beside it, and the lit share."""
    px = img.load()
    on, side, lit, n = 0.0, 0.0, 0, 0
    for run in segments(points, w, h):
        for (x0, y0), (x1, y1) in zip(run, run[1:]):
            dx, dy = x1 - x0, y1 - y0
            length = math.hypot(dx, dy)
            if length < 1e-3:
                continue
            nx, ny = -dy / length, dx / length
            k = 0.0
            while k < length:
                x, y = x0 + dx * k / length, y0 + dy * k / length
                k += STEP
                c = luminance(px, x, y, w, h)
                a = luminance(px, x + nx * SIDE, y + ny * SIDE, w, h)
                b = luminance(px, x - nx * SIDE, y - ny * SIDE, w, h)
                if c is None or a is None or b is None:
                    continue
                s = (a + b) / 2
                on += c
                side += s
                lit += c - s > LIT
                n += 1
    if not n:
        return {'line': None, 'bg': None, 'contrast': None, 'lit': None, 'n': 0}
    return {'line': on / n, 'bg': side / n, 'contrast': (on - side) / n, 'lit': lit / n, 'n': n}


def fmt(v, spec: str = '6.1f') -> str:
    return format(v, spec) if v is not None else '     -'


def box(points, w: int, h: int, margin: int = 64):
    xs = [x for run in segments(points, w, h) for x, _ in run]
    ys = [y for run in segments(points, w, h) for _, y in run]
    if not xs:
        return None
    return (max(0, int(min(xs)) - margin), max(0, int(min(ys)) - margin),
            min(w, int(max(xs)) + margin), min(h, int(max(ys)) + margin))


def verdict(rows: list[dict]) -> str:
    """One frame or many: the contrast on the fixed line just before death against each frame after it."""
    before = [r for r in rows if r['rel'] < 0 and r['fixed']['contrast'] is not None]
    after = [r for r in rows if r['rel'] >= 0 and r['fixed']['contrast'] is not None]
    if not before or not after:
        return 'no verdict: the line has no samples before or after the death'
    base = before[-1]['fixed']['contrast']
    if base <= LIT / 2:
        return f'no verdict: the strip is hardly visible before its death (contrast {base:.1f})'
    gone = next((r for r in after if r['fixed']['contrast'] < base * 0.25), None)
    if gone is None:
        return f'not gone within {len(after)} Presents: contrast {base:.1f} before, {after[-1]["fixed"]["contrast"]:.1f} at rel {after[-1]["rel"]}'
    steps = [r for r in after if r['rel'] <= gone['rel']]
    first = steps[0]['fixed']['contrast']
    if gone['rel'] == 0 or first < base * 0.25:
        return (f'GONE IN ONE FRAME: contrast {base:.1f} at rel {before[-1]["rel"]} -> {first:.1f} at rel {steps[0]["rel"]} '
                f'(lit share {before[-1]["fixed"]["lit"]:.2f} -> {steps[0]["fixed"]["lit"]:.2f})')
    return (f'fades over {gone["rel"] + 1} Presents: contrast {base:.1f} -> {gone["fixed"]["contrast"]:.1f} at rel {gone["rel"]} '
            f'(lit share {before[-1]["fixed"]["lit"]:.2f} -> {gone["fixed"]["lit"]:.2f})')


def main(argv: list[str]) -> int:
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__)
        return 0 if argv else 2
    folder = argv[0]
    crops = '--crops' in argv[1:]
    from PIL import Image, ImageDraw
    shots = parse_meta(os.path.join(folder, 'meta.txt'))
    if not shots:
        print(f'{folder}: no shot lines in meta.txt (the probe took no picture: see SMOKECAP in EDF6VehicleCrew.log)')
        return 1
    status = 0
    for hide in sorted({s['hide'] for s in shots}):
        rows = sorted((s for s in shots if s['hide'] == hide), key=lambda s: s['rel'])
        ref = next((s for s in rows if s['rel'] == 0), None) or rows[-1]
        print(f'\n== SmokeProbeHide {hide}: {len(rows)} pictures, fixed line from {ref["file"]} '
              f'({sum(1 for p in ref["pts"] if math.isfinite(p[0]))} of {len(ref["pts"])} points on the screen)')
        print(' rel  present  gameframe  subframe fresh dead verts |  fixed line    bg contr   lit |    own line contr   lit | file')
        out = []
        for s in rows:
            path = os.path.join(folder, s['file'])
            if not os.path.exists(path):
                print(f'{s["rel"]:+4d}  (missing {s["file"]})')
                status = 1
                continue
            img = Image.open(path).convert('RGB')
            w, h = img.size
            fixed = sample(img, ref['pts'], w, h)
            own = sample(img, s['pts'], w, h)
            out.append({'rel': s['rel'], 'fixed': fixed, 'own': own})
            print(f'{s["rel"]:+4d} {s["present"]:8d} {s["gameframe"]:10d} {s["subframe"]:9d} {s["fresh"]:5d} {s["dead"]:4d} '
                  f'{s["verts"]:5d} | {fmt(fixed["line"])} {fmt(fixed["bg"])} {fmt(fixed["contrast"])} {fmt(fixed["lit"], "5.2f")} | '
                  f'{fmt(own["line"])} {fmt(own["contrast"])} {fmt(own["lit"], "5.2f")} | {s["file"]}')
            if crops:
                b = box(ref['pts'], w, h)
                if b:
                    marked = img.copy()
                    draw = ImageDraw.Draw(marked)
                    for run in segments(ref['pts'], w, h):
                        draw.line(run, fill=(255, 0, 255), width=1)
                    img.crop(b).save(os.path.join(folder, f'crop_hide{hide}_{s["rel"]:+03d}.png'))
                    marked.crop(b).save(os.path.join(folder, f'cropline_hide{hide}_{s["rel"]:+03d}.png'))
        print(f'-> {verdict(out)}')
    return status


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
