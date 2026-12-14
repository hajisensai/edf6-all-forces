"""The origin shift probe's verdict (src/streamworld_shift.cpp, docs/streamworld-re.md §9.1): reads the SWSHIFT lines of
one run (EDF6VehicleCrew.log, from its last `SWSHIFT request queued` on) and prints a PASS / FAIL row a mode.

  python tests/autopilot/streamworld_shift_analyze.py LOG [LABEL]

A mode passes when (the thresholds are src/streamworld_shift_logic.h's):
  - every shift of it ran (n `tag=shift` lines, each with its post600) and the run logged `SWSHIFT done`;
  - the tank's height over the ground (tank_h) at every post60 / post600 is within 5 cm of the mode's first pre, and the
    ray under it hit the ground every time;
  - no body was out of the world's bounds at any sample (w0oob / w1oob 0, the tank body's bflags without 0x10);
  - a shift's cost (us: both worlds, the game side, C's rebuild) has p99 <= 4 ms;
  - pingpong (A) only: the tank, after each even count (a -d shift's post600), within 1 cm of the mode's first pre, and
    |vy| <= 0.05 m/s at every post600 (B and C report both without failing on them: the bounds written back are the
    question there).
Exit code 0 when every mode passed, 1 otherwise (2: no SWSHIFT run in the log).
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import math
import re
import sys

MOST_HEIGHT_CHANGE = 0.05
MOST_RETURN_MISS = 0.01
MOST_REST_SPEED = 0.05
MOST_P99_US = 4000.0
OUT_OF_BOUNDS = 0x10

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


def p99(values: list[float]) -> float:
    """Nearest-rank 99th percentile (nan for none)."""
    if not values:
        return math.nan
    ordered = sorted(values)
    return ordered[max(0, math.ceil(0.99 * len(ordered)) - 1)]


def _dist(a, b) -> float:
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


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
                           'height_diff': 0.0, 'no_ground': 0, 'oob': 0, 'bflags_oob': 0, 'return_miss': 0.0,
                           'vy': 0.0, 'samples': 0}
        m = modes[name]
        tag = f['tag']
        if tag == 'shift':
            m['shifts'] += 1
            if isinstance(f.get('us'), (int, float)):
                m['costs'].append(float(f['us']))
            continue
        m['samples'] += 1
        if (f.get('w0oob') or 0) or (f.get('w1oob') or 0):
            m['oob'] += 1
        if isinstance(f.get('bflags'), int) and f['bflags'] & OUT_OF_BOUNDS:
            m['bflags_oob'] += 1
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
        if m['oob'] or m['bflags_oob']:
            why.append(f'out of bounds at {m["oob"]} samples (tank body {m["bflags_oob"]})')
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
             f'{"mode":4} {"result":6} {"shifts":>6} {"dh_max_m":>9} {"p99_us":>8} {"ret_m":>7} {"vy":>6}  why']
    ok = bool(result['modes']) and result['done'] and not result['stops']
    for m in result['modes']:
        lines.append(f'{m["mode"]:4} {"PASS" if m["pass"] else "FAIL":6} {m["shifts"]:6d} {m["height_diff"]:9.3f} '
                     f'{m["p99_us"]:8.0f} {m["return_miss"]:7.3f} {m["vy"]:6.3f}  {"; ".join(m["why"])}')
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
