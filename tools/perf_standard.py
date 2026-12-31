"""One measurement, one verdict: thread CPU time turned into the machine's standard ms, disturbed seconds dropped, an
interval, a stop line written before the run, and the results kept so nothing is measured twice.

  python tools/perf_standard.py list [TEXT]          the results kept (scenario, settings or DLL containing TEXT)
  python tools/perf_standard.py show ID              one of them
  python tools/perf_standard.py compare ID_A ID_B [--side A|B] [--stop "step>=1.0"]
                                                     two launches (two DLLs): standard ms only, the error between launches in it
  python tools/perf_standard.py judge RUN_OUT [--stop ...]   a perfrun output folder judged again, nothing run
  python tools/perf_standard.py calibrate            the machine's standard state measured anew (another ruler id: results
                                                     kept under the old one are no longer compared)

What is measured. The plugin's PERF STD rows (src/perf_standard.h, PerfProbe=1), one a second: the cycles each part of the
frame had on its thread. A thread pushed off its core or waiting adds nothing, so the wall clock is in no conclusion here.
  game     what a frame that takes one step costs the game thread up to its wait for the renderer: the step, and the rest of
           a frame. (Not the plain mean a frame: at 160 fps a faster build takes fewer steps a frame, and its mean would
           fall for that alone.)
  step     System::update's steps, a step; its phases ai (the step's setup in it), pre, havok, object, camera, a step
  draw     recording the frame, a frame
  render   the render thread, a frame
  process  every thread of the game, a frame (reference only, no stop line: it moves with the frame rate)

The standard ms. The same work costs more cycles when the cores hold a lower clock, when another process sits on the
other half of the core, or when others use the memory. A fixed piece of work (common/edf/cost_ruler.h) runs on the game
thread and on the render thread every 100 ms between their own work, so it sees what they see. Its cost over the standard one
(this machine's undisturbed state, kept in ruler-standard.json) is the factor the thread's CPU time is divided by. MIXES
says how its parts make one factor, and what is done about not knowing a phase's own mix.
"""
from __future__ import annotations

import dataclasses
import hashlib
import json
import math
import os
import re
import statistics
import subprocess
import sys
import time

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RULER = os.path.join(ROOT, 'build', 'perf_ruler.exe')
PHASES = ('ai', 'pre', 'havok', 'object', 'camera')
METRICS = ('game', 'step', *PHASES, 'draw', 'render')   # what a stop line may name
ALL_METRICS = (*METRICS, 'process')
PARTS = ('clock', 'core', 'l3', 'dram')

# How the ruler's parts make one factor. A phase lies somewhere between all computing (its cycles follow `core`) and all waiting for
# memory (`dram`): tools/perf_ruler_trial.py's phases do, both ends met. Where is not known, so the middle gives the numbers and every
# interval is the union over the middle and both ends: narrow while the two parts are alike, wide once memory alone is dear. `clock` (inside
# `core`: apart from it, the other half of the core) and `l3` (too jumpy from one second to the next) are shown, not used.
MIXES = ({'core': 0.5, 'dram': 0.5}, {'core': 1.0}, {'dram': 1.0})
MEMORY_FULL = 1.2       # `dram` past this: the bandwidth itself is short, and plain copying gets dearer than any ruler part says (memory_error)
CROSS_RUN = 0.10        # between launches: the share of a standard ms two equal builds may differ by (docs/agent/agent-rules-detail.md)
# A second is dropped by the ruler alone, never by the costs it is there to judge.
READINGS_MIN = 5        # of about 10 a second: fewer and the factor is not known
JUMP = {'core': 0.12, 'dram': 0.25}     # away from the middle of its leg's seconds: a disturbance that came or went (alike_pairs: of its pair)
RANGE = {'core': 1.8, 'dram': 2.3}      # past what the ruler was tried under (perf_ruler load, 6 threads)
KEPT_SHARE, KEPT_MIN = 0.4, 3           # a leg with fewer seconds left is out, and its pair with it
PAIRS_MIN = 4                           # fewer A/B pairs: no interval worth a verdict
T95 = (12.71, 4.30, 3.18, 2.78, 2.57, 2.45, 2.36, 2.31, 2.26, 2.23, 2.20, 2.18, 2.16, 2.14, 2.13, 2.12, 2.11, 2.10, 2.09, 2.09,
       2.08, 2.07, 2.07, 2.06, 2.06, 2.06, 2.05, 2.05, 2.05, 2.04)

_COST = r'(\d+)/(-?\d+)'
ROW = re.compile(
    r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF STD ruler=(\S+) begin=(\d+) end=(\d+) hz=(\d+) tsc=(\d+) frames=(\d+) steps=(\d+) '
    r'worst=(\d+) ' + ' '.join(f'{n}={_COST}' for n in ('game', 'step', 'draw', *PHASES)) + r' render=(\d+) process=(\d+) '
    r'game_ruler=(\d+):(\d+)/(\d+)/(\d+)/(\d+) render_ruler=(\d+):(\d+)/(\d+)/(\d+)/(\d+) spent=(\d+) others=([\d.]+) cores=(\d+)')


