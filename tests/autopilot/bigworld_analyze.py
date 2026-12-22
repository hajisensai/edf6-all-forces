"""The big world's one verdict from one launch (tests/autopilot/bigworld_run.py): the launch's EDF6VehicleCrew.log rows cut into the
run's stages, each judged by its own analyzer and, where there is none, by the rules here.

  objects    probe swobj (streamworld_objects_analyze): every unknown, and what the run read of its photos and of building 0's fall
             storey by storey (streamworld_objects_run.judge_shots, handed in);
  track      probe streamworld racetrack tow=1 (streamworld_analyze): the ground, the digs, the far shot, the tanks, the memory;
  straight   probe streamworld straight over the open ground, the room's origin moving with the player (straight() below);
  shift      probe swshift (streamworld_shift_analyze): the worlds moved to and fro under a tank at rest;
  place      the same racetrack and `probe swprops` over a real place's ground, buildings and woods (streamworld_analyze,
             streamworld_props_analyze with the walk round buildings, a building's fall and what came back after a recycle), its
             load (streamworld_analyze.place_problems);
  landing    probe streamworld straight there, a few km, no shift: the player set down on the place's ground;
  battle     the place's own mission, probe streamworld away (streamworld_analyze.battle_problems);
  win        probe streamworld win there: every wave came, and the mission itself said it is won.

A stage the run could not begin, or that was not over in its time, fails: it says so in the stages file.

  python tests/autopilot/bigworld_analyze.py LOG STAGES.json      (the run script writes both into build/, and calls judge() itself)
"""
from __future__ import annotations

import json
import math
import re
import sys

import launch_log
import streamworld_analyze as sa
import streamworld_objects_analyze as oa
import streamworld_props_analyze as pa
import streamworld_shift_analyze as ha

STAGES = ('objects', 'track', 'straight', 'shift', 'place', 'landing', 'battle', 'win')
STRAIGHT_M = 50000.0        # docs/streamworld-re.md §9.6 E1
LANDING_M = 3000.0
OPEN_HALF = 65000.0         # m: src/bigworld_logic.h, a streamed map's physics world (docs/streamworld-re.md §14)
LEAST_SHIFTS = 3            # over STRAIGHT_M: the probe's threshold is 8192 m, 12288 with something alive about (the tank left behind)
MOST_SHIFT_ERROR = 0.02     # m the player or the ground under them is off in the world after a shift (a float32 at 16 km: 1 mm)
MOST_RAY_OFF = 0.0305 + sa.MOST_RAY_SLACK   # half the ground's height step and the ray's own error
MOST_ASIDE = 5.0            # m off where the soldier was put, past a tick's travel
MOST_SHIFT_MS = 50.0        # docs/streamworld-props.md §7: a frame
MOST_FEET = 0.3             # m the landed soldier's feet are off the ground
MOST_TANK_OFF = 0.1         # m the tank left at the start moved meanwhile
LEAST_WAVES = 4             # tools/bigworld_mission.py: a, b and c, the transports, d
FIRST = {'objects': 'SWOBJ request queued', 'track': 'SWRUN request queued', 'straight': 'SWRUN request queued',
         'shift': 'SWSHIFT request queued', 'place': 'SWRUN request queued', 'landing': 'SWRUN request queued',
         'battle': 'SWRUN request queued', 'win': 'SWRUN request queued'}


def _vec(row: str, name: str) -> tuple[float, ...] | None:
    m = re.search(r'\b' + name + r'=\(([^)]*)\)', row)
    try:
        return tuple(float(v) for v in m[1].split(',')) if m else None
    except ValueError:
        return None


def _finite(v: object) -> bool:
    return isinstance(v, (int, float)) and math.isfinite(v)


