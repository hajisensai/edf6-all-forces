"""What each optimisation of a StepAb launch saves a simulation step (src/step_ab.h), all of them from the one mission.

  python tools/step_ab_report.py vehiclecrew.log --stop crowdPose=0.8 --stop teamWake=0.25

A stop line is the least saving, in ms a step, written before the launch. The whole 95% interval at or over it: 过; all of it
under: 不过; else, or with fewer than MIN_PAIRS pairs: 不明确. tools/perfrun.py --rotate runs the launch and this together.
NAME=MS@WINDOW[+WINDOW] says, before the launch, that the item can only save in those windows of a step. The step's other
windows then tell how fast the machine ran in each segment, and the verdict is on the item's windows at the speed of its
neighbours: other programs' load moves a whole step by more than most items save. A cost the item adds to the other windows
would read as a slow machine, so the whole step's interval must not lie under the stop line either.
Exit code: 0 every stop line passed, 1 one failed or the run was invalid, 2 a fault was logged, 3 one is unclear.
"""
from __future__ import annotations

import _paths  # noqa: F401
import perf_standard

import argparse
import json
import math
import re
import statistics
from collections import Counter
from pathlib import Path

# ini StepAb's bits in order (src/step_ab_logic.h kKinds) and each item's own switch; None: not on this branch yet
ITEMS = {'crowdPose': 'CrowdPose', 'enlist': None, 'ball': None, 'distant': 'SimLod', 'teamWake': 'TeamWakeFast',
         'bulletBlocks': 'BulletBlocks', 'commitFold': 'ObjectCommitFold', 'wheels': 'UnitDecideMT',
         'seats': 'UnitDecideMT', 'sound': 'SoundAsync', 'units': 'UnitDecideMT', 'slot5': 'Slot5Work'}
FRAME_ITEMS = ('sound',)   # work after the steps too, once a frame: judged by the step's saving + the frame's, spread over the steps
WINDOWS = ('ai', 'slot4', 'bullet', 'physics', 'slot5', 'rest')
MIN_PAIRS = 10
MIN_STEPS = 150        # of a segment's 180: the rest were steps of the paused game
MIN_OBJECTS = 0.9      # of the fullest of the three segments of a sample: a launch opens with a burst no later one matches
PAUSE_LEAD = 1.0       # tools/busy_gate.py looks once a second: a load is up to that much older than its first reading
# Two-sided 95% Student critical values, df 1..60. Keep df 60 for longer runs.
T975 = (
    12.706205, 4.302653, 3.182446, 2.776445, 2.570582, 2.446912, 2.364624, 2.306004, 2.262157, 2.228139,
    2.200985, 2.178813, 2.160369, 2.144787, 2.131450, 2.119905, 2.109816, 2.100922, 2.093024, 2.085963,
    2.079614, 2.073873, 2.068658, 2.063899, 2.059539, 2.055529, 2.051831, 2.048407, 2.045230, 2.042272,
    2.039513, 2.036933, 2.034515, 2.032245, 2.030108, 2.028094, 2.026192, 2.024394, 2.022691, 2.021075,
    2.019541, 2.018082, 2.016692, 2.015368, 2.014103, 2.012896, 2.011741, 2.010635, 2.009575, 2.008559,
    2.007584, 2.006647, 2.005746, 2.004879, 2.004045, 2.003241, 2.002465, 2.001717, 2.000995, 2.000298,
)
FIELDS = ('seg', 'on', 'steps', 'objects', 'cost', 'cpu', 'blocked', 'wall', 'from', 'to')
ROW = re.compile(r'\bSTEPAB\s+' + r'\s+'.join(key + r'=(\w+(?:\.\d+)?)' for key in FIELDS) + r'(.*)')
LEFT_OUT = re.compile(r'\bSTEPAB item (\w+): LEFT OUT, (.*)')


def built(item, ini=None):
    """The generated reader includes measurement-only switches omitted from the shipped ini."""
    key = ITEMS[item]
    if not key:
        return False
    if ini is not None:
        return re.search(rf'^{key}=', ini, re.M) is not None
    reader = (Path(__file__).resolve().parents[1] / 'src/config.inc').read_text(encoding='utf-8')
    return re.search(rf'\bRead(?:Bool|Int)\(L"{key}",', reader) is not None


