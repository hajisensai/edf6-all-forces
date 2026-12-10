"""Reads a SmokeProbeCapture folder (src/smokecap.cpp: <game>/Captures/smokeprobe_<time>/,
step<S>_hide<H>_scale<T>_<rel>.png and meta.txt) and measures, for each step (SmokeProbeHide H, TrailShrinkScale T), the
probe's RocketBullet01 on each picture from 5 Presents before its first dead frame to 119 after it (from 30 on every
third): how bright its smoke strip's line is against its sides, and how long its flame (the bright beam) still reaches
up the line from the impact.

  python tests/autopilot/smokecap_analyze.py DIR [--crops] [--profile]

The pictures are cropped (meta: cropx / cropy, the picture's place in the frame); the points are the frame's. Two lines:
  fixed  the smoke strip's screen line at its first dead Present (rel 0), the same on every picture (the camera does not
         move): its impact end is the one lower on the screen (the round falls onto the ground)
  own    the strip's line as submitted for that Present (fresh=0: none submitted, the newest before it)
Columns: line = mean luminance (0..255, Rec.709) on the line, bg = mean 24 px to either side, contrast = line - bg,
lit = share of the line's samples more than 12 above their own sides; beam = px from the impact up the fixed line to the
beam's tip (samples with a pixel within 6 px across the line >= 240 and 40 above the same pixel on the step's last
picture, the beam long gone; from the first lit sample up, gaps up to 96 px bridged), % = of the
beam at the last Present before the death, litpx = all such px on the line. The curve below each table draws beam per
picture; --profile adds each picture's line from the impact (16 px a character: # >= 240, + >= 180). At SmokeProbeHide 0
the smoke near the impact is as bright as the beam (its floor); at 4 the smoke is not drawn and the beam stands alone.
--crops writes cropline_step<S>_<rel>.png (the fixed line drawn on a copy) beside the pictures.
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
BEAM_LUM = 240.0   # the beam: tone-mapped to white
BEAM_OVER = 40.0   # ...and this much brighter than the same pixel on the step's last picture (the beam long gone)
BEAM_STEP = 4.0    # px between beam samples
BEAM_ACROSS = 6    # px either side of the line its brightest pixel is looked for in
BEAM_GAP = 96.0    # px of unlit line bridged on the way to the tip
CURVE = 60         # characters of the widest beam in the curve


def parse_meta(path: str) -> list[dict]:
    shots = []
    with open(path, encoding='utf-8', errors='replace') as f:
        for row in f:
            if not row.startswith('shot '):
                continue
            head, _, pts = row.rstrip('\n').partition(' pts ')
            words = head.split()
            shot = {'file': words[1], 'cropx': 0, 'cropy': 0}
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


def shifted(points, dx: int, dy: int):
    """The frame's points in a picture cropped at (dx, dy)."""
    return [(x - dx, y - dy, a) for x, y, a in points]


def impact_first(points) -> list[tuple[float, float]]:
    """The fixed line's points on the screen, from its impact end (the lower one on the screen) up."""
    pts = [(x, y) for x, y, _ in points if math.isfinite(x) and math.isfinite(y)]
    if len(pts) > 1 and pts[0][1] > pts[-1][1]:
        return pts
    return pts[::-1]