def straight(rows: list[str], dist: float, shifts: int) -> tuple[list[str], list[str]]:
    """(what is wrong, what was measured) of one straight flight of `dist` m with at least `shifts` moves of the room's origin
    (0: none at all, a real place's)."""
    why = [r.partition(' ')[2] for r in rows if 'SWRUN stop' in r or 'SWRUN refused' in r or 'SWRUN request refused' in r]
    notes: list[str] = []
    start = next((p for p in (sa.parse(r, 'SWRUN straight start') for r in rows) if p), None)
    done = next((p for p in (sa.parse(r, 'SWRUN straight done') for r in rows) if p), None)
    if not start:
        why.append('no SWRUN straight start')
    if not done:
        why.append('the flight not done (no SWRUN straight done)')
    elif not done.get('flown', 0) >= dist:
        why.append(f'flown {done.get("flown")} m < {dist:.0f} m')

    # --- the moves of the origin ---
    moved = [(r, sa.parse(r, 'SWORIGIN') or {}) for r in rows if 'SWORIGIN epoch=' in r]
    why += [r.partition(' ')[2] for r in rows if 'SWORIGIN stays' in r]
    if shifts and len(moved) < shifts:
        why.append(f'the room\'s origin moved {len(moved)} times < {shifts}')
    if not shifts and moved:
        why.append(f'the room\'s origin moved {len(moved)} times on a real place')
    if done and done.get('shifts') != len(moved):
        why.append(f'{done.get("shifts")} moves counted, {len(moved)} logged')
    epochs = [p.get('epoch') for _, p in moved]
    if any(not isinstance(e, int) for e in epochs) or any(b != a + 1 for a, b in zip(epochs, epochs[1:])):
        why.append(f'the moves\' epochs are not one after another: {epochs}')
    error, ground = 0.0, 0.0
    for r, p in moved:
        was, now = _vec(r, 'player'), _vec(r, 'now')
        n = p.get('epoch')
        if not was or not now or len(was) != 3 or len(now) != 3:
            why.append(f'move {n}: where the player was and is cannot be read')
            continue
        off = max(abs(a - b) for a, b in zip(was, now))
        error = max(error, off)
        if not off <= MOST_SHIFT_ERROR:
            why.append(f'move {n}: the player {off:.4f} m off in the world')
        if not (_finite(p.get('ray')) and _finite(p.get('ray_now'))):
            why.append(f'move {n}: no ground under the player before or after ({p.get("ray")}, {p.get("ray_now")})')
        else:
            ground = max(ground, abs(p['ray'] - p['ray_now']))
            if abs(p['ray'] - p['ray_now']) > MOST_SHIFT_ERROR:
                why.append(f'move {n}: the ground under the player {p["ray"]} -> {p["ray_now"]} m')
        if p.get('out') != 0:
            why.append(f'move {n}: {p.get("out")} things left outside the world\'s box')
        if p.get('late') != 0:
            why.append(f'move {n}: the player taken for one who joined late')
        if not (_finite(p.get('ms')) and p['ms'] <= MOST_SHIFT_MS):
            why.append(f'move {n}: took {p.get("ms")} ms > {MOST_SHIFT_MS:.0f}')
    if moved:
        notes.append(f'{len(moved)} moves of the origin, the player at most {error:.4f} m and the ground {ground:.4f} m off, the longest '
                     f'{max((p["ms"] for _, p in moved if _finite(p.get("ms"))), default=math.nan):.1f} ms')

    # --- on the way ---
    samples = [p for p in (sa.parse(r, 'SWLINE') for r in rows if 'SWLINE t=' in r) if p]
    speed = start.get('speed', math.nan) if start else math.nan
    if len(samples) < 20 or (done and len(samples) < done.get('samples', 0) - 2):
        why.append(f'{len(samples)} samples of the flight')
    def ground_hit(p: dict) -> bool:
        return p.get('pool') == 1 and _finite(p.get('ray'))
    # over a place the ray from the sky may end on a roof or a tree: something over the ground
    over = [p for p in samples if not shifts and p.get('pool') == 0 and _finite(p.get('ray')) and _finite(p.get('surf')) and p['ray'] >= p['surf']]
    bare = [p for p in samples if not ground_hit(p) and p not in over]
    if bare:
        why.append(f'{len(bare)} samples without laid ground under the player (first at s={bare[0].get("s")})')
    rays = [abs(p['ray'] - p['surf']) for p in samples if ground_hit(p) and _finite(p.get('surf'))]
    if not max(rays, default=math.inf) <= MOST_RAY_OFF:
        why.append(f'the ground the rays hit {max(rays, default=math.nan):.4f} m off the one drawn > {MOST_RAY_OFF:.4f}')
    aside = [max(abs(p['x'] - p['put_x']) - speed * p['tick_ms'] * 0.001, abs(p['z'] - p['put_z'])) for p in samples
             if all(_finite(p.get(k)) for k in ('x', 'z', 'put_x', 'put_z', 'tick_ms'))]
    if len(aside) < len(samples) or not max(aside, default=math.inf) <= MOST_ASIDE:
        why.append(f'the player {max(aside, default=math.nan):.2f} m off where they were put, past a tick\'s travel ({len(aside)} of '
                   f'{len(samples)} samples) > {MOST_ASIDE:.0f}')
    half = start.get('half') if start else None
    local = max((max(abs(p.get('lx', math.inf)), abs(p.get('lz', math.inf))) for p in samples), default=math.nan)
    if shifts and not (_finite(half) and half >= OPEN_HALF):
        why.append(f'the open ground\'s world is +-{half} m < {OPEN_HALF:.0f}')
    if not (_finite(half) and local < half):
        why.append(f'the player {local:.0f} m from the origin, the world\'s box is +-{half} m')
    # a move's own frame is judged by the move's time
    calm = [q['ms'] for p, q in zip(samples, samples[1:]) if p.get('epoch') == q.get('epoch') and _finite(q.get('ms'))]
    cost = sa.p99(calm) if calm else math.nan
    if not cost <= sa.MOST_P99_MS:
        why.append(f'the streamed ground\'s tick p99 {cost:.2f} ms > {sa.MOST_P99_MS}')
    if samples:
        notes.append(f'{len(samples)} samples, the ray at most {max(rays, default=math.nan):.4f} m off the ground, at most {local:.0f} m from the '
                     f'origin, tick p99 {cost:.2f} ms, commit {samples[0].get("commit")} -> {samples[-1].get("commit")} MB')

    # --- the end ---
    landed = next((p for p in (sa.parse(r, 'SWLINE landed') for r in rows) if p), None)
    if not landed:
        why.append('the player never came down (no SWLINE landed)')
    elif landed.get('ground') != 1 or not (_finite(landed.get('y')) and _finite(landed.get('surf')) and abs(landed['y'] - landed['surf']) <= MOST_FEET):
        why.append(f'the player did not land on the ground: ground={landed.get("ground")} y={landed.get("y")} surf={landed.get("surf")}')
    tank = next((p for p in (sa.parse(r, 'SWLINE tank') for r in rows) if p), None)
    if not tank or tank.get('there') != 1:
        why.append('the tank left at the start is gone')
    elif not all(_finite(tank.get(k)) and abs(tank[k]) <= MOST_TANK_OFF for k in ('moved', 'dy')):
        why.append(f'the tank left at the start moved {tank.get("moved")} m, {tank.get("dy")} m up or down')
    return why, notes