# --- The rows ---

@dataclasses.dataclass
class Window:
    """One PERF STD row: `ms` each metric's CPU time (this machine's now), `wall` the same stretches by the clock (none for
    render and process), the two rulers' parts in ns, the cores others used."""
    ruler: str
    end: float          # the row's stamp, a time of day in seconds
    seconds: float
    frames: int
    steps: int
    ms: dict
    wall: dict
    gauge: dict         # 'game' / 'render' -> {part: ns}, {} when it took too few readings
    others: float
    spent: float        # the ruler's own share of a core


def parse_row(line: str) -> Window | None:
    m = ROW.search(line)
    if not m:
        return None
    g = iter(m.groups())
    stamp = int(next(g)) * 3600 + int(next(g)) * 60 + float(next(g))
    ruler = next(g)
    begin, end, hz, tsc, frames, steps, _worst = (int(next(g)) for _ in range(7))
    seconds = (end - begin) / hz
    cycles, ticks = {}, {}
    for name in ('game', 'step', 'draw', *PHASES):
        cycles[name], ticks[name] = int(next(g)), int(next(g))
    cycles['render'], cycles['process'] = int(next(g)), int(next(g))
    gauge = {}
    if seconds <= 0 or tsc <= 0:
        return None
    a_ms = tsc / seconds / 1000   # Windows counts a thread's cycles in the time stamp counter's
    for side in ('game', 'render'):
        n = int(next(g))
        parts = {p: int(next(g)) / a_ms * 1e6 for p in PARTS}
        gauge[side] = parts if n >= READINGS_MIN and all(parts.values()) else {}
    spent, others = int(next(g)), float(next(g))
    ms = {k: v / a_ms for k, v in cycles.items()}
    wall = {k: v / hz * 1000 for k, v in ticks.items()}
    for costs in (ms, wall):   # a step, a frame; game: a frame taking one step
        rest = costs['game'] - costs['step']
        for name in ('step', *PHASES):
            costs[name] = costs[name] / steps if steps else math.nan
        for name in ('draw', 'render', 'process'):
            if name in costs:
                costs[name] = costs[name] / frames if frames else math.nan
        costs['game'] = costs['step'] + rest / frames if frames else math.nan
    return Window(ruler, stamp, seconds, frames, steps, ms, wall, gauge, others, spent / tsc)


def _tod(t: float) -> float:
    lt = time.localtime(t)
    return lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec + (t % 1)


def read_windows(log: str, window: tuple[float, float] | None = None) -> list[Window]:
    """The rows of `log` lying wholly inside `window` (wall-clock seconds, over midnight too), all of them without one."""
    out = []
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            for line in f:
                w = parse_row(line) if 'PERF STD ruler=' in line else None
                if w is None:
                    continue
                if window is not None:
                    since = (w.end - _tod(window[0]) + 43200) % 86400 - 43200
                    if not (since - w.seconds >= -0.25 and since <= window[1] - window[0] + 0.5):
                        continue
                out.append(w)
    except OSError:
        pass
    return out


# --- The machine's standard state ---

def home() -> str:
    return os.environ.get('EDF6_PERF_HOME') or os.path.join(os.environ.get('APPDATA') or os.path.expanduser('~'), 'EDF6AllForces')


def cpu_name() -> str:
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'HARDWARE\DESCRIPTION\System\CentralProcessor\0') as key:
            return ' '.join(str(winreg.QueryValueEx(key, 'ProcessorNameString')[0]).split())
    except (ImportError, OSError):
        import platform
        return platform.processor() or 'unknown'


def _run_ruler(*args: str) -> str:
    if not os.path.isfile(RULER):
        raise SystemExit(f'no {RULER}: cmake --build build --target perf_ruler')
    return subprocess.run([RULER, *args], capture_output=True, text=True, check=True).stdout.strip()


def make_standard(raw: dict, cpu: str) -> dict:
    parts = {p: raw[p] / raw['hz'] * 1e9 for p in PARTS}
    text = json.dumps([cpu, raw['ruler'], {p: round(v, 3) for p, v in parts.items()}])
    return {'id': hashlib.sha256(text.encode()).hexdigest()[:8], 'cpu': cpu, 'ruler': raw['ruler'], 'ns': parts,
            'median_ns': {p: raw[p + '_median'] / raw['hz'] * 1e9 for p in PARTS}, 'readings': raw['readings'],
            'made': time.strftime('%Y-%m-%d %H:%M:%S')}