def read(lines):
    """The segments, the faults, and why an asked item was not in the rotation."""
    rows, absent = [], {}
    faults = 0
    for line in lines:
        if 'CROWDPOSE FAULT' in line or 'UNITSTEP FAULT' in line or 'UNITSTEP TORN' in line:
            faults += 1
        if out := LEFT_OUT.search(line):
            absent[out[1]] = out[2].strip()
        match = ROW.search(line)
        if not match:
            continue
        row = {k: v if k == 'on' else float(v) for k, v in zip(FIELDS, match.groups())}
        row['uncounted'] = row['wall'] - row['cost']
        counters = Counter()
        module = ''
        for token in match[len(FIELDS) + 1].split():
            key, sep, value = token.partition('=')
            if not sep:
                module = key + '.'
            elif not module:
                row[key] = float(value)
            elif value.isdecimal():
                counters[module + key] += int(value)
        row['notes'] = counters
        rows.append(row)
    # A worker fault can occur in warm-up or in the unfinished final segment.
    reported = sum(n for row in rows for k, n in row['notes'].items() if k.split('.')[-1] == 'faults')
    return rows, max(faults, reported), absent


def pauses_of(run):
    """The stretches of a perfrun run.json in which the machine was too busy, as (begin, end); one never ended goes on."""
    return [(p['at'] - PAUSE_LEAD, p['at'] + p.get('seconds', math.inf))
            for p in (run.get('busy') or {}).get('pauses', []) if 'at' in p]


def usable(rows, pauses=()):
    """The rows, None where one cannot be compared: a pair with a None in it is lost, a later round of the rotation makes it up."""
    return [r if r['steps'] >= MIN_STEPS and
            not any(r['from'] < end and r['to'] > begin for begin, end in pauses) else None for r in rows]


def pairs(rows, item):
    """(off, on, off) neighbours; `rows` from usable. The mission's first segment has its loading in it."""
    rows = rows[1:]
    for left, on, right in zip(rows, rows[1:], rows[2:]):
        if not (left and on and right):
            continue
        objects = [r['objects'] for r in (left, on, right)]
        if not min(objects) or min(objects) < max(objects) * MIN_OBJECTS:
            continue
        if left['on'] == right['on'] == 'off' and on['on'] == item and left['seg'] + 1 == on['seg'] == right['seg'] - 1:
            yield left, on, right


def error95(cost, segments):
    """Half the 95% interval of the mean. Neighbouring samples share an off segment, so they lean the same way and
    their own spread tells too little: with independent segments a sample has variance 1.5, a shared neighbour adds 0.25."""
    n = len(cost)
    if n < 2:
        return math.inf
    shared = sum(b - a == 2 for a, b in zip(segments, segments[1:])) / n
    widen = math.sqrt((1.5 + 0.5 * shared) / (1.5 - 0.5 * shared / (n - 1)))
    return T975[min(n - 1, 60) - 1] * statistics.stdev(cost) / math.sqrt(n) * widen


def steadied(samples, own):
    """What each sample saves in the windows `own`, the machine's speed taken from the step's other windows."""
    others = [w for w in WINDOWS if w not in own]
    for left, on, right in samples:
        def beside(windows):
            return sum(left[w] + right[w] for w in windows) / 2
        yield beside(own) * sum(on[w] for w in others) / beside(others) - sum(on[w] for w in own)


def verdict(mean, error, n, stop):
    if n < MIN_PAIRS or mean - error < stop <= mean + error:
        return '不明确'
    return '过' if mean - error >= stop else '不过'


