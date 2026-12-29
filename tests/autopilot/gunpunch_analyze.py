"""The gun-punch bench's verdict (gunpunch_run.py; the pictures and bench.jsonl of src/gunpunch_bench.cpp).

  python tests/autopilot/gunpunch_analyze.py build/gunpunch/<time>

Shot sets (pictures from abeam of the muzzle), each against its own frame before the shot:
  area     part of the picture that changed past the scene's own noise (the two frames before it against each other);
  peak     the brightest changed part (its 99.9th percentile of luminance, 0..255);
  flame    the last picture frame with fire in it (bright and far brighter than before): the flame lasts at least so long;
  barrel   how far the muzzle's bone moved along its parent (its local position, mm), and what is left 90 frames on;
  bend     pixels the background moved round the fire (block matching). Reported, never judged: smoke and light over the
           same background move the match too.
Bursts (the player's own camera): the drawn camera's angles less their own slow drift (a running median): the shake's
peak, and how long after the last round it is back under a tenth of it. The aim (the seat's two mount angles, the
soldier's look) must not move more with the switches on than off.
The sample vehicles are judged; the Gallic cannon and the Varius are the references and only reported.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import json
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw

LOG = 'bench.jsonl'
SAMPLES = ('EDF6TR_GDF005_MISSION', 'EDF6TR_BMPT_MISSION', 'V505_TANK_MISSION')
NAMES = {'EDF6TR_GDF005_MISSION': 'GDF-005', 'EDF6TR_BMPT_MISSION': 'BMPT', 'V505_TANK_MISSION': 'Blacker',
         'V601_TANK_AI': 'Varius', 'FOOT': 'Gallic'}
OFFSETS = (-2, -1, 1, 2, 3, 4, 5, 6, 8, 11, 15, 22, 30, 60, 90)  # kBeforeCount and kAfter
PICTURES = len(OFFSETS)
# What a pass needs. The design's own words where it has them (docs/plans/feature-gun-punch.md); the rest is what tells a
# working effect from none.
WHITE_HOT = 235                   # 「前 2～3 帧白热」: the fire's peak within three frames
FLAME_LAST = 22                   # frames: fire still in the picture after this is the "too much flame" complaint
FIRE_MIN = 1.4                    # times the stock flash's fire one frame on (stock against stock: 0.99; the effect: 1.9 and up)
BARREL_MIN = 5.0                  # mm a sample's barrel must run back more than with the switch off (the BMPT's twin
                                  # barrels run a fixed 120 mm without it, 127 by the calibre)
BARREL_BACK = 0.2                 # of its run left at frame 90 at most
SHAKE_MIN = 0.02                  # degrees the shake must add over the same burst with the switch off
LINGER = (500.0, 1000.0)          # ms after the last round: the shake is over by then (「0.35～0.5 秒」); the hull still rocks,
LINGER_MAX = 0.15                 # as with the switches off, and of the shake's peak at most this is left over that
AIM_SHAKE = 0.25                  # of the shake the switches add, at most this may be in the aim too (the least judged: 0.02 deg)
AIM_MAX = 0.15                    # degrees the aim may move more than with the switches off (the same set twice: up to 0.11)
AIM_FRAMES = 10                   # frames from the first round that is judged over: the shake is at its largest there; later
                                  # the hull rocks on its springs apart from run to run, a round more or less fired
AIM_APART = 3.0                  # degrees between the two shots' muzzles: more, and one round bursts near by, the other far off
HAZE_REACH = 16                  # pixels the heat haze can bend the background by
LUMA = np.array([0.299, 0.587, 0.114], dtype=np.float32)


def load(folder: str) -> dict[int, dict]:
    """The log by set: its head, its frames and its pictures (in the order wanted)."""
    sets: dict[int, dict] = {}
    with open(os.path.join(folder, LOG), encoding='utf-8') as f:
        for line in f:
            row = json.loads(line)
            if row['k'] == 'set':
                sets[row['set']] = {**row, 'frames': [], 'pictures': []}
            elif row['set'] in sets:
                sets[row['set']]['frames' if row['k'] == 'f' else 'pictures'].append(row)
    return sets


def picture(path: str) -> np.ndarray:
    with Image.open(path) as im:
        return np.asarray(im.convert('RGB'), dtype=np.float32)


# --- One shot's pictures ---
def rgb_delta(frame: np.ndarray, base: np.ndarray) -> np.ndarray:
    # Three explicit RGB planes avoid a variable-length reduction at every pixel.
    delta = np.abs(frame - base)
    return np.maximum(np.maximum(delta[..., 0],delta[..., 1]),delta[..., 2])


def noise_limit(before: list[np.ndarray]) -> float:
    if len(before)<2:
        return 20.0
    return max(20.0,float(np.percentile(rgb_delta(before[0],before[-1]),99.5)) + 8.0)


def change(before: list[np.ndarray], after: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Pixels beyond the measured pre-shot noise, plus their source frame's luminance."""
    return rgb_delta(after,before[-1]) > noise_limit(before), after @ LUMA


