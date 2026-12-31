"""tools/perf_standard.py and perfrun's --stop / --again, offline (no game, no ruler run):
  - the PERF STD row, made from the plugin's own format string (src/perf_standard.cpp): cycles to ms, a step, a frame, the
    metric that does not fall with the frame rate, the rows inside a window (over midnight too);
  - the seconds dropped: by the ruler's jump, its range, missing readings, no steps; not by a cost, and not a side whose own
    setting makes the ruler dearer;
  - the interval against known numbers, alike neighbours widening it; a drift over the launch, a common slowdown of the
    machine and a ruler moved by the setting itself leave a known saving inside the interval;
  - the stop lines: their two forms, refusals, PASS / FAIL / UNCLEAR on either side, too little left: UNCLEAR;
  - the results kept: the key's parts, the same question answered without the game (perfrun.main), --again and its reason, a
    failed launch not kept, two launches compared with the error between them.
Exit code 1 when one fails.
"""
from __future__ import annotations

import contextlib
import io
import json
import os
import random
import re
import sys
import tempfile
import time

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import perf_standard as ps  # noqa: E402
import perfrun  # noqa: E402

failures: list[str] = []
STD = {'id': 'testtest', 'cpu': 'x', 'ruler': '1.1944', 'ns': {'clock': 10000.0, 'core': 9000.0, 'l3': 80000.0, 'dram': 6000.0}}
HZ, TSC = 10_000_000, 4_700_000   # QPC a second; TSC cycles a ms


def check(ok: bool, what: str) -> None:
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


def row_format() -> str:
    with open(os.path.join(ROOT, 'src', 'perf_standard.cpp'), encoding='utf-8') as f:
        text = f.read()
    call = text[text.index('Log("PERF STD ruler='):]
    fmt = ''.join(re.findall(r'"([^"]*)"', call[:call.index('ruler::kVersion')]))
    return re.sub(r'%(?:llu|lld|u)', '%d', fmt)


FORMAT = row_format()


def row(at: float, *, costs: dict | None = None, dear: dict | None = None, frames: int = 100, steps: int = 60, readings: int = 20,
        wall: float = 1.0, ruler: str = '1.1944', others: float = 3.0) -> str:
    """A row stamped `at` (a time of day): `costs` the undisturbed ms (a step; draw, render, rest a frame), each made dearer by
    `dear` as evaluate()'s first mix has it, `wall` times that on the clock."""
    c = {'ai': 0.5, 'pre': 1.5, 'havok': 1.0, 'object': 1.8, 'camera': 0.2, 'draw': 1.0, 'rest': 0.3, 'render': 2.0, **(costs or {})}
    d = {'clock': 1.0, 'core': 1.0, 'l3': 1.0, 'dram': 1.0, **(dear or {})}
    k = sum(share * d[p] for p, share in ps.MIXES[0].items())
    cyc = {n: v * k * TSC for n, v in c.items()}
    step = sum(cyc[p] for p in ps.PHASES) * steps
    game = step + (cyc['draw'] + cyc['rest']) * frames
    pairs = []
    for v in (game, step, cyc['draw'] * frames, *(cyc[p] * steps for p in ps.PHASES)):
        pairs += [int(v), int(v / TSC / 1000 * HZ * wall)]
    gauge = [int(STD['ns'][p] * d[p] * TSC / 1e6) for p in ps.PARTS]
    major, compiler = (int(x) for x in ruler.split('.'))
    values = (major, compiler, 1000, 1000 + HZ, HZ, TSC * 1000, frames, steps, 200000, *pairs, int(cyc['render'] * frames),
              int(cyc['render'] * frames + game), readings, *gauge, readings, *gauge, 1_000_000, others, 16)
    at %= 86400
    return f'[{int(at // 3600):02d}:{int(at % 3600 // 60):02d}:{at % 60:06.3f}] ' + FORMAT % values


def leg(at: float, n: int = 9, noise: float = 0.0, rng: random.Random | None = None, **k) -> list[ps.Window]:
    out = []
    for i in range(n):
        costs = dict(k.get('costs') or {})
        if noise:
            costs['pre'] = costs.get('pre', 1.5) * (1 + rng.gauss(0, noise))
        out.append(ps.parse_row(row(at + i, **{**k, 'costs': costs})))
    return out


def order(rounds: int) -> str:
    return ''.join('AB' if r % 2 == 0 else 'BA' for r in range(rounds))


