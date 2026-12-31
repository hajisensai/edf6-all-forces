"""The big world's one verdict from one launch (tests/autopilot/bigworld_run.py): the launch's EDF6VehicleCrew.log rows cut into the
run's stages, each judged by its own analyzer and, where there is none, by the rules here.

  objects    probe swobj (streamworld_objects_analyze): every unknown, and what the run read of its photos and of building 0's fall
             (streamworld_objects_run.judge_shots, handed in);
  track      probe streamworld racetrack tow=1 (streamworld_analyze): the ground, the digs, the far shot, the tanks, the memory;
  straight   probe streamworld straight over the open ground, the room's origin moving with the player (straight() below). The tank left at
             the start is an empty one, and those turn on the spot by themselves (docs/re/streamworld-re.md §14.9; 1.6 m of its body's
             origin in 47 s on a place, no move of the origin there): judged is the point it turns round, over each move, and over
             the whole flight against what it drifts with nothing moving it;
  shift      probe swshift (streamworld_shift_analyze): the worlds moved to and fro under a tank at rest;
  creep      probe swshift creep, on this ground and on the stock plain; only when asked for by name (creep() below): which switch
             stops an empty tank's creep, or where alone it creeps;
  swap       the stock plain, entered from the streamed ground and left for a place: the worlds go back to the run's ini's own size and
             then to the place's, with everything the game put into them (world_fit.worlds, world_fit.turns);
  place      the same racetrack and `probe swprops` over a real place's ground, buildings and woods (streamworld_analyze,
             streamworld_props_analyze with the walk round buildings, a building's fall and what came back after a recycle), its
             load (streamworld_analyze.place_problems);
  landing    probe streamworld straight there, a few km, no shift: the player set down on the place's ground;
  room       probe swprops room=1 there: a building taken down, somebody put in its place and the building let come up again, five times
             (room() below): what goes out of it, what has it come up over them after 10 s, and the player aboard, who never has;
  tank       only when named: probe swprops room=2, the empty tank's case of the room stage alone;
  bug        only when named: probe swprops room=3, the ant's;
  battle     the place's own mission, probe streamworld away (streamworld_analyze.battle_problems);
  win        probe streamworld win there: every wave came, and the mission itself said it is won.

A stage the run could not begin, or that was not over in its time, fails: it says so in the stages file. One given up because what it
needs was already known to be missing is `NOT RUN` with that reason, and fails the run as well. A stage whose only trouble is times
measured while the machine was overloaded (streamworld_props_analyze.overloaded) is `INVALID（无效，需重测）`: no pass, to be run again. A stage red for its times (LATENCY) has
what the machine did besides printed with it, as has one that was given up: whether something else took the processor or the memory is then read, not guessed.

  python tests/autopilot/bigworld_analyze.py LOG STAGES.json      (the run script writes both into build/, and calls judge() itself)
"""
from __future__ import annotations

import json
import math
import re
import sys

import bigworld_mission
import launch_log
import machine_load
import streamworld_analyze as sa
import streamworld_objects_analyze as oa
import streamworld_props_analyze as pa
import streamworld_shift_analyze as ha
import world_fit

STAGES = ('objects', 'track', 'straight', 'shift', 'swap', 'place', 'landing', 'room', 'battle', 'win')
VOXEL_PROBES = ('voxelshift', 'voxel')
VOXEL = (*VOXEL_PROBES, 'voxelroom')         # a launch of their own
ALL = (*STAGES[:5], 'creep', *STAGES[5:7], 'tank', 'bug', *STAGES[7:], *VOXEL)       # creep, tank, bug: diagnoses, no part of the acceptance
STRAIGHT_M = 50000.0        # docs/re/streamworld-re.md §9.6 E1
LANDING_M = 3000.0
OPEN_HALF = 65000.0         # m: src/bigworld_logic.h, a streamed map's physics world (docs/re/streamworld-re.md §14)
LEAST_SHIFTS = 3            # over STRAIGHT_M: the probe's threshold is 8192 m, 12288 with something alive about (the tank left behind)
MOST_SHIFT_ERROR = 0.02     # m the player or the ground under them is off in the world after a shift (a float32 at 16 km: 1 mm)
MOST_RAY_OFF = 0.0305 + sa.MOST_RAY_SLACK   # half the ground's height step and the ray's own error
MOST_ASIDE = 5.0            # m off where the soldier was put, past a tick's travel
MOST_SHIFT_MS = 50.0        # docs/notes/streamworld-props.md §7: a frame
MOST_FEET = 0.3             # m the landed soldier's feet are off the ground
MOST_TANK_RISE = 0.1        # m the tank left at the start stands higher or lower over the ground under it than it did
MOST_SUNK = 1.0             # m under the ground: not on it
BLOCK_M = 1024.0            # src/streamworld_logic.h kBlock
LAID_NOW = re.compile(r'STREAMWORLD laid now: block \((-?\d+),(-?\d+)\) under the player')
MOST_TANK_JUMP = 0.05       # m the point it turns round (streamworld_shift_analyze.TANK_ARM) moves over one move of the origin, 250 ms: at the
                            # 0.09 m/s of the fastest turn seen the point itself goes 5 mm, a float32 at 65 km is 8 mm