def report(lines, stops, pauses=()):
    """(text, exit code) over every item seen or asked."""
    rows, faults, absent = read(lines)
    good = usable(rows, pauses)
    cut = sum(any(r['from'] < end and r['to'] > begin for begin, end in pauses) for r in rows)
    text = [f'STEPAB {len(rows)} segments, {sum(r is None for r in good)} not used ({cut} in a busy pause), faults {faults}; '
            'ms a simulation step']
    results = []
    for item in ITEMS:
        samples = list(pairs(good, item))
        n = len(samples)
        stop = stops.get(item)
        if not n and stop is None and not any(r['on'] == item for r in rows):
            continue
        line = '无停止线' if stop is None else f'停止线 {stop:g}'
        if not n:
            why = f' ({absent[item]})' if item in absent else ''
            text.append(f'{item}: 0 pairs{why}, {line}' + ('' if stop is None else ': 不明确'))
            results.append('不明确' if stop is not None else '')
            continue

        def saved(key):
            return [(left[key] + right[key]) / 2 - on[key] for left, on, right in samples]

        framed = all(row.get('frames') for sample in samples for row in sample)
        cost = saved('cost')
        if item in FRAME_ITEMS and framed:
            cost = [step + frame for step, frame in zip(cost, saved('framestep'))]
        mean, error = statistics.mean(cost), error95(cost, [on['seg'] for _, on, _ in samples])
        result = '' if stop is None else verdict(mean, error, n, stop)
        own = getattr(stop, 'own', ())
        if own:
            steady = list(steadied(samples, own))
            fair, slack = statistics.mean(steady), error95(steady, [on['seg'] for _, on, _ in samples])
            result = '不过' if result == '不过' else verdict(fair, slack, n, stop)
        if faults and item in ('crowdPose', 'wheels', 'seats', 'units') and result:
            result = '不明确'
        if item in FRAME_ITEMS and not framed and result:
            result = '不明确'   # the half after the steps was not timed
        results.append(result)
        text.append(f'{item}: saves {mean:.4f} 95% [{mean - error:.4f}, {mean + error:.4f}] pairs {n}, {line}' + (f': {result}' if result else ''))
        text.append('  ' + ' '.join(f'{k} {statistics.mean(saved(k)):.4f}' for k in (*WINDOWS, 'cpu', 'blocked', 'uncounted')))
        if own:
            text.append(f'  {"+".join(own)} at the neighbours\' speed: saves {fair:.4f} 95% [{fair - slack:.4f}, {fair + slack:.4f}] (judged)')
        if item in FRAME_ITEMS:
            text.append(f'  step {statistics.mean(saved("cost")):.4f} + frames\' work {statistics.mean(saved("framestep")):.4f} a step '
                        f'({statistics.mean(saved("frame")):.4f} a sound frame)' if framed else '  the frames\' work was not timed')
        notes = Counter()
        for _, on, _ in samples:
            notes.update(on['notes'])
        if item in ('wheels', 'seats', 'units'):
            for part, used, total in (('wheels', 'castused', 'casts'), ('seats', 'used', 'seats')):
                if item in (part, 'units'):
                    count = notes['units.' + total]
                    taken = notes['units.' + used]
                    rate = f'{taken / count:.3%}' if count else '无样本'
                    text.append(f'  {part} {used}/{total} {taken}/{count} {rate}')
        if item == 'crowdPose' and (ants := notes['pose.used'] + notes['pose.stock']):
            text.append(f'  used/ants {notes["pose.used"] / ants:.3%} stale/probed {notes["pose.stale"]}/{notes["pose.probed"]}')
    code = 2 if faults else 1 if '不过' in results else 3 if '不明确' in results else 0
    return '\n'.join(text) + '\n', code


class Stop(float):
    own = ()   # the windows the item can save in, declared before the launch


def parse_stop(text):
    name, sep, value = text.partition('=')
    value, at, own = value.partition('@')
    own = tuple(own.split('+')) if at else ()
    try:
        stop = Stop(value)
    except ValueError:
        stop = Stop('nan')
    if name not in ITEMS or not sep or not math.isfinite(stop) or at and (
            not set(own) < set(WINDOWS) or name in FRAME_ITEMS):
        raise ValueError(f'{text}: NAME=MS[@WINDOW[+WINDOW]], NAME one of {" ".join(ITEMS)}')
    stop.own = own
    return name, stop


def report_run(lines, stops, run):
    """Use the same launch checks during --rotate and when reading its log later."""
    text, code = report(lines, stops, pauses_of(run))
    why = perf_standard.unfit(run)
    if not why:
        return text, code
    # Preserve the diagnostics and measured numbers, but the launch
    # cannot pass even if all observed segments beat their stop lines.
    held = run.get('population')
    if held and not held.get('held') and not (run.get('key_error') or run.get('drive_rc')):
        notice = f'本局判定作废，敌人数没保持住: mean {held.get("mean", 0):.0f} of {held.get("want")}'
        if run.get('error'):
            text += f'the run failed: {run["error"]}\n'
    else:
        notice = '本局判定作废：' + ('the run failed: ' if run.get('error') else '') + why
    return notice + '\n\n' + text, 1


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('log', type=Path)
    parser.add_argument('--stop', action='append', default=[], metavar='NAME=MS')
    parser.add_argument('--run', type=Path, help='perfrun\'s run.json with pauses and launch status (default: the one beside the log)')
    args = parser.parse_args(argv)
    try:
        stops = dict(map(parse_stop, args.stop))
    except ValueError as e:
        parser.error(str(e))
    run = args.run or args.log.with_name('run.json')
    metadata = json.loads(run.read_text(encoding='utf-8')) if args.run or run.is_file() else {}
    with args.log.open(encoding='utf-8', errors='replace') as log:
        text, code = report_run(log, stops, metadata)
    print(text, end='')
    return code


if __name__ == '__main__':
    raise SystemExit(main())
