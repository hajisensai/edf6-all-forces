"""The streamed blocks' racetrack verdict (src/streamworld.cpp `probe streamworld racetrack`; docs/streamworld-re.md §9.8):
reads one run's SWRUN / SWPROBE / SWDIG / SWDIGPUB / SWREVISIT / SWTANK / SWDROP / SWPUB / SWMEM / SWLATE / MEMORY lines of EDF6VehicleCrew.log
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
    the surface under it, and still over its last 3 s), never more than MOST_SINK under it, and its first sample within
    MOST_TANK_SLIDE m (sideways) of where it was placed (the move area's clamp put it 35 m under the ground once);
  - memory, by lap: the hold ended with the memory settled (SWMEM hold settled=1: under 16 MB over 5 s, the game's own
    loading after the first frame done), and from the second lap on (SWMEM lap / flown n >= 2: every block key and slot
    seen once) no lap committed more than MOST_LAP_MB either way. The first lap (each slot's first publish, SWPUB
    first=1 grew=: its one-time cost) is reported, not judged; no base rate is subtracted;
  - the blocks' rigid-body collision: a tank dropped 3 m over the flat airfield first (SWDROP ref=1: its ride height, the
    origin over the ground at rest, within 0.03 m of the same row's on the stock ground), then over a live block's
    flattest spot comes to rest (its path over 0.5 s within 5 mm) at that ride height over the streamed plane there
    (SWDROP ok=1: gap within 0.03 m of expect = ride / cos(slope), plus the plane's misfit; a pool block under it, still
    in that block); the reference and DROPS_BEFORE more before the flight (lap=0, the newest published blocks), one every
    lap flown (lap>=1), no SWDROP fail;
  - warps (SWJUMP, before the flight): the soldier warped JUMPS times onto the window's farthest block not laid stands
    on it: the block live the tick after the warp (laid before the physics step), never more than 0.1 m under where it
    was put, on the ground and within 0.1 m of the streamed surface at the end (ok=1);
  - towed (SWRUN mode tow=1: the player's soldier flown round the track, the foci the game's own): it reached the track's
    start (SWTOW at the start), kept within MOST_TOW_LAG m of the track point (SWPROBE tow_lag, p99) and the camera's eye
    within MOST_CAM m of it (cam: the camera follows the real object), every sample under the soldier itself;
  - a focus's own block live within MOST_LATE_MS of the frame the focus wanted it (SWLATE of the flight and the tank),
    never left behind unlaid (ms=-1).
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
MOST_TANK_SLIDE = 2.0      # m sideways off where the tank was placed at its first sample
MOST_LAP_MB = 32.0         # MB a lap from the second on may commit (either way)
MOST_TOW_LAG = 100.0       # m the towed soldier may trail the track point (p99)
MOST_CAM = 100.0           # m the camera's eye may be off the towed soldier, horizontally
JUMPS = 4                  # warps checked before the flight (src/streamworld.cpp kJumps)
DROPS_BEFORE = 3           # blocks dropped on before the flight (src/streamworld.cpp kDropsBefore)
MOST_LATE_MS = 500.0       # ms from a focus wanting its block to the block being live
DEFAULT_DIST = 50000.0

_FIELD = re.compile(r'(\w+)=(\S+)')
_POOL = re.compile(r'STREAMWORLD map \S+: .*, (\d+) blocks \(\d+ in the ring\)')   # the pool's slots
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
    placed = next((t for t in (parse(r, 'SWTANK found') for r in rows) if t and _finite(t.get('px'))), None)
    mem = [m for m in (parse(r, 'SWMEM') for r in rows) if m]
    hold = next((m for m in mem if m.get('phase') == 'hold'), None)
    pubs = [x for x in (parse(r, 'SWPUB') for r in rows) if x]
    firsts = [x['grew'] for x in pubs if x.get('first') == 1 and _finite(x.get('grew'))]
    again = [x['grew'] for x in pubs if x.get('first') == 0 and _finite(x.get('grew'))]
    fly_mem = [m for m in mem if m.get('phase') in ('lap', 'flown') and _finite(m.get('grew')) and _finite(m.get('secs'))]
    every_drop = [x for x in (parse(r, 'SWDROP') for r in rows if 'SWDROP fail' not in r) if x]
    refs = [x for x in every_drop if x.get('ref') == 1]
    drops = [x for x in every_drop if x.get('ref') != 1]
    jumps = [x for x in (parse(r, 'SWJUMP') for r in rows) if x]
    pool = next((int(m.group(1)) for m in (_POOL.search(r) for r in rows) if m), 0)
    drop_fails = [r[r.find('SWDROP'):] for r in rows if 'SWDROP fail' in r]
    late = [x for x in (parse(r, 'SWLATE') for r in rows) if x and x.get('phase') in ('fly', 'tank')]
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
        under = [t for t in tank if _finite(t.get('surf')) and t['y'] < t['surf'] - MOST_SINK]
        if under:
            u = under[0]
            why.append(f'the tank under the surface from t={u.get("t")} (y {u["y"]:.3f}, surface {u["surf"]:.3f})')
        first = tank[0]
        if placed is None:
            why.append('no SWTANK found row with where it was placed')
        elif _finite(first.get('x')) and _finite(first.get('z')):
            slide = math.hypot(first['x'] - placed['px'], first['z'] - placed['pz'])
            if slide > MOST_TANK_SLIDE:
                why.append(f'the tank {slide:.1f} m sideways off where it was placed at its first sample '
                           f'(placed x={placed["px"]} z={placed["pz"]}, first x={first["x"]} z={first["z"]})')
    fly_grew = sum(m['grew'] for m in fly_mem)
    fly_secs = sum(m['secs'] for m in fly_mem)
    steady = [m for m in fly_mem if isinstance(m.get('n'), int) and m['n'] >= 2]
    worst_lap = max(steady, key=lambda m: abs(m['grew']), default=None)
    if not hold or not fly_mem:
        why.append('no SWMEM hold / flight rows')
    else:
        if hold.get('settled') != 1:
            why.append(f'the memory never settled before the flight (the hold ended at {hold.get("secs")} s with '
                       f'{hold.get("window_mb")} MB over its last {hold.get("window_secs")} s)')
        if not steady:
            why.append('no lap past the first (nothing to judge the memory by)')
        elif abs(worst_lap['grew']) > MOST_LAP_MB:
            why.append(f'lap {worst_lap["n"]} committed {worst_lap["grew"]:.1f} MB ({worst_lap.get("pubs")} publishes) '
                       f'> {MOST_LAP_MB:.0f} MB either way')
    tow = any(re.search(r'SWRUN mode tow=1\b', r) for r in rows)
    lags = [p['tow_lag'] for p in probes if _finite(p.get('tow_lag'))]
    cams = [p['cam'] for p in probes if _finite(p.get('cam'))]
    if tow:
        if not any('SWTOW at the start' in r for r in rows):
            why.append('towed: the soldier never reached the track\'s start')
        if not (p99(lags) <= MOST_TOW_LAG):
            why.append(f'towed: the soldier {p99(lags):.1f} m behind the track point (p99) > {MOST_TOW_LAG:.0f} m')
        if len(cams) < len(probes) or max(cams, default=math.inf) > MOST_CAM:
            why.append(f'towed: the camera {max(cams, default=math.nan):.1f} m off the soldier ({len(cams)} of {len(probes)} '
                       f'samples with a camera) > {MOST_CAM:.0f} m')
    before = [x for x in drops if x.get('lap') == 0]
    lap_drops = {x.get('lap') for x in drops if isinstance(x.get('lap'), int) and x['lap'] >= 1}
    laps_flown = len(fly_mem)
    why += [f'drop: {f}' for f in drop_fails]
    if len(jumps) < JUMPS:
        why.append(f'{len(jumps)} warps checked < {JUMPS}')
    for x in jumps:
        if x.get('ok') != 1:
            why.append(f'warped onto block {x.get("key")} ({x.get("from")} m): live the next tick {x.get("live_next")}, '
                       f'{x.get("drop")} m under where it was put, on the ground {x.get("ground")}, '
                       f'{x.get("y")} against the surface {x.get("surf")}')
    if not refs:
        why.append('no reference drop (SWDROP ref=1: the ride height the others are judged by)')
    for x in refs + drops:
        if x.get('ok') != 1:
            what = 'the reference tank on the airfield' if x in refs else f'a tank dropped on block {x.get("key")} (lap {x.get("lap")})'
            why.append(f'{what} did not rest as expected: gap {x.get("gap")} m, expected {x.get("expect")} m '
                       f'(plane misfit {x.get("resid")}), still {x.get("still")} (moved {x.get("moved")} m), '
                       f'collision under it {x.get("ray_gap")} m, pool {x.get("pool")}')
    if len(before) < DROPS_BEFORE:
        why.append(f'{len(before)} drops before the flight < {DROPS_BEFORE}')
    if len(lap_drops) < laps_flown:
        why.append(f'drops in {len(lap_drops)} laps of {laps_flown} flown')
    left = [x for x in late if x.get('left') == 1]
    late_ms = [x['ms'] for x in late if _finite(x.get('ms')) and x['ms'] >= 0]
    worst_late = max(late_ms, default=0.0)
    if left:
        why.append(f'{len(left)} focus blocks left behind before they were laid (first {left[0].get("key")})')
    if worst_late > MOST_LATE_MS:
        why.append(f'a focus\'s block live {worst_late:.0f} ms after the focus wanted it > {MOST_LATE_MS:.0f} ms')
    crashed = crash(rows)
    why = crashed + why
    return {'why': why, 'pass': not why, 'crash': crashed, 'samples': len(probes), 'flown': flown, 'ray_surface': worst_ray,
            'ray_sample': max(ray_sample, default=math.nan), 'half': half, 'p99_ms': cost, 'max_ms': max(ms, default=math.nan),
            'digs': len(digs), 'passes': sum(len(v) for v in visits.values()), 'sink': worst_sink, 'memory': memory,
            'fly_mb': fly_grew, 'fly_secs': fly_secs, 'late_ms': worst_late,
            'settle_secs': hold.get('secs') if hold else math.nan, 'worst_lap_mb': worst_lap['grew'] if worst_lap else math.nan,
            'tow': tow, 'tow_lag': p99(lags), 'cam': max(cams, default=math.nan),
            'first_pubs': firsts, 'again_pubs': again, 'pool': pool, 'drops': len(drops), 'jumps': len(jumps),
            'jump_drop': max((x['drop'] for x in jumps if _finite(x.get('drop'))), default=math.nan),
            'ride': refs[0].get('gap', math.nan) if refs else math.nan,
            'drop_off': max((abs(x['gap'] - x['expect']) for x in drops if _finite(x.get('gap')) and _finite(x.get('expect'))),
                            default=math.nan),
            'seam': max((abs(x['gap'] - x['ray_gap']) for x in refs + drops if _finite(x.get('gap')) and _finite(x.get('ray_gap'))),
                        default=math.nan),
            'laps': [(m.get('n'), m.get('grew'), m.get('pubs')) for m in fly_mem]}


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
    if result.get('laps'):
        lines.append(f'memory the flight: {result["fly_mb"]:.0f} MB in {result["fly_secs"]:.0f} s after {result["settle_secs"]} s '
                     f'to settle; from the second lap at most {result["worst_lap_mb"]:.1f} MB a lap; by lap (n, MB, publishes): '
                     + ' '.join(f'({n},{g:.0f},{p})' for n, g, p in result['laps']))
    if result.get('first_pubs') or result.get('again_pubs'):
        f, a = result['first_pubs'], result['again_pubs']
        lines.append(f'memory a publish: a slot\'s first {sum(f) / len(f) if f else math.nan:.2f} MB ({len(f)} slots, '
                     f'{sum(f):.1f} MB), a re-publish {sum(a) / len(a) if a else math.nan:.2f} MB ({len(a)})')
        mean = sum(f) / len(f) if f else math.nan
        lines.append(f'the streamed blocks\' own resident memory: {result.get("pool", 0)} slots x {mean:.2f} MB = '
                     f'{result.get("pool", 0) * mean:.1f} MB (the mean measured at a slot\'s first publish, {len(f)} measured)')
    if result.get('tow'):
        lines.append(f'towed: the soldier {result["tow_lag"]:.1f} m behind the track point (p99), the camera at most '
                     f'{result["cam"]:.1f} m off it')
    if result.get('drops'):
        lines.append(f'rigid-body drops: {result["drops"]}, the ride height on the airfield {result["ride"]:.4f} m, at rest at most '
                     f'{result["drop_off"]:.4f} m off ride / cos(slope), the origin over the collision at most '
                     f'{result["seam"]:.4f} m off its gap over the height field')
    if result.get('jumps'):
        lines.append(f'warps: {result["jumps"]}, at most {result["jump_drop"]:.4f} m under where the soldier was put')
    lines.append(f'a focus\'s block late at most {result.get("late_ms", 0.0):.1f} ms')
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