def standard(fresh: bool = False) -> dict:
    """ruler-standard.json: this machine's, made the first time (8 s, one thread, mostly asleep) and again when the processor or
    the ruler is another one. A machine never idle is fine: the 5th percentile of thousands of readings is taken, and a
    standard a little off scales every result alike."""
    path = os.path.join(home(), 'ruler-standard.json')
    cpu, ruler = cpu_name(), _run_ruler('id')
    if not fresh:
        try:
            with open(path, encoding='utf-8') as f:
                kept = json.load(f)
            if kept['cpu'] == cpu and kept['ruler'] == ruler and all(kept['ns'][p] > 0 for p in PARTS):
                return kept
            print(f'ruler standard: {kept["cpu"]} / {kept["ruler"]} is not this machine\'s {cpu} / {ruler}: made again')
        except (OSError, ValueError, KeyError):
            pass
    made = make_standard(json.loads(_run_ruler('calibrate', '8')), cpu)
    os.makedirs(home(), exist_ok=True)
    with open(path + '.new', 'w', encoding='utf-8') as f:
        json.dump(made, f, indent=1)
    os.replace(path + '.new', path)
    print(f'ruler standard {made["id"]} made for {cpu}')
    return made


def dear(w: Window, side: str, std: dict, part: str) -> float:
    """What the ruler's `part` cost over the standard (1.0: the same) on that thread."""
    return w.gauge[side][part] / std['ns'][part]


def measured(w: Window, metric: str) -> bool:
    """Whether the second has the metric at all. The render thread's cycles are 0 and its ruler empty when it was never opened (its Present
    hook refused, src/perf_probe.cpp TryPresentHook): not a render thread that costs nothing, nor one the game thread's ruler speaks for."""
    return metric not in ('render', 'process') or bool(w.gauge['render']) and w.ms['render'] > 0


def factor(w: Window, metric: str, std: dict, mix: dict) -> float:
    if metric == 'process':
        return (factor(w, 'game', std, mix) + factor(w, 'render', std, mix)) / 2
    side = 'render' if metric == 'render' else 'game'
    return sum(share * dear(w, side, std, part) for part, share in mix.items())


# --- Which seconds count ---

def disturbed(windows: list[Window], std: dict) -> list[str | None]:
    """For each of one leg's seconds why it is dropped, None when it counts. A jump is measured from the middle of the leg's own: a load
    there all through the leg is what the factor is for, a setting that itself makes the ruler dearer loses nothing for it."""
    out: list[str | None] = []
    usable = [w for w in windows if w.gauge['game']]
    middle = {p: statistics.median(dear(w, 'game', std, p) for w in usable) for p in JUMP} if usable else {}
    for w in windows:
        why = None
        if not w.frames or not w.steps:
            why = 'no steps'
        elif not w.gauge['game']:
            why = 'too few ruler readings'
        else:
            for p, limit in JUMP.items():
                at = dear(w, 'game', std, p)
                if at > RANGE[p]:
                    why = f'{p} x{at:.2f}: past what the ruler was tried under'
                elif abs(at / middle[p] - 1) > limit:
                    why = f'{p} x{at:.2f}, the others x{middle[p]:.2f}'
                if why:
                    break
        out.append(why)
    return out


# --- The interval ---

def interval(values: list[float]) -> tuple[float, float]:
    """The mean of `values` in their order and the 95 % half width: Student's t, the variance raised by (1 + r) / (1 - r) for
    neighbours alike by r (never lowered)."""
    n = len(values)
    mean = statistics.fmean(values)
    if n < 2:
        return mean, math.inf
    var = statistics.variance(values)
    if var > 0 and n >= 4:
        r = sum((a - mean) * (b - mean) for a, b in zip(values, values[1:])) / (var * (n - 1))
        r = min(max(r, 0.0), 0.9)
        var *= (1 + r) / (1 - r)
    t = T95[n - 2] if n - 2 < len(T95) else 1.96
    return mean, t * math.sqrt(var / n)


def alike_pairs(pairs: list[tuple[list[Window], list[Window]]], std: dict) -> list[bool]:
    """Which pairs had the same machine under both legs: their rulers as far apart as the pairs' usual, give or take JUMP (what the setting
    itself does to the ruler is in every pair, a load that came between two legs is not)."""
    out = [True] * len(pairs)
    for p, limit in JUMP.items():
        apart = [math.log(statistics.fmean(dear(w, 'game', std, p) for w in b) / statistics.fmean(dear(w, 'game', std, p) for w in a))
                 for a, b in pairs]
        usual = statistics.median(apart) if apart else 0.0
        out = [ok and abs(d - usual) <= math.log(1 + limit) for ok, d in zip(out, apart)]
    return out


def _union(spans: list[tuple[float, float]]) -> tuple[float, float]:
    return min(a for a, _ in spans), max(b for _, b in spans)