def win(rows: list[str], pilot: list[str]) -> tuple[list[str], list[str]]:
    """The battle fought to its end: `rows` the plugin's, `pilot` the autopilot's of the stage."""
    # (the mission it won ends under the probe: `SWRUN stop: the scene ended during the run` is how it stops)
    why = [r.partition(' ')[2] for r in rows if 'SWRUN stop: win' in r or 'SWRUN refused' in r or 'SWRUN request refused' in r]
    if not any('SWWIN armed' in r for r in rows):
        why.append('the probe never armed (SWWIN armed)')
    waves = [p for p in (sa.parse(r, 'SWWIN') for r in rows if 'SWWIN wave=' in r) if p]
    if len(waves) < LEAST_WAVES or any(not p.get('foes', 0) for p in waves):
        why.append(f'{len(waves)} waves of enemies came < {LEAST_WAVES}')
    ends = [r[r.index('CYCLE result='):].split() for r in pilot if 'CYCLE result=' in r]
    if not ends:
        why.append('the mission never ended by itself (no CYCLE result=)')
    elif ends[0][1:] != ['result=1', 'CLEAR']:
        why.append(f'the mission ended {" ".join(ends[0][1:])}, not CLEAR')
    return why, [f'{len(waves)} waves ({", ".join(str(p.get("foes")) for p in waves)} enemies), then {" ".join(ends[0][1:]) if ends else "nothing"}']


