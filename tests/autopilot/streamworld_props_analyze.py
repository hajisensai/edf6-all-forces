"""The streamed props' verdict from one racetrack run's EDF6VehicleCrew.log rows (tests/autopilot/streamworld_props_run.py;
docs/notes/streamworld-props.md §7): the SWRUN racetrack (src/streamworld.cpp) recycles the blocks every lap, the props runtime
(src/streamworld_props.cpp) logs SWPROP, its probe (`probe swprops`) SWPTEST. Passes when:

  - run        SWRUN done, no CRASH, a props table read, the probe armed with every asked destroy (at least one);
  - pop-in     every `SWPROP ready` (each item its block wants in: the near singles, the far models) within
               MOST_READY_MS of its publish (MOST_JUMP_SETTLE_MS for one published within 10 s of a jump, jump=1),
               or within the ticks a 60 fps game has in that time (READY_FPS: a run of stalled frames gives the props
               few ticks, the ms then the game's: a note), nothing failed;
  - near       each SWPTEST near window after the first with missing_frames=0: no frame with a buildable single within
               the near radius of the player not standing (the lead segment's prefetch, scaled with the speed, had it
               in before the player got there; frames in the 10 s after a jump are not in it); the fastest speed is
               printed;
  - jump       each SWPTEST jump (the player warped: SWPROP jump; no prefetch sees one coming): its near singles all
               standing within MOST_JUMP_SETTLE_MS of it (missing_ms); one cut by the next jump sooner is a note;
  - walk       asked for (`probe swprops walk=N`, the runner's default): soldiers were sent across standing props, all of them
               got to the other side, and no point of a path they followed, nor they, came inside an outline (inside=0);
  - stand      with storeys=1: every building of storeys standing near the start (SWPTEST stand) has a collision body for each of its
               parts, in the world, fixed, at its own place in the table;
  - layers     with storeys=1: every collision layer's ray at that building's walls meets what the game's layer table says, and a body of a
               system group is met or passed by the group's rules (SWPTEST side / groups: world_fit.py);
  - storeys    asked for (`probe swprops storeys=1`, the runners' with a real place): one standing building of storeys hit in its
               lowest one falls storey by storey (building_shots.fall: the batches from the lowest up, dust, the stock's own
               pieces) and its state is recorded for the room (SWPROP state); no building to hit fails;
  - far        with far groups in the table, some far model attached (SWPROP far in); none of a group attached after a
               member's destroyed event (a marked group keeps its singles in their end state: docs §8.3);
  - frames     each SWPTEST frames window's p99 after the first at most MOST_FRAME_P99_MS. Over it never passes: it fails when it is the
               plugin's (more than half the slow frames, > 50 ms, with the props' tick over 4 ms; or, by the plugin's word of the
               game thread and its workers (slow_held=, p99_free=: src/thread_watch.h), its p99 within the limit without the time its
               frames can owe the workers, or most of its slow frames theirs), when over a tenth of the slow frames' time was not seen,
               when the plugin does not say, and when others had not overloaded the machine in that window (overloaded()): whoever's
               it is, the game stuttered. With the machine overloaded by others it measured the machine: INVALID, but for a window
               its own run answers for (by_controls()): waits of the plugin's making next to none, and the same stretch of the
               track, laps apart in the same launch (so the same DLL), flown within the limit often enough. That one is listed with
               the windows it was held against, and does not void the run;
  - tick       each SWPTEST frames window's tick p99 after the first at most MOST_TICK_P99_US by the wall clock. Over it never
               passes: the props' own when their thread's processor time (tick_cpu_p99_us) is over it too, or was not measured,
               or other processes had not overloaded the machine (it waited for something of ours, or for the game's own other
               threads); with it under and the machine overloaded by others in that very window (overloaded()) the window measured the machine: INVALID, the run to be done again.
               A tick that stood in a wait one of the plugin's workers can have been behind (tick_held_ms= of the window) is no matter of
               the machine: with one the window fails, and so does any SWPTEST stall whose tick_held= is over MOST_TICK_HELD_MS; but for
               what a landing means to wait (feet_ms=, sp::kFeetWaitMs at most);
  - teardown   every `SWPROP gone` with own_bodies=0 (the props' bodies all left the world);
  - obstacles  every SWPROP summary with obstacles_in - obstacles_out = obstacles_live (each one registered let go
               exactly once, the held ones counted), some registered (the last obstacles_in > 0); each SWPTEST obstacles
               row (after the first) with in_world >= LEAST_IN_WORLD of held (the AI worlds took them: their own
               reference beside ours);
  - destroyed  each SWPTEST destroyed id: the collapse hook saw it fall (SWPROP fell: slot 14 with +0x188 set), its
               destroyed event posted (SWPROP state kind=3) and, after its block was recycled (a SWPROP gone of it
               past the destroy), a replay built destroyed: flag=1 (slot 15 refuses it: no collapse played again), and
               with a `_gr` its ground drawn (render != 0), without one nothing built (none=1); no object let go by the
               stock that had not fallen (SWPROP let go fell=0);
  - broken     each SWPTEST broke id: a later replay with its template part in omit;
  - memory     the racetrack's SWMEM lap rows: the median of the two-lap commit changes, halved, from the second lap on
               at most MOST_LAP_MEDIAN_MB, from at least LEAST_LAPS lap-to-lap changes (INVALID from fewer). Robust to a one-time step such
               as the test range's own ~62 MB (it touches two of them; the largest one-lap step is printed, not judged)
               and to the heap's lap-to-lap swing (swprops8: +1.7 / -1.3 / +1.3 / -1.2 / +1.7 MB, a median one-lap change
               of +1.30 MB over a commit that went 9388.7 -> 9390.9 MB in five laps: a two-lap change cancels the swing). Where every lap
               tells the heap's free room (heap=, heap_commit=) that holds for what is in use, and the commit may have grown on the way as
               long as it has levelled off: the median over the later half of the laps is within it too;
  - registrations  every SWPROP summary: the structure registrations (regs=) as many as the id index's (reg_ids=), none
               without its near item (reg_orphans=0), the collapse states (collapse_states=: they go with their
               registration, BuildingRecordGone) at most regs + probe_regs + STOCK_COLLAPSES (the map's own buildings);
  - stuck      the last SWPROP summary with stuck=0.

  python tests/autopilot/streamworld_props_analyze.py LOG     (the run script calls analyze() itself)
"""
from __future__ import annotations