CREEP_S = 240               # one ground's creep probe: the player put down, two tanks, src/creep_probe_logic.h Milliseconds()
CREEP_MPS, CREEP_DPS = 0.001, 0.1   # a tank faster than either creeps (the shift stage's: 0.009 m/s; one put to rest: 0)
CREEP_SWITCHES = {'stab': 'stab.cpp / turretcam.cpp 的炮塔稳定与镜头瞄准', 'autoturret': 'EDF6AutoTurret 对 403 / 404 的逐帧接管'}
CREEP_ORDER = ('home', 'stab', 'autoturret', 'all', 'home', 'rest', 'all_rest', 'home', 'away', 'further', 'home')
CREEP_AWAY = {'away': 9216.0, 'further': 27648.0}   # m; every other where the tanks were put
LEAST_WAVES = 4             # tools/bigworld_mission.py: a, b and c, the transports, d
FIRST = {'objects': 'SWOBJ request queued', 'track': 'SWRUN request queued', 'straight': 'SWRUN request queued',
         'shift': 'SWSHIFT request queued', 'place': 'SWRUN request queued', 'landing': 'SWRUN request queued',
         'swap': 'BIGWORLD world filter=', 'creep': 'SWCREEP request queued', 'battle': 'SWRUN request queued', 'win': 'SWRUN request queued',
         'room': 'SWROOM request queued', 'tank': 'SWROOM request queued', 'bug': 'SWROOM request queued', 'voxelroom': 'SWROOM request queued'}


# a time over its limit, in what an analyzer says is wrong: `p99 9.1 ms > 4.0`, `ready 1720 ms after its publish > 1500`, `p99 5210 us`
LATENCY = re.compile(r'\d (?:ms|us)\b[^>;]*> ?\d|\bp99 \d+ us\b')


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

    # --- the blocks laid at once ---
    at = None
    for r in rows:
        if p := (sa.parse(r, 'SWLINE') if 'SWLINE t=' in r else None):
            at = p.get('x'), p.get('z')
        elif 'SWORIGIN epoch=' in r:
            now = _vec(r, 'now')
            at = (now[0], now[2]) if now and len(now) == 3 else at
        elif (m := LAID_NOW.search(r)) and at and all(map(_finite, at)):
            block, own = (int(m[1]), int(m[2])), tuple(math.floor(v / BLOCK_M) for v in at)
            if max(abs(a - b) for a, b in zip(block, own)) > 1:
                why.append(f'block {block} laid at once for somebody standing there, the player is on {own}')

    # --- the end ---
    landed = next((p for p in (sa.parse(r, 'SWLINE landed') for r in rows) if p), None)
    if not landed:
        why.append('the player never came down (no SWLINE landed)')
    elif landed.get('ground') != 1 or not (_finite(landed.get('y')) and _finite(landed.get('surf')) and abs(landed['y'] - landed['surf']) <= MOST_FEET):
        why.append(f'the player did not land on the ground: ground={landed.get("ground")} y={landed.get("y")} surf={landed.get("surf")}')
    tank = next((p for p in (sa.parse(r, 'SWLINE tank') for r in rows) if p), None)
    if not tank or tank.get('there') != 1:
        why.append('the tank left at the start is gone')
    else:
        bad, note = _tank_left(rows, samples, tank)
        why += bad
        notes += note
    return why, notes


def starts(launch: list[str]) -> list[str]:
    """What is wrong with where the player and the units stood a second after each streamed map's ground was live."""
    why: list[str] = []
    live = None
    for r in [*launch, None]:
        if r is None or 'STREAMWORLD live on ' in r:
            if live:
                why.append(f'{live}: where the player began was never said (STREAMWORLD start)')
            live = r and r.partition('STREAMWORLD live on ')[2].partition(':')[0]
        elif 'STREAMWORLD start: ' in r:
            p = sa.parse(r, 'STREAMWORLD start:') or {}
            if not (_finite(p.get('y')) and _finite(p.get('surf'))) or p['y'] < p['surf'] - MOST_SUNK:
                why.append(f'{live}: the player began at y {p.get("y")}, the ground there is {p.get("surf")}')
            if p.get('sunk') != 0:
                why.append(f'{live}: {p.get("sunk")} of {p.get("units")} units under the world, the lowest {p.get("lowest")} m')
            live = None
    return why