def fire(before: list[np.ndarray], after: np.ndarray, white_hot: bool = True) -> float:
    """The part of the picture that is fire: far brighter than before, and white-hot or orange (sunlit dust and smoke
    are as bright, but grey or tan). What the heat haze only moved is not: a pixel must beat all that was within its reach.
    white_hot False: orange only (a flame cools through it; the round's own white trail and sunlit cloud come later)."""
    return fire_fraction(fire_reference(before[-1]),after,after @ LUMA,white_hot)


def fire_reference(last: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    # This data is immutable for the duration of one shot only.
    light = last @ LUMA
    return light, around(light), around(last[..., 0]-last[..., 2])


def fire_fraction(reference, after, luma, white_hot):
    light, white_bound, red_bound = reference
    red = after[..., 0]-after[..., 2]
    orange = (red>110) & (after[..., 0]>200) & (luma-light>50) & (red-red_bound>30)
    if white_hot:
        orange |= (luma>245) & (luma-white_bound>30)
    return float(orange.mean())


def around(x: np.ndarray) -> np.ndarray:
    """The largest of `x` within HAZE_REACH of each pixel (a square)."""
    for axis in (0, 1):
        pad = [(HAZE_REACH, HAZE_REACH) if a == axis else (0, 0) for a in (0, 1)]
        x = np.lib.stride_tricks.sliding_window_view(np.pad(x, pad, mode='edge'), 2 * HAZE_REACH + 1, axis=axis).max(axis=-1)
    return x


def apart(a: dict, b: dict) -> float:
    """Degrees between the muzzles of two sets at their first shots (NaN: one has none)."""
    d = [next((np.array(f['dir'], dtype=float) for f in one['frames'] if f['shot'] and f.get('dir')), None) for one in (a, b)]
    if d[0] is None or d[1] is None:
        return math.nan
    return math.degrees(math.acos(min(1.0, float(d[0] @ d[1]) / float(np.linalg.norm(d[0]) * np.linalg.norm(d[1])))))


def bend(before: np.ndarray, after: np.ndarray, block: int = 32, reach: int = 8) -> tuple[float, int]:
    """(the 90th percentile of the blocks' own movement in pixels, how many blocks could be matched): each textured block
    of `before` looked for within `reach` in `after`; one whose light changed or that matches nowhere is left out."""
    a, b = before @ LUMA, after @ LUMA
    moves = []
    height, width = a.shape
    for y in range(reach, height - block - reach, block):
        for x in range(reach, width - block - reach, block):
            p = a[y:y + block, x:x + block]
            if p.std() < 6:
                continue
            p0 = p - p.mean()
            area = b[y - reach:y + block + reach, x - reach:x + block + reach]
            views = np.lib.stride_tricks.sliding_window_view(area, (block, block))
            mean = views.mean(axis=(2, 3))
            std = views.std(axis=(2, 3))
            score = np.einsum('ijkl,kl->ij', views, p0) / (block * block * np.maximum(std, 1e-3) * p.std())
            j, i = np.unravel_index(int(score.argmax()), score.shape)
            if score[j, i] < 0.8 or abs(float(mean[j, i] - p.mean())) > 25:
                continue
            moves.append(math.hypot(j - reach, i - reach))
    return (float(np.percentile(moves, 90)) if moves else math.nan, len(moves))


def barrel(frames: list[dict]) -> tuple[float, float]:
    """(the furthest a muzzle's bone ran from where it lay before the shot, mm; what was left of it at the end)."""
    best = (0.0, 0.0)
    guns = max((len(f['bone']) for f in frames), default=0)
    for g in range(guns):
        rows = [(f['rel'], f['bone'][g]) for f in frames if g < len(f['bone']) and f['bone'][g] and None not in f['bone'][g]]
        still = [p for rel, p in rows if rel < 0]
        moved = [p for rel, p in rows if rel >= 0]
        if not still or not moved:
            continue
        rest = np.median(np.array(still), axis=0)
        run = np.linalg.norm(np.array(moved) - rest, axis=1) * 1000
        if run.max() > best[0]:
            best = (float(run.max()), float(run[-1]))
    return best


def shot(folder: str, one: dict) -> dict:
    shots = {p['want']: picture(os.path.join(folder, p['name'])) for p in one['pictures']}
    before = [shots[w] for w in sorted(shots) if w < 0]
    out: dict = {'pictures': len(shots), 'area': {}, 'peak': 0.0, 'peak_all': 0.0, 'flame': 0, 'fire': 0.0, 'bend': math.nan, 'blocks': 0, 'noise': math.nan}
    out['barrel'], out['left'] = barrel(one['frames'])
    if not before:
        return out
    base = before[-1]
    limit = noise_limit(before)
    reference = fire_reference(base)
    if len(before) > 1:
        out['noise'] = float((rgb_delta(before[0],base)>limit).mean())
    rel = {p['want']: p['rel'] for p in one['pictures']}
    for want in sorted(w for w in shots if w > 0):
        mask = rgb_delta(shots[want],base)>limit
        luma = shots[want] @ LUMA
        out['area'][want] = float(mask.mean())
        light = float(np.percentile(luma[mask], 99.9)) if mask.any() else 0.0
        out['peak_all'] = max(out['peak_all'], light)
        if want <= 3:
            out['peak'] = max(out['peak'], light)
        burning = fire_fraction(reference,shots[want],luma,want <= FLAME_LAST)
        if want == 1:
            out['fire'] = burning
        if burning > 2e-4:
            out['flame'] = rel[want]
        if want in (2, 4, 6, 8):
            value, blocks = bend(before[-1], shots[want])
            if blocks >= 6 and not value <= out['bend']:     # NaN first
                out['bend'], out['blocks'] = value, blocks
    return out


# --- One burst ---
def median(x: np.ndarray, width: int) -> np.ndarray:
    pad = width // 2
    return np.median(np.lib.stride_tricks.sliding_window_view(np.pad(x, pad, mode='edge'), width), axis=1)


def angles(frames: list[dict]) -> np.ndarray:
    """The drawn camera's yaw, pitch and roll in degrees, a row a frame."""
    rows = []
    for f in frames:
        x, y, z = f['look']
        look, top = np.array(f['look']), np.array(f['top'])
        up = top - look * float(top @ look)
        side = np.array([z, 0.0, -x])
        side /= max(1e-9, float(np.linalg.norm(side)))
        level = np.cross(look, side)
        rows.append((math.atan2(x, z), math.atan2(y, math.hypot(x, z)), math.atan2(float(up @ side), float(up @ level))))
    return np.degrees(np.unwrap(np.array(rows), axis=0))


def burst(one: dict) -> dict:
    frames = [f for f in one['frames'] if 'look' in f and 'top' in f]
    out: dict = {'shots': sum(f['shot'] for f in one['frames']), 'peak': math.nan, 'settle': math.nan, 'aim': math.nan, 'aim_fast': math.nan, 'drift': math.nan, 'linger': math.nan, 'frames': len(frames),
                 'eye': math.nan}
    out['barrel'], out['left'] = barrel(one['frames'])
    aims = np.array([f['aim'] for f in one['frames']], dtype=np.float64)
    first = next((i for i, f in enumerate(one['frames']) if f['shot']), None)
    if first is not None:
        still = aims[max(0, first - 10):first + 1]
        moved = np.degrees(np.unwrap(aims, axis=0) - still[0])
        out['aim'] = float(np.abs(moved)[first:first + AIM_FRAMES + 1].max())
        out['drift'] = float(np.abs(moved)[first:].max())
        if len(moved) >= 31:
            out['aim_fast'] = float(max(np.abs(moved[:, k] - median(moved[:, k], 31))[first:].max() for k in range(moved.shape[1])))
    if len(frames) < 60 or first is None:
        return out
    turn = angles(frames)
    fast = np.abs(np.stack([turn[:, k] - median(turn[:, k], 31) for k in range(3)], axis=1)).max(axis=1)
    fired = [i for i, f in enumerate(frames) if f['shot']]
    if not fired:
        return out
    out['peak'] = float(fast[fired[0]:].max())
    over = [i for i in range(fired[-1], len(frames)) if fast[i] > max(0.1 * out['peak'], 0.005)]
    out['settle'] = float(frames[over[-1]]['ms'] - frames[fired[-1]]['ms']) if over else 0.0
    late = [i for i in range(fired[-1], len(frames)) if LINGER[0] <= frames[i]['ms'] - frames[fired[-1]]['ms'] <= LINGER[1]]
    out['linger'] = float(fast[late].max()) if late else math.nan
    eyes = np.array([f['eye'] for f in frames])
    slow = np.stack([median(eyes[:, k], 31) for k in range(3)], axis=1)
    out['eye'] = float(np.linalg.norm(eyes - slow, axis=1)[fired[0]:].max() * 1000)
    return out


# --- The verdict ---
def ini_problem(one: dict) -> str | None:
    """The switches in effect through the set are the ones its tag says (the hot reload took)."""
    on = one['tag'] == 'on'
    for f in one['frames']:
        if any((v or 0) > 0 for v in f['ini']) != on or (on and not all((v or 0) > 0 for v in f['ini'])):
            return f'the switches were {f["ini"]} in the "{one["tag"]}" set'
    return None


def judge_shot(name: str, off: dict, on: dict) -> list[str]:
    bad = []
    for tag, s in (('off', off), ('on', on)):
        if s['pictures'] != PICTURES:
            bad.append(f'{name} {tag}: {s["pictures"]} of {PICTURES} pictures')
    early = max((on['area'].get(w, 0.0) for w in (1, 2, 3)), default=0.0)
    if not early > max(3 * on['noise'], 5e-4):
        bad.append(f'{name}: nothing seen at the muzzle in its first three frames (area {early:.4%})')
    if not on['peak'] >= WHITE_HOT:
        bad.append(f'{name}: not white-hot in its first three frames (peak {on["peak"]:.0f}, wants {WHITE_HOT})')
    if not on['fire'] >= FIRE_MIN * off['fire']:
        bad.append(f'{name}: no more fire than the stock flash one frame on ({on["fire"]:.2%} against {off["fire"]:.2%})')
    if on['flame'] > FLAME_LAST:
        bad.append(f'{name}: fire still there {on["flame"]} frames on (at most {FLAME_LAST})')
    if not on['barrel'] - off['barrel'] >= BARREL_MIN:
        bad.append(f'{name}: the barrel ran {on["barrel"]:.1f} mm against {off["barrel"]:.1f} with it off (wants {BARREL_MIN:g} more)')
    elif on['left'] > BARREL_BACK * on['barrel']:
        bad.append(f'{name}: the barrel is still {on["left"]:.1f} mm back 90 frames on')
    return bad


def judge_burst(name: str, off: dict, on: dict) -> list[str]:
    bad = []
    if not on['peak'] - off['peak'] >= SHAKE_MIN:
        bad.append(f'{name}: the drawn camera shakes {on["peak"]:.3f} deg against {off["peak"]:.3f} with it off (wants {SHAKE_MIN:g} more)')
    if not on['linger'] <= off['linger'] + LINGER_MAX * on['peak']:
        bad.append(f'{name}: the shake is not over {LINGER[0]:.0f} ms after the last round ({on["linger"]:.3f} deg against {off["linger"]:.3f} with it off)')
    if not on['aim_fast'] - off['aim_fast'] <= max(0.02, AIM_SHAKE * (on['peak'] - off['peak'])):
        bad.append(f'{name}: the shake is in the aim too ({on["aim_fast"]:.3f} deg against {off["aim_fast"]:.3f} with it off)')
    if not on['aim'] - off['aim'] <= AIM_MAX:
        bad.append(f'{name}: the aim moved {on["aim"]:.3f} deg against {off["aim"]:.3f} with it off')
    return bad


def by_calibre(rows: list[tuple[str, float, float, float]]) -> list[str]:
    """The barrel's run and the shake must grow with the calibre between the samples: rows of (name, mm, run, shake)."""
    bad = []
    for (a, small, run_a, shake_a), (b, large, run_b, shake_b) in zip(sorted(rows, key=lambda r: r[1]), sorted(rows, key=lambda r: r[1])[1:]):
        if large < 1.2 * small:       # a few mm apart: too near for the frames to tell
            continue
        if not run_b > run_a:
            bad.append(f'the barrel runs no further at {large:.0f} mm ({b}, {run_b:.1f} mm) than at {small:.0f} ({a}, {run_a:.1f} mm)')
        if not shake_b > shake_a:
            bad.append(f'the shake is no larger at {large:.0f} mm ({b}, {shake_b:.3f}) than at {small:.0f} ({a}, {shake_a:.3f})')
    return bad


def sheet(folder: str, name: str, pair: dict[str, dict], wide: int = 300) -> str | None:
    """Both sets of one gun, off over on, a column a picture."""
    wants = sorted({p['want'] for s in pair.values() for p in s['pictures']})
    wants = [w for w in wants if w >= -1]
    if not wants:
        return None
    with Image.open(os.path.join(folder, next(p['name'] for s in pair.values() for p in s['pictures']))) as im:
        tall = round(wide * im.height / im.width)
    per = 7
    lines = math.ceil(len(wants) / per)
    out = Image.new('RGB', (per * wide, lines * 2 * (tall + 16) + 8 * lines), (24, 24, 24))
    draw = ImageDraw.Draw(out)
    for r, tag in enumerate(('off', 'on')):
        files = {p['want']: p for p in pair[tag]['pictures']} if tag in pair else {}
        for i, want in enumerate(wants):
            x, y = (i % per) * wide, (i // per) * (2 * (tall + 16) + 8) + r * (tall + 16)
            draw.text((x + 4, y + 2), f'{NAMES.get(name, name)} {tag} ' + ('before' if want < 0 else f'+{files[want]["rel"] if want in files else want}'), fill=(230, 230, 230))
            if want in files:
                with Image.open(os.path.join(folder, files[want]['name'])) as im:
                    out.paste(im.convert('RGB').resize((wide, tall), Image.Resampling.BILINEAR), (x, y + 16))
    path = os.path.join(folder, f'compare_{NAMES.get(name, name)}.png')
    out.save(path)
    return path


def coverage_problem(one: dict) -> str | None:
    pictures = one['pictures']
    wants = sorted(p['want'] for p in pictures)
    late = [(p['want'], p['rel']) for p in pictures if p['want'] != p['rel']]
    if wants == list(OFFSETS) and not late:
        return None
    missing = sorted(set(OFFSETS) - set(wants))
    return f"set {one['set']} has {len(wants)} of {PICTURES} pictures, missing {missing}, timing mismatches {late}"


def report(folder: str, vehicles: list[str], foot: bool, problems: list[str] | None = None) -> int:
    """Prints the table and the verdict; 0 when it passed."""
    sets = load(folder)
    bad = [p for p in (problems or [])]
    notes: list[str] = []
    last: dict[tuple[str, str, str], dict] = {}
    for one in sets.values():
        last[(one['row'], one['mode'], one['tag'])] = one
    grow = []
    sheets = []
    for row in (['FOOT'] if foot else []) + vehicles:
        name, judged = NAMES.get(row, row), row in SAMPLES
        mode = 'foot' if row == 'FOOT' else 'shot'
        to = bad if judged else notes
        pair = {tag: last[(row, mode, tag)] for tag in ('off', 'on') if (row, mode, tag) in last}
        s = {tag: shot(folder, one) for tag, one in pair.items()}
        for tag in s:
            # Reference guns have no visual threshold, but still need a
            # full, correctly timed sequence to support a comparison.
            if gap := coverage_problem(pair[tag]):
                bad.append(f'{name} {tag}: {gap}')
            one, why = s[tag], ini_problem(pair[tag])
            if why:
                bad.append(f'{name}: {why}')
            gun = pair[tag]['guns'][0] if pair[tag]['guns'] else {'mm': 0.0}
            area = ' '.join(f'{one["area"].get(w, math.nan):.2%}' for w in (1, 3, 8, 30, 90))
            print(f'{name:8} {tag:3} {gun["mm"]:6.1f} mm | changed at +1 +3 +8 +30 +90: {area} (noise {one["noise"]:.2%}) | peak '
                  f'{one["peak"]:.0f} | fire to +{one["flame"]} | barrel {one["barrel"]:.1f} mm, left {one["left"]:.1f} | bend '
                  + (f'~{one["bend"]:.1f} px ({one["blocks"]} blocks, not judged)' if one['blocks'] else 'not measurable'))
        if judged and pair and not any(g['sample'] for one in pair.values() for g in one['guns']):
            bad.append(f'{name}: its gun is not of the sample set')
        if len(s) == 2:
            to += judge_shot(name, s['off'], s['on']) if judged else []
            off_aim = apart(pair['off'], pair['on'])
            if not off_aim <= AIM_APART:
                to.append(f'{name}: the two shots went {off_aim:.1f} deg apart: their pictures do not compare')
            path = sheet(folder, row, pair)
            sheets += [path] if path else []
        else:
            to.append(f'{name}: only {", ".join(s) or "no"} shot set')
        if mode == 'foot':
            continue
        runs = {tag: last[(row, 'burst', tag)] for tag in ('off', 'on') if (row, 'burst', tag) in last}
        b = {tag: burst(one) for tag, one in runs.items()}
        for tag, one in b.items():
            why = ini_problem(runs[tag])
            if why:
                bad.append(f'{name} burst: {why}')
            print(f'{name:8} {tag:3} burst {one["shots"]} rounds | camera shake {one["peak"]:.3f} deg, {one["eye"]:.1f} mm, over '
                  f'{one["settle"]:.0f} ms after the last | aim moved {one["aim"]:.3f} deg, with the hull\'s rocking {one["drift"]:.3f} (not judged)')
        if len(b) == 2:
            to += judge_burst(name, b['off'], b['on']) if judged else []
        else:
            to.append(f'{name}: only {", ".join(b) or "no"} burst')
        if judged and len(s) == 2 and len(b) == 2:
            grow.append((name, pair['on']['guns'][0]['mm'], s['on']['barrel'], b['on']['peak']))
    bad += by_calibre(grow)
    for path in sheets:
        print('sheet:', path)
    for n in notes:
        print('reference:', n)
    for b_ in bad:
        print('PROBLEM', b_)
    print('FAIL' if bad else 'PASS')
    return 1 if bad else 0


def main(argv: list[str]) -> int:
    if len(argv) != 1 or argv[0] in ('-h', '--help'):
        print(__doc__)
        return 0 if argv else 1
    rows = {s['row'] for s in load(argv[0]).values()}
    order = [r for r in NAMES if r != 'FOOT' and (r in rows or r in SAMPLES)]
    return report(argv[0], order, 'FOOT' in rows)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