def beam(img, late, line: list[tuple[float, float]], w: int, h: int) -> dict:
    """The beam along `line` (impact first): its tip (px from the impact), its lit px, and the profile. A sample is lit
    when a pixel within BEAM_ACROSS of it is white and was not on `late` (the step's last picture, of the same size):
    the sky, a lamp or the blast's lasting glow are no beam."""
    px = img.load()
    lpx = late.load()
    lit_at: list[bool] = []
    for (x0, y0), (x1, y1) in zip(line, line[1:]):
        dx, dy = x1 - x0, y1 - y0
        length = math.hypot(dx, dy)
        if length < 1e-3:
            continue
        nx, ny = -dy / length, dx / length
        k = 0.0
        while k < length:
            x, y = x0 + dx * k / length, y0 + dy * k / length
            k += BEAM_STEP
            lit = False
            for o in range(-BEAM_ACROSS, BEAM_ACROSS + 1, 2):
                v = luminance(px, x + nx * o, y + ny * o, w, h)
                u = luminance(lpx, x + nx * o, y + ny * o, w, h)
                lit = lit or (v is not None and u is not None and v >= BEAM_LUM and v - u >= BEAM_OVER)
            lit_at.append(lit)
    # From the first lit sample (the blast's own glow over the impact lasts to the last picture: not lit there) up.
    tip, gap = 0.0, 0.0
    first = next((i for i, lit in enumerate(lit_at) if lit), len(lit_at))
    for i, lit in enumerate(lit_at[first:], first):
        if lit:
            tip, gap = (i + 1) * BEAM_STEP, 0.0
        else:
            gap += BEAM_STEP
            if gap > BEAM_GAP:
                break
    per = max(1, int(16 / BEAM_STEP))
    profile = ''.join('#' if sum(lit_at[i:i + per]) * 2 >= per else ('+' if any(lit_at[i:i + per]) else '.')
                      for i in range(0, len(lit_at), per))
    return {'tip': tip, 'litpx': sum(lit_at) * BEAM_STEP, 'profile': profile}


def beam_verdict(rows: list[dict]) -> str:
    """How long the beam took to shrink: game frames from the death to its tip at a quarter, and to its floor."""
    before = [r for r in rows if r['rel'] < 0]
    after = [r for r in rows if r['rel'] >= 0]
    if not before or not after:
        return 'no verdict: no pictures before or after the death'
    base = before[-1]['beam']['tip']
    floor = min(r['beam']['tip'] for r in after)
    if base <= 0:
        return 'no verdict: no beam on the line before the death'
    g0 = after[0]['gameframe']
    quarter = next((r for r in after if r['beam']['tip'] <= floor + (base - floor) * 0.25), None)
    flat = next((r for r in after if r['beam']['tip'] <= floor + BEAM_GAP / 2), None)
    say = [f'{base:.0f} px before the death, {floor:.0f} px at least after it']
    if quarter:
        say.append(f'down to a quarter of the way at rel {quarter["rel"]} ({quarter["gameframe"] - g0} game frames)')
    if flat:
        say.append(f'at its floor at rel {flat["rel"]} ({flat["gameframe"] - g0} game frames)')
    return '; '.join(say)


def curve(rows: list[dict]) -> str:
    """The beam's tip per picture as a bar, the widest CURVE characters."""
    most = max((r['beam']['tip'] for r in rows), default=0.0) or 1.0
    return '\n'.join(f'  {r["rel"]:+4d} g{r["gameframe"]:<6d} {r["beam"]["tip"]:5.0f} |' + '=' * round(CURVE * r['beam']['tip'] / most)
                     for r in rows)


def compare(summary) -> str:
    """The steps side by side: the beam's tip and its lit px by game frames from the death."""
    if not summary:
        return ''
    marks = (-1, 0, 5, 10, 15, 20, 25, 30, 40, 50, 60, 70, 80, 90, 100, 110)
    label = 'step 0 hide 0 scale 16 litpx: '
    lines = ['', '== the beam by game frames from the death, each step (tip: px up the line from the impact; litpx: lit px on it)',
             'game frames from the death:'.ljust(len(label)) + ' '.join(f'{m:>5d}' for m in marks)]
    for key in ('tip', 'litpx'):
        for step, hide, scale, out in summary:
            after = [r for r in out if r['rel'] >= 0]
            if not after:
                continue
            g0 = after[0]['gameframe']
            cells = []
            for m in marks:
                if m < 0:
                    pre = [r for r in out if r['rel'] < 0]
                    hit = pre[-1] if pre else None
                else:
                    hit = next((r for r in after if r['gameframe'] - g0 >= m), None)
                cells.append(f'{hit["beam"][key]:5.0f}' if hit else '    -')
            lines.append(f'step {step} hide {hide} scale {scale} {key}:'.ljust(len(label)) + ' '.join(cells))
    return '\n'.join(lines)