def _turns_round(x: object, z: object, yaw: object) -> tuple[float, float] | None:
    """The point an empty tank turns round, from where its hull's origin stands and points."""
    if not (_finite(x) and _finite(z) and _finite(yaw)):
        return None
    return x + ha.TANK_ARM * math.sin(yaw), z + ha.TANK_ARM * math.cos(yaw)


def _tank_left(rows: list[str], samples: list[dict], tank: dict) -> tuple[list[str], list[str]]:
    """(what is wrong, what was measured) of the tank left at the start, there at the end."""
    began = next(((p, r) for p, r in ((sa.parse(r, 'SWLINE left'), r) for r in rows) if p), None)
    ended = next(r for r in rows if 'SWLINE tank' in r)
    left = began[0] if began else {}
    was, now = (_turns_round(p.get('x'), p.get('z'), p.get('yaw')) for p in (left, tank))
    if not was or not now or not all(_finite(p.get(k)) for p in (left, tank) for k in ('y', 'surf')):
        return ['where the tank left at the start stood and stands cannot be read'], []
    why = []
    if left['y'] < left['surf'] - MOST_SUNK:
        why.append(f'the tank left at the start was put {left["surf"] - left["y"]:.1f} m under the ground: nothing is measured by it')
    seconds = ha.since(ha.clock(began[1]), ha.clock(ended))
    off, most = math.dist(was, now), ha.drift_limit(seconds)
    if off > most:
        why.append(f'the tank left at the start is {off:.3f} m off (the point it turns round) after {seconds:.0f} s > {most:.3f}, what one drifts by itself')
    rise = (tank['y'] - tank['surf']) - (left['y'] - left['surf'])
    if abs(rise) > MOST_TANK_RISE:
        why.append(f'the tank left at the start stands {rise:+.3f} m over the ground from where it stood')
    at = [_turns_round(p.get('left_x'), p.get('left_z'), p.get('left_yaw')) for p in samples]
    if not all(at):
        why.append(f'{sum(a is None for a in at)} of {len(at)} samples without the tank left at the start')
    jumps = [(math.dist(a, b), q.get('epoch')) for a, b, p, q in zip(at, at[1:], samples, samples[1:]) if a and b and p.get('epoch') != q.get('epoch')]
    worst, epoch = max(jumps, default=(0.0, None))
    if worst > MOST_TANK_JUMP:
        why.append(f'move {epoch} of the origin moved the tank left at the start {worst:.3f} m > {MOST_TANK_JUMP}')
    turned = math.degrees(math.remainder(tank['yaw'] - left['yaw'], math.tau))
    return why, [f'the tank left at the start: its body {math.dist((left["x"], left["z"]), (tank["x"], tank["z"])):.3f} m from where it was after {seconds:.0f} s, '
                 f'turned {turned:+.1f} deg, the point it turns round {off:.3f} m (most {most:.3f}), at most {worst:.3f} m over a move of the origin']


def _creep_verdict(tank: list[dict]) -> str:
    """What one tank's conditions say of its creep."""
    def creeps(p: dict) -> bool:
        return p['mps'] > CREEP_MPS or p['dps'] > CREEP_DPS
    of: dict[str, list[bool]] = {}
    for p in tank:
        of.setdefault(p['cond'], []).append(creeps(p))
    if not any(any(v) for v in of.values()):
        return 'still under every condition: no creep here'
    if not any(of['home']):
        far = [n for n in ('away', 'further') if of[n][0]]
        return 'at rest where it was put; ' + (f'creeps {" and ".join(far)}: the distance' if far else 'no switch can be judged')
    if not all(of['home']):
        return f'comes and goes with nothing off ({"/".join("creeps" if b else "rests" for b in of["home"])}): no switch can be judged'
    stops = [n for n in CREEP_SWITCHES if not of[n][0]]
    if stops:
        return 'creeps; STOPPED BY switching off ' + ', '.join(f'{n} ({CREEP_SWITCHES[n]})' for n in stops)
    if not of['all'][0]:
        return 'creeps; no switch stops it by itself, all of ours together do'
    bare = next(p for p in tank if p['cond'] == 'all')
    if not of['all_rest'][0]:
        return (f'STOCK: creeps with everything of ours off, and rests once the turret\'s say is left out of the game\'s own test: the turret\'s hinges '
                f'off their targets keep it awake (nothing else did in {bare["blocked"]} of {bare["ticks"]} ticks)')
    kept = {'speed over 0.01 m/s': bare['fast'], 'spin over 0.0075 rad/s': bare['spinning'], 'turret alone': bare['blocked']}
    return ('STOCK: creeps with everything of ours off, the turret\'s say left out too: the car\'s own step keeps the hull moving ('
            + ', '.join(f'{k} {v}' for k, v in kept.items()) + f' of {bare["ticks"]} ticks)')