def _table(got: tuple[list[str], bool]) -> tuple[list[str], list[str]]:
    lines, ok = got
    return ([] if ok else ['see the table below']), lines


def _judge(name: str, rows: list[str], plan: dict) -> tuple[list[str], list[str]]:
    """(what is wrong, what to print) of one stage's rows."""
    first = FIRST[name]
    if not any(first in r for r in rows):
        return [f'the probe never got the request (no `{first}`: see the PROBE rows of the autopilot log)'], []
    if name == 'objects':
        why, lines = _table(oa.table(oa.analyze(oa.this_run(rows))))
        fall = plan.get('shots')
        if fall is None:
            why.append('the photos and building 0\'s fall were not judged')
        elif not fall:
            why.append('the photos or building 0\'s fall storey by storey are not right (the shots rows)')
        if any(re.match(r'u\d\s+SKIP', x) for x in lines):
            why.append('an unknown was not looked at (SKIP)')
        return why, lines
    if name == 'track':
        return _table(sa.table(sa.analyze(sa.this_run(rows), dist=float(plan['dist'])), 'racetrack'))
    if name == 'straight':
        return straight(sa.this_run(rows), float(plan.get('dist', STRAIGHT_M)), LEAST_SHIFTS)
    if name == 'shift':
        return _table(ha.table(ha.analyze(ha.this_run(rows))))
    if name == 'landing':
        return straight(sa.this_run(rows), float(plan.get('dist', LANDING_M)), 0)
    if name == 'win':
        return win(sa.this_run(rows), plan.get('pilot', []))
    if name == 'battle':
        return sa.battle_problems(rows, plan['place']), []
    run = sa.this_run(rows)
    why, lines = _table(sa.table(sa.analyze(run, dist=float(plan['dist']), place=True), 'racetrack'))
    bad, more = _table(pa.table(pa.analyze(rows)))   # the whole stage: the props' table is read with the map, before the probe
    return why + bad + sa.place_problems(rows, plan['place']), lines + more


def judge(launch: list[str], stages: dict[str, dict], asked: tuple[str, ...] = STAGES) -> tuple[list[str], bool]:
    """The printed verdict and whether everything `asked` passed. `stages`: name -> {'rows': [first, end), 'why': what stopped it or
    None, ...} as the run wrote it."""
    lines: list[str] = []
    ok = True
    lost = [r for r in launch if r.startswith(launch_log.LOST)]
    if lost:
        return [*lost, 'the rows are not all there: no verdict on a part of the run'], False
    for name in asked:
        plan = stages.get(name)
        if plan is None:
            why, more = ['never begun'], []
        else:
            rows = launch[plan['rows'][0]:plan['rows'][1]]
            why, more = _judge(name, rows, plan)
            if plan.get('why'):
                why.insert(0, plan['why'])
            why = [*dict.fromkeys([*(c for c in sa.crash(rows)), *why])]
        ok = ok and not why
        lines += [f'{"FAIL" if why else "PASS"} {name}', *('  FAIL ' + w for w in why), *('  ' + m for m in more)]
    crashed = [c for c in sa.crash(launch)]
    if crashed:
        ok = False
        lines += [f'FAIL {c}' for c in crashed]
    return lines, ok


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__)
        return 2
    with open(argv[0], encoding='utf-8', errors='replace') as f:
        launch = f.read().splitlines()
    with open(argv[1], encoding='utf-8') as f:
        saved = json.load(f)
    lines, ok = judge(launch, saved['stages'], tuple(saved['asked']))
    print('\n'.join(lines))
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