def rows() -> None:
    w = ps.parse_row(row(50000.0))
    check(w is not None, 'PERF STD: the plugin\'s own format is read')
    near = lambda a, b: abs(a - b) < 0.002   # noqa: E731
    check(near(w.ms['step'], 5.0) and near(w.ms['pre'], 1.5) and near(w.ms['draw'], 1.0) and near(w.ms['render'], 2.0) and
          near(w.ms['game'], 6.3) and near(w.seconds, 1.0), f'cycles to ms, a step and a frame ({w.ms})')
    fast = ps.parse_row(row(50000.0, frames=160))
    check(near(fast.ms['game'], 6.3) and near(fast.ms['step'], 5.0), 'game: the same at 160 frames a second as at 100')
    off = ps.parse_row(row(50000.0, wall=3.0))
    check(near(off.ms['step'], 5.0) and near(off.wall['step'], 15.0), 'pushed off the core for two thirds: the wall ms only')
    check(ps.parse_row(row(50000.0, readings=2)).gauge['game'] == {}, 'too few readings: no factor')
    check(ps.parse_row('[00:00:01.000] PERF STD off: no thread cycles') is None, 'another PERF STD line: no row')
    with tempfile.TemporaryDirectory() as d:
        log = os.path.join(d, 'x.log')
        midnight = time.mktime((2026, 12, 31, 23, 59, 57, 0, 0, -1))
        with open(log, 'w', encoding='utf-8') as f:
            for i in range(-3, 12):
                f.write(row(86397.0 + i) + '\n')
        got = ps.read_windows(log, (midnight, midnight + 8))
        check(len(got) == 8 and got[0].end == 86398.0 and got[-1].end == 5.0, f'a window over midnight: its 8 rows ({len(got)})')


def dropping() -> None:
    a = leg(0)
    a[3] = ps.parse_row(row(3, dear={'core': 1.4}))
    a[4] = ps.parse_row(row(4, dear={'dram': 2.0}))
    a[5] = ps.parse_row(row(5, readings=1))
    a[6] = ps.parse_row(row(6, steps=0))
    a[7] = ps.parse_row(row(7, costs={'pre': 9.0}))
    why = ps.disturbed(a, STD)
    check([i for i, w in enumerate(why) if w] == [3, 4, 5, 6] and why[3].startswith('core') and why[4].startswith('dram'),
          f'dropped: the ruler\'s jumps, no readings, no steps; a dear second itself stays ({why})')
    check(not any(ps.disturbed(leg(0, dear={'core': 1.4}), STD)), 'a side dearer throughout: nothing of it dropped')
    check(all(ps.disturbed(leg(0, dear={'core': 2.5}), STD)), 'past what the ruler was tried under: all dropped')


def matched() -> None:
    """A load that comes and goes in long stretches."""
    busy = {'core': 1.25, 'dram': 1.9}
    under = lambda loaded: ps.evaluate([(v, leg(i * 15, costs={'pre': 1.5 if v == 'A' else 1.2}, dear=busy if i in loaded else None))   # noqa: E731
                                        for i, v in enumerate(order(6))], STD)
    r = under({2, 3, 8, 9})
    s = r['metrics']['pre']['saving']
    check(r['pairs'] == 6 and r['seconds_kept'] == r['seconds'] and s['low'] <= 0.3 <= s['high'], f'a load over whole pairs: every second counts ({s})')
    r = under({2, 9})
    check(r['pairs'] == 4 and r['pairs_apart'] == 2, 'a load under one leg of a pair only: that pair is out')
    legs = [(v, leg(i * 15)) for i, v in enumerate(order(6))]
    legs[1][1][4] = ps.parse_row(row(19, dear={'core': 1.5}, costs={'pre': 9.0}))
    r = ps.evaluate(legs, STD)
    check(r['seconds_kept'] == r['seconds'] - 1 and abs(r['metrics']['pre']['saving']['ms']) < 0.01, 'one disturbed second of a leg: out of the numbers')
    r = under({0, 3, 5, 8, 10})
    check(r['problem'] and 'A/B pairs left' in r['problem'], 'under one leg of most pairs: no numbers')
    calm, full = (ps.evaluate([('', leg(0, dear={'dram': d}))], STD)['metrics']['camera'][''] for d in (1.0, 2.0))
    check(full['high'] / full['low'] > 1.8 * 1.9 and calm['high'] / calm['low'] < 1.01, 'memory bandwidth short: an interval as wide as copying may be off')