def memory_error(low: float, high: float, windows: list[Window], std: dict) -> tuple[float, float]:
    """The interval stretched towards zero for what copying costs beyond the ruler once memory bandwidth is short: up to 1.85 times at
    `dram` x2.06 in the trial, about as much as `dram` is past MEMORY_FULL."""
    over = max(0.0, statistics.fmean(dear(w, 'game', std, 'dram') for w in windows) - MEMORY_FULL)
    return min(low, low / (1 + over)), max(high, high / (1 + over))


def absolute(legs: list[list[Window]], metric: str, std: dict) -> dict:
    """One side's standard ms and its interval within the launch: over its legs, over the seconds when there is one leg."""
    spans, value = [], None
    for mix in MIXES:
        if len(legs) > 1:
            points = [statistics.fmean(w.ms[metric] / factor(w, metric, std, mix) for w in leg) for leg in legs]
        else:
            points = [w.ms[metric] / factor(w, metric, std, mix) for w in legs[0]]
        mean, half = interval(points)
        value = mean if value is None else value
        spans.append((mean - half, mean + half))
    low, high = memory_error(*_union(spans), [w for leg in legs for w in leg], std)
    return {'ms': value, 'low': low, 'high': high}


def saving(pairs: list[tuple[list[Window], list[Window]]], metric: str, std: dict) -> dict:
    """What B saves over A in standard ms (A less B; below zero B costs more), from the pairs of neighbouring legs. The legs run
    AB BA AB ..: a drift of the scene has the opposite sign in every other pair, it cancels in the mean and is in the width.

    When B itself makes the ruler dearer than A does (its worker threads on the other half of the cores, its own memory traffic),
    dividing each side by its own factor would hide that cost: with the pairs' factors apart beyond their own noise, both sides of
    a pair are divided by the pair's common one instead."""
    spans, value, moved = [], None, False
    for mix in MIXES:
        def of(leg: list[Window]) -> float:
            return statistics.fmean(factor(w, metric, std, mix) for w in leg)
        apart, noise = interval([math.log(of(b) / of(a)) for a, b in pairs])
        common = abs(apart) > noise
        moved |= common
        points = []
        for a, b in pairs:
            if common:
                k = (of(a) + of(b)) / 2
                points.append((statistics.fmean(w.ms[metric] for w in a) - statistics.fmean(w.ms[metric] for w in b)) / k)
            else:
                points.append(statistics.fmean(w.ms[metric] / factor(w, metric, std, mix) for w in a) -
                              statistics.fmean(w.ms[metric] / factor(w, metric, std, mix) for w in b))
        mean, half = interval(points)
        value = mean if value is None else value
        spans.append((mean - half, mean + half))
    low, high = memory_error(*_union(spans), [w for pair in pairs for leg in pair for w in leg], std)
    return {'ms': value, 'low': low, 'high': high, 'ruler_moved': moved}


# --- The stop lines ---

STOP = re.compile(r'^(?:([AB])\.)?([a-z]+)\s*(>=|<=)\s*(-?\d+(?:\.\d+)?)\s*(?:ms)?$')


@dataclasses.dataclass
class Stop:
    side: str
    metric: str
    op: str
    ms: float
    text: str

    def words(self) -> str:
        if self.op == '<=':
            return f'{self.metric} costs at most {self.ms:g} standard ms'
        other = 'A' if self.side == 'B' else 'B'
        return f'{self.side} saves at least {self.ms:g} standard ms of {self.metric} over {other}'


def parse_stop(text: str, flip: bool) -> Stop:
    """`METRIC>=MS` (an A/B: B, the --flip side, saves at least MS; A.METRIC>=MS: A does; below zero: costs at most that much more)
    or `METRIC<=MS` (one build: it costs at most MS)."""
    m = STOP.match(text.strip())
    if not m:
        raise SystemExit(f'--stop "{text}": METRIC>=MS (what --flip saves) or METRIC<=MS (what one build costs), METRIC one of '
                         + ' '.join(METRICS))
    side, metric, op, ms = m[1], m[2], m[3], float(m[4])
    if metric not in METRICS:
        raise SystemExit(f'--stop "{text}": {metric} is not one of {" ".join(METRICS)}')
    if flip != (op == '>='):
        raise SystemExit(f'--stop "{text}": ' + ('with --flip the line is a saving, METRIC>=MS' if flip else
                                                 'without --flip the line is a cost, METRIC<=MS'))
    if side and not flip:
        raise SystemExit(f'--stop "{text}": A. and B. are the sides of --flip')
    return Stop(side or 'B', metric, op, ms, text.strip())


def verdict_of(low: float, high: float, stop: Stop) -> str:
    """PASS: the whole interval on the asked side of the line; FAIL: on the other; UNCLEAR: the line is in it."""
    if stop.op == '>=':
        return 'PASS' if low >= stop.ms else 'FAIL' if high < stop.ms else 'UNCLEAR'
    return 'PASS' if high <= stop.ms else 'FAIL' if low > stop.ms else 'UNCLEAR'


