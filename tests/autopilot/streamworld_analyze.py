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
  - memory, by lap: the hold ended with the memory settled (SWMEM hold settled=1: under 8 MB over 15 s, and at least
    LEAST_HOLD_SECS held: the game's own loading after the first frame done). From the second lap on (SWMEM lap / flown
    n >= 2: every block key and slot seen once) the laps' committed memory, robust to a one-time step of the game's own
    (2026-12-14 seventh run: +63 MB in one 159 ms frame, no publish within a second): their median within
    MOST_LAP_MEDIAN_MB, their sum less the largest lap within MOST_LAP_MB, and the largest lap's own publishes (the sum of
    its SWPUB grew) within MOST_LAP_MB, either way. The largest lap is reported against its publishes x the measured
    re-publish cost, with the largest single step of the committed memory over the flight: when, how much, whether a
    publish was within a second of it and which modules logged there. The first lap (each slot's first publish, SWPUB
    first=1 grew=: its one-time cost) is reported, not judged; no base rate is subtracted;
  - the blocks' rigid-body collision: a tank dropped 3 m over the flat airfield first (SWDROP ref=1: its ride height, the
    origin over the ground at rest, within 0.03 m of the same row's on the stock ground), then over a live block's
    flattest spot comes to rest (its path over 0.5 s within 5 mm) at that ride height over the streamed plane there
    (SWDROP ok=1: gap within 0.03 m of expect = ride / cos(slope), plus the plane's misfit; a pool block under it, still
    in that block); the reference's ride height is this run's own, only bounded to [RIDE_LO, RIDE_HI]. A tank not still in
    time that only turns on the spot, as an empty one does, is judged the same (still=0 turning=1: one point of its hull,
    1.05 m ahead, stayed within 5 mm over 10 s: src/streamworld_turn_logic.h); one that goes anywhere is not judged but dropped
    again (SWDROP retry, reported); the reference and DROPS_BEFORE more before the
    flight (lap=0, the newest published blocks), one every lap flown (lap>=1), no SWDROP fail;
  - warps (SWJUMP, before the flight): the soldier warped JUMPS times onto the window's farthest block not laid stands
    on it: the block live the tick after the warp (laid before the physics step), never more than 0.1 m under where it
    was put, on the ground and within 0.1 m of the streamed surface at the end (ok=1);
  - a shell past the window (SWFAR, after the warps, before the flight): a shot lobbed 5 km out was taken over and its
    crater is the host's event in the edit table at its landing point, the ground there lowered, the block's build there
    too, the block outside the window (SWFAR done ok=1), no SWFAR fail;
  - towed (SWRUN mode tow=1: the player's soldier flown round the track, the foci the game's own): it reached the track's
    start (SWTOW at the start) and kept with the track point: its distance behind it (SWPROBE tow_lag) at most the track
    the probe advanced since the warp before last (lead: the position read may be that warp's) plus MOST_TOW_SLIP (p99),
    and the camera's eye within MOST_CAM m plus a tick's travel (speed x tick_ms, the longest tick round the sample) of
    it (cam: the camera follows the real object), every sample under the soldier itself. Both offsets scale with the
    frame time (a 289 ms frame put the camera 74 m off at 400 m/s), so they are judged against the ticks, the raw p99 /
    worst reported;
  - a focus's own block live within MOST_LATE_MS of the frame the focus wanted it (SWLATE of the flight and the tank),
    never left behind unlaid (ms=-1).
The ray against the base ground (Sample, before quantisation and folding) and the MEMORY lines are reported only.
A crash (a CRASH row) fails it and is reported as its CRASH row and the last STREAMWORLD / SWRUN row before it.
Exit code 0 when it passed, 1 otherwise (2: no SWRUN run in the log).
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import launch_log  # noqa: E402
import math
import re
import sys

MOST_RAY_SLACK = 0.01      # m: a float32 ray's error at a few km plus the hit's own
MOST_SINK = 0.5            # m under the surface a body's origin may be (its contact)
MOST_OBJECT_OFF = 1.0        # m from a body's box to the object standing in it (SWOVER object_box)
MOST_TANK_OVER = 5.0       # m: the tank's origin over the ground at rest
MOST_TANK_DRIFT = 0.1      # m: its height change over its last 3 s
MOST_P99_MS = 6.0
MOST_REVISIT_DRIFT = 0.01  # m
MOST_TANK_SLIDE = 2.0      # m sideways off where the tank was placed at its first sample
MOST_LAP_MB = 32.0         # MB: the laps from the second on less the largest, and the largest's own publishes (either way)
MOST_LAP_MEDIAN_MB = 8.0   # MB: the median lap from the second on (either way)
LEAST_HOLD_SECS = 30.0     # s held before the flight at least (src/streamworld.cpp kLeastHoldMs)
STEP_NEAR_SECS = 1.0       # s round the largest memory step a publish / another module's row counts as there
RIDE_LO, RIDE_HI = 0.12, 0.17   # m: the reference tank's ride height on flat streamed ground (src/streamworld.cpp)
MOST_TOW_SLIP = 10.0       # m the towed soldier may trail the track point past the probe's lead (p99)
MOST_VIEW_WAIT = 5     # samples at the track's start without a camera: two views have to be drawn after the warp there
MOST_CAM = 30.0            # m the camera's eye may be off the towed soldier, horizontally, past a tick's travel
JUMPS = 4                  # warps checked before the flight (src/streamworld.cpp kJumps)
DROPS_BEFORE = 3           # blocks dropped on before the flight (src/streamworld.cpp kDropsBefore)
MOST_LATE_MS = 500.0       # ms from a focus wanting its block to the block being live
DEFAULT_DIST = 50000.0

_FIELD = re.compile(r'(\w+)=(\S*[^\s:])')   # a colon behind a value is the sentence's, not the value's
_POOL = re.compile(r'STREAMWORLD map \S+: .*, (\d+) blocks \(\d+ in the ring\)')   # the pool's slots
_MEMORY = re.compile(r'MEMORY (.+?): the game (\d+) MB committed \(peak (\d+)\), (\d+) MB in RAM')
_STAMP = re.compile(r'^\[?(\d+):(\d+):(\d+(?:\.\d+)?)\]?\s+(\S+)')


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


# This launch's rows of the rotating log (tests/autopilot/launch_log.py): log_size marks it before the launch,
# rows_since / read_launch / launch_rows read from the mark on across .log.1 / .log.2 (the last two also say when
# rows were lost).
log_size = launch_log.mark
rows_since = launch_log.rows_since
read_launch = launch_log.read
launch_rows = launch_log.launch_rows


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


def _stamp(row: str) -> tuple[float, str]:
    """The row's time of day in s (nan without one) and its first word (the module's tag)."""
    m = _STAMP.match(row)
    if not m:
        return math.nan, ''
    return int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3)), m.group(4)