def creep(rows: list[str]) -> tuple[list[str], list[str]]:
    """(what kept the diagnosis from being made, the table and each tank's verdict). A creep itself is no failure: this stage asks why."""
    why = [r.partition(' ')[2] for r in rows if 'SWCREEP stop' in r]
    lines: list[str] = []
    starts = [i for i, r in enumerate(rows) if 'SWCREEP ground=' in r]
    parts = {}
    for i, end in zip(starts, [*starts[1:], len(rows)]):
        parts[re.search(r'ground=(\w+)', rows[i])[1]] = rows[i:end]
    said = {}
    for ground in ('streamed', 'stock'):
        part = parts.get(ground)
        if part is None:
            why.append(f'nothing measured on the {ground} ground')
            continue
        if not any('SWCREEP done' in r for r in part):
            why.append(f'{ground}: not done')
        for name in ('level', 'slope'):
            if any(f'SWCREEP spot={name} none' in r for r in part):
                lines.append(f'{ground} {name}: no such spot round the player')
                if name == 'level':
                    why.append(f'{ground}: no level spot for the tank')
                continue
            slope = next((p.get('slope') for p in (sa.parse(r, 'SWCREEP') for r in part if f'SWCREEP spot={name} at=' in r) if p), None)
            tank = [p for p in (sa.parse(r, 'SWCREEP') for r in part if 'SWCREEP n=' in r and f' tank={name} ' in r) if p]
            if [p.get('cond') for p in tank] != list(CREEP_ORDER) or not all(
                    _finite(p.get(k)) for p in tank for k in ('moved', 'turned', 'ms', 'x', 'path', 'lin', 'ang', 'ticks', 'awake', 'physics', 'step', 'fast', 'spinning', 'blocked')):
                why.append(f'{ground} {name}: {len(tank)} readable conditions, not the {len(CREEP_ORDER)} of the run in their order')
                continue
            lost = [p['cond'] for p in tank[1:] if abs(p['x'] - tank[0]['x'] - CREEP_AWAY.get(p['cond'], 0.0)) > 50.0]
            if lost:
                why.append(f'{ground} {name}: the tank did not stand where {", ".join(lost)} wants it (the worlds were not moved)')
                continue
            lines.append(f'{ground} {name} (slope {slope} deg)')
            for p in tank:
                p['mps'], p['dps'] = p['moved'] * 1000.0 / p['ms'], abs(p['turned']) * 1000.0 / p['ms']
                lines.append(f'  {p["cond"]:9}{CREEP_AWAY.get(p["cond"], 0.0) / 1000:5.1f} km {p["mps"] * 1000:9.3f} mm/s {p["dps"]:8.3f} deg/s  '
                             f'path {p["path"] * 1000:8.2f} mm  max {p["lin"]:.4f} m/s {p["ang"]:.4f} rad/s  awake {p["awake"]}/{p["ticks"]} '
                             f'turret {p.get("turret")} kept up by speed {p["fast"]} spin {p["spinning"]} turret alone {p["blocked"]} stick {p.get("input")} wheels {p.get("wheels")} traction {p.get("traction")} '
                             f'spin/tick physics {p["physics"]:+.5f} step {p["step"]:+.5f}')
            for h in (sa.parse(r, 'SWCREEP hinge') for r in part if f' of={name} ' in r):
                if h and h.get('cond') in ('home', 'all') and h.get('type'):
                    lines.append(f'    {h["cond"]:5} hinge {h.get("hinge")} type {h.get("type")}: off its target {h.get("moving")} ticks, mean '
                                 f'{h.get("off_mean")} most {h.get("off_most")} rad, axis rate at most {h.get("rate_most")}')
            said[ground, name] = _creep_verdict(tank)
    lines += [f'=> {g} {n}: {v}' for (g, n), v in said.items()]
    return why, lines


