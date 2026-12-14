"""The origin shift probe's verdict (src/streamworld_shift.cpp, docs/streamworld-re.md §9.1): reads the SWSHIFT lines of
one run (EDF6VehicleCrew.log, from its last `SWSHIFT request queued` on) and prints a PASS / FAIL row a mode.

  python tests/autopilot/streamworld_shift_analyze.py LOG [LABEL]

A mode passes when (the thresholds are src/streamworld_shift_logic.h's):
  - every shift of it ran (n `tag=shift` lines, each with its post600) and the run logged `SWSHIFT done`;
  - the tank's height over the ground (tank_h) at every post60 / post600 is within 5 cm of the mode's first pre, and the
    ray under it hit the ground every time;
  - no body was out of the world at any sample: w0out / w1out 0 (bodies whose expanded AABB is not inside the bounds
    +0x4F0 / +0x500, the test 0xE53A97 makes), and the tank body's AABB inside w0's bounds. A log of the first probe build
    (2026-12-14, before w0out) has only the tank's AABB to judge by: `aabbf` there is the raw +0x60.. floats 0, 1, 2, 4,
    5, 6 (max x, y, z, min x, y, then the shape pointer's low half), so its min z is not known and is not checked.
    body +0x58 bit 0x10 (w0oob there, w0f10 now) is an AABB rewritten for the broadphase, not out of bounds: not judged;
  - a shift's cost (us: both worlds, the game side, C's rebuild) has p99 <= 4 ms;
  - pingpong (A) only: the tank, after each even count (a -d shift's post600), within 1 cm of the mode's first pre, and
    |vy| <= 0.05 m/s at every post600 (B and C report both without failing on them: the bounds written back are the
    question there).
Exit code 0 when every mode passed, 1 otherwise (2: no SWSHIFT run in the log).
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import math
import os
import re
import sys

MOST_HEIGHT_CHANGE = 0.05
MOST_RETURN_MISS = 0.01
MOST_REST_SPEED = 0.05
MOST_P99_US = 4000.0

_FIELD = re.compile(r'(\w+)=(\([^)]*\)|\S+)')


def _value(text: str):
    if text.startswith('('):   # (x,y,z), or a box (lo..hi) as six numbers
        try:
            return tuple(float(p) for p in text[1:-1].replace('..', ',').split(','))
        except ValueError:
            return text
    if text == 'none':
        return None
    if text.startswith('0x'):
        try:
            return int(text, 16)
        except ValueError:
            return text
    try:
        return int(text)
    except ValueError:
        pass
    try:
        return float(text)
    except ValueError:
        return text


def parse(row: str) -> dict | None:
    """One SWSHIFT sample or shift line as a dict of its fields (tuples for (..), None for none), or None."""
    at = row.find('SWSHIFT tag=')
    if at < 0:
        return None
    return {k: _value(v) for k, v in _FIELD.findall(row[at + len('SWSHIFT '):])}


def this_run(rows: list[str]) -> list[str]:
    """The rows from the last `SWSHIFT request queued` on (the log is appended across launches)."""
    starts = [i for i, r in enumerate(rows) if 'SWSHIFT request queued' in r]
    return rows[starts[-1]:] if starts else []


def log_size(path: str) -> int:
    """The log's size now (0 when there is none): where this launch's rows will start."""
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


def rows_since(path: str, start: int) -> list[str]:
    """The log's rows from byte `start` on (from its start when it is shorter now: renamed to .log.1 past its limit)."""
    try:
        with open(path, 'rb') as f:
            if os.fstat(f.fileno()).st_size >= start:
                f.seek(start)
            data = f.read()
    except OSError:
        return []
    return data.decode('utf-8', errors='replace').splitlines()


def p99(values: list[float]) -> float:
    """Nearest-rank 99th percentile (nan for none)."""
    if not values:
        return math.nan
    ordered = sorted(values)
    return ordered[max(0, math.ceil(0.99 * len(ordered)) - 1)]


def _dist(a, b) -> float:
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def tank_aabb(f: dict):
    """The tank body's AABB as ((min x, y, z), (max x, y, z)), a min / max axis None when the log does not have it;
    None with no AABB in the sample. `aabb` (lo..hi) is the probe's now; `aabbf` the first build's raw floats."""
    a = f.get('aabb')
    if isinstance(a, tuple) and len(a) == 6:
        return a[:3], a[3:]
    a = f.get('aabbf')
    if isinstance(a, tuple) and len(a) == 6:   # +0x60, +0x64, +0x68, +0x70, +0x74, +0x78
        return (a[3], a[4], None), a[:3]
    return None


def tank_inside(f: dict) -> bool:
    """The tank body's AABB inside world 0's bounds in this sample (True when either is not logged)."""
    box = tank_aabb(f)
    lo, hi = f.get('w0min'), f.get('w0max')
    if box is None or not isinstance(lo, tuple) or not isinstance(hi, tuple):
        return True
    for i in range(3):
        if box[0][i] is not None and not lo[i] <= box[0][i]:
            return False
        if box[1][i] is not None and not box[1][i] <= hi[i]:
            return False
    return True