import sys

import building_shots
import streamworld_analyze as base
import world_fit

MOST_READY_MS = 1500.0
READY_FPS = 60
MOST_FRAME_P99_MS = 50
MOST_TICK_P99_US = 2000.0
MOST_TICK_HELD_MS = 4.0      # one look of the plugin's watch (src/thread_watch.h kEveryMs)
MOST_JUMP_SETTLE_MS = 2500
MOST_UNSEEN = 0.1   # of the slow frames' time
# A machine this loaded takes a ready thread off the processor for milliseconds, or stands it in a page fault or behind the page file's growth.
MOST_CPU, MOST_CPU_PEAK = 80.0, 90.0   # % of all its processors, over the window / in its busiest second
LEAST_COMMIT_MB = 2048.0
INVALID = 'INVALID（无效，需重测）'
EXCUSED = '已由对照排除'
CONTROL_S = 5.0          # s two windows' places in their laps may differ by
LEAST_CONTROLS = 5       # windows of other laps there, within the limit
MOST_AGAINST = 0.2       # of the windows there, those over it (this one among them): more and it is the place, not the moment
MOST_OURS = 0.01         # of the slow frames' time: held by, seen beside or possibly beside the plugin's workers
LEAST_IN_WORLD = 0.9
MOST_LAP_MEDIAN_MB = 1.0
STOCK_COLLAPSES = 64   # the map's own buildings with a collapse state (hit ones; the racetrack hits none of its own)
# Lap-to-lap changes the memory is judged from (12 laps). A step of one lap is in two of the two-lap changes: a median of them is not its
# doing from five on, the later half has five from nine two-lap changes on, and those are ten one-lap ones. Fewer say nothing either way.
LEAST_LAPS = 10

parse = base.parse
crash = base.crash
this_run = base.this_run
rows_since = base.rows_since
log_size = base.log_size
read_launch = base.read_launch
launch_rows = base.launch_rows


def _rows(rows: list[str], tag: str, have: str | None = None) -> list[dict]:
    out = []
    for r in rows:
        if have is not None and have not in r:
            continue
        p = parse(r, tag)
        if p is not None:
            out.append(p)
    return out


def _phases(rows: list[str]) -> tuple[list[tuple[float, dict]], list[tuple[float, float]]]:
    """The run's SWPTEST frames windows with the times they were said at (their ends), and its laps' (first, last) times of day."""
    windows, laps = [], []
    for r in rows:
        at = base._stamp(r)[0]
        if (f := parse(r, 'SWPTEST frames')) is not None:
            windows.append((at, f))
        elif (m := parse(r, 'SWMEM')) is not None and ('phase=lap ' in r or 'phase=flown ' in r):
            laps.append((laps[-1][1] if laps else at - m.get('secs', 0.0), at))
    return windows, laps