def scripted_waves(seen: list[int], landed: list[tuple[int, int]], drops: list[tuple[float, int]], theme: str) -> str | None:
    """What is not right of the waves `seen` (their enemies, as they came) and of what `landed` on a standing one (its wave from 1, how
    many) against the script's (tools/bigworld_mission.py), of one player at some difficulty. Site a's first, less what it lost before the
    probe looked (its flying ones may land on it, once); then sites b and c, the transports and the leaders, each of exactly its own number.
    Only the transports drop more, one each at a time, on their own wave or, as they fall, after it: `drops`, (s since they came, how many),
    never more together than their generators had time for."""
    each = bigworld_mission.CARRIERS
    want = [bigworld_mission.wave_sizes(theme, 1, d) for d in range(5)]
    for w in want:
        air = [n for at, n in landed if at == 1]
        if (len(seen) >= 4 and 0 < seen[0] <= w['a'] + (0 if air else w['a_air']) and air in ([], [w['a_air']]) and
                seen[1:3] == [w['bc'], w['carriers']] and seen[-1] == w['boss'] and all(n <= each for n in seen[3:-1]) and
                all(at == 1 or 3 <= at < len(seen) and n <= each for at, n in landed)):
            break
    else:
        return (f'the waves are of {seen} enemies, with (wave, how many) {landed} landed on them, not the script\'s '
                + ' or '.join(str([w[n] for n in ('bc', 'carriers', 'boss')]) for w in want))
    total = 0
    for at, n in drops:
        total += n
        if total > bigworld_mission.most_dropped(at):
            return f'{total} dropped within {at:.0f} s of the transports, whose generators had time for {bigworld_mission.most_dropped(at)}'
    return None


def _clock(row: str) -> float:
    """The time of day of a row of the plugin's log, s."""
    h, m, s = re.match(r'\[(\d+):(\d+):([\d.]+)\]', row).groups()
    return int(h) * 3600 + int(m) * 60 + float(s)


def transports_dropped(rows: list[str]) -> list[tuple[float, int]]:
    """(s since the transports came at the earliest, how many) of every wave past theirs that is not the last and of what landed from theirs
    on: the script makes them once the wave before was struck (`SWWIN hit`)."""
    came, drops, last = None, [], max((i for i, r in enumerate(rows) if 'SWWIN wave=' in r), default=-1)
    struck = None
    for i, r in enumerate(rows):
        if 'SWWIN hit wave=2 ' in r:
            struck = _clock(r)
        p = sa.parse(r, 'SWWIN landed') if 'SWWIN landed wave=' in r else sa.parse(r, 'SWWIN') if 'SWWIN wave=' in r else None
        if not p or i == last or p['wave'] < 3:
            continue
        if came is None:
            came = struck if struck is not None else _clock(r)
        if 'landed' in r or p['wave'] > 3:
            drops.append(((_clock(r) - came) % 86400.0, int(p['foes'])))
    return drops


def win(rows: list[str], pilot: list[str], place: str) -> tuple[list[str], list[str]]:
    """The battle fought to its end: `rows` the plugin's, `pilot` the autopilot's of the stage."""
    # (the mission it won ends under the probe: `SWRUN stop: the scene ended during the run` is how it stops)
    why = [r.partition(' ')[2] for r in rows if 'SWRUN stop: win' in r or 'SWRUN refused' in r or 'SWRUN request refused' in r]
    if not any('SWWIN armed' in r for r in rows):
        why.append('the probe never armed (SWWIN armed)')
    waves = [p for p in (sa.parse(r, 'SWWIN') for r in rows if 'SWWIN wave=' in r) if p]
    landed = [p for p in (sa.parse(r, 'SWWIN landed') for r in rows if 'SWWIN landed wave=' in r) if p]
    if len(waves) < LEAST_WAVES or any(not p.get('foes', 0) for p in waves):
        why.append(f'{len(waves)} waves of enemies came < {LEAST_WAVES}')
    elif bad := scripted_waves([int(p['foes']) for p in waves], [(int(p['wave']), int(p['foes'])) for p in landed],
                               transports_dropped(rows), bigworld_mission.plans()[place]['theme']):
        why.append(bad)
    ends = [r[r.index('CYCLE result='):].split() for r in pilot if 'CYCLE result=' in r]
    if not ends:
        why.append('the mission never ended by itself (no CYCLE result=)')
    elif ends[0][1:] != ['result=1', 'CLEAR']:
        why.append(f'the mission ended {" ".join(ends[0][1:])}, not CLEAR')
    why += sa.packs_left(rows)
    drops = f', {sum(int(p["foes"]) for p in landed)} more landed' if landed else ''
    return why, [f'{len(waves)} waves ({", ".join(str(p.get("foes")) for p in waves)} enemies{drops}), then {" ".join(ends[0][1:]) if ends else "nothing"}']


def _table(got: tuple[list[str], bool], why: tuple | list = ()) -> tuple[list[str], list[str]]:
    """(what is wrong, the table): a table that did not pass gives its reasons by themselves, `why` where its analyzer says them, else its
    rows that failed. Never none: a FAIL nobody can look up was a run lost (run 14 of 2026-12-23)."""
    lines, ok = got
    if ok:
        return [], lines
    said = list(why) or [x.strip() for x in lines if re.search(r'\bFAIL\b', x) or x.startswith(('run not done', 'stopped'))]
    return said or ['the table did not pass and gives no reason'], lines


