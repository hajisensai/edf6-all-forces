"""Summarize PERF BODIES samples and the bounding-box candidates from PERF BURST."""
import _paths  # noqa: F401
import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from pathlib import Path
import sys


@dataclass
class Burst:
    time: str
    data: dict
    owners: list = field(default_factory=list)
    pairs: list = field(default_factory=list)

    def show(self):
        d = self.data
        total = int(d['overlaps'])
        same = sum(int(o['self']) for o in self.owners)
        print(f"{self.time} begin={d['begin']} ms={d['ms']} build={d['build']} finish={d['finish']} "
              f"bodies={d['bodies']} overlaps={total} cut={d['cut']} self={same}/{total} ({ratio(same, total)})"
              + (" 已截断，比例仅计已扫描部分" if d['cut'] == '1' else ""))
        objects = [o for o in self.owners if o['class'] != 'remaining']
        for o in sorted(objects, key=lambda x: -int(x['overlaps']))[:3]:
            print(f"  对象 {o['class']}/{o['sgo']}#{o['ref']} dead={o['dead']} bodies={o['bodies']} "
                  f"active={o['active']} quality={o['quality']} overlaps={o['overlaps']} self={o['self']} xyz={o['xyz']}")
        for p in sorted(self.pairs, key=lambda x: -int(x['overlaps']))[:3]:
            print(f"  配对 {p['a']} + {p['b']} overlaps={p['overlaps']}")


def ratio(n, d):
    return f'{100 * n / d:.2f}%' if d else '无样本'


def metrics(row):
    for key in ('total', 'broad', 'fixed', 'key', 'moving'):
        yield key, int(row[key])
    for key in ('active', 'still', 'reach', 'stillreach'):
        names = ('fixed', 'key', 'moving') if key in ('active', 'still') else ('100', '300', '800', 'beyond')
        for name, value in zip(names, row[key].split('/'), strict=True):
            yield f'{key}.{name}', int(value)
    yield 'census_ms', float(row['census_ms'])


def report(lines):
    sums, peaks = Counter(), Counter()
    classes = defaultdict(Counter)
    bursts = []
    samples = 0
    for line in lines:
        prefix, marker, text = line.partition('PERF ')
        if not marker or not text.startswith(('BODIES ', 'BURST ')):
            continue
        kind, *words = text.split()
        tag = words.pop(0) if words and '=' not in words[0] else ''
        row = dict(word.split('=', 1) for word in words if '=' in word)
        if kind == 'BURST':
            if not tag:
                bursts.append(Burst(prefix.strip(), row))
            elif tag == 'OWNER' and bursts:
                bursts[-1].owners.append(row)
            elif tag == 'PAIR' and bursts:
                bursts[-1].pairs.append(row)
        elif tag == 'FAULT':
            print('PERF BODIES FAULT，进程已停用刚体普查。', file=sys.stderr)
        elif tag == 'OWNER' and samples:
            stats = classes[row['class'], row['sgo']]
            for key in ('bodies', 'active', 'still'):
                stats[key] += int(row[key])
            stats['peak'] = max(stats['peak'], int(row['active']))
        elif not tag or (tag == 'QUALITY' and samples):
            if not tag:
                samples += 1
                values = metrics(row)
            else:
                values = ((q, int(n)) for q, n in row.items())
            for key, value in values:
                sums[key] += value
                peaks[key] = max(peaks[key], value)
    if not samples:
        print('没有 PERF BODIES 普查行，请检查 Debug=1 和 PerfProbe>=1。', file=sys.stderr)
        return 2

    print(f'刚体普查（{samples} 次）  平均 / 最大')
    for key, value in sums.items():
        print(f'  {key} {value / samples:.3f} / {peaks[key]:g}')
    active = sums['active.moving']
    still, distant, both = sums['still.moving'], sums['reach.beyond'], sums['stillreach.beyond']
    print(f'活跃动态刚体累计 {active}，静止 {ratio(still, active)}，800 米外 {ratio(distant, active)}，'
          f'交集 {ratio(both, active)}，并集 {ratio(still + distant - both, active)}')
    print('活跃最多的 12 类（按各次日志中的活跃数累计）')
    for (cls, sgo), stats in sorted(classes.items(), key=lambda item: (-item[1]['active'], item[0]))[:12]:
        print(f"  {cls}/{sgo} active={stats['active']} peak={stats['peak']} "
              f"bodies={stats['bodies']} still={stats['still']}")
    print(f'暴涨快照（{len(bursts)} 次，包围盒重叠）')
    for burst in bursts:
        burst.show()
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    args = parser.parse_args()
    with args.log.open(encoding='utf-8-sig', errors='replace') as lines:
        return report(lines)


if __name__ == '__main__':
    sys.exit(main())