# --- A launch's legs to a result ---

def enough(kept: list[Window], of: list[Window]) -> bool:
    return len(kept) >= max(KEPT_MIN, math.ceil(KEPT_SHARE * len(of)))


def evaluate(legs: list[tuple[str, list[Window]]], std: dict) -> dict:
    """One scenario's result: `legs` in their order, each its variant ('A' / 'B', or '' for one build) and its seconds."""
    by: dict[str, list[int]] = {}
    for i, (v, _) in enumerate(legs):
        by.setdefault(v, []).append(i)
    problem = None
    every = [w for _, ws in legs for w in ws]
    if not every:
        problem = 'no PERF STD rows: a build without src/perf_standard.cpp, or PerfProbe=0'
    elif any(w.ruler != std['ruler'] for w in every):
        problem = f'the DLL\'s ruler {every[0].ruler} is not this build\'s {std["ruler"]}: build perf_ruler from the DLL\'s source'
    if problem:
        return {'problem': problem, 'legs': len(legs), 'seconds': len(every), 'dropped': {}, 'metrics': {}}
    kept: list[list[Window]] = [[] for _ in legs]
    dropped: dict[str, int] = {}
    for i, (_, seconds) in enumerate(legs):
        for w, why in zip(seconds, disturbed(seconds, std)):
            if why is None:
                kept[i].append(w)
            else:
                kind = why.split(' ')[0] if why.split(' ')[0] in JUMP else why
                dropped[kind] = dropped.get(kind, 0) + 1
    good = [enough(k, ws) for k, (_, ws) in zip(kept, legs)]
    counted = [w for k, ok in zip(kept, good) if ok for w in k]
    out = {'problem': None, 'legs': len(legs), 'legs_kept': sum(good), 'seconds': len(every), 'seconds_kept': len(counted),
           'dropped': dropped, 'metrics': {}}
    if counted:
        out['ruler'] = {p: statistics.fmean(dear(w, 'game', std, p) for w in counted) for p in PARTS}
        out['others'] = statistics.fmean(w.others for w in counted)
    if 'A' in by and 'B' in by:
        pairs = []
        for i in range(0, len(legs) - 1, 2):
            if good[i] and good[i + 1] and {legs[i][0], legs[i + 1][0]} == {'A', 'B'}:
                a, b = (i, i + 1) if legs[i][0] == 'A' else (i + 1, i)
                pairs.append((kept[a], kept[b]))
        alike = alike_pairs(pairs, std)
        out['pairs_apart'] = alike.count(False)
        pairs = [p for p, ok in zip(pairs, alike) if ok]
        out['pairs'] = len(pairs)
        if len(pairs) < PAIRS_MIN:
            out['problem'] = (f'{len(pairs)} A/B pairs left of {len(legs) // 2} ({out["pairs_apart"]} with another load under A than under B), '
                              f'{PAIRS_MIN} needed')
            return out
        for metric in ALL_METRICS:
            seen = [tuple([w for w in side if measured(w, metric)] for side in p) for p in pairs]
            seen = [(a, b) for (a, b), p in zip(seen, pairs) if enough(a, p[0]) and enough(b, p[1])]
            if len(seen) < PAIRS_MIN:
                out['metrics'][metric] = {'problem': f'{metric} was measured in {len(seen)} of {len(pairs)} A/B pairs, {PAIRS_MIN} needed'}
                continue
            out['metrics'][metric] = {'A': absolute([a for a, _ in seen], metric, std),
                                      'B': absolute([b for _, b in seen], metric, std), 'saving': saving(seen, metric, std),
                                      'cpu': [statistics.fmean(w.ms[metric] for p in seen for w in p[s]) for s in (0, 1)],
                                      'wall': [statistics.fmean(w.wall[metric] for p in seen for w in p[s]) for s in (0, 1)]
                                      if metric in counted[0].wall else None}
        return out
    usable = [k for k, ok in zip(kept, good) if ok]
    if len(counted) < 8:
        out['problem'] = f'{len(counted)} undisturbed seconds, 8 needed'
        return out
    for metric in ALL_METRICS:
        seen = [[w for w in leg if measured(w, metric)] for leg in usable]
        seen = [s for s, leg in zip(seen, usable) if enough(s, leg)]
        if sum(map(len, seen)) < 8:
            out['metrics'][metric] = {'problem': f'{metric} was measured in {sum(map(len, seen))} seconds, 8 needed'}
            continue
        out['metrics'][metric] = {'': absolute(seen, metric, std), 'cpu': [statistics.fmean(w.ms[metric] for s in seen for w in s)],
                                  'wall': [statistics.fmean(w.wall[metric] for w in counted)] if metric in counted[0].wall else None}
    return out