# who, and whether they are put out of the building's place, and when it may be up (ms since it was let: at least, at most;
# src/streamworld_props_logic.h RoomOf, kRoomGoesMs, kRoomPersonMs). Nobody is in it once it is up.
ROOM = {'soldier': (1, 0, 5000), 'tank': (1, 0, 5000), 'foot': (1, 0, 5000), 'aboard': (0, 45000, 46000), 'bug': (1, 0, 5000)}
# room=4: buildings broken by voxels first (kRoomCases): with a way out of them who stands there stays (None: inside it, unmoved), out of a hole in the
# roof nobody walks
ROOM_BROKEN = {'soldier_way': (None, 0, 5000), 'tank_way': (None, 0, 5000), 'bug_way': (None, 0, 5000), 'soldier_roof': (1, 0, 5000)}
ROOM_BY_SIZE = ('tank_way', 'bug_way')   # a way out for a man is none for what is broader (SWROOM who): put out, then
ROOM_STAYED = 0.5   # m at most that one who stays is off where they stood, all but one that goes its own way
ROOM_OVER = 1.5     # m at most over or under the ground once moved
ROOM_WALKS = ('bug', 'bug_way')   # goes its own way at once, up walls too (an ant 0.4 m a tick): its place is the one it was put at (SWROOM put)
ROOM_LEFT = 5       # ticks at most from the player's tank put beside the building to it being up (kRoomLeftTicks)


def room(rows: list[str], cases: tuple[str, ...] = tuple(ROOM)) -> tuple[list[str], list[str]]:
    said = {p['case']: p for r in rows if (p := sa.parse(r, 'SWROOM')) and 'ok' in p and 'case' in p}
    gone = {p['case']: r.partition(' why=')[2] for r in rows if ' why=' in r and (p := sa.parse(r, 'SWROOM')) and 'ok' in p and 'case' in p}
    put = {p['case']: p for r in rows if 'SWROOM put ' in r and (p := sa.parse(r, 'SWROOM put')) and 'case' in p}
    stay = {p['id']: r.partition(' why=')[2] for r in rows if ' why=' in r and (p := sa.parse(r, 'SWPROP stay')) and 'id' in p}
    why = [r.partition('] ')[2] or r for r in rows if 'SWROOM stop' in r]
    if not any('SWROOM done' in r for r in rows):
        why.append('the cases were not all gone through (no SWROOM done)')
    for name in cases:
        out, least, most = {**ROOM, **ROOM_BROKEN}[name]
        p = said.get(name)
        if p is None:
            why.append(f'{name}: nothing said')
            continue
        if name in gone:
            lost = next((r.partition('SWROOM lost ')[2] for r in reversed(rows) if f'SWROOM lost case={name} ' in r), '')
            why.append(f'{name}: not gone through (step {p.get("step")}): {gone[name]}{lost and f"; {lost}"}')
            continue
        if name in ROOM_BROKEN and not any(f'SWROOM broken case={name} id={p.get("id")} ' in r and f'open={int(out is None)}' in r for r in rows):
            why.append(f'{name}: nothing said of how it was broken (no SWROOM broken)')
            continue
        if out is None and name in ROOM_BY_SIZE:
            who = next((q for r in rows if (q := sa.parse(r, 'SWROOM who')) and q.get('case') == name), None)
            if who is None:
                why.append(f'{name}: nothing said of whether it has a way out for its size (no SWROOM who)')
                continue
            out = None if who.get('open') == 1 else 1
        if out is None:
            if not p.get('placed') or p.get('out') or f'SWPROP out id={p.get("id")} ' in '\n'.join(rows):
                why.append(f'{name}: put out of a building they can walk out of, or it did not come up (out {p.get("out")}, placed {p.get("placed")} after {p.get("ms")} ms)')
            elif not least <= p.get('ms', -1) <= most:
                why.append(f'{name}: the building came up after {p.get("ms")} ms, not {least} to {most}')
            elif name not in ROOM_WALKS and not (p.get('inside') == 1 and p.get('moved', math.inf) <= ROOM_STAYED):
                why.append(f'{name}: moved {p.get("moved")} m, in the building {p.get("inside")}: nobody was to touch them')
            continue
        left = f' (who stayed: {stay[p["id"]]})' if out and p.get('id') in stay else ''
        ms, over = p.get('ms', -1), p.get('over_ground', math.nan)
        if not p.get('placed'):
            why.append(f'{name}: the building did not come up in {ms} ms{left}')
        elif (p.get('out'), p.get('inside')) != (out, 0):
            why.append(f'{name}: put out {p.get("out")} (wanted {out}), in the building once it was up {p.get("inside")} (wanted 0){left}')
        elif not least <= ms <= most:
            why.append(f'{name}: the building came up after {ms} ms, not {least} to {most}')
        elif name == 'aboard' and not 0 <= p.get('left_ticks', -1) <= ROOM_LEFT:
            why.append(f'{name}: the building came up {p.get("left_ticks")} ticks after the player had left it, not 0 to {ROOM_LEFT}')
        elif name in ROOM_WALKS and out and name not in put:
            why.append(f'{name}: nothing said of where it was put (no SWROOM put)')
        elif name in put and not (put[name].get('clear') == 1 and abs(put[name].get('over_ground', math.nan)) <= ROOM_OVER):
            why.append(f'{name}: put with a building within its {put[name].get("radius")} m or off the ground (clear={put[name].get("clear")}, {put[name].get("over_ground")} m over it)')
        elif not (p.get('moved', 0) > 0 and (name in ROOM_WALKS or abs(over) <= ROOM_OVER)):
            why.append(f'{name}: put {p.get("moved")} m away, {over} m over the ground there')
        ident = f'id={p.get("id")} '
        until = next((i for i, r in enumerate(rows) if 'SWROOM left ' in r and ident in r), len(rows))   # those put out once the player has left are right
        said_out = any(f'SWPROP out {ident}' in r for r in rows[:until])
        waited = next((q for r in rows if (q := sa.parse(r, 'SWPROP waits')) and q.get('id') == p.get('id')), None)
        if said_out != bool(out) or (not out and (waited or {}).get('for') != 'player'):
            why.append(f'{name}: the building\'s own rows say otherwise (SWPROP out {said_out}, waits {waited and waited.get("for")})')
    return why, [f'{n}: up after {p.get("ms")} ms, moved {p.get("moved")} m' for n, p in said.items()]