def intervals() -> None:
    mean, half = ps.interval([1.0, 2.0, 3.0])
    check(abs(mean - 2) < 1e-9 and abs(half - 4.30 / 3 ** .5) < 1e-9, 'three values: t(2) s / sqrt 3')
    swing = ps.interval([1, 2, 1, 2, 1, 2, 1, 2])[1]
    runs = ps.interval([1, 1, 1, 1, 2, 2, 2, 2])[1]
    check(runs > swing * 1.8, f'neighbours alike: a wider interval ({runs:.2f}, {swing:.2f})')
    rng = random.Random(4)
    inside = 0
    for _ in range(40):   # a saving of 0.3 of 1.5 in pre; the scene 4 % dearer a leg, another load a pair on the whole machine
        legs = []
        load: dict = {}
        for i, v in enumerate(order(6)):
            load = load if i % 2 else {'clock': rng.uniform(1, 1.1), 'core': rng.uniform(1, 1.3), 'dram': rng.uniform(1, 1.3)}
            pre = (1.5 if v == 'A' else 1.2) + 0.04 * i
            legs.append((v, leg(i * 15, noise=0.02, rng=rng, costs={'pre': pre}, dear=load)))
        s = ps.evaluate(legs, STD)['metrics']['pre']['saving']
        inside += s['low'] <= 0.3 <= s['high']
    check(inside >= 37, f'a known saving under a drifting scene and a changing load: in the interval {inside} of 40 times')
    # B's own threads make the ruler dearer and its phase too: that is a cost of B, not the machine's
    legs = [(v, leg(i * 15, dear={'core': 1.0 if v == 'A' else 1.3})) for i, v in enumerate(order(6))]
    s = ps.evaluate(legs, STD)['metrics']['step']['saving']
    check(s['ruler_moved'] and s['high'] < 0, f'a setting that itself makes the cores dearer: its cost is not divided away ({s})')


def stops() -> None:
    s = ps.parse_stop('step>=1.0', True)
    check((s.side, s.metric, s.ms) == ('B', 'step', 1.0) and ps.parse_stop('A.pre >= -0.2 ms', True).side == 'A' and
          ps.parse_stop('render<=4', False).op == '<=', 'the two forms')
    for text, flip in (('step>1', True), ('wall>=1', True), ('process>=1', True), ('step<=1', True), ('step>=1', False),
                       ('A.step<=1', False), ('step>=', True)):
        try:
            ps.parse_stop(text, flip)
            check(False, f'{text} refused')
        except SystemExit:
            pass
    check([ps.verdict_of(lo, hi, s) for lo, hi in ((1.0, 1.4), (0.2, 0.99), (0.9, 1.1))] == ['PASS', 'FAIL', 'UNCLEAR'],
          'an interval above, below and over the line')
    rng = random.Random(1)
    legs = [(v, leg(i * 15, noise=0.02, rng=rng, costs={'pre': 1.5 if v == 'A' else 0.9})) for i, v in enumerate(order(6))]
    result = ps.evaluate(legs, STD)
    say = lambda *t: ps.judge(result, [ps.parse_stop(x, True) for x in t])[0]   # noqa: E731
    check(say('pre>=0.4') == 'PASS' and say('pre>=0.8') == 'FAIL' and say('pre>=0.6') == 'UNCLEAR' and
          say('A.pre>=0.1') == 'FAIL' and say('A.pre>=-0.8') == 'PASS' and say('pre>=0.4', 'pre>=0.8') == 'FAIL' and
          say('pre>=0.4', 'pre>=0.6') == 'UNCLEAR', 'the verdict of a run, each side, several lines')
    text = ps.text_of(result, [ps.parse_stop('pre>=0.4', True)], 'x')
    check('VERDICT: PASS' in text and 'B saves' in text, 'the section says so')
    few = ps.evaluate(legs[:4] + [(v, ws[:1]) for v, ws in legs[4:]], STD)
    check(few['problem'] and ps.judge(few, [ps.parse_stop('pre>=0.4', True)])[0] == 'UNCLEAR', 'legs cut short: UNCLEAR')
    check(ps.judge(ps.evaluate([(v, []) for v in 'ABBA'], STD), [s])[0] == 'UNCLEAR', 'no rows at all: UNCLEAR')
    other = ps.evaluate([(v, leg(i * 15, ruler='2.1944')) for i, v in enumerate(order(6))], STD)
    check('ruler' in (other['problem'] or ''), 'another ruler\'s rows: no numbers')
    one = ps.evaluate([('', leg(0, 20, noise=0.01, rng=rng))], STD)
    check(ps.judge(one, [ps.parse_stop('step<=6', False)])[0] == 'PASS' and ps.judge(one, [ps.parse_stop('step<=4', False)])[0] ==
          'FAIL' and ps.judge(one, [ps.parse_stop('step<=5.05', False)])[0] == 'UNCLEAR', 'one build against a fixed line')