def analyze(rows: list[str]) -> dict:
    """{'modes': [result per mode in run order], 'done': bool, 'stops': [why]} for one run's rows."""
    modes: dict[str, dict] = {}
    order: list[str] = []
    stops = [r[r.find('SWSHIFT stop:') + len('SWSHIFT stop: '):] for r in rows if 'SWSHIFT stop:' in r]
    done = any(r.rstrip().endswith('SWSHIFT done') for r in rows)
    expected = {}
    for r in rows:
        m = re.search(r'SWSHIFT mode done mode=(\w) n=(\d+)', r)
        if m:
            expected[m.group(1)] = int(m.group(2))
    for r in rows:
        f = parse(r)
        if not f or 'mode' not in f:
            continue
        name = str(f['mode'])
        if name not in modes:
            order.append(name)
            modes[name] = {'mode': name, 'shifts': 0, 'post600': 0, 'costs': [], 'first_pre': None, 'pre_h': None,
                           'height_diff': 0.0, 'no_ground': 0, 'oob': 0, 'world_out': 0, 'tank_out': 0, 'old': False,
                           'return_miss': 0.0, 'vy': 0.0, 'samples': 0}
        m = modes[name]
        tag = f['tag']
        if tag == 'shift':
            m['shifts'] += 1
            if isinstance(f.get('us'), (int, float)):
                m['costs'].append(float(f['us']))
            continue
        m['samples'] += 1
        if 'w0out' in f:
            out = (f.get('w0out') or 0) + (f.get('w1out') or 0)
            m['world_out'] = max(m['world_out'], out)
            if out:
                m['oob'] += 1
        else:
            m['old'] = True
        if not tank_inside(f):
            m['tank_out'] += 1
        tank = f.get('tank')
        h = f.get('tank_h')
        if tag == 'pre' and m['first_pre'] is None:
            m['first_pre'] = tank
            m['pre_h'] = h
        if tag in ('post60', 'post600'):
            if h is None:
                m['no_ground'] += 1
            elif m['pre_h'] is not None:
                m['height_diff'] = max(m['height_diff'], abs(h - m['pre_h']))
        if tag == 'post600':
            m['post600'] += 1
            vy = f.get('vy')
            if isinstance(vy, (int, float)):
                m['vy'] = max(m['vy'], abs(vy))
            if isinstance(f.get('k'), int) and f['k'] % 2 == 1 and m['first_pre'] and tank:
                m['return_miss'] = max(m['return_miss'], _dist(tank, m['first_pre']))
    results = []
    for name in order:
        m = modes[name]
        m['p99_us'] = p99(m['costs'])
        why = []
        want = expected.get(name)
        if want is None or m['shifts'] != want or m['post600'] != want:
            why.append(f'incomplete ({m["shifts"]} shifts, {m["post600"]} post600, want {want})')
        if m['pre_h'] is None:
            why.append('no ground under the tank at the first pre')
        if m['no_ground']:
            why.append(f'no ground {m["no_ground"]}x')
        if m['height_diff'] > MOST_HEIGHT_CHANGE:
            why.append(f'height {m["height_diff"]:.3f} m')
        if m['oob']:
            why.append(f'bodies out of the world at {m["oob"]} samples (most {m["world_out"]})')
        if m['tank_out']:
            why.append(f'the tank body out of the world at {m["tank_out"]} samples')
        if not (m['p99_us'] <= MOST_P99_US):
            why.append(f'p99 {m["p99_us"]:.0f} us')
        if name == 'A':
            if m['return_miss'] > MOST_RETURN_MISS:
                why.append(f'return miss {m["return_miss"]:.3f} m')
            if m['vy'] > MOST_REST_SPEED:
                why.append(f'|vy| {m["vy"]:.3f} m/s')
        m['why'] = why
        m['pass'] = not why
        results.append(m)
    return {'modes': results, 'done': done, 'stops': stops}


def table(result: dict, label: str = '') -> tuple[list[str], bool]:
    """The printed rows and whether the run passed (every mode, the run done, no stop)."""
    lines = [f'SWSHIFT {label}'.rstrip(),
             f'{"mode":4} {"result":6} {"shifts":>6} {"dh_max_m":>9} {"p99_us":>8} {"ret_m":>7} {"vy":>6} {"out":>9}  why']
    ok = bool(result['modes']) and result['done'] and not result['stops']
    for m in result['modes']:
        out = 'tank-only' if m['old'] else str(m['world_out'])
        lines.append(f'{m["mode"]:4} {"PASS" if m["pass"] else "FAIL":6} {m["shifts"]:6d} {m["height_diff"]:9.3f} '
                     f'{m["p99_us"]:8.0f} {m["return_miss"]:7.3f} {m["vy"]:6.3f} {out:>9}  {"; ".join(m["why"])}')
        ok = ok and m['pass']
    if not result['done']:
        lines.append('run not done (no `SWSHIFT done`)')
    for s in result['stops']:
        lines.append(f'stopped: {s}')
    return lines, ok


def main(argv: list[str]) -> int:
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__)
        return 0 if argv else 2
    with open(argv[0], encoding='utf-8', errors='replace') as f:
        rows = this_run(f.read().splitlines())
    if not rows:
        print('no SWSHIFT run in', argv[0])
        return 2
    lines, ok = table(analyze(rows), argv[1] if len(argv) > 1 else '')
    print('\n'.join(lines))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
