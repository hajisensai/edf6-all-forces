import contextlib
import io
import json
import random
import re
import statistics
import tempfile
from pathlib import Path

import step_ab_report as report

ROOT = Path(__file__).resolve().parents[1]
checks = 0


def check(ok):
    global checks
    checks += 1
    if not ok:
        raise AssertionError(f'check {checks}')


def fixture(items, rounds, off=21.0, saves=None, spread=0.0, growth=0.0, frame=None):
    """The rotation's log: a segment every 4 s from t=1000, each item once a round."""
    rng = random.Random(7)
    rows = []
    for i in range(2 * len(items) * rounds + 1):
        on = items[i // 2 % len(items)] if i % 2 else 'off'
        cost = off + growth * i + rng.uniform(-spread, spread) - (saves or {}).get(on, 0)
        rows.append(f'[t] STEPAB seg={i} on={on} steps=180 objects=1000 cost={cost:.4f} cpu={cost - 2:.4f} blocked=2.0000 '
                    f'wall={cost + 1:.4f} from={1000 + 4 * i}.00 to={1004 + 4 * i}.00 ai=1.0000 slot4=3.0000 bullet=1.0000 '
                    f'physics=4.0000 slot5={cost - 10:.4f} rest=1.0000 '
                    + ('' if frame is None else f'frames=360 frame={frame[on]:.4f} framestep={2 * frame[on]:.4f} ') + 'pose used=256 stock=1 late=0 moved=0 probed=1 stale=0 faults=0\n')
    return rows


def run(path, rows, code, *stops, pauses=None):
    path.write_text(''.join(rows), encoding='utf-8')
    side = path.with_name('run.json')
    side.unlink(missing_ok=True)
    if pauses is not None:
        side.write_text(json.dumps({'busy': {'pauses': pauses}}), encoding='utf-8')
    stream = io.StringIO()
    with contextlib.redirect_stdout(stream):
        got = report.main([str(path), *(a for s in stops for a in ('--stop', s))])
    check(got == code)
    return stream.getvalue()


def coverage(step):
    """How often the 95% interval holds the true saving (0), over independent segments; step 2 = neighbours share an off segment."""
    rng = random.Random(4242)
    held = 0
    for _ in range(4000):
        cost = [rng.gauss(20, 1) for _ in range(10 * step + 1)]
        at = range(1, 10 * step, step)
        saved = [(cost[i - 1] + cost[i + 1]) / 2 - cost[i] for i in at]
        held += abs(statistics.mean(saved)) <= report.error95(saved, list(at))
    return held / 4000


def several(path):
    """Each item its own line and verdict, from one log."""
    items = ['crowdPose', 'teamWake', 'commitFold']
    rows = fixture(items, 12, saves={'crowdPose': 1, 'teamWake': 0.1, 'commitFold': 0.5}, spread=0.2)
    text = run(path, rows, 1, 'crowdPose=0.8', 'teamWake=0.25', 'commitFold=0.5')
    line = {k: next(row for row in text.splitlines() if row.startswith(k + ':')) for k in items}
    check(line['crowdPose'].endswith('停止线 0.8: 过') and 'pairs 11' in line['crowdPose'])
    check(line['teamWake'].endswith('停止线 0.25: 不过') and 'pairs 12' in line['teamWake'])
    check(line['commitFold'].endswith('停止线 0.5: 不明确'))
    check('used/ants 99.611% stale/probed 0/11' in text)
    run(path, rows, 0, 'crowdPose=0.8')
    check('teamWake: saves' in run(path, rows, 3, 'commitFold=0.5') and '无停止线' in run(path, rows, 0))
    # A drift of the scene falls on every item alike.
    check('crowdPose: saves 1.0000 95% [1.0000, 1.0000]' in run(path, fixture(items, 12, saves={'crowdPose': 1}, growth=.05), 0, 'crowdPose=1'))
    # Under ten pairs nothing is settled, however clear it looks.
    check('pairs 9,' in run(path, fixture(['crowdPose'], 10, saves={'crowdPose': 5}), 3, 'crowdPose=1'))
    check('pairs 10,' in run(path, fixture(['crowdPose'], 11, saves={'crowdPose': 5}), 0, 'crowdPose=1'))
    left = ['STEPAB item sound: LEFT OUT, not installed\n', *rows]
    check('sound: 0 pairs (not installed), 停止线 1: 不明确' in run(path, left, 3, 'sound=1'))


def steadied(path):
    """A machine 0 to 40% slower from one segment to the next hides 0.5 ms of 21; the step's other windows show it."""
    rng = random.Random(9)
    def rows(saves, elsewhere=0.0):
        out = []
        for i, row in enumerate(fixture(['teamWake'], 20)):
            on = i % 2
            slow = rng.uniform(1, 1.4)
            parts = {'ai': 1, 'slot4': 3 + on * elsewhere, 'bullet': 2 - on * saves, 'physics': 4, 'slot5': 10, 'rest': 1}
            parts = {k: v * slow for k, v in parts.items()}
            row = re.sub(r' cost=[\d.]+', f' cost={sum(parts.values()):.4f}', row)
            for k, v in parts.items():
                row = re.sub(rf' {k}=[\d.]+', f' {k}={v:.4f}', row)
            out.append(row)
        return out
    good = rows(0.5)
    check('停止线 0.25: 不明确' in run(path, good, 3, 'teamWake=0.25'))
    text = run(path, good, 0, 'teamWake=0.25@bullet')
    check("bullet at the neighbours' speed: saves 0." in text and '停止线 0.25: 过' in text)
    check('停止线 0.25: 不过' in run(path, rows(0.0), 1, 'teamWake=0.25@bullet'))
    check('停止线 0.25: 不过' in run(path, rows(0.5, elsewhere=9), 1, 'teamWake=0.25@bullet'))   # paid for in slot4


def sound(path):
    """The sound works after the steps too: judged by both. 360 frames to 180 steps here, so a frame's saving counts twice."""
    rows = fixture(['sound', 'teamWake'], 14, saves={'sound': 0.4, 'teamWake': 0.4}, frame={'off': 0.5, 'sound': 0.1, 'teamWake': 0.1})
    text = run(path, rows, 1, 'sound=1.15', 'teamWake=1.15')
    check('sound: saves 1.2000 95% [1.2000, 1.2000]' in text and '停止线 1.15: 过' in text)
    check("step 0.4000 + frames' work 0.8000 a step (0.4000 a sound frame)" in text)
    check('teamWake: saves 0.4000' in text and '停止线 1.15: 不过' in text)   # the others by the step alone
    for untimed in (fixture(['sound'], 14, saves={'sound': 2}), [row.replace('frames=360', 'frames=0') for row in rows]):
        check("frames' work was not timed" in run(path, untimed, 3, 'sound=0.1'))
    check(report.built('sound', '[VehicleCrew]\nSoundAsync=1\n') and not report.built('sound', '; SoundAsync=1\n'))
    check(report.built('crowdPose') and not report.built('enlist'))


def units(path):
    items = ['wheels', 'seats', 'units']
    check(all(report.built(item) and report.ITEMS[item] == 'UnitDecideMT' for item in items))
    rows = [r.rstrip() + ' units seats=10 used=7 casts=20 castused=16\n'
            for r in fixture(items, 14, saves=dict.fromkeys(items, 1))]
    stops = [item + '=0.5' for item in items]
    text = run(path, rows, 0, *stops)
    check(text.count('70.000%') == 2 and text.count('80.000%') == 2)
    check(text.count('停止线 0.5: 过') == 3)
    for fault in ('UNITSTEP FAULT audit torn=1 overrun=0', 'UNITSTEP TORN'):
        check(run(path, rows + [fault], 2, *stops).count('停止线 0.5: 不明确') == 3)


def lost(path):
    """A segment that cannot be compared takes its pairs with it."""
    rows = fixture(['crowdPose', 'teamWake'], 14, saves={'crowdPose': 1, 'teamWake': 1})
    whole = run(path, rows, 0, 'crowdPose=1', 'teamWake=1')
    check('crowdPose: saves 1.0000 95% [1.0000, 1.0000] pairs 13' in whole and 'pairs 14' in whole)
    check('slot5 1.0000 rest 0.0000 cpu 1.0000 blocked 0.0000 uncounted 0.0000' in whole)
    for was, now, unused in (('steps=180', 'steps=149', 1), ('objects=1000', 'objects=899', 0), ('objects=1000', 'objects=0', 0)):
        bad = rows.copy()
        bad[10] = bad[10].replace(was, now)   # an off segment between a teamWake and a crowdPose one
        text = run(path, bad, 0, 'crowdPose=1', 'teamWake=1')
        check(f'{unused} not used (0 in' in text and text.count('pairs 12') == 1 and text.count('pairs 13') == 1)
    # The launch opens with a burst twice as full as all after it (2026-12-31, bench:1500): only the samples across its end are lost.
    burst = [r.replace('objects=1000', 'objects=2000') if i < 6 else r for i, r in enumerate(rows)]
    text = run(path, burst, 0, 'crowdPose=1', 'teamWake=1')
    check('0 not used' in text and text.count('pairs 12') == 1 and text.count('pairs 14') == 1)
    # Two rows gone from the log: the off segment after them is no neighbour of the item before them.
    text = run(path, rows[:10] + rows[12:], 0, 'crowdPose=1', 'teamWake=1')
    check('crowdPose: saves 1.0000 95% [1.0000, 1.0000] pairs 12' in text and 'teamWake: saves 1.0000 95% [1.0000, 1.0000] pairs 13' in text)
    # Busy from 1041.5 to 1043: segment 10 (1040..1044), its cost off the scale. Nothing of it stays.
    busy = rows.copy()
    busy[10] = re.sub(r'cost=[\d.]+', 'cost=90.0', busy[10])
    run(path, busy, 3, 'crowdPose=1', pauses=[])
    text = run(path, busy, 0, 'crowdPose=1', pauses=[{'cause': 'cpu', 'at': 1041.5, 'seconds': 1.5}, {'error': 'x'}])
    check('(1 in a busy pause)' in text and 'crowdPose: saves 1.0000 95% [1.0000, 1.0000] pairs 12' in text)
    # Read a second late: the segment before is lost too. One that never ended takes the rest.
    check('(2 in a busy' in run(path, rows, 0, 'crowdPose=1', pauses=[{'cause': 'cpu', 'at': 1040.5, 'seconds': 1}]))
    check('(47 in a busy' in run(path, rows, 3, 'crowdPose=1', pauses=[{'cause': 'cpu', 'at': 1041.5}]))


def rejected_run(path):
    """Re-reading the same log must not turn an invalid launch into a pass."""
    path.write_text(''.join(fixture(['crowdPose'], 14, saves={'crowdPose': 1})), encoding='utf-8')
    for name in ('run.json', 'other.json'):
        side = path.with_name(name)
        side.write_text(json.dumps({'drive_rc': 2, 'key_error': 'missed key'}), encoding='utf-8')
        extra = [] if name == 'run.json' else ['--run', str(side)]
        with contextlib.redirect_stdout(io.StringIO()) as stream:
            code = report.main([str(path), '--stop', 'crowdPose=0.8', *extra])
        check(code == 1 and stream.getvalue().startswith('本局判定作废'))
        check(stream.getvalue().count('missed key') == stream.getvalue().count('drive.py exit 2') == 1)
        side.unlink()


def main():
    logic = (ROOT / 'src/step_ab_logic.h').read_text(encoding='utf-8')
    check(re.findall(r'\{"(\w+)",\d+\}', logic) == list(report.ITEMS))
    check(tuple(re.search(r'kWindowNames\[kWindows\]=\{(.*?)\}', logic)[1].replace('"', '').split(',')) == report.WINDOWS)
    keys = (ROOT / 'src/step_ab_logic.h').with_name('config.inc').read_text(encoding='utf-8')
    check(all(f'L"{key}"' in keys and report.built(item) for item, key in report.ITEMS.items() if key))
    check(f'FixInt("StepAb",n.stepAb,0,{2 ** len(report.ITEMS) - 1})' in keys)
    for bad in ('pose=1', 'crowdPose', 'crowdPose=x', 'crowdPose=nan', 'teamWake=1@', 'teamWake=1@bullets', 'sound=1@bullet',
                'teamWake=1@' + '+'.join(report.WINDOWS)):
        try:
            report.parse_stop(bad)
            check(False)
        except ValueError:
            check(True)
    check(report.parse_stop('teamWake=0.25@bullet+ai')[1].own == ('bullet', 'ai') and report.parse_stop('teamWake=0.25') == ('teamWake', 0.25))
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / 'vehiclecrew.log'
        rejected_run(path)
        several(path)
        steadied(path)
        sound(path)
        units(path)
        lost(path)
        rows = fixture(['crowdPose'], 14, saves={'crowdPose': 1})
        run(path, [rows[0].replace('faults=0', 'faults=1'), *rows[1:]], 2, 'crowdPose=0.8')
        check('crowdPose=' not in run(path, rows + ['CROWDPOSE FAULT 0xC0000005 at 32\n'], 2, 'crowdPose=0.8'))
    for step in (2, 4):
        check(0.94 <= coverage(step) <= 0.965)
    print(f'step_ab_report: {checks} assertions')


if __name__ == '__main__':
    main()