def median(values: list[float]) -> float:
    if not values:
        return math.nan
    o = sorted(values)
    n = len(o)
    return o[n // 2] if n % 2 else 0.5 * (o[n // 2 - 1] + o[n // 2])


def lap_publishes(rows: list[str]) -> dict[int, float]:
    """The publishes' own committed MB (SWPUB grew) by lap: those after the flight's first sample and before SWMEM lap n
    are lap n's."""
    out: dict[int, float] = {}
    n = 0
    flying = False
    for r in rows:
        if 'SWPROBE ' in r:
            flying = True
        elif 'SWMEM ' in r:
            m = parse(r, 'SWMEM')
            if m and m.get('phase') in ('lap', 'flown') and isinstance(m.get('n'), int):
                n = m['n']
        elif flying and 'SWPUB ' in r:
            x = parse(r, 'SWPUB')
            if x and _finite(x.get('grew')):
                out[n + 1] = out.get(n + 1, 0.0) + x['grew']
    return out


def largest_step(rows: list[str]) -> dict | None:
    """The largest change of the committed memory between two consecutive SWPROBE / SWPUB rows of the flight: when, how
    much, whether a publish was within STEP_NEAR_SECS of it, the other modules' tags there."""
    flying = False
    prev = None
    best = None
    for i, r in enumerate(rows):
        if 'SWPROBE ' in r:
            flying = True
        if flying and ('phase=flown' in r or 'SWRUN flown' in r or 'SWRUN done' in r):
            break
        if not flying or ('SWPROBE ' not in r and 'SWPUB ' not in r):
            continue
        m = re.search(r'\bcommit=(\d+(?:\.\d+)?)', r)
        if not m or float(m.group(1)) <= 0.0:
            continue
        c = float(m.group(1))
        if prev is not None and (best is None or abs(c - prev[1]) > abs(best['mb'])):
            best = {'mb': c - prev[1], 'at': i, 'from': prev[0]}
        prev = (i, c)
    if best is None:
        return None
    t, _ = _stamp(rows[best['at']])
    best['when'] = rows[best['at']][:rows[best['at']].find(']') + 1] if rows[best['at']].startswith('[') else ''
    near_pub = False
    tags: list[str] = []
    for r in rows[max(0, best['from'] - 400):best['at'] + 400]:
        u, tag = _stamp(r)
        if not (_finite(t) and _finite(u) and abs(u - t) <= STEP_NEAR_SECS):
            continue
        if 'SWPUB ' in r:
            x = parse(r, 'SWPUB')
            near_pub = near_pub or bool(x and _finite(x.get('grew')) and abs(x['grew']) >= 0.5 * abs(best['mb']))
        elif tag and not tag.startswith('SW') and tag not in tags:
            tags.append(tag)
    best['publish'] = near_pub
    best['tags'] = tags
    return best


def standing_on(x: dict) -> bool:
    """A place's row whose ray from the sky, or whose body, is over the drawn ground: a roof or a tree there."""
    at = x['ray'] if 'ray' in x else x.get('y')
    return _finite(at) and _finite(x.get('surf')) and at >= x['surf'] - MOST_SINK


MOST_ROOT_OFF = 0.5     # m a tree's root may be off the ground under it (the game plants them 5 cm in; the slope within the trunk)
MOST_ROOT_ASIDE = 2.0   # m between where the ray met a trunk and its root


def map_tree(x: dict) -> bool:
    """An SWOVER row whose body is a tree of the map's own: the game's table of what the ground piece grew owns the body, and it is
    rooted in the ground under it, there."""
    return (x.get('grown') == 'tree' and all(_finite(x.get(k)) for k in ('root_x', 'root_y', 'root_z', 'under')) and
            abs(x['root_y'] - x['under']) <= MOST_ROOT_OFF and math.hypot(x['root_x'] - x['x'], x['root_z'] - x['z']) <= MOST_ROOT_ASIDE)


def may_stand(p: dict, x: dict, place: bool) -> bool:
    """Whether what a sample's ray met over the streamed ground (`x`, its SWOVER row) has business there. A real place: its buildings and
    woods, never a plant of the base map it runs on (they stand at the test range's heights). Open ground: a tree of the map's, or a
    body that moves with its object in it."""
    if place:
        return standing_on(p) and x.get('grown') in (None, 'none')
    return map_tree(x) or (x.get('fixed') == 0 and x.get('object') not in (None, 0, '0x0') and _finite(x.get('object_box'))
                           and x['object_box'] <= MOST_OBJECT_OFF)


def analyze(rows: list[str], dist: float = DEFAULT_DIST, place: bool = False) -> dict:
    """`place`: a real place's ground, with buildings and woods on it. A ray may end on a roof and a tank come down on a tree there:
    what is over the ground is counted, not judged; under it, or with nothing under it, fails as everywhere."""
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
    # A sample whose ray met something else first (its SWOVER row, right after it: the body, and the rays' next hits under it): what the
    # ray met is listed, and the ground is judged by the hit under it, by the same rule. No row, or no block under it: no ground.
    # What it met must be something that may stand there (`may_stand`): any other is ground or a wall left where none is drawn.
    standing, stray = [], []
    for i, r in enumerate(rows):
        p = parse(r, 'SWPROBE')
        x = parse(rows[i + 1], 'SWOVER') if p and p.get('pool') == 0 and i + 1 < len(rows) else None
        if x and x.get('slot') == -1 and x.get('under_pool') == 1 and _finite(x.get('under')) and (x.get('x'), x.get('z')) == (p.get('x'), p.get('z')):
            standing.append((p, x))
            if not may_stand(p, x, place):
                stray.append(x)
    for p, x in standing:
        for q in probes:
            if (q.get('t'), q.get('s')) == (p.get('t'), p.get('s')):
                q['ray'], q['pool'] = x['under'], 1
    roofs = [p for p in probes if place and p.get('pool') == 0 and standing_on(p)]
    ground = [p for p in probes if p not in roofs]
    no_ground = [p for p in ground if p.get('pool') != 1 or not _finite(p.get('ray'))]
    ray_miss = [abs(p['ray'] - p['surf']) for p in ground if _finite(p.get('ray')) and _finite(p.get('surf'))]
    ray_sample = [abs(p['ray'] - p['sample']) for p in ground if _finite(p.get('ray')) and _finite(p.get('sample'))]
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
    every_drop = [x for x in (parse(r, 'SWDROP') for r in rows if 'SWDROP fail' not in r and 'SWDROP retry' not in r) if x]
    retries = [r[r.find('SWDROP'):] for r in rows if 'SWDROP retry' in r]
    far = [x for x in (parse(r, 'SWFAR done') for r in rows) if x]
    far_fails = [r[r.find('SWFAR'):] for r in rows if 'SWFAR fail' in r or 'SWFAR refused' in r]
    refs = [x for x in every_drop if x.get('ref') == 1]
    drops = [x for x in every_drop if x.get('ref') != 1]
    jumps = [x for x in (parse(r, 'SWJUMP') for r in rows) if x]
    pool = next((int(m.group(1)) for m in (_POOL.search(r) for r in rows) if m), 0)
    drop_fails = [r[r.find('SWDROP'):] for r in rows if 'SWDROP fail' in r and not (place and 'never at rest' in r)]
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
    if stray:
        x = stray[0]
        why.append(f'{len(stray)} samples met something over the ground that has no business there (first body {x.get("body")} at '
                   f'x={x.get("x")} z={x.get("z")} top={x.get("top")}: fixed={x.get("fixed")} object={x.get("object")} '
                   f'object_box={x.get("object_box")} grown={x.get("grown")} root_y={x.get("root_y")} under={x.get("under")})')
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
        seen = visits.get(seq, [])
        vs = [v for v in seen if not (place and v.get('pool') == 0 and standing_on(v))]
        if not any(v.get('recycled') == 1 for v in seen):
            # its block kept all run (something stood in it): the run did not cover a crater laid again from the table
            why.append(f'dig {seq}: never passed again after its block was recycled ({len(vs)} passes; not covered: '
                       f'its block was {"live" if d.get("live") == 1 else "laid"} at the dig and never recycled after)')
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
        if not (-MOST_SINK <= over) or not (place or over <= MOST_TANK_OVER):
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
    by_lap = lap_publishes(rows)
    again_mean = sum(again) / len(again) if again else math.nan
    lap_median = median([abs(m['grew']) for m in steady])
    rest_mb = sum(m['grew'] for m in steady) - (worst_lap['grew'] if worst_lap else 0.0)
    worst_pub_mb = by_lap.get(worst_lap['n'], 0.0) if worst_lap else math.nan
    step = largest_step(rows)
    if not hold or not fly_mem:
        why.append('no SWMEM hold / flight rows')
    else:
        if hold.get('settled') != 1:
            why.append(f'the memory never settled before the flight (the hold ended at {hold.get("secs")} s with '
                       f'{hold.get("window_mb")} MB over its last {hold.get("window_secs")} s)')
        elif not (_finite(hold.get('secs')) and hold['secs'] >= LEAST_HOLD_SECS):
            why.append(f'the hold ended after {hold.get("secs")} s < {LEAST_HOLD_SECS:.0f} s')
        if not steady:
            why.append('no lap past the first (nothing to judge the memory by)')
        else:
            if lap_median > MOST_LAP_MEDIAN_MB:
                why.append(f'the laps from the second committed {lap_median:.1f} MB a lap (median) > {MOST_LAP_MEDIAN_MB:.0f} MB')
            if abs(rest_mb) > MOST_LAP_MB:
                why.append(f'the laps from the second less the largest committed {rest_mb:.1f} MB > {MOST_LAP_MB:.0f} MB either way')
            if abs(worst_pub_mb) > MOST_LAP_MB:
                why.append(f'lap {worst_lap["n"]}\'s publishes themselves committed {worst_pub_mb:.1f} MB > {MOST_LAP_MB:.0f} MB '
                           f'either way')
    tow = any(re.search(r'SWRUN mode tow=1\b', r) for r in rows)
    speed = start['speed'] if start and _finite(start.get('speed')) else math.nan
    lags = [p['tow_lag'] for p in probes if _finite(p.get('tow_lag'))]
    slips = [p['tow_lag'] - p['lead'] for p in probes if _finite(p.get('tow_lag')) and _finite(p.get('lead'))]
    cams = [p['cam'] for p in probes if _finite(p.get('cam'))]
    # the camera past a tick's travel (the longest tick round the sample)
    cam_over = [p['cam'] - speed * p['tick_ms'] * 0.001 for p in probes if _finite(p.get('cam')) and _finite(p.get('tick_ms'))]
    worst_tick = max((p['tick_ms'] for p in probes if _finite(p.get('tick_ms'))), default=math.nan)
    if tow:
        if not any('SWTOW at the start' in r for r in rows):
            why.append('towed: the soldier never reached the track\'s start')
        if len(slips) < len(probes) or not (p99(slips) <= MOST_TOW_SLIP):
            why.append(f'towed: the soldier {p99(slips):.1f} m behind the track point past the probe\'s lead (p99; '
                       f'{len(slips)} of {len(probes)} samples with both) > {MOST_TOW_SLIP:.0f} m')
        # The first samples may come before a view was drawn at the track's start (the plugin says no camera then: nothing to compare).
        waited = next((i for i, p in enumerate(probes) if _finite(p.get('cam'))), len(probes))
        without = sum(1 for p in probes[waited:] if not (_finite(p.get('cam')) and _finite(p.get('tick_ms'))))
        far_off = sum(1 for c in cam_over if c > MOST_CAM)
        if not cam_over or waited > MOST_VIEW_WAIT or without:
            why.append(f'towed: no camera to compare in the first {waited} samples (at most {MOST_VIEW_WAIT}) and in {without} of the {len(probes) - waited} after')
        if far_off:
            why.append(f'towed: the camera off the soldier past a tick\'s travel by over {MOST_CAM:.0f} m in {far_off} of {len(cam_over)} samples, '
                       f'{max(cam_over):.1f} m at the most')
    before = [x for x in drops if x.get('lap') == 0]
    lap_drops = {x.get('lap') for x in drops if isinstance(x.get('lap'), int) and x['lap'] >= 1}
    laps_flown = len(fly_mem)
    why += [f'drop: {f}' for f in drop_fails]
    if len(jumps) < JUMPS:
        why.append(f'{len(jumps)} warps checked < {JUMPS}')
    for x in jumps:
        if x.get('ok') != 1 and not (place and x.get('live_next') == 1 and x.get('ground') == 1 and standing_on(x)):
            why.append(f'warped onto block {x.get("key")} ({x.get("from")} m): live the next tick {x.get("live_next")}, '
                       f'{x.get("drop")} m under where it was put, on the ground {x.get("ground")}, '
                       f'{x.get("y")} against the surface {x.get("surf")}')
    if not refs:
        why.append('no reference drop (SWDROP ref=1: the ride height the others are judged by)')
    for x in refs:
        if not place and not (_finite(x.get('gap')) and RIDE_LO - x.get('resid', 0.0) <= x['gap'] <= RIDE_HI + x.get('resid', 0.0)):
            why.append(f'the reference ride height {x.get("gap")} m outside [{RIDE_LO}, {RIDE_HI}] m')
    for x in refs + drops:
        moving = x.get('still') != 1 and x.get('turning') != 1
        if (x.get('ok') != 1 or moving) and not (place and standing_on(x)):
            what = 'the reference tank on the airfield' if x in refs else f'a tank dropped on block {x.get("key")} (lap {x.get("lap")})'
            expect = f'{RIDE_LO}..{RIDE_HI}' if x in refs else x.get('expect')
            why.append(f'{what} did not rest as expected: gap {x.get("gap")} m, expected {expect} m '
                       f'(plane misfit {x.get("resid")}), still {x.get("still")} (moved {x.get("moved")} m), '
                       f'turning on the spot {x.get("turning")} (the point it turns round {x.get("pivot_off")} m off), '
                       f'collision under it {x.get("ray_gap")} m, pool {x.get("pool")}')
    if len(before) < DROPS_BEFORE:
        why.append(f'{len(before)} drops before the flight < {DROPS_BEFORE}')
    if len(lap_drops) < laps_flown and not place:
        why.append(f'drops in {len(lap_drops)} laps of {laps_flown} flown')
    why += [f'far shot: {f}' for f in far_fails]
    if not far:
        why.append('no shell past the window judged (SWFAR done)')
    for x in far:
        if x.get('ok') != 1:
            why.append(f'the shell past the window: crater seq {x.get("seq")} at ({x.get("x")}, {x.get("z")}) block {x.get("key")} '
                       f'in the window {x.get("in_window")}, ground {x.get("before")} -> {x.get("after")} (depth {x.get("depth")}), '
                       f'its build {x.get("q_before")} -> {x.get("q_after")}, dug {x.get("late_ms")} ms late in a '
                       f'{x.get("frame_ms")} ms frame')
    left = [x for x in late if x.get('left') == 1]
    late_ms = [x['ms'] for x in late if _finite(x.get('ms')) and x['ms'] >= 0]
    worst_late = max(late_ms, default=0.0)
    if left:
        why.append(f'{len(left)} focus blocks left behind before they were laid (first {left[0].get("key")})')
    if worst_late > MOST_LATE_MS:
        why.append(f'a focus\'s block live {worst_late:.0f} ms after the focus wanted it > {MOST_LATE_MS:.0f} ms')
    crashed = crash(rows)
    why = crashed + why
    return {'why': why, 'pass': not why, 'over': [x for _, x in standing], 'roofs': len(roofs), 'crash': crashed, 'samples': len(probes), 'flown': flown, 'ray_surface': worst_ray,
            'ray_sample': max(ray_sample, default=math.nan), 'half': half, 'p99_ms': cost, 'max_ms': max(ms, default=math.nan),
            'digs': len(digs), 'passes': sum(len(v) for v in visits.values()), 'sink': worst_sink, 'memory': memory,
            'fly_mb': fly_grew, 'fly_secs': fly_secs, 'late_ms': worst_late,
            'settle_secs': hold.get('secs') if hold else math.nan, 'worst_lap_mb': worst_lap['grew'] if worst_lap else math.nan,
            'worst_lap': worst_lap.get('n') if worst_lap else None, 'worst_lap_pubs': worst_lap.get('pubs') if worst_lap else None,
            'worst_lap_pub_mb': worst_pub_mb, 'again_mean': again_mean, 'lap_median_mb': lap_median, 'rest_mb': rest_mb,
            'step': step, 'retries': retries, 'turning': [x['pivot_off'] for x in refs + drops if x.get('turning') == 1], 'far': far,
            'tow': tow, 'tow_lag': p99(lags), 'tow_slip': p99(slips), 'cam': max(cams, default=math.nan),
            'cam_over': max(cam_over, default=math.nan), 'worst_tick_ms': worst_tick,
            'first_pubs': firsts, 'again_pubs': again, 'pool': pool, 'drops': len(drops), 'jumps': len(jumps),
            'jump_drop': max((x['drop'] for x in jumps if _finite(x.get('drop'))), default=math.nan),
            'ride': refs[0].get('gap', math.nan) if refs else math.nan,
            'drop_off': max((abs(x['gap'] - x['expect']) for x in drops if _finite(x.get('gap')) and _finite(x.get('expect'))),
                            default=math.nan),
            'seam': max((abs(x['gap'] - x['ray_gap']) for x in refs + drops if _finite(x.get('gap')) and _finite(x.get('ray_gap'))),
                        default=math.nan),
            'laps': [(m.get('n'), m.get('grew'), m.get('pubs')) for m in fly_mem]}


PLACE_HALF = 20580.0           # m: src/bigworld_logic.h kPlaceHalf
PLACE_TOP = 32768.0         # m: ...and how high its physics world goes


def packs_left(rows: list[str]) -> list[str]:
    """The map packs a mission left open: a scene's end lets every one go (src/map_packs.cpp SceneOver; the game calls it several times on
    the way out, so the last count before the next mission asks for its own), else each place played keeps its buildings' in memory for good."""
    out, left = [], None
    for r in [*rows, 'MAPPACK request']:
        if (m := re.search(r'MAPPACK scene over: closed=\d+ still_open=(\d+)', r)):
            left = int(m[1])
        elif 'MAPPACK request' in r:
            if left:
                out.append(f'{left} map packs were still open when the mission was over (MAPPACK scene over: <pack> still open)')
            left = None
    return out


def packs_unsaid(launch: list[str]) -> list[str]:
    """The scenes of a whole launch that asked for map packs and ended without a word of them (map_packs.cpp SceneOver says one for every
    scene that asked, closed or not): what was left open in them nobody knows. A mission begun again releases no resource group and may
    load its map anew: the same map named again with no scene over between is the same scene. The scene the game was shut down in has no end of its own: map_packs.cpp GameOver says that."""
    out, asked, scene = [], 0, 'the launch'
    for r in launch:
        if 'MAPPACK request name=' in r:
            asked += 1
        elif re.search(r'MAPPACK scene over: closed=\d+ still_open=\d+', r):
            asked = 0
        elif 'STREAMWORLD scene over:' in r or ((m := re.search(r'STREAMWORLD map (\w+):', r)) and m[1] != scene):
            if asked:
                out.append(f'{scene}: {asked} map packs asked for and no word of them at its end (no MAPPACK scene over: closed= still_open=)')
            asked = 0
        elif 'MAPPACK game over:' in r:
            asked = 0
        if (m := re.search(r'STREAMWORLD map (\w+):', r)):
            scene = m[1]
    if asked:
        out.append(f'{scene}: {asked} map packs asked for, and the rows end with no word of them (no MAPPACK scene over, no MAPPACK game over)')
    return out


def place_problems(launch: list[str], place: str) -> list[str]:
    """What this launch's rows (the whole launch's: the load comes before the run) do not show of a real place's load."""
    name = 'AF_PLACE_' + place.upper()
    wants = ((f"STREAMWORLD place {name}: the script's PreloadMap is given ", 'the script\'s PreloadMap was not redirected to its base map'),
             (f"STREAMWORLD place {name}: the script's Map is given ", 'the script\'s Map was not redirected to its base map'),
             (f'STREAMWORLD place {place}: site ', 'its heights were not read'),
             (f"STREAMWORLD place {name}: its base map's own plants are left out", 'the test range\'s trees and grass were grown on it'),
             (f'STREAMWORLD live on {name}:', 'the streamed ground never went live on it'),
             *((f'STREAMWORLD far tile {n}: corner (', f'far tile {n} was never drawn') for n in range(5)),
             (f'SWPROP place {name}: ', 'its buildings\' and woods\' files were not checked'),
             (f'SWPROP table {name} templates=', 'its buildings and woods were not read'),
             ('SWPROP ready block=', 'no block of its buildings and woods was ever laid out'))
    out = [f'{name}: {why}' for text, why in wants if not any(text in r for r in launch)]
    # The size the worlds themselves have: changed for it, or the last mission's already.
    stood = [p for p in (parse(r, 'BIGWORLD standing') for r in launch if 'BIGWORLD standing half=' in r) if p]
    if not stood:
        out.append(f'{name}: the physics world\'s own size was never read back (BIGWORLD standing)')
    elif (stood[-1].get('half'), stood[-1].get('top')) != (PLACE_HALF, PLACE_TOP):
        out.append(f'{name}: the physics world is +-{stood[-1].get("half")} m, up to {stood[-1].get("top")}, not +-{PLACE_HALF:.0f}, up to {PLACE_TOP:.0f}')
    out += packs_left(launch)
    bad = ('STREAMWORLD refused', 'umbra box is not finite', 'is in no open pack nor the map', 'no props (install All Forces again)')
    lost = [r for r in launch if 'SWPROP ready block=' in r and ' failed=0 ' not in r]
    return out + [r.partition(' ')[2] for r in launch if any(b in r for b in bad)] + [r.partition(' ')[2] for r in lost]


FIGHT = re.compile(r'SWBATTLE complete=(\d) players=(\d+) blocks=\d+ player=\((-?\d+),(-?\d+)\) allies=(\d+) hp=[\d.]+ enemies=(\d+)')


# Back within a second, what stood round the player stands: 200 ms are 12 frames at 60 a second, in which the build worker (32 a frame)
# makes some 380 singles again, a quarter of a city's within 500 m; all of it anew took 46 frames (750 ms, the run of 2026-12-23).
MOST_RETURN_MS = 200


HELD_MS = 3000   # streamworld_props_logic.h kHoldMs: what stood round a player back within it never went
LEAST_NUDGE_M = 0.5


def return_problems(rows: list[str]) -> list[str]:
    """How long the player stood without a building, or a building's collision: after `SWBATTLE return`, long enough away that all of it
    had gone, within 60 m, and whether it could move in the first second; after `SWBATTLE quick back`, within the near radius."""
    where = [next((i for i, r in enumerate(rows) if f'SWBATTLE {w} to (' in r), None) for w in ('return', 'quick out', 'quick back')]
    over = next((i for i, r in enumerate(rows) if 'SWBATTLE over' in r), None)
    if where[0] is None or None in where[1:]:
        return ['the player never went out and right back (SWBATTLE return / quick out / quick back)']
    seen = [(i, p) for i, r in enumerate(rows) if (p := parse(r, 'SWPROP return'))]
    long = next((p for i, p in seen if where[0] <= i < where[1] and p.get('away_ms', 0) > HELD_MS), None)
    quick = next((p for i, p in seen if i > where[2] and p.get('away_ms', HELD_MS + 1) <= HELD_MS), None)
    out = [] if over is not None and over > where[2] else ['the probe did not go all its ways (no SWBATTLE over): the run was taken away before its end']
    if long is None:
        out.append('after the long way back nothing said of what stands round the player (no SWPROP return)')
    elif not long.get('close', 0):
        out.append('the long way back came to a place with no building within 60 m (close=0)')
    else:   # close_ms: the last time one within 60 m had no collision; whole: all within the near radius back before the probe gave up
        if not long.get('close_ms', MOST_RETURN_MS + 1) <= MOST_RETURN_MS:
            out.append(f'{long.get("away_ms")} ms away and back: of the {long["close"]} buildings within 60 m some had no collision for {long.get("close_ms")} ms > '
                       f'{MOST_RETURN_MS}')
        if not long.get('whole'):
            out.append(f'{long.get("away_ms")} ms away and back: of the {long.get("near")} buildings within the near radius not all stood again: the last missing one was '
                       f'seen at {long.get("missing_ms")} ms, up to {long.get("held")} were kept back for somebody in their place, still at {long.get("held_ms")} ms')
    nudge = next((p for r in rows[where[0]:where[1]] if (p := parse(r, 'SWBATTLE nudge'))), None)
    if nudge is None:
        out.append('whether the player could move after it is not said (no SWBATTLE nudge)')
    elif not nudge.get('walked'):
        out.append(f'whether the player could move after it is not known: the probe\'s walk never reached the soldier ({nudge.get("walked")} of {nudge.get("ticks")} ticks)')
    elif not nudge.get('moved', 0.0) >= LEAST_NUDGE_M:
        out.append(f'back, the player was stuck: walked four ways in {nudge.get("ms")} ms ({nudge["walked"]} of {nudge.get("ticks")} ticks, on the ground in '
                   f'{nudge.get("ground")}) it got {nudge.get("moved")} m')
    if quick is None:
        return [*out, 'after the quick return nothing said of what stands round the player (no SWPROP return)']
    p = quick
    if not p.get('near', 0):
        return [*out, 'the quick return came to a place with no building near (near=0)']
    if not p.get('whole'):
        return [*out, f'{p.get("away_ms")} ms away and back: the buildings round the player never all stood again ({p.get("missing")} of {p["near"]} missing)']
    return out + [f'{p.get("away_ms")} ms away and back: {what} within the near radius missing for {p.get(k)} ms > {MOST_RETURN_MS} ({p.get("missing")} of {p["near"]} at first)'
                  for k, what in (('missing_ms', 'buildings'), ('bodies_ms', 'collision'), ('held_ms', 'buildings kept back for somebody in their place')) if not p.get(k, MOST_RETURN_MS + 1) <= MOST_RETURN_MS]


# ms one step of the AI may take: both its worlds, the small agents' and the big ones' (docs/npc-navmesh-re.md section 8). WORKED OUT, not
# read in the game: off line the game's own six city maps take 437 at the worst (NW_RINKAI01, 195 + 242, thirty routes of 600 m asked at
# once in the game's own AI), and run 22 took 2.2 times what the same work takes off line: 960. A route to a player out of the navigation's
# reach is always searched to the game's own end of it, 10000 faces, three such to a step and world: 530 off line in Sakae, so 1170, and
# room for the denser places (655 off line in Kyoto). tests/autopilot/stock_ai_step.py reads both in the game on NW_RINKAI01: put
# what it reads here.
MOST_AI_STEP_MS = 960
MOST_AI_STEP_AWAY_MS = 1500


def ai_problems(launch: list[str]) -> list[str]:
    """How long a step of the AI took, and how long what stands stayed unknown to it (SWPROP summary, one every 10 s and of those 10 s)."""
    seen = [(i, p) for i, r in enumerate(launch) if (p := parse(r, 'SWPROP summary'))]
    away: set[int] = set()
    for out, back in (('departure', 'return'), ('quick out', 'quick back')):
        a, b = (next((i for i, r in enumerate(launch) if f'SWBATTLE {w} to (' in r), None) for w in (out, back))
        if a is not None and b is not None:
            after = next((i for i, _ in seen if i > b), len(launch))      # its ten seconds began before the way back
            away.update(range(a, after + 1))
    home = next((i for i, r in enumerate(launch) if 'SWBATTLE return to (' in r), None)
    if home is None or not any(i > home for i, _ in seen):
        return ['nothing said of the AI after the player came back (no SWPROP summary)']
    worst = {}
    for i, p in seen:
        ms = p.get('ai_behind_ms', math.inf)
        worst[i in away] = max(worst.get(i in away, 0), ms)
    problems = [f'one step of the AI took {worst[far_off]:.0f} ms > {most} {where}' for far_off, most, where in
                ((False, MOST_AI_STEP_MS, 'with the player in the town'), (True, MOST_AI_STEP_AWAY_MS, 'with the player out of the town'))
                if not worst.get(far_off, 0) <= most]
    late = [(p.get('obstacles_owed', 1), q.get('obstacles_owed', 1)) for (_, p), (_, q) in zip(seen, seen[1:])]
    late = [x for x in late if all(x)]
    if late:
        problems.append(f'what stands stayed unknown to the AI for more than 10 s: {late[0][0]} buildings owed to it, then {late[0][1]}')
    return problems


def battle_problems(launch: list[str], place: str) -> list[str]:
    """What this launch's rows do not show of a real place's own mission with `probe streamworld away`: the place's load, its
    navigation, and both sides there before the player left, while it was away and after it came back."""
    name = 'AF_PLACE_' + place.upper()
    out = crash(launch) + place_problems(launch, place)
    out += [f'{name}: the {size} agents\' navigation was not taken from the place\'s file' for size in ('small', 'big')
            if not any(f'STREAMWORLD navigation ({size} agents): ' in r and name.lower() in r.lower() for r in launch)]
    out += [r.partition(' ')[2] for r in launch if 'SWRUN refused' in r or 'SWRUN stop' in r]
    marks = [next((i for i, r in enumerate(launch) if f'SWBATTLE {w} to (' in r), None) for w in ('departure', 'return')]
    if None in marks:
        return [*out, 'the player never left and came back (SWBATTLE departure / return)']
    out += return_problems(launch[marks[1]:]) + ai_problems(launch)
    legs = (('before the player left', launch[:marks[0]]), ('while it was away', launch[marks[0]:marks[1]]), ('after it came back', launch[marks[1]:]))
    for when, rows in legs:
        seen = [FIGHT.search(r) for r in rows]
        seen = [m for m in seen if m and m[1] == '1']
        if not seen:
            out.append(f'no whole count of the fight {when}')
        elif not int(seen[-1][5]) or not int(seen[-1][6]):
            out.append(f'the fight {when}: {seen[-1][5]} allies, {seen[-1][6]} enemies')
    return out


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
                     f'to settle; from the second lap a median {result["lap_median_mb"]:.1f} MB a lap, '
                     f'{result["rest_mb"]:.1f} MB less the largest; by lap (n, MB, publishes): '
                     + ' '.join(f'({n},{g:.0f},{p})' for n, g, p in result['laps']))
        if result.get('worst_lap') is not None:
            pubs = result.get('worst_lap_pubs')
            guess = pubs * result['again_mean'] if isinstance(pubs, int) and _finite(result['again_mean']) else math.nan
            lines.append(f'memory the largest lap: lap {result["worst_lap"]} {result["worst_lap_mb"]:.1f} MB; its {pubs} publishes '
                         f'x {result["again_mean"]:.2f} MB a re-publish = {guess:.1f} MB, its publishes\' own grew '
                         f'{result["worst_lap_pub_mb"]:.1f} MB')
        st = result.get('step')
        if st:
            lines.append(f'memory the largest step: {st["mb"]:+.1f} MB at {st["when"] or "row " + str(st["at"])}, '
                         + ('a publish within 1 s of it' if st['publish'] else 'no publish within 1 s of it')
                         + (f'; there: {" ".join(st["tags"])}' if st['tags'] else ''))
    if result.get('first_pubs') or result.get('again_pubs'):
        f, a = result['first_pubs'], result['again_pubs']
        lines.append(f'memory a publish: a slot\'s first {sum(f) / len(f) if f else math.nan:.2f} MB ({len(f)} slots, '
                     f'{sum(f):.1f} MB), a re-publish {sum(a) / len(a) if a else math.nan:.2f} MB ({len(a)})')
        mean = sum(f) / len(f) if f else math.nan
        lines.append(f'the streamed blocks\' own resident memory: {result.get("pool", 0)} slots x {mean:.2f} MB = '
                     f'{result.get("pool", 0) * mean:.1f} MB (the mean measured at a slot\'s first publish, {len(f)} measured)')
    if result.get('tow'):
        lines.append(f'towed: the soldier {result["tow_lag"]:.1f} m behind the track point (p99; {result["tow_slip"]:.1f} m past '
                     f'the probe\'s lead), the camera at most {result["cam"]:.1f} m off it ({result["cam_over"]:.1f} m past a '
                     f'tick\'s travel); the longest tick {result["worst_tick_ms"]} ms')
    if result.get('retries'):
        lines.append(f'drops not at rest in time, dropped again: {len(result["retries"])} ({result["retries"][0]})')
    if result.get('turning'):
        lines.append(f'drops judged turning on the spot, the point they turn round at most {max(result["turning"]):.4f} m off: {len(result["turning"])}')
    if result.get('drops'):
        lines.append(f'rigid-body drops: {result["drops"]}, the ride height on the airfield {result["ride"]:.4f} m, at rest at most '
                     f'{result["drop_off"]:.4f} m off ride / cos(slope), the origin over the collision at most '
                     f'{result["seam"]:.4f} m off its gap over the height field')
    for x in result.get('far', []):
        lines.append(f'a shell past the window: taken at x={x.get("taken_at_x")}, crater seq {x.get("seq")} at ({x.get("x")}, '
                     f'{x.get("z")}), ground {x.get("before")} -> {x.get("after")}, dug {x.get("late_ms")} ms after it landed, in a '
                     f'{x.get("frame_ms")} ms frame (same frame {x.get("same_frame")})')
    if result.get('jumps'):
        lines.append(f'warps: {result["jumps"]}, at most {result["jump_drop"]:.4f} m under where the soldier was put')
    for x in result.get('over', []):
        lines.append(f'over the ground, not it: body {x.get("body")} flags {x.get("flags")} at ({x.get("x")}, {x.get("z")}), top {x.get("top")}, '
                     f'box {x.get("box")}, nearest object {x.get("object")} {x.get("object_off")} m off; the block under it at {x.get("under")}')
    if result.get('roofs'):
        lines.append(f'{result["roofs"]} samples over a roof or a tree')
    lines.append(f'a focus\'s block late at most {result.get("late_ms", 0.0):.1f} ms')
    lines += ['FAIL   ' + w for w in result['why']]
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