def store() -> None:
    """perfrun.main with the launch faked: measured once, then answered from the store."""
    import drive
    import gamelease
    saved = {(m, k): getattr(m, k) for m, k in (
        (perfrun, 'multi_run'), (perfrun, 'one_run'), (perfrun, 'SAMPLER'), (perfrun, 'AUTOPILOT'), (ps, 'RULER'), (ps, 'standard'),
        (perfrun.gamedir, 'find_or_dev'), (gamelease, 'lease'), (drive, 'test_mount'), (drive, 'BELOW_NORMAL'),
        (perfrun, 'legs_table'))}
    import perf_report
    report = perf_report.report
    with tempfile.TemporaryDirectory() as d:
        os.environ['EDF6_PERF_HOME'] = os.path.join(d, 'home')
        game = os.path.join(d, 'game')
        os.makedirs(os.path.join(game, 'Mods', 'Plugins'))
        dll = os.path.join(d, 'EDF6VehicleCrew.dll')
        ini = os.path.join(game, 'Mods', 'Plugins', 'EDF6VehicleCrew.ini')
        with open(ini, 'w', encoding='utf-8') as f:
            f.write('[VehicleCrew]\nObjectUpdateMT=1\n')
        with open(dll, 'wb') as f:
            f.write(b'one')
        launches: list = []
        outcome = [0]

        def fake_multi(game_, legs, out, dll_, opts):
            launches.append([x['scenario'] for x in legs])
            t0 = time.time() - 3600
            for i, (name, x) in enumerate(zip(perfrun.leg_names(legs), legs)):
                os.makedirs(os.path.join(out, name))
                at = t0 + i * 15
                with open(os.path.join(out, name, 'vehiclecrew.log'), 'w', encoding='utf-8') as f:
                    for k in range(1, 11):
                        pre = (1.5 if x['variant'] == 'A' else 1.1) + 0.01 * (k % 3) * (i % 2)
                        f.write(row(ps._tod(at) + k, costs={'pre': pre}) + '\n')
                with open(os.path.join(out, name, 'run.json'), 'w', encoding='utf-8') as f:
                    json.dump({'scenario': x['scenario'], 'variant': x['variant'], 'group': x['group'], 'leg': i + 1,
                               'windows': {'cpu': [at, at + 10]}}, f)
            return outcome[0]

        def run(*argv) -> tuple[int, str]:
            said = io.StringIO()
            with contextlib.redirect_stdout(said):
                rc = perfrun.main([*argv, '--dll', dll, '--out', os.path.join(d, f'out{len(launches)}')])
            return rc, said.getvalue()
        try:
            perfrun.multi_run = fake_multi
            perfrun.legs_table = lambda dirs: ''
            perf_report.report = lambda run_dir, *a: ''
            perfrun.SAMPLER = perfrun.AUTOPILOT = ps.RULER = os.path.abspath(__file__)
            ps.standard = lambda fresh=False: STD
            perfrun.gamedir.find_or_dev = lambda: game
            gamelease.lease = lambda *a, **k: contextlib.nullcontext()
            drive.test_mount = lambda *a, **k: contextlib.nullcontext()
            flip = ('--flip', 'ObjectUpdateMT=0', '--stop', 'pre>=0.2')
            rc, said = run('bench:2000', *flip)
            check(rc == 0 and 'VERDICT: PASS' in said and len(launches) == 1 and len(launches[0]) == 2 * perfrun.STOP_ROUNDS,
                  f'--stop: {perfrun.STOP_ROUNDS} rounds, one verdict')
            rc, said = run('bench:2000', *flip)
            check(rc == 0 and 'VERDICT: PASS' in said and len(launches) == 1 and '--again' in said,
                  'asked again: the kept result, the game not started')
            rc, said = run('bench:2000', '--flip', 'objectupdatemt=0', '--stop', 'pre>=0.9')
            check('VERDICT: FAIL' in said and len(launches) == 1 and 'pre>=0.2' in said,
                  'another line on the same measurement: judged from the kept result, the first line shown')
            rc, said = run('bench:2000', *flip, '--again', 'the switch did not take')
            kept = ps.read_store()
            check(len(launches) == 2 and [e['again'] for e in kept] == [None, 'the switch did not take'] and
                  kept[0]['key_id'] == kept[1]['key_id'], '--again: measured, the reason kept')
            run('bench:2000', 'bench:4000', *flip)
            check(launches[2] == ['bench:4000'] * 12, 'one of two scenarios kept: only the other runs')
            run('bench:2000', *flip, '--ini', 'NpcParallelThink=0')
            check(len(launches) == 4, 'another ini: another question')
            with open(dll, 'wb') as f:
                f.write(b'two')
            outcome[0] = 1
            run('bench:2000', *flip)
            check(len(launches) == 5 and ps.read_store()[-1]['key']['dll'] == kept[0]['key']['dll'], 'a failed launch is not kept')
            outcome[0] = 0
            run('bench:2000', *flip)
            check(len(launches) == 6 and ps.read_store()[-1]['key']['dll'] != kept[0]['key']['dll'], 'another DLL: measured')
            a, b = ps.read_store()[0], ps.read_store()[-1]
            text = ps.compare(a, b, 'A', 'B', ps.parse_stop('pre>=0.1', True))
            check('VERDICT: PASS' in text, 'two launches compared by standard ms')
            check('VERDICT: FAIL' in ps.compare(a, b, 'A', 'B', ps.parse_stop('A.pre>=0.1', True)), 'the same two, the other way round')
            line = next(x for x in ps.compare(a, b, 'A', 'A', None).splitlines() if x.startswith('| step |'))
            low, high = (float(v) for v in line.split('|')[5].split('..'))
            check(high - low >= 2 * ps.CROSS_RUN * 5 * 0.99, f'the error between launches is in the interval ({line})')
            b['key']['standard'] = 'else'
            try:
                ps.compare(a, b, 'A', 'A', None)
                check(False, 'another standard refused')
            except SystemExit:
                pass
            with open(ps.store_path(), 'a', encoding='utf-8') as f:
                f.write('{"cut sho')
            check(len(ps.read_store()) == 5, 'a line cut short: the others stand')
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    perfrun.options(['bench:2000', '--flip', 'A=1', '--again', '--stop', 'pre>=1'])
                check(False, '--again without a reason refused')
            except SystemExit:
                pass
        finally:
            for (m, k), v in saved.items():
                setattr(m, k, v)
            perf_report.report = report
            os.environ.pop('EDF6_PERF_HOME', None)