def judge(result: dict, stops: list[Stop]) -> tuple[str, list[str]]:
    """PASS (every line holds), FAIL (one does not), UNCLEAR (else), and a sentence a line."""
    if not stops:
        return '', []
    if result['problem']:
        return 'UNCLEAR', [f'UNCLEAR {s.text}: {result["problem"]}' for s in stops]
    each, lines = [], []
    for s in stops:
        m = result['metrics'][s.metric]
        if m.get('problem'):
            each.append('UNCLEAR')
            lines.append(f'UNCLEAR {s.text}: {m["problem"]}')
            continue
        if s.op == '>=':
            value, low, high = (m['saving'][k] for k in ('ms', 'low', 'high'))
            if s.side == 'A':
                value, low, high = -value, -high, -low
        else:
            value, low, high = (m[''][k] for k in ('ms', 'low', 'high'))
            low, high = low - CROSS_RUN * value, high + CROSS_RUN * value   # against a fixed line: the launch's own error too
        each.append(verdict_of(low, high, s))
        lines.append(f'{each[-1]} {s.text} ({s.words()}): {value:.3f} [{low:.3f}, {high:.3f}]')
    return 'FAIL' if 'FAIL' in each else 'UNCLEAR' if 'UNCLEAR' in each else 'PASS', lines


def text_of(result: dict, stops: list[Stop], title: str = '') -> str:
    """The standard-ms section of a report."""
    verdict, lines = judge(result, stops)
    out = [f'## Standard ms{": " + title if title else ""}', '']
    if verdict:
        out += [f'VERDICT: {verdict}', *(f'- {line}' for line in lines), '']
    drops = ', '.join(f'{k} {n}' for k, n in sorted(result['dropped'].items())) or 'none'
    out.append(f'{result.get("seconds_kept", 0)} of {result["seconds"]} seconds counted (dropped: {drops}), '
               f'{result.get("legs_kept", 0)} of {result["legs"]} legs'
               + (f', {result["pairs"]} A/B pairs ({result["pairs_apart"]} more had another load under A than under B)' if 'pairs' in result
                  else ''))
    if result.get('ruler'):
        out.append('ruler over the standard: ' + ', '.join(f'{p} x{v:.2f}' for p, v in result['ruler'].items())
                   + f'; other processes on {result["others"]:.1f} cores')
    if result.get('left_out'):
        out.append('legs left out: ' + '; '.join(result['left_out']))
    if result['problem']:
        return '\n'.join([*out, f'no numbers: {result["problem"]}']) + '\n'
    out.append('')
    ab = 'pairs' in result
    out += ['| standard ms | ' + ('A | B | B saves | 95 % | ' if ab else 'cost | 95 % | ') + 'thread CPU ms | wall ms (reference only) |',
            '|---|' + '---|' * (6 if ab else 4)]
    for name in ALL_METRICS:
        m = result['metrics'][name]
        if m.get('problem'):
            out.append(f'| {name} | {m["problem"]} |' + ' |' * (5 if ab else 3))
            continue
        cpu = ' / '.join(f'{v:.3f}' for v in m['cpu'])
        wall = ' / '.join(f'{v:.3f}' for v in m['wall']) if m['wall'] else ''
        if ab:
            s = m['saving']
            out.append(f'| {name}{" *" if s["ruler_moved"] else ""} | {m["A"]["ms"]:.3f} | {m["B"]["ms"]:.3f} | {s["ms"]:.3f} | '
                       f'{s["low"]:.3f} .. {s["high"]:.3f} | {cpu} | {wall} |')
        else:
            v = m['']
            out.append(f'| {name} | {v["ms"]:.3f} | {v["low"]:.3f} .. {v["high"]:.3f} | {cpu} | {wall} |')
    if ab and any(result['metrics'][n].get('saving', {}).get('ruler_moved') for n in ALL_METRICS):
        out += ['', '\\* the two sides\' rulers differ beyond their noise: both divided by the pair\'s common factor (saving())']
    return '\n'.join(out) + '\n'


def group_name(scenario: str, group: int | None) -> str:
    """An A/B's name among a launch's: its place in it too, the same scenario may be asked for twice with other settings."""
    return scenario + (f' #{group + 1}' if group else '')


def unfit(run: dict) -> str | None:
    """Why a sampled leg (its run.json, or perfrun's marks for it) says nothing about what was asked, None when it does."""
    why = [run[k] for k in ('error', 'key_error') if run.get(k)]
    held = run.get('population')
    if held and not held.get('held'):   # bench: the numbers are another size's
        why.append(f'population not held: {held.get("mean", 0):.0f} of {held.get("want")} (max {held.get("max")})')
    if run.get('drive_rc'):
        why.append(f'the run failed (drive.py exit {run["drive_rc"]})')
    return '; '.join(why) or None