def main(argv: list[str]) -> int:
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__)
        return 0 if argv else 2
    folder = argv[0]
    crops = '--crops' in argv[1:]
    profile = '--profile' in argv[1:]
    from PIL import Image, ImageDraw
    shots = parse_meta(os.path.join(folder, 'meta.txt'))
    if not shots:
        print(f'{folder}: no shot lines in meta.txt (the probe took no picture: see SMOKECAP in EDF6VehicleCrew.log)')
        return 1
    status = 0
    summary = []
    for step in sorted({s.get('step', 0) for s in shots}):
        rows = sorted((s for s in shots if s.get('step', 0) == step), key=lambda s: s['rel'])
        hide, scale = rows[0].get('hide', 0), rows[0].get('scale', 1)
        ref = next((s for s in rows if s['rel'] == 0), None) or rows[-1]
        line = impact_first(ref['pts'])
        print(f'\n== step {step}: SmokeProbeHide {hide}, TrailShrinkScale {scale}: {len(rows)} pictures, fixed line from '
              f'{ref["file"]} ({len(line)} of {len(ref["pts"])} points on the screen, impact at '
              f'{line[0][0]:.0f},{line[0][1]:.0f} px)' if line else f'\n== step {step}: no fixed line')
        print(' rel  present  gameframe  subframe fresh dead verts |  fixed line    bg contr   lit |    own line contr   lit |'
              '  beam    %  litpx | file')
        late = None
        for s in reversed(rows):
            try:
                late = Image.open(os.path.join(folder, s['file'])).convert('RGB')
                print(f'beam against {s["file"]} (rel {s["rel"]}), the last readable picture')
                break
            except (OSError, SyntaxError):
                continue
        out = []
        for s in rows:
            path = os.path.join(folder, s['file'])
            if not os.path.exists(path):
                print(f'{s["rel"]:+4d}  (missing {s["file"]})')
                status = 1
                continue
            try:
                img = Image.open(path).convert('RGB')
            except (OSError, SyntaxError) as e:   # a picture cut short (the game quit while it was written)
                print(f'{s["rel"]:+4d}  (unreadable {s["file"]}: {e})')
                status = 1
                continue
            w, h = img.size
            dx, dy = s['cropx'], s['cropy']
            fixed_pts = shifted(ref['pts'], dx, dy)
            fixed = sample(img, fixed_pts, w, h)
            own = sample(img, shifted(s['pts'], dx, dy), w, h)
            b = beam(img, late, [(x - dx, y - dy) for x, y in line], w, h)
            out.append({'rel': s['rel'], 'gameframe': s['gameframe'], 'fixed': fixed, 'own': own, 'beam': b})
            base = next((r['beam']['tip'] for r in reversed(out) if r['rel'] < 0), None)
            pct = f'{100 * b["tip"] / base:4.0f}' if base else '   -'
            print(f'{s["rel"]:+4d} {s["present"]:8d} {s["gameframe"]:10d} {s["subframe"]:9d} {s["fresh"]:5d} {s["dead"]:4d} '
                  f'{s["verts"]:5d} | {fmt(fixed["line"])} {fmt(fixed["bg"])} {fmt(fixed["contrast"])} {fmt(fixed["lit"], "5.2f")} | '
                  f'{fmt(own["line"])} {fmt(own["contrast"])} {fmt(own["lit"], "5.2f")} | '
                  f'{b["tip"]:5.0f} {pct} {b["litpx"]:6.0f} | {s["file"]}')
            if profile:
                print(f'      {b["profile"]}')
            if crops:
                marked = img.copy()
                draw = ImageDraw.Draw(marked)
                for run in segments(fixed_pts, w, h):
                    draw.line(run, fill=(255, 0, 255), width=1)
                marked.save(os.path.join(folder, f'cropline_step{step}_{s["rel"]:+04d}.png'))
        print(f'-> smoke line: {verdict(out)}')
        print(f'-> beam: {beam_verdict(out)}')
        print(curve(out))
        summary.append((step, hide, scale, out))
    print(compare(summary))
    return status


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