def by_controls(rows: list[str], k: int) -> str | None:
    """Why the run's `k`th SWPTEST frames window, over the limit on an overloaded machine, says nothing of the plugin; None: it may."""
    windows, laps = _phases(rows)
    at, f = windows[k]
    whole = [b - a for a, b in laps[:-1]]
    if not whole or not f.get('slow_ms', 0) or f.get('tick_held_ms', 0) - f.get('feet_ms', 0) > 0:
        return None
    period = base.median(whole)

    def place(t: float) -> tuple[int, float] | None:
        return next(((n, t - a) for n, (a, b) in enumerate(laps) if a <= t <= b), None)

    def told(tag: str, key: str) -> float | None:   # of the row said with this window (some 0.01 s after it at most)
        return next((p[key] for r in rows if abs(base._stamp(r)[0] - at) < 0.1 and (p := parse(r, tag)) is not None and p.get('ms') == f['slow_ms'] and key in p), None)
    held, beside, here = told('SWPTEST slow', 'held'), told('SWPTEST waits', 'beside'), place(at)
    if held is None or beside is None or here is None or held + beside + f.get('slow_unseen_ms', 0) > MOST_OURS * f['slow_ms']:
        return None
    same = []
    for t, w in windows[1:]:
        there = place(t)
        if there is None or there[0] == here[0] and t != at:
            continue
        apart = abs(there[1] - here[1])
        if min(apart, abs(period - apart)) <= CONTROL_S:
            same.append((there[0], w.get('p99', float('inf'))))
    good = [x for x in same if x[1] <= MOST_FRAME_P99_MS]
    if len({n for n, _ in good}) < LEAST_CONTROLS or len(same) - len(good) > MOST_AGAINST * len(same):
        return None
    clock = next(r.split(']')[0].split('[')[-1] for r in rows if base._stamp(r)[0] == at and 'SWPTEST frames' in r)
    return (f'{clock} the window {here[1]:.0f} s into lap {here[0] + 1}, p99 {f["p99"]} ms ({held + beside:.0f} of its slow frames\' {f["slow_ms"]} ms held by or beside the '
            f'plugin\'s workers): {len(good)} windows of other laps within {CONTROL_S:.0f} s of there pass ({sum(n < here[0] for n, _ in good)} before it, '
            f'{sum(n > here[0] for n, _ in good)} after), the worst p99 {max(p for _, p in good)} ms; {len(same) - len(good) - 1} others do not')


def overloaded(f: dict) -> list[str]:
    """What of a SWPTEST frames window says others overloaded the machine in it: the game's own processor time and the commit it took in
    the window are not the machine's fault. Without the plugin's others_cpu= the two cannot be told apart: nothing is excused."""
    if 'others_cpu' not in f:
        return []
    out = []
    if f['others_cpu'] >= MOST_CPU or f.get('others_cpu_peak', 0) >= MOST_CPU_PEAK:
        out.append(f'processors {f["others_cpu"]}% busy with other processes, {f.get("others_cpu_peak")}% in their busiest second '
                   f'(with the game {f.get("machine_cpu")}% / {f.get("machine_cpu_peak")}%)')
    grew = max(0, f.get('game_grew_mb', 0))
    if (left := f.get('commit_free_mb', LEAST_COMMIT_MB) + grew) < LEAST_COMMIT_MB:
        out.append(f'{left} MB of commit left before what the game took in it')
    if (longer := f.get('commit_grew_mb', 0) - grew) > 0:
        out.append(f'the page file made {longer} MB longer than the game itself asked for')
    return out