def _runs(out: str) -> list[tuple[str, dict, str]]:
    """The run.json files of a perfrun output folder in their order: (the scenario's name, the run, its folder)."""
    dirs = [out] if os.path.isfile(os.path.join(out, 'run.json')) else \
        [os.path.join(out, n) for n in os.listdir(out) if os.path.isfile(os.path.join(out, n, 'run.json'))]
    runs = []
    for d in dirs:
        with open(os.path.join(d, 'run.json'), encoding='utf-8') as f:
            run = json.load(f)
        # one build's legs are results of their own; an A/B's belong together
        runs.append((group_name(run.get('scenario', '?'), run.get('group')) if run.get('variant') else os.path.basename(d), run, d))
    return sorted(runs, key=lambda r: r[1].get('leg', 0))


def run_legs(out: str) -> dict[str, list[tuple[str, list[Window]]]]:
    """The scenarios of a perfrun output folder (a run, or its legs), each its legs in their order; an unfit leg without seconds, so its
    pair is out with it."""
    scenes: dict[str, list[tuple[str, list[Window]]]] = {}
    for name, run, d in _runs(out):
        windows = run.get('windows') or {}
        spans = windows.get('spans') or ([windows['cpu']] if 'cpu' in windows else [])   # paused: the stretches between (busy_gate.py)
        rows = [w for span in spans if not unfit(run) for w in read_windows(os.path.join(d, 'vehiclecrew.log'), tuple(span))]
        scenes.setdefault(name, []).append((run.get('variant') or '', rows))
    return scenes


def results(out: str, std: dict) -> dict[str, dict]:
    """evaluate() of each scenario of a perfrun output folder, with why legs were left out."""
    left: dict[str, list[str]] = {}
    for name, run, d in _runs(out):
        if why := unfit(run):
            left.setdefault(name, []).append(f'{os.path.basename(d)}: {why}')
    each = {}
    for name, legs in run_legs(out).items():
        each[name] = result = {**evaluate(legs, std), 'ab': any(v for v, _ in legs)}
        if name in left:
            result['left_out'] = left[name]
            if result['problem']:
                result['problem'] = '; '.join([*([result['problem']] if result['seconds'] else []), *left[name]])
    return each


# --- The results kept ---

def store_path() -> str:
    return os.path.join(home(), 'perf-results.jsonl')


def ini_values(text: str) -> dict[str, str]:
    out = {}
    for line in text.splitlines():
        line = line.strip()
        if line and line[0] not in ';#[' and '=' in line:
            key, _, value = line.partition('=')
            out[key.strip().lower()] = value.split(';')[0].strip()
    return out


def ini_diff(text: str, shipped: str) -> dict[str, str]:
    """What the launch's ini sets differently from the one shipped in this source tree."""
    base = ini_values(shipped)
    return {k: v for k, v in sorted(ini_values(text).items()) if base.get(k) != v}


# 2: `ini` is what the game ran with, D3DCalls and a scenario's own ini= in it (1 kept some results under settings that never ran).
KEY_VERSION = 2


def key_of(*, dll: str, turret: str | None, scene: dict, flip: list[str], ini: dict[str, str], std: dict) -> dict:
    sides = sorted({s.partition('=')[0].strip().lower(): s.partition('=')[2].strip() for s in flip}.items())   # the last of a key is what runs
    return {'version': KEY_VERSION, 'dll': dll, 'turret': turret, 'scene': scene, 'flip': [list(s) for s in sides], 'ini': ini, 'ruler': std['ruler'],
            'standard': std['id']}


def key_id(key: dict) -> str:
    return hashlib.sha256(json.dumps(key, sort_keys=True).encode()).hexdigest()[:10]


def read_store() -> list[dict]:
    out = []
    try:
        with open(store_path(), encoding='utf-8') as f:
            for line in f:
                try:
                    out.append(json.loads(line))
                except ValueError:
                    continue   # a line cut short by a crash: the others stand
    except OSError:
        pass
    return out


def find(key: dict) -> dict | None:
    """The last result kept under `key`."""
    want = key_id(key)
    return next((e for e in reversed(read_store()) if e['key_id'] == want), None)


def keep(key: dict, result: dict, out: str, stops: list[str], again: str | None) -> dict:
    kid = key_id(key)
    n = sum(1 for e in read_store() if e['key_id'] == kid) + 1
    entry = {'id': f'{kid}-{n}', 'key_id': kid, 'at': time.strftime('%Y-%m-%d %H:%M:%S'), 'key': key, 'result': result, 'out': out,
             'stops': stops, 'again': again}
    os.makedirs(home(), exist_ok=True)
    with open(store_path(), 'a', encoding='utf-8') as f:
        f.write(json.dumps(entry) + '\n')
    return entry


