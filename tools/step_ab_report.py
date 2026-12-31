"""Compare alternating simulation segments within one mission."""
import _paths  # noqa: F401

import argparse
import math
import re
import statistics
from collections import Counter
from pathlib import Path

# Two-sided 95% Student critical values, df 1..60. Keep df 60 for longer runs.
T975 = (
    12.706205, 4.302653, 3.182446, 2.776445, 2.570582, 2.446912, 2.364624, 2.306004, 2.262157, 2.228139,
    2.200985, 2.178813, 2.160369, 2.144787, 2.131450, 2.119905, 2.109816, 2.100922, 2.093024, 2.085963,
    2.079614, 2.073873, 2.068658, 2.063899, 2.059539, 2.055529, 2.051831, 2.048407, 2.045230, 2.042272,
    2.039513, 2.036933, 2.034515, 2.032245, 2.030108, 2.028094, 2.026192, 2.024394, 2.022691, 2.021075,
    2.019541, 2.018082, 2.016692, 2.015368, 2.014103, 2.012896, 2.011741, 2.010635, 2.009575, 2.008559,
    2.007584, 2.006647, 2.005746, 2.004879, 2.004045, 2.003241, 2.002465, 2.001717, 2.000995, 2.000298,
)
FIELDS = ('seg', 'on', 'steps', 'objects', 'cost', 'cpu', 'blocked', 'wall')
ROW = re.compile(r'\bSTEPAB\s+' + r'\s+'.join(key + r'=(-?\d+(?:\.\d+)?)' for key in FIELDS) + r'(.*)')


def read(lines):
    rows = []
    faults = 0
    for line in lines:
        if 'CROWDPOSE FAULT' in line:
            faults += 1
        match = ROW.search(line)
        if not match:
            continue
        row = {k: float(v) for k, v in zip(FIELDS, match.groups())}
        counters = Counter()
        module = ''
        for token in match.group(9).split():
            key, sep, value = token.partition('=')
            if not sep:
                module = key + '.'
            elif value.isdecimal():
                counters[module + key] += int(value)
        row['notes'] = counters
        rows.append(row)
    # A worker fault can occur in warm-up or in the unfinished final segment.
    reported = sum(n for row in rows for k, n in row['notes'].items() if k.split('.')[-1] == 'faults')
    return rows, max(faults, reported)


def pairs(rows, item):
    threshold = max((r['objects'] for r in rows), default=0) * 0.9
    valid = [r if r['steps'] >= 200 and r['objects'] >= threshold else None for r in rows[1:-1]]
    for left, on, right in zip(valid, valid[1:], valid[2:]):
        if not (left and on and right):
            continue
        if left['on'] == right['on'] == -1 and on['on'] == item and left['seg'] + 1 == on['seg'] == right['seg'] - 1:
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


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--item', type=int, choices=range(4), required=True)
    parser.add_argument('--pass', dest='minimum', type=float)
    parser.add_argument('--floor', type=float)
    args = parser.parse_args(argv)
    if (args.minimum is None) != (args.floor is None):
        parser.error('--pass and --floor must be given together')
    with args.log.open(encoding='utf-8', errors='replace') as log:
        rows, faults = read(log)
    samples = list(pairs(rows, args.item))
    n = len(samples)
    notes = Counter()
    for _, on, _ in samples:
        notes.update(on['notes'])
    print(f'item={args.item} pairs={n} faults={faults}', *(f'{k}={v}' for k, v in notes.items()))
    if args.item == 0:
        for name, value, total in [('used/ants', notes['pose.used'], notes['pose.used'] + notes['pose.stock']),
                                   ('stale/probed', notes['pose.stale'], notes['pose.probed'])]:
            print(name, f'{value / total:.3%}' if total else 'n/a')
    if not n:
        return 2 if faults else 3

    def savings(key):
        return [(left[key] + right[key]) / 2 - on[key] for left, on, right in samples]

    cost = savings('cost')
    mean = statistics.mean(cost)
    error = error95(cost, [on['seg'] for _, on, _ in samples])
    low = mean - error
    print(f'saved ms/step cost={mean:.4f} 95%=[{low:.4f}, {mean + error:.4f}] '
          f'cpu={statistics.mean(savings("cpu")):.4f} blocked={statistics.mean(savings("blocked")):.4f}')
    if faults:
        return 2
    if n < 10:
        return 3
    if args.minimum is not None and not (mean >= args.minimum and low > args.floor):
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