def analyze(rows: list[str]) -> dict:
    invalid: list[str] = []
    why: list[str] = []
    notes: list[str] = []
    crashed = crash(rows)
    why += crashed
    if not any('SWRUN done' in r for r in rows):
        why.append('the racetrack not done (no `SWRUN done`)')
    tables = _rows(rows, 'SWPROP table', 'templates=')
    if not tables or not tables[-1].get('props'):
        why.append('no props table read (SWPROP table ... props=)')
    armed = _rows(rows, 'SWPTEST armed')
    if not armed:
        why.append('the probe never armed (SWPTEST armed)')
    elif not armed[-1].get('destroyed') or armed[-1].get('destroyed') != armed[-1].get('asked_destroy'):
        why.append(f'the probe destroyed {armed[-1].get("destroyed")} of {armed[-1].get("asked_destroy")} asked')

    # --- the walk ---
    if any(p.get('walk') for p in _rows(rows, 'SWPTEST start')):
        walked = _rows(rows, 'SWPTEST path')
        if not walked:
            why.append('the walk asked for never ended (no SWPTEST path)')
        else:
            p = walked[-1]
            n = p.get('walkers', 0)
            if not n:
                why.append('no soldier was sent across a prop: ' + next((r for r in rows if 'SWPTEST walk start' in r), 'no SWPTEST walk start'))
            if p.get('inside', 0):
                why.append(f'{p["inside"]} of {p.get("points")} path points inside an outline: ' + '; '.join(
                    f'id {w.get("id")} {w.get("inside")} up to {w.get("deepest")} m deep (itself {w.get("body")}, at {w.get("at")})' for w in _rows(rows, 'SWPTEST walker') if w.get('inside')))
            if p.get('arrived', 0) != n:
                why.append(f'{p.get("arrived")} of {n} walkers got round their prop: ' + '; '.join(
                    f'id {w.get("id")} lost={w.get("lost")} ordered={w.get("ordered")} left={w.get("left")} m'
                    for w in _rows(rows, 'SWPTEST walker') if not w.get('arrived')))
            if n and not p.get('points', 0) > n:
                why.append(f'{p.get("points")} path points judged for {n} walkers')
            notes.append(f'{p.get("arrived")} of {n} walkers got round a prop, {p.get("inside")} of {p.get("points")} path points in an outline')

    # --- a building of storeys hit in its lowest one ---
    if any(p.get('storeys') for p in _rows(rows, 'SWPTEST start')):
        stand = _rows(rows, 'SWPTEST stand', 'buildings=')
        if not stand or not stand[-1].get('buildings'):
            why.append('no building of storeys looked at where it stands (no SWPTEST stand)')
        else:
            p = stand[-1]
            if p.get('lacking', 1) or not p.get('bodies', 0) >= p.get('parts', 0) >= p['buildings']:
                each = [f'id {x.get("id")} ({x.get("template")}) {x.get("with_body")} of {x.get("parts")}' for x in _rows(rows, 'SWPTEST stand lacks')]
                why.append(f'{p.get("lacking")} of {p["buildings"]} buildings of storeys with fewer collision bodies than parts: ' + '; '.join(each))
            why += [f'{p[k]} {what} (of {p.get("bodies")} bodies, {p["buildings"]} buildings; the furthest {p.get("most_off")} m, id {p.get("worst")})'
                    for k, what in (('away', 'buildings stand away from their place in the table'), ('not_added', 'collision bodies the world has not let in'),
                                    ('not_fixed', 'collision bodies that are not fixed')) if p.get(k, 1)]
            notes.append(f'{p["buildings"]} buildings of storeys stand at their place, {p.get("bodies")} bodies')
            why += world_fit.sides(rows) + world_fit.groups(rows)
        at = next((i for i, r in enumerate(rows) if 'SWPTEST storeys id=' in r), None)
        h = parse(rows[at], 'SWPTEST storeys') if at is not None else None
        if at is None or not h:
            why.append('no building of storeys was hit (no SWPTEST storeys)')
        elif not h.get('hit') or not h.get('registered'):
            why.append('no building of storeys was hit: ' + rows[at].partition(' ')[2])
        else:
            # The probe hits again before another wall when nothing came of the first hit: what follows is not the first's fall.
            second = next((i for i in range(at + 1, len(rows)) if 'SWPTEST storeys again' in rows[i]), None)
            came = building_shots.fall(rows[:second], at, str(h['record']), h['parts'])
            if second is not None:
                inner = building_shots.fall(rows, second, str(h['record']), h['parts'])
                why.append(f'building id {h["id"]}: nothing came of the hit at its wall, hit again at another it '
                           + ('fell' if inner['cracks'] else 'did not fall either') + ' (BLAST / BUILDING HIT rows say where the hit went)')
            why += [f'building id {h["id"]} ({h["parts"]} storeys), its lowest storey hit: {w}' for w in came['why']]
            if not any(f.get('id') == h['id'] for f in _rows(rows[at:], 'SWPROP state')):
                why.append(f'building id {h["id"]}: its fall was never recorded (no SWPROP state)')
            notes.append(f'building id {h["id"]} of {h["parts"]} storeys fell in {came["cracks"]} batches, {came["releases"]} came loose, '
                         f'{came["debris_pieces"]} native pieces')

    # Rows in order with their index, to pair what came after what.
    indexed = list(enumerate(rows))

    # --- pop-in ---
    ready = [(i, p) for i, r in indexed for p in [parse(r, 'SWPROP ready')] if p]
    if not ready:
        why.append('no block made ready (SWPROP ready)')
    worst = max((p.get('ms', 0.0) for _, p in ready), default=0.0)
    stalled = []
    for _, p in ready:
        most = MOST_JUMP_SETTLE_MS if p.get('jump', 0) else MOST_READY_MS
        if p.get('ms', 0.0) <= most:
            pass
        elif 'ticks' in p and p['ticks'] <= most * READY_FPS / 1000:
            stalled.append(f'{p.get("block")} {p.get("ms"):.0f} ms in {p["ticks"]} ticks')
        else:
            after = ' after a jump' if p.get('jump', 0) else ''
            why.append(f'block {p.get("block")} ready {p.get("ms")} ms after its publish{after} > {most:.0f}'
                       + (f' ({p["ticks"]} ticks)' if 'ticks' in p else ''))
        if p.get('failed', 0):
            why.append(f'block {p.get("block")}: {p.get("failed")} items failed to place')
    notes.append(f'{len(ready)} blocks made ready, the worst {worst:.0f} ms after its publish')
    if stalled:
        notes.append(f'{len(stalled)} blocks over the ms but within the ticks (frames stalled): ' + '; '.join(stalled))

    # --- near ---
    near = _rows(rows, 'SWPTEST near')
    if len(near) < 2:
        why.append('fewer than 2 SWPTEST near windows')
    for n in near[1:]:
        if n.get('missing_frames', 0):
            why.append(f'{n.get("missing_frames")} of {n.get("frames")} frames with up to {n.get("missing_max")} buildable singles '
                       f'within {n.get("r")} m not standing (speed up to {n.get("speed_max")} m/s)')
    if near:
        notes.append(f'near radius {near[-1].get("r")} m, the fastest {max(n.get("speed_max", 0.0) for n in near):.0f} m/s')

    # --- far ---
    far_in = [(i, p) for i, r in indexed for p in [parse(r, 'SWPROP far in')] if p]
    if tables and tables[-1].get('fars') and not far_in:
        why.append(f'{tables[-1].get("fars")} far groups in the table, no far model attached (SWPROP far in)')
    notes.append(f'{len(far_in)} far models attached')

    # --- jumps ---
    jumps = _rows(rows, 'SWPTEST jump')
    cut = 0
    for j in jumps:
        if j.get('missing_ms', 0) > MOST_JUMP_SETTLE_MS:
            why.append(f'after a {j.get("d")} m jump near singles missing for {j.get("missing_ms")} ms > {MOST_JUMP_SETTLE_MS}')
        elif j.get('cut', 0):
            cut += 1
    if jumps:
        notes.append(f'{len(jumps)} jumps, near singles all in at most {max(j.get("missing_ms", 0) for j in jumps)} ms after one'
                     + (f' ({cut} cut short by the next jump)' if cut else ''))

    # --- frames ---
    frames = _rows(rows, 'SWPTEST frames')
    excused: list[str] = []
    for k, f in enumerate(frames[1:], 1):
        p99 = f.get('p99', 0.0)
        if 'tick_p99_us' in f and f.get('tick_p99_us', 0) > MOST_TICK_P99_US:
            said = f'a 10 s window\'s props tick p99 {f.get("tick_p99_us")} us > {MOST_TICK_P99_US:.0f}'
            own, load = f.get('tick_cpu_p99_us', -1), overloaded(f)
            waited = f.get('tick_held_ms', 0) - f.get('feet_ms', 0)
            if own < 0:
                why.append(said + ', the thread\'s own processor time not measured')
            elif own > MOST_TICK_P99_US:
                why.append(f'{said}, {own} us of it the thread\'s own work')
            elif load and 'tick_held_ms' not in f:
                why.append(f'{said}, whether it waited for the plugin\'s own workers not said')
            elif waited > 0:
                why.append(f'{said}, {waited:.0f} ms of the window\'s ticks in a wait one of the plugin\'s own workers can have been behind')
            elif load:
                invalid.append(f'{said}, but only {own} us of processor time (p99) and the machine overloaded: ' + ', '.join(load))
            else:
                why.append(f'{said}, {own} us of processor time (p99) and the machine not overloaded: the tick waited')
        if p99 <= MOST_FRAME_P99_MS:
            continue
        if 'slow' not in f:
            why.append(f'a 10 s window\'s frame p99 {p99} ms > {MOST_FRAME_P99_MS:.0f}')
            continue
        slow, own, load = f.get('slow', 0), f.get('slow_tick', 0), overloaded(f)
        told = 'slow_held' in f
        held, slow_ms, unseen = f.get('slow_held', 0), f.get('slow_ms', 0), f.get('slow_unseen_ms', 0)
        free = f.get('p99_free', 0.0)
        said = f'a 10 s window\'s frame p99 {p99} ms > {MOST_FRAME_P99_MS:.0f}'
        if own * 2 > slow:
            why.append(f'{said}: {own} of its {slow} slow frames in the props\' tick')
        elif not told:
            why.append(f'{said}: whether its {slow} slow frames waited for the plugin\'s workers not said')
        elif unseen > MOST_UNSEEN * slow_ms:
            why.append(f'{said}: {unseen} of its slow frames\' {slow_ms} ms not seen, whose they are is not known')
        elif free <= MOST_FRAME_P99_MS or held * 2 > slow:
            why.append(f'{said}, {free} ms without the time the plugin\'s workers can have held: {held} of its {slow} slow frames their doing')
        elif load and (answer := by_controls(rows, k)):
            excused.append(f'{answer}; the machine overloaded: ' + ', '.join(load))
        elif load:
            invalid.append(f'{said} ({free} without the plugin\'s workers, {own}/{slow} slow in the props\' tick), the machine overloaded: ' + ', '.join(load))
        else:
            why.append(f'{said} with the machine not overloaded ({free} without the plugin\'s workers, {own}/{slow} slow in the props\' tick):'
                       ' the game stuttered, by what is not known')
    for f in frames[1:]:
        if 'tick_held_ms' in f and (waited := f['tick_held_ms'] - f.get('feet_ms', 0)) > 0:
            notes.append(f'{waited:.0f} ms of a window\'s ticks in a wait one of the plugin\'s workers can have been behind')
    for s in _rows(rows, 'SWPTEST slow', 'game_ready=')[1:]:
        if s.get('ms', 0) >= 1000:
            notes.append(f'slow frames of {s["ms"]} ms: the game thread on a processor {s.get("game_run")}, ready without one {s.get("game_ready")}, '
                         f'at a page {s.get("game_page")}, a lock {s.get("game_lock")}, in another wait {s.get("game_wait")} (for what: SWPTEST waits); the plugin\'s '
                         f'workers at work in {s.get("worker_at")} of them (their state unknown in {s.get("worker_unknown")}), they can have held {s.get("held")}')
    for w in _rows(rows, 'SWPTEST waits')[1:]:
        if w.get('ms', 0) >= 200:
            notes.append(f'slow frames of {w["ms"]} ms: the game thread\'s waits by the kernel\'s reason number {w.get("game_why")}; the render thread ready '
                         f'without a processor {w.get("render_ready")}, at a lock {w.get("render_lock")}, in another wait {w.get("render_wait")} ({w.get("render_why")}); '
                         f'{w.get("beside")} waited beside a worker at work with neither at a lock (not counted as the worker\'s); '
                         f'base priorities game {w.get("game_base")} render {w.get("render_base")} worker {w.get("worker_base")}')
    # The build worker takes the renderer's own lock: below the thread that waits for it, whoever has the processors decides how long.
    for w in _rows(rows, 'SWPTEST waits'):
        if w.get('worker_base', 0) and w['worker_base'] < max(w.get('game_base', 0), w.get('render_base', 0)):
            why.append(f'the build worker\'s base priority {w["worker_base"]} below the game\'s {w.get("game_base")} or the render thread\'s {w.get("render_base")}')
            break
    grown = _rows(rows, 'SWMEM grown')
    if grown:
        last = [g for g in grown if g.get('n') == grown[-1].get('n')]
        notes.append(f'the heap\'s kinds that grew the most from lap {last[0].get("since")} to {last[0].get("n")}: ' + '; '.join(
            f'{g.get("blocks")} more of {g.get("bytes")} bytes{" (" + str(g["begins"]) + ")" if g.get("begins") not in (None, 0, "0") else ""}, {g.get("kb")} KB'
            for g in last[:6]))
    traced = _rows(rows, 'SWMEM traced')
    if traced:
        t = traced[-1]
        leaks = [x for x in _rows(rows, 'SWMEM leak') if x.get('n') == t.get('n')]
        notes.append(f'the blocks of {t.get("bytes")} bytes still there a lap after they were made, at n={t.get("n")} ({t.get("unnoted")} of nobody known, '
                     f'{t.get("lost")} not noted): ' + ('; '.join(f'{x.get("blocks")} by {x.get("by")}' for x in leaks[:3]) or 'none'))
    stalls = _rows(rows, 'SWPTEST stall')
    for x in stalls:
        # Rows from before the plugin said tick_held= (run 12): the most it can have been, by the tick's waits and the frame's held.
        waited = x.get('tick_held', min(x.get('held', 0), sum(x.get(k, 0) for k in ('tick_page', 'tick_lock', 'tick_wait')))) - x.get('feet_ms', 0)
        if waited > MOST_TICK_HELD_MS:
            why.append(f'a {x.get("ms")} ms frame\'s props tick stood {waited:.0f} ms in a wait one of the plugin\'s own workers can have been behind '
                       f'({x.get("top")})')
    if stalls:
        mine = [x for x in stalls if x.get('tick_us', 0) > 4000]
        notes.append(f'{len(stalls)} frames over 200 ms, {len(mine)} with the props\' tick over 4 ms')
    if len(frames) < 2:
        why.append('fewer than 2 SWPTEST frames windows')
    else:
        notes.append(f'frame p99 worst {max(f.get("p99", 0.0) for f in frames[1:]):.2f} ms over {len(frames) - 1} windows')

    # --- teardown ---
    gone = _rows(rows, 'SWPROP gone')
    for g in gone:
        if g.get('own_bodies', 0) != 0:
            why.append(f'block {g.get("block")} gone with {g.get("own_bodies")} of its props\' bodies still in the world')
    notes.append(f'{len(gone)} blocks torn down')

    # --- obstacles ---
    summaries = _rows(rows, 'SWPROP summary')
    for m in summaries:
        if m.get('obstacles_in', 0) - m.get('obstacles_out', 0) != m.get('obstacles_live', 0):
            why.append(f'obstacles in {m.get("obstacles_in")} - out {m.get("obstacles_out")} != held {m.get("obstacles_live")}')
    # --- registrations ---
    for m in summaries:
        if 'regs' not in m:
            why.append('a SWPROP summary without its registration counts (regs=)')
            break
        regs, probe = m.get('regs', 0), m.get('probe_regs', 0)
        if m.get('reg_ids') != regs:
            why.append(f'registrations {regs} != the id index\'s {m.get("reg_ids")}')
        if m.get('reg_orphans') != 0:
            why.append(f'{m.get("reg_orphans")} registrations without their item (reg_orphans)')
        if m.get('collapse_states', 0) > regs + probe + STOCK_COLLAPSES:
            why.append(f'collapse states {m.get("collapse_states")} > registrations {regs} + {probe} + {STOCK_COLLAPSES}')
    if summaries and 'regs' in summaries[-1]:
        notes.append(f'registrations at the end {summaries[-1]["regs"]}, collapse states {summaries[-1].get("collapse_states")}')
    registered = summaries[-1].get('obstacles_in', 0) if summaries else 0
    if registered <= 0:
        why.append('no obstacle registered (SWPROP summary obstacles_in=)')
    seen = _rows(rows, 'SWPTEST obstacles')
    for o in seen[1:]:
        if o.get('held', 0) and o.get('in_world', 0) < LEAST_IN_WORLD * o['held']:
            why.append(f'obstacles in the AI worlds {o.get("in_world")} of {o.get("held")} held')
    notes.append(f'{registered} obstacles registered')

    # --- destroyed / broken replays ---
    for i, r in indexed:
        d = parse(r, 'SWPTEST destroyed')
        if d:
            pid = d.get('id')
            posted = [j for j, rr in indexed[i + 1:] for e in [parse(rr, 'SWPROP state')] if e and e.get('id') == pid and e.get('kind') == 3]
            if not any(f.get('id') == pid for _, rr in indexed[i + 1:] for f in [parse(rr, 'SWPROP fell')] if f):
                why.append(f'destroyed id {pid}: the collapse hook never saw it fall (no SWPROP fell)')
            if not posted:
                seen = [w for w in _rows(rows, 'SWPTEST watch') if w.get('id') == pid]
                why.append(f'destroyed id {pid}: no destroyed event posted' + (
                    f' (last seen: st={seen[-1].get("st")} alive={seen[-1].get("alive")} flag={seen[-1].get("flag")} '
                    f'records={seen[-1].get("records")})' if seen else ''))
            elif d.get('group', -1) >= 0:
                g = d['group']
                if any(j > posted[0] and p.get('group') == g for j, p in far_in):
                    why.append(f'destroyed id {pid}: its group {g}\'s far model attached again after the event (a whole block shown)')
            # Gone whole: one wanted again while it was let go (SWPROP back) kept what still stood, this one with it.
            torn = [j for j, rr in indexed[i + 1:] for t in [parse(rr, 'SWPROP gone')] if t and t.get('block') == d.get('block')]
            later = [p for j, rr in indexed[i + 1:] for p in [parse(rr, 'SWPROP replay')] if p and p.get('id') == pid]
            if not torn:
                why.append(f'destroyed id {pid}: its block {d.get("block")} never recycled after the destroy')
            elif not [p for j, rr in indexed if j > torn[0] for p in [parse(rr, 'SWPROP replay')] if p and p.get('id') == pid]:
                # One with a far group is built marked near or not (§8.1); one with none only near: after the recycle it
                # had to be built again only if it came near (the watch's want=1, or dist= within the near radius:
                # near then, so wanted). A watch without want=, or whose dist= is not a measurement (negative: the
                # plugin had no distance to give, e.g. before it measured a recycled block's prop from the table),
                # cannot tell, so it is not taken as off the way.
                watch = [w for j, rr in indexed if j > torn[0] for w in [parse(rr, 'SWPTEST watch')] if w and w.get('id') == pid]
                near_r = next((n.get('r') for n in _rows(rows, 'SWPTEST near') if n.get('r')), 500)
                came = [w for w in watch if w.get('want') == 1 or (0 <= w.get('dist', -1) <= near_r)]
                unmeasured = [w for w in watch if 'want' not in w or not isinstance(w.get('dist'), (int, float)) or w['dist'] < 0]
                if d.get('group', -1) >= 0 or came or not watch or unmeasured:
                    why.append(f'destroyed id {pid}: never built again after its block was recycled' + (
                        f' (came near: want={came[0].get("want")} dist={came[0].get("dist")})' if came else
                        f' (cannot tell it stayed away: {len(unmeasured)} of {len(watch)} watches without a measured '
                        f'want= / dist=)' if unmeasured else ''))
                else:
                    notes.append(f'destroyed id {pid}: not near again after its block was recycled (no far group: built near '
                                 f'only; nearest {min(w["dist"] for w in watch):.0f} m of {len(watch)} watches), not judged')
            for p in later:
                if p.get('none') == 1:
                    if d.get('gr') == 1:
                        why.append(f'destroyed id {pid}: built as nothing though its template has a _gr')
                    continue
                if p.get('destroyed') != 1 or p.get('flag') != 1:
                    why.append(f'destroyed id {pid}: replayed destroyed={p.get("destroyed")} flag={p.get("flag")} (a collapse could play)')
                if d.get('gr') == 1 and not p.get('render'):
                    why.append(f'destroyed id {pid}: its _gr ground not registered for drawing (render=0)')
                if d.get('gr') == 0:
                    why.append(f'destroyed id {pid}: built though its template has no _gr (none=1 expected)')
        b = parse(r, 'SWPTEST broke')
        if b:
            pid, k = b.get('id'), b.get('tpart', -1)
            later = [p for _, rr in indexed[i + 1:] for p in [parse(rr, 'SWPROP replay')] if p and p.get('id') == pid]
            if not later:
                why.append(f'broken id {pid}: never built again')
            for p in later:
                omit = p.get('omit', '0x0')
                bits = int(omit, 16) if isinstance(omit, str) else int(omit)
                if k < 0 or not bits >> k & 1:
                    why.append(f'broken id {pid}: replayed with omit {omit}, part {k} not left out')

    for g in _rows(rows, 'SWPROP let go'):
        if g.get('fell') == 0:
            why.append(f'prop {g.get("id")} in block {g.get("block")}: its object let go by the stock though it never fell')

    # --- memory ---
    laps = [m for m in _rows(rows, 'SWMEM') if m.get('phase') == 'lap' and base._finite(m.get('commit'))]
    commits = [float(m['commit']) for m in laps]
    deltas = [b - a for a, b in zip(commits[1:], commits[2:])]   # from the second lap on
    if len(deltas) < LEAST_LAPS:
        invalid.append(f'memory not judged: {len(deltas)} lap-to-lap changes < {LEAST_LAPS} (fly further: --dist)')
    else:
        twos = lambda all_: [(b - a) / 2 for a, b in zip(all_[1:], all_[3:])]   # noqa: E731
        med = base.median(twos(commits))
        # What the heap keeps committed and has handed to nobody (the free room between its blocks) is no leak while it levels off: what
        # is in use is the commit without it. Known only where every lap says it.
        spare = [m['heap_commit'] - m['heap'] for m in laps if base._finite(m.get('heap')) and base._finite(m.get('heap_commit'))]
        used = [c - s for c, s in zip(commits, spare)] if len(spare) == len(commits) else None
        held = [m for m in _rows(rows, 'SWMEM props') if 'blocks' in m]
        if used is None:
            if not abs(med) <= MOST_LAP_MEDIAN_MB:
                why.append(f'memory grows {med:.2f} MB a lap (median two-lap change from the second lap, halved) > {MOST_LAP_MEDIAN_MB}'
                           ' (what of it is in use is not said: no heap= in every SWMEM lap row)')
        else:
            live, all_ = base.median(twos(used)), twos(commits)
            last = base.median(all_[len(all_) // 2:])   # the later half's trend: one low (or high) reading at the end is not one
            if not abs(live) <= MOST_LAP_MEDIAN_MB:
                why.append(f'memory in use grows {live:.2f} MB a lap (median two-lap change from the second lap, halved, of the commit without the heap\'s free room) > {MOST_LAP_MEDIAN_MB}')
            if not abs(med) <= MOST_LAP_MEDIAN_MB and not abs(last) <= MOST_LAP_MEDIAN_MB:
                late = lambda of: base.median(twos(of)[len(all_) // 2:])   # noqa: E731
                why.append(f'the memory committed grows on: {med:.2f} MB a lap, still {last:.2f} in the later half of the laps > {MOST_LAP_MEDIAN_MB} '
                           f'(there what is in use {late(used):+.2f}, the heap\'s free room {late(spare):+.2f})')
            notes.append(f'memory by the lap: in use {" ".join(f"{u:.1f}" for u in used)}, the heap\'s free room {" ".join(f"{s:.1f}" for s in spare)} MB')
        for k in ('blocks', 'singles', 'fars', 'ready', 'going', 'obstacles', 'regs', 'slots', 'retired', 'left', 'states', 'ground', 'body_slots'):
            if held:
                notes.append(f'held at each lap\'s end: {k} ' + ' '.join(str(h.get(k)) for h in held))
        step = max(deltas, key=abs)
        notes.append(f'memory: median {med:+.2f} MB a lap over {len(deltas)} laps (one-lap median {base.median(deltas):+.2f}), '
                     f'the largest step {step:+.1f} MB')

    # --- stuck ---
    if not summaries:
        why.append('no SWPROP summary')
    elif summaries[-1].get('stuck', 0) != 0:
        why.append(f'{summaries[-1].get("stuck")} blocks stuck (objects that would not expire)')
    return {'ok': not why and not invalid, 'why': why, 'invalid': invalid, 'excused': excused, 'notes': notes}


def table(result: dict, label: str = '') -> tuple[list[str], bool]:
    lines = [f'streamed props {label}'.rstrip()]
    lines += ['  ' + n for n in result['notes']]
    lines += ['  FAIL ' + w for w in result['why']]
    lines += [f'  {INVALID} {w}' for w in result['invalid']]
    lines += [f'  {EXCUSED} {w}' for w in result['excused']]
    return lines, result['ok']


def main(argv: list[str]) -> int:
    if len(argv) != 1:
        print(__doc__)
        return 2
    with open(argv[0], encoding='utf-8', errors='replace') as f:
        rows = this_run(f.read().splitlines())
    result = analyze(rows)
    lines, ok = table(result)
    print('\n'.join(lines))
    print('PASS' if ok else 'FAIL' if result['why'] else INVALID)
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