def standards() -> None:
    raw = {'ruler': '1.1944', 'hz': 4.7e9, 'readings': 900, **{p: 47000 for p in ps.PARTS}, **{p + '_median': 50000 for p in ps.PARTS}}
    asked: list = []
    saved = ps._run_ruler, ps.cpu_name
    with tempfile.TemporaryDirectory() as d:
        os.environ['EDF6_PERF_HOME'] = d
        try:
            ps._run_ruler = lambda *a: asked.append(a[0]) or (raw['ruler'] if a[0] == 'id' else json.dumps(raw))
            ps.cpu_name = lambda: 'one'
            with contextlib.redirect_stdout(io.StringIO()):
                first, second = ps.standard(), ps.standard()
                once = first == second and asked.count('calibrate') == 1 and abs(first['ns']['core'] - 10000) < 1e-6
                ps.cpu_name = lambda: 'two'
                third = ps.standard()
            check(once, 'the standard: made once, then read')
            check(third['cpu'] == 'two' and third['id'] != first['id'] and asked.count('calibrate') == 2, 'another processor: made again')
        finally:
            ps._run_ruler, ps.cpu_name = saved
            os.environ.pop('EDF6_PERF_HOME', None)


rows()
dropping()
matched()
intervals()
stops()
standards()
store()
print(f'{len(failures)} failed' if failures else 'all passed')
sys.exit(1 if failures else 0)
