"""The streamed blocks' racetrack verdict (src/streamworld.cpp `probe streamworld racetrack`; docs/streamworld-re.md §9.8):
reads one run's SWRUN / SWPROBE / SWDIG / SWDIGPUB / SWREVISIT / SWTANK / SWPUB / MEMORY lines of EDF6VehicleCrew.log
(from its last `SWRUN request queued` on) and prints a PASS / FAIL table.

  python tests/autopilot/streamworld_analyze.py LOG

The run passes when:
  - it logged `SWRUN done`, no `SWRUN stop` / `refused`, and flew at least --dist m (SWRUN flown);
  - ground under the focus all the way: every SWPROBE's ray hit a pool block (pool=1);
  - the ray against the stored surface (SurfaceY: the quantised samples folded as the field folds them) within half a
    quantisation step (SWRUN start's half_step) plus MOST_RAY_SLACK (the float32 ray) at every SWPROBE and SWREVISIT;
  - no sinking through: the player's feet never more than MOST_SINK under the surface under them;
  - the block publishes' frame cost (SWPROBE ms: the worst frame of each 100 ms) p99 <= MOST_P99_MS;
  - every dig (SWDIG of the run's own) made a crater (surf_after under surf_before by at least half its depth), was
    passed over again after its block had been recycled (SWREVISIT recycled=1) and every pass found the same surface
    (within MOST_REVISIT_DRIFT of the first) on the ray;
  - the tank parked by the first crater rests on the surface (SWTANK: its last y within [-MOST_SINK, MOST_TANK_OVER] of
    the surface under it, and still over its last 3 s).
The ray against the base ground (Sample, before quantisation and folding) and the MEMORY lines are reported only.
A crash (a CRASH row) fails it and is reported as its CRASH row and the last STREAMWORLD / SWRUN row before it.
Exit code 0 when it passed, 1 otherwise (2: no SWRUN run in the log).
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import math
import os
import re
import sys

MOST_RAY_SLACK = 0.01      # m: a float32 ray's error at a few km plus the hit's own
MOST_SINK = 0.5            # m under the surface a body's origin may be (its contact)
MOST_TANK_OVER = 5.0       # m: the tank's origin over the ground at rest
MOST_TANK_DRIFT = 0.1      # m: its height change over its last 3 s
MOST_P99_MS = 6.0
MOST_REVISIT_DRIFT = 0.01  # m
DEFAULT_DIST = 50000.0

_FIELD = re.compile(r'(\w+)=(\S+)')
_MEMORY = re.compile(r'MEMORY (.+?): the game (\d+) MB committed \(peak (\d+)\), (\d+) MB in RAM')


def _value(text: str):
    try:
        return int(text)
    except ValueError:
        pass
    try:
        return float(text)
    except ValueError:
        return text


def parse(row: str, tag: str) -> dict | None:
    """The key=value fields of a `tag` line (SWPROBE, SWDIG, ...), or None when the row is not one."""
    at = row.find(tag + ' ')
    if at < 0:
        return None
    return {k: _value(v) for k, v in _FIELD.findall(row[at + len(tag) + 1:])}


def this_run(rows: list[str]) -> list[str]:
    """The rows from the last `SWRUN request queued` on (the log is appended across launches)."""
    starts = [i for i, r in enumerate(rows) if 'SWRUN request queued' in r]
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


def crash(rows: list[str]) -> list[str]:
    """The game's crash in these rows, if it crashed: its CRASH row and the last STREAMWORLD / SWRUN row before it
    (how far the streamed world got). Empty when there is no CRASH row."""
    at = next((i for i, r in enumerate(rows) if 'CRASH ' in r), None)
    if at is None:
        return []
    last = next((r for r in reversed(rows[:at]) if 'STREAMWORLD ' in r or 'SWRUN ' in r), None)
    return [f'crashed: {rows[at].strip()}',
            f'last streamed-world row before it: {last.strip() if last else "(none)"}']


def p99(values: list[float]) -> float:
    """Nearest-rank 99th percentile (nan for none)."""
    if not values:
        return math.nan
    ordered = sorted(values)
    return ordered[max(0, math.ceil(0.99 * len(ordered)) - 1)]


def _finite(v) -> bool:
    return isinstance(v, (int, float)) and math.isfinite(v)


def analyze(rows: list[str], dist: float = DEFAULT_DIST) -> dict:
    start = next((parse(r, 'SWRUN start') for r in rows if 'SWRUN start ' in r), None)
    half = start['half_step'] if start and _finite(start.get('half_step')) else math.nan
    most_ray = half + MOST_RAY_SLACK
    why: list[str] = []
    done = any('SWRUN done' in r for r in rows)
    stops = [r[r.find('SWRUN'):] for r in rows if 'SWRUN stop' in r or 'SWRUN refused' in r or 'SWRUN request refused' in r]
    flown = 0.0
    for r in rows:
        m = re.search(r'SWRUN flown (\d+) m', r)
        if m:
            flown = float(m.group(1))
    probes = [p for p in (parse(r, 'SWPROBE') for r in rows) if p]
    no_ground = [p for p in probes if p.get('pool') != 1 or not _finite(p.get('ray'))]
    ray_miss = [abs(p['ray'] - p['surf']) for p in probes if _finite(p.get('ray')) and _finite(p.get('surf'))]
    ray_sample = [abs(p['ray'] - p['sample']) for p in probes if _finite(p.get('ray')) and _finite(p.get('sample'))]
    sink = [p['player_surf'] - p['player_y'] for p in probes if _finite(p.get('player_y')) and _finite(p.get('player_surf'))]
    ms = [p['ms'] for p in probes if _finite(p.get('ms'))]
    # the run's own digs (a blast's or a `dig` command's SWDIG carries no ray_before)
    digs = {d['seq']: d for d in (parse(r, 'SWDIG') for r in rows) if d and d.get('seq') and 'ray_before' in d}
    visits: dict[int, list[dict]] = {}
    for v in (parse(r, 'SWREVISIT') for r in rows):
        if v:
            visits.setdefault(v['seq'], []).append(v)
    tank = [t for t in (parse(r, 'SWTANK') for r in rows) if t and _finite(t.get('y'))]
    memory = [m.groups() for m in (_MEMORY.search(r) for r in rows) if m]

    if not start:
        why.append('no SWRUN start')
    if not done:
        why.append('run not done (no `SWRUN done`)')
    why += [f'stopped: {s}' for s in stops]
    if flown < dist:
        why.append(f'flown {flown:.0f} m < {dist:.0f} m')
    if not probes:
        why.append('no SWPROBE samples')
    if no_ground:
        p = no_ground[0]
        why.append(f'{len(no_ground)} samples without a pool block under the focus (first at s={p.get("s")} '
                   f'x={p.get("x")} z={p.get("z")})')
    worst_ray = max(ray_miss, default=0.0)
    if not (worst_ray <= most_ray):
        why.append(f'ray against the surface {worst_ray:.4f} m > {most_ray:.4f} m')
    worst_sink = max(sink, default=0.0)
    if worst_sink > MOST_SINK:
        why.append(f'the player {worst_sink:.3f} m under the surface')
    cost = p99(ms)
    if not (cost <= MOST_P99_MS):
        why.append(f'frame p99 {cost:.3f} ms > {MOST_P99_MS} ms')
    if not digs:
        why.append('no dig')
    for seq, d in sorted(digs.items()):
        depth = d.get('depth', 0.0)
        if not (_finite(d.get('surf_before')) and _finite(d.get('surf_after'))
                and d['surf_before'] - d['surf_after'] >= 0.5 * depth):
            why.append(f'dig {seq}: no crater (surf {d.get("surf_before")} -> {d.get("surf_after")}, depth {depth})')
        vs = visits.get(seq, [])
        if not any(v.get('recycled') == 1 for v in vs):
            why.append(f'dig {seq}: never passed again after its block was recycled ({len(vs)} passes)')
        rays = [v['ray'] for v in vs if _finite(v.get('ray')) and v.get('pool') == 1]
        if len(rays) != len(vs):
            why.append(f'dig {seq}: a pass found no pool block under it')
        for v in vs:
            if _finite(v.get('ray')) and _finite(v.get('surf')) and abs(v['ray'] - v['surf']) > most_ray:
                why.append(f'dig {seq} pass {v.get("visit")}: ray {v["ray"]:.4f} vs surface {v["surf"]:.4f}')
        if rays and max(rays) - min(rays) > MOST_REVISIT_DRIFT:
            why.append(f'dig {seq}: the crater moved between passes ({min(rays):.4f}..{max(rays):.4f})')
    if not tank:
        why.append('no SWTANK samples')
    else:
        last = tank[-1]
        over = last['y'] - last['surf'] if _finite(last.get('surf')) else math.nan
        if not (-MOST_SINK <= over <= MOST_TANK_OVER):
            why.append(f'the tank {over:.3f} m over the surface at rest')
        tail = [t['y'] for t in tank if _finite(t.get('t')) and t['t'] >= last.get('t', 0.0) - 3.0]
        if tail and max(tail) - min(tail) > MOST_TANK_DRIFT:
            why.append(f'the tank still moving over its last 3 s ({max(tail) - min(tail):.3f} m)')
    crashed = crash(rows)
    why = crashed + why
    return {'why': why, 'pass': not why, 'crash': crashed, 'samples': len(probes), 'flown': flown, 'ray_surface': worst_ray,
            'ray_sample': max(ray_sample, default=math.nan), 'half': half, 'p99_ms': cost, 'max_ms': max(ms, default=math.nan),
            'digs': len(digs), 'passes': sum(len(v) for v in visits.values()), 'sink': worst_sink, 'memory': memory}


def table(result: dict, label: str = '') -> tuple[list[str], bool]:
    if result.get('crash'):     # nothing measured to the end: the crash and how far it got, not a row of nan
        return [f'STREAMWORLD {label}'.rstrip(), 'FAIL   the game crashed', *result['why']], False
    lines = [f'STREAMWORLD {label}'.rstrip(),
             f'{"result":6} {"samples":>7} {"flown_m":>8} {"ray-surf":>9} {"ray-sample":>10} {"half":>7} {"p99_ms":>7} '
             f'{"max_ms":>7} {"digs":>4} {"passes":>6}',
             f'{"PASS" if result["pass"] else "FAIL":6} {result["samples"]:7d} {result["flown"]:8.0f} '
             f'{result["ray_surface"]:9.4f} {result["ray_sample"]:10.4f} {result["half"]:7.4f} {result["p99_ms"]:7.3f} '
             f'{result["max_ms"]:7.3f} {result["digs"]:4d} {result["passes"]:6d}']
    for when, committed, peak, ram in result['memory']:
        lines.append(f'memory {when}: {committed} MB committed (peak {peak}), {ram} MB in RAM')
    lines += result['why']
    return lines, result['pass']


def main(argv: list[str]) -> int:
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__)
        return 0 if argv else 2
    with open(argv[0], encoding='utf-8', errors='replace') as f:
        rows = this_run(f.read().splitlines())
    if not rows:
        with open(argv[0], encoding='utf-8', errors='replace') as f:
            crashed = crash(f.read().splitlines())
        print('\n'.join(['no SWRUN run in ' + argv[0], *crashed]))
        return 2
    lines, ok = table(analyze(rows))
    print('\n'.join(lines))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
