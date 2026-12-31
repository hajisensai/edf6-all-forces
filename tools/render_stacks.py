"""Summarize the render thread's work in one or more rip_sampler captures."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
import re

import _paths  # noqa: F401


_EDF = re.compile(r'EDF\.dll\+(?:0x)?([0-9a-f]+)', re.I)
_COMMANDS = (
    (0x11E2247, 0x11E3B42, 'pass1'),
    (0x11E3E1C, 0x11E3FD1, 'collect'),
    (0x11E3FD1, 0x11E410C, 'prepass'),
    (0x11E410C, 0x11E41F5, 'query issue'),
    (0x11E41F5, 0x11E4270, 'query read'),
)


def destination(offsets):
    if any(0x175000 <= a < 0x176200 for a in offsets):
        return 'map'
    if any(0x10EE90 <= a < 0x10F991 for a in offsets):
        return 'terrain'
    if any(0x6BF9F0 <= a < 0x6BFD00 or 0x6C2C10 <= a < 0x6C2D00 for a in offsets):
        return 'animated'
    return 'world end' if 0x11E3AE7 in offsets else 'other'


def classify(frames):
    offsets = [int(m[1], 16) for frame in frames if (m := _EDF.fullmatch(frame))]
    if not any(0x111B900 <= a <= 0x111BA00 for a in offsets):
        return None
    if 0x111B968 in offsets:
        return 'idle'
    if not any(0x11B5A70 <= a < 0x11B5C80 for a in offsets):
        return 'non-view'
    if not any(0x11E2120 <= a < 0x11E4400 for a in offsets):
        return 'umbra' if any(f.lower().startswith('umbra') for f in frames) else 'view other'
    # The dispatcher extends past the last possible command return address.
    c = next((a for a in offsets if 0x11E2120 <= a < 0x11E435C), None)
    if c in (0x11E4106, 0x11E4107):
        return 'flush'
    if c is not None:
        for start, end, name in _COMMANDS:
            if start <= c < end:
                if name in ('pass1', 'prepass'):
                    return f'{name} {destination(offsets)}'
                return name
    return 'command other'


def analyze(lines):
    totals = Counter()
    waits = Counter()
    chains = defaultdict(Counter)
    for line in lines:
        if not line.startswith('T '):
            continue
        frames = line.split()[4:]
        name = classify(frames)
        if not name:
            continue
        totals[name] += 1
        module = frames[0].partition('+')[0].lower()
        if module in ('ntdll.dll', 'win32u.dll', 'ntdll', 'win32u'):
            waits[name] += 1
        # Keep the sampled instruction and its callers, not the common thread startup.
        chains[name][tuple(reversed(frames[:4]))] += 1

    total = sum(totals.values())
    busy = total - totals['idle']
    groups = {}
    for name, count in totals.most_common():
        n = total if name == 'idle' else busy
        p = count / n
        groups[name] = dict(samples=count, busy_pct=None if name == 'idle' else 100*p,
                            waits=waits[name], error95_pp=196*math.sqrt(p*(1-p)/n),
                            chains=[dict(frames=frames, samples=num)
                                    for frames, num in chains[name].most_common(5)])
    return dict(warning='too few samples' if total < 100 else None, samples=total, busy=busy,
                idle_pct=100*totals['idle']/total if total else None, groups=groups)


def read_files(paths):
    def samples():
        for path in paths:
            with path.open(encoding='utf8', errors='replace') as file:
                yield from file
    return analyze(samples())


def group_table(report):
    lines = [report['warning'], ''] if report['warning'] else []
    lines.extend(['| group | samples | busy % | waits | 95% error (pp) |', '|---|---:|---:|---:|---:|'])
    for name, row in report['groups'].items():
        pct = '' if row['busy_pct'] is None else f"{row['busy_pct']:.2f}"
        lines.append(f"| {name} | {row['samples']} | {pct} | {row['waits']} | {row['error95_pp']:.2f} |")
    return lines


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('files', nargs='+', type=Path, metavar='FILE')
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    report = read_files(args.files)
    if args.json:
        print(json.dumps(report))
        return
    print('\n'.join(group_table(report)))
    idle = 'n/a' if report['idle_pct'] is None else f"{report['idle_pct']:.2f}%"
    print(f"\nbusy samples: {report['busy']}, idle: {idle}")
    for name, row in report['groups'].items():
        print(f'\n{name} (outer to inner)')
        for chain in row['chains']:
            print(f"  {chain['samples']:4}  " + ' -> '.join(chain['frames']))


if __name__ == '__main__':
    main()
