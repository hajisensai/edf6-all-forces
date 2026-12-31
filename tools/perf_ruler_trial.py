"""How far the standard ms can be trusted on this machine, tried without the game: perf_ruler.exe's stand-in (a step of five unlike
kinds of work) with nothing beside it, beside 6 computing threads, beside 2 and beside 6 threads streaming through memory.

  python tools/perf_ruler_trial.py drift [--save FILE]   a table: each phase's wall, thread CPU and standard ms in the four states and
                                                         how far each strays from the first (about 40 s)
  python tools/perf_ruler_trial.py find [SPIN]           perfrun --flip in small (about 65 s): B does SPIN (0.1) more of the pre phase, a
                                                         load comes and goes beside it; the interval should hold that difference
  python tools/perf_ruler_trial.py again FILE            drift's table from a saved run

CROSS_RUN in tools/perf_standard.py comes from drift. Not a test: its numbers are the machine's, another one's differ.
"""
from __future__ import annotations

import json
import os
import random
import statistics
import subprocess
import sys
import threading
import time

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import perf_standard as ps

STATES = (('quiet', None), ('6 cores computing', 'core 6'), ('2 threads in memory', 'mem 2'), ('6 threads in memory', 'mem 6'))
SECONDS = 9


def stand_in(seconds: float, *more: str) -> list[str]:
    return subprocess.run([ps.RULER, 'game', str(seconds), *more], capture_output=True, text=True, check=True).stdout.splitlines()


def beside(kind: str | None, seconds: float):
    return subprocess.Popen([ps.RULER, 'load', *kind.split(), str(seconds)]) if kind else None


def drift_table(runs: dict[str, list[str]], std: dict) -> str:
    out = []
    base: dict = {}
    states = {}
    for state, lines in runs.items():
        ws = [w for w in map(ps.parse_row, lines) if w and w.steps][1:]
        why = ps.disturbed(ws, std)
        kept = [w for w, y in zip(ws, why) if y is None] or [w for w in ws if w.gauge['game']]
        states[state] = kept
        out.append(f'{state}: {len(kept)} of {len(ws)} seconds, others on {statistics.fmean(w.others for w in ws):.1f} cores, the ruler '
                   f'{statistics.fmean(w.spent for w in ws) * 100:.2f}% of a core, '
                   + ', '.join(f'{p} x{statistics.fmean(ps.dear(w, "game", std, p) for w in kept):.2f}' for p in ps.PARTS))
    kinds = ['wall', 'thread CPU', 'standard']
    out += ['', '| metric | ' + ' | '.join(f'{s}: {k}' for s in states for k in kinds) + ' |', '|---|' + '---|' * (len(states) * len(kinds))]
    worst = {(s, k): 0.0 for s in states for k in [*kinds, 'outside the interval']}
    for metric in ps.METRICS:
        cells = []
        for state, ws in states.items():
            values = [statistics.fmean(w.wall[metric] for w in ws) if metric in ws[0].wall else None,
                      statistics.fmean(w.ms[metric] for w in ws),
                      ps.absolute([ws], metric, std)['ms']]
            for kind, v in zip(kinds, values):
                if v is None:
                    cells.append('')
                    continue
                first = base.setdefault((metric, kind), v)
                off = v / first - 1
                worst[state, kind] = max(worst[state, kind], abs(off))
                cells.append(f'{v:.3f} ({off:+.0%})' if v is not first else f'{v:.3f}')
            got, first = ps.absolute([ws], metric, std), ps.absolute([next(iter(states.values()))], metric, std)
            miss = max(0.0, got['low'] - first['high'], first['low'] - got['high']) / first['ms']   # what CROSS_RUN is there for
            worst[state, 'outside the interval'] = max(worst[state, 'outside the interval'], miss)
        out.append(f'| {metric} | ' + ' | '.join(cells) + ' |')
    for state in states:
        out.append(f'worst, {state}: ' + ', '.join(f'{k} {v:.1%}' for (s, k), v in worst.items() if s == state))
    return '\n'.join(out)


def drift(save: str | None) -> None:
    std = ps.standard()
    runs = {}
    for state, kind in STATES:
        load = beside(kind, SECONDS + 2.5)
        time.sleep(1.0)
        runs[state] = stand_in(SECONDS)
        if load:
            load.wait()
    if save:
        with open(save, 'w', encoding='utf-8') as f:
            json.dump(runs, f)
    print(drift_table(runs, std))


def find(spin: float) -> None:
    std = ps.standard()
    stop = threading.Event()

    def loads() -> None:
        rng = random.Random()
        while not stop.wait(rng.uniform(5, 12)):
            beside(rng.choice(('core 6', 'mem 2')), rng.uniform(8, 16)).wait()
    t = threading.Thread(target=loads, daemon=True)
    t.start()
    lines = stand_in(61, str(spin))
    stop.set()
    t.join()
    ws = [w for w in map(ps.parse_row, lines) if w]
    began = ws[0].end - ws[0].seconds
    legs = [('B' if (k + 1) >> 1 & 1 else 'A', [w for w in ws if w.end - w.seconds >= began + 5 * k + 0.1 and w.end <= began + 5 * k + 5])
            for k in range(12)]
    result = ps.evaluate(legs, std)
    with open(os.path.join(ps.home(), 'trial-find.json'), 'w', encoding='utf-8') as f:   # judged again without running
        json.dump(lines, f)
    print(ps.text_of(result, [], f'B: {spin:g} more of pre'))
    if not result['problem']:
        m = result['metrics']['pre']
        true = -spin * m['A']['ms']
        s = m['saving']
        print(f'the difference put in: about {true:.3f}; found {s["ms"]:.3f} [{s["low"]:.3f}, {s["high"]:.3f}]: '
              + ('inside' if s['low'] <= true <= s['high'] else 'OUTSIDE'))


def main(argv: list[str]) -> int:
    if argv[:1] == ['drift']:
        drift(argv[2] if argv[1:2] == ['--save'] else None)
    elif argv[:1] == ['find']:
        find(float(argv[1]) if len(argv) > 1 else 0.1)
    elif argv[:1] == ['again'] and len(argv) == 2:
        with open(argv[1], encoding='utf-8') as f:
            print(drift_table(json.load(f), ps.standard()))
    else:
        print(__doc__)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
