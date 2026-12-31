import contextlib
import io
import random
import statistics
import tempfile
from pathlib import Path

import step_ab_report as report

checks = 0


def check(ok):
    global checks
    checks += 1
    if not ok:
        raise AssertionError(f'check {checks}')


def fixture(costs):
    return [
        f'[test] STEPAB seg={i} on={0 if i % 2 else -1} steps=240 objects={500 if i < 6 else 1000} '
        f'cost={cost} cpu={cost - 2} blocked=2 wall=28 pose used=256 stock=1 late=0 moved=0 probed=1 stale=0 faults=0\n'
        for i, cost in enumerate(costs)
    ]


def run(path, rows, code, floor='0.5'):
    path.write_text(''.join(rows), encoding='utf-8')
    stream = io.StringIO()
    with contextlib.redirect_stdout(stream):
        check(report.main([str(path), '--item', '0', '--pass', '0.8', '--floor', floor]) == code)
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


def main():
    saving = fixture([21, 20] * 14)
    equal = fixture([21, 21] * 14)
    rising = fixture([10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
                      24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37])
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / 'vehiclecrew.log'
        text = run(path, saving, 0)
        check('pairs=10' in text and 'pose.used=2560' in text)
        check('used/ants 99.611%' in text and 'stale/probed 0.000%' in text)
        check('cost=1.0000 95%=[1.0000, 1.0000] cpu=1.0000 blocked=0.0000' in text)
        run(path, saving, 1, '1')
        check('cost=0.0000' in run(path, equal, 1))
        text = run(path, rising, 1)
        check('pairs=10' in text and 'cost=0.0000' in text)
        rows, faults = report.read(rising)
        check(not faults and [on['seg'] for _, on, _ in report.pairs(rows, 0)] == list(range(7, 26, 2)))
        check('pairs=9' in run(path, saving[:-1], 3))
        short = saving.copy()
        short[10] = short[10].replace('steps=240', 'steps=199')
        check('pairs=8' in run(path, short, 3))
        run(path, [saving[0].replace('faults=0', 'faults=1'), *saving[1:]], 2)
        run(path, saving + ['CROWDPOSE FAULT 0xC0000005 at 32\n'], 2)
        noisy = saving.copy()
        noisy[7] = noisy[7].replace('cost=20', 'cost=22')
        check('cost=0.8000 95%=[0.2753, 1.3247]' in run(path, noisy, 1))
    for step in (2, 4):
        check(0.94 <= coverage(step) <= 0.965)
    print(f'step_ab_report: {checks} assertions')


if __name__ == '__main__':
    main()