def entry_text(e: dict, stops: list[Stop]) -> str:
    k = e['key']
    head = (f'result {e["id"]} of {e["at"]}: {k["scene"]["scenario"]}, DLL {k["dll"][:12]}'
            + (f', B: {"; ".join("=".join(s) for s in k["flip"])}' if k['flip'] else '')
            + (f', measured again because: {e["again"]}' if e.get('again') else ''))
    return f'{head}\nreports: {e["out"]}\n\n' + text_of(e['result'], stops, k['scene']['scenario'])


def compare(a: dict, b: dict, side_a: str, side_b: str, stop: Stop | None) -> str:
    """Two launches: `b`'s saving over `a` in standard ms. The interval: both launches' own, and CROSS_RUN of the dearer one for what
    only a second launch shows (perf_standard's trial: the ruler's own error under another load)."""
    for e in (a, b):
        if e['result']['problem']:
            raise SystemExit(f'{e["id"]} has no numbers: {e["result"]["problem"]}')
    ka, kb = a['key'], b['key']
    if ka.get('version') != KEY_VERSION or kb.get('version') != KEY_VERSION:
        raise SystemExit(f'{a["id"]} or {b["id"]} was kept by an older perfrun, whose settings may not be what ran: not compared')
    if ka['standard'] != kb['standard']:
        raise SystemExit(f'{a["id"]} and {b["id"]} were kept under different ruler standards: their ms are not the same unit')
    if ka['scene'] != kb['scene']:
        raise SystemExit(f'{a["id"]} and {b["id"]} are not the same scene: {ka["scene"]} / {kb["scene"]}')
    out = [f'{a["id"]} (A) against {b["id"]} (B), {ka["scene"]["scenario"]}', '',
           '| standard ms | A | B | B saves | 95 %, launches apart |', '|---|---|---|---|---|']
    line = ''
    for name in ALL_METRICS:
        if why := a['result']['metrics'][name].get('problem') or b['result']['metrics'][name].get('problem'):
            out.append(f'| {name} | {why} | | | |')
            if stop and stop.metric == name:
                line = f'VERDICT: UNCLEAR {stop.text}: {why}'
            continue
        x, y = a['result']['metrics'][name][side_a], b['result']['metrics'][name][side_b]
        got = x['ms'] - y['ms']
        apart = CROSS_RUN * max(x['ms'], y['ms'])
        low, high = x['low'] - y['high'] - apart, x['high'] - y['low'] + apart
        out.append(f'| {name} | {x["ms"]:.3f} | {y["ms"]:.3f} | {got:.3f} | {low:.3f} .. {high:.3f} |')
        if stop and stop.metric == name:
            if stop.side == 'A':
                low, high = -high, -low
            line = f'VERDICT: {verdict_of(low, high, stop)} {stop.text} ({stop.words()})'
    return '\n'.join(out + ([line] if line else [])) + '\n'


def _entry(ident: str) -> dict:
    hits = [e for e in read_store() if e['id'].startswith(ident)]
    if not hits:
        raise SystemExit(f'no result {ident}: python tools/perf_standard.py list')
    return hits[-1]


def main(argv: list[str]) -> int:
    import argparse
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='what', required=True)
    p = sub.add_parser('list')
    p.add_argument('text', nargs='?', default='')
    p = sub.add_parser('show')
    p.add_argument('id')
    p = sub.add_parser('compare')
    p.add_argument('a')
    p.add_argument('b')
    p.add_argument('--side', choices=('A', 'B'), default='A', help='the side taken of a --flip result (default A, as given)')
    p.add_argument('--stop')
    p = sub.add_parser('judge')
    p.add_argument('out')
    p.add_argument('--stop', action='append', default=[])
    sub.add_parser('calibrate')
    args = ap.parse_args(argv)
    if args.what == 'calibrate':
        print(json.dumps(standard(fresh=True), indent=1))
    elif args.what == 'list':
        for e in read_store():
            k = e['key']
            line = (f'{e["id"]}  {e["at"]}  {k["scene"]["scenario"]}  {k["dll"][:12]}  '
                    + ('; '.join('='.join(s) for s in k['flip']) or '-') + f'  {e["result"]["problem"] or "ok"}')
            if args.text.lower() in (line + json.dumps(k)).lower():
                print(line)
    elif args.what == 'show':
        e = _entry(args.id)
        print(entry_text(e, [parse_stop(s, bool(e['key']['flip'])) for s in e['stops']]))
    elif args.what == 'compare':
        a, b = _entry(args.a), _entry(args.b)
        sides = [args.side if e['key']['flip'] else '' for e in (a, b)]
        print(compare(a, b, *sides, parse_stop(args.stop, True) if args.stop else None))
    else:
        for name, result in results(args.out, standard()).items():
            flip = result['ab']
            print(text_of(result, [parse_stop(s, flip) for s in args.stop], name))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