def voxel(name: str, rows: list[str], plan: dict) -> tuple[list[str], list[str]]:
    """A stage that is the autopilot's own probe (bigworld_voxel.py): every verdict must be a yes but what another run has to show (ELSEWHERE)."""
    import bigworld_voxel
    said = bigworld_voxel.verdicts(name, plan, rows)
    why = [v.line() for v in said if v.answer != bigworld_voxel.judge.YES and v.item not in bigworld_voxel.judge.ELSEWHERE]
    return why, [x for v in said for x in (v.line(), *(f'    {f}' for f in v.facts[:12] if v.answer != bigworld_voxel.judge.YES or v.item == 'break'))]


def _judge(name: str, rows: list[str], plan: dict) -> tuple[list[str], list[str]]:
    """(what is wrong, what to print) of one stage's rows."""
    if name in VOXEL_PROBES:
        return voxel(name, rows, plan)
    first = FIRST[name]
    if not any(first in r for r in rows):
        return [f'the probe never got the request (no `{first}`: see the PROBE rows of the autopilot log)'], []
    if name == 'objects':
        why, lines = _table(oa.table(oa.analyze(oa.this_run(rows))))
        fall = plan.get('shots')
        if fall is None:
            why.append('the photos and building 0\'s fall were not judged')
        elif isinstance(fall, str):
            why.append(f'{pa.INVALID} {fall}')
        elif not fall:
            why.append('the photos or building 0\'s fall are not right (the shots rows)')
        if any(re.match(r'u\d\s+SKIP', x) for x in lines):
            why.append('an unknown was not looked at (SKIP)')
        return why, lines
    if name == 'track':
        track = sa.analyze(sa.this_run(rows), dist=float(plan['dist']))
        why, lines = _table(sa.table(track, 'racetrack'), track['why'])
        return why + world_fit.outer(rows, 'stream'), lines
    if name == 'straight':
        return straight(sa.this_run(rows), float(plan.get('dist', STRAIGHT_M)), LEAST_SHIFTS)
    if name == 'shift':
        return _table(ha.table(ha.analyze(ha.this_run(rows))))
    if name == 'creep':
        return creep(rows)
    if name == 'swap':
        got = world_fit.parse_world(rows)
        return ([] if got and all(p.get('kind') == 'stock' for p in got) else ['its worlds are not a stock map\'s (BIGWORLD world kind)']), []
    if name == 'landing':
        return straight(sa.this_run(rows), float(plan.get('dist', LANDING_M)), 0)
    if name == 'win':
        return win(sa.this_run(rows), plan.get('pilot', []), plan['place'])
    if name == 'room':
        return room(rows)
    if name == 'voxelroom':
        return room(rows, tuple(ROOM_BROKEN))
    if name in ('tank', 'bug'):
        return room(rows, (name,))
    if name == 'battle':
        return sa.battle_problems(rows, plan['place']), []
    run = sa.this_run(rows)
    track = sa.analyze(run, dist=float(plan['dist']), place=True)
    why, lines = _table(sa.table(track, 'racetrack'), track['why'])
    props = pa.analyze(rows)   # the whole stage: the props' table is read with the map, before the probe
    bad, more = _table(pa.table(props), [*props['why'], *(f'{pa.INVALID} {w}' for w in props['invalid'])])
    return why + bad + sa.place_problems(rows, plan['place']) + world_fit.outer(rows, 'place'), lines + more


def judge(launch: list[str], stages: dict[str, dict], asked: tuple[str, ...] = STAGES, ini: float | None = None) -> tuple[list[str], bool]:
    """The printed verdict and whether everything `asked` passed. `stages`: name -> {'rows': [first, end), 'why': what stopped it or
    None, ...} as the run wrote it; `ini`: the BigWorld the run had (None: as the plugin says)."""
    lines: list[str] = []
    ok = True
    lost = [r for r in launch if r.startswith(launch_log.LOST)]
    if lost:
        return [*lost, 'the rows are not all there: no verdict on a part of the run'], False
    for name in asked:
        plan = stages.get(name)
        if plan is None:
            why, more = ['never begun'], []
        elif plan.get('skipped'):
            ok = False
            lines.append(f'NOT RUN（未跑） {name}: {plan["skipped"]}')
            continue
        else:
            rows = launch[plan['rows'][0]:plan['rows'][1]]
            why, more = _judge(name, rows, plan)
            if plan.get('why'):
                why.insert(0, plan['why'])
            why = [*dict.fromkeys([*(c for c in sa.crash(rows)), *why])]
            if why and plan.get('machine') and (plan.get('why') or any(LATENCY.search(x) for x in (*why, *more))):
                more += [f'the machine {when} the stage: {machine_load.text(m)}' for when, m in plan['machine'].items()]
        ok = ok and not why
        void = bool(why) and all(w.startswith(pa.INVALID) for w in why)
        lines += [f'{pa.INVALID if void else "FAIL" if why else "PASS"} {name}',
                  *('  ' + w if w.startswith(pa.INVALID) else '  FAIL ' + w for w in why), *('  ' + m for m in more)]
    took = {n: stages[n]['secs'] for n in asked if stages.get(n, {}).get('secs') is not None}
    if took:
        lines.append(f'seconds each stage took ({sum(took.values()):.0f} in all): ' + ', '.join(f'{n} {s:.0f}' for n, s in took.items()))
    played = any(stages.get(n) is not None and not stages[n].get('skipped') for n in asked)
    unfit = world_fit.worlds(launch, ini) if played else []
    ran = [n for n in asked if stages.get(n) is not None and not stages[n].get('skipped')]
    if 'swap' in ran and 0 < ran.index('swap') < len(ran) - 1:      # a streamed map before it and one after it
        unfit += world_fit.turns(launch)
    if unfit:
        ok = False
        lines += [f'FAIL worlds: {w}' for w in unfit]
    if unsaid := sa.packs_unsaid(launch):   # over the launch: a mission's packs are asked for in one stage and let go in a later one
        ok = False
        lines += [f'FAIL {u}' for u in unsaid]
    if sunk := starts(launch):
        ok = False
        lines += [f'FAIL start: {s}' for s in sunk]
    crashed = [c for c in sa.crash(launch)]
    if crashed:
        ok = False
        lines += [f'FAIL {c}' for c in crashed]
    return lines, ok


def of_stage(lines: list[str], name: str) -> list[str]:
    """What the verdict says of one stage: its own line and those indented under it."""
    at = next((i for i, x in enumerate(lines) if not x.startswith(' ') and (x.endswith(f' {name}') or x.startswith(f'NOT RUN（未跑） {name}:'))), None)
    if at is None:
        return []
    end = next((i for i in range(at + 1, len(lines)) if not lines[i].startswith(' ')), len(lines))
    return lines[at:end]


def last_line(lines: list[str], ok: bool) -> str:
    """The run's one word: INVALID when nothing failed and all that keeps it from passing is a stage measured on an overloaded machine."""
    if ok:
        return 'PASS'
    void = [x for x in lines if x.startswith(pa.INVALID)]
    return pa.INVALID if void and not any(x.startswith(('FAIL', 'NOT RUN')) for x in lines) else 'FAIL'


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__)
        return 2
    with open(argv[0], encoding='utf-8', errors='replace') as f:
        launch = f.read().splitlines()
    with open(argv[1], encoding='utf-8') as f:
        saved = json.load(f)
    lines, ok = judge(launch, saved['stages'], tuple(saved['asked']), saved.get('ini'))
    print('\n'.join(lines))
    print(last_line(lines, ok))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
