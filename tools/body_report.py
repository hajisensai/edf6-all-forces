"""Summarize PERF BODIES samples and the bounding-box candidates from PERF BURST."""
import _paths  # noqa: F401
import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from itertools import groupby
from pathlib import Path
import re
import sys


@dataclass
class Snapshot:
    time: str
    data: dict
    owners: list = field(default_factory=list)
    pairs: list = field(default_factory=list)
    caches: list = field(default_factory=list)
    categories: dict = field(default_factory=dict)

    def show(self):
        d = self.data
        total = int(d['overlaps'])
        unknown = int(d.get('self_unknown', 0))
        known = total - unknown
        same = sum(int(o['self']) for o in self.owners)
        print(f"{d['phase']} 步 {d['step']} {self.time} begin={d['begin']} ms={measured(d['ms'])} "
              f"build={measured(d['build'])} finish={measured(d['finish'])} base={measured(d['base'])} "
              f"postsolve={measured(d['postsolve'])} commands={measured(d['commands'])} "
              f"caches={measured(d['caches'])} cluster={measured(d['cluster'])} "
              f"bodies={d['bodies']} overlaps={total} cut={d['cut']} self={same}/{known} ({ratio(same, known)})"
              + (f" 自身重叠未知 {unknown} 对" if unknown else "")
              + (" 已截断，比例仅计已扫描部分" if d['cut'] == '1' else ""))
        objects = [o for o in self.owners if o['class'] != 'remaining']
        for o in sorted(objects, key=lambda x: -int(x['overlaps']))[:3]:
            print(f"  对象 {o['class']}/{o['sgo']}#{o['ref']} dead={o['dead']} bodies={o['bodies']} "
                  f"active={o['active']} quality={o['quality']} kinds={o['kinds']} layers={o['layers']} "
                  f"seen_steps={measured(o['seen_steps'])} form={measured(o['form'])} "
                  f"overlaps={o['overlaps']} self={o['self']} xyz={o['xyz']}")
        for p in sorted(self.pairs, key=lambda x: -int(x['overlaps']))[:3]:
            print(f"  配对 {p['a']} + {p['b']} overlaps={p['overlaps']} layers={p['layers']} "
                  f"box_depth={measured(p['box_depth'])}")
        if int(d['caches']) >= 0:
            owners = {f"{o['class']}/{o['sgo']}#{o['ref']}": o for o in objects}
            depths = {pair_key(p): p['box_depth'] for p in self.pairs}
            for p in self.caches[:8]:
                sides = [owners.get(p[key], {}) for key in ('a', 'b')]
                ages = '/'.join(measured(o.get('seen_steps', '-1')) for o in sides)
                forms = '/'.join(measured(o.get('form', '-1')) for o in sides)
                print(f"  缓存 {p['a']} + {p['b']} caches={measured(p['caches'])} layers={p['layers']} "
                      f"box_depth={measured(depths.get(pair_key(p), '-1'))} seen_steps={ages} form={forms}")
            for (a, b), count in self.categories.items():
                print(f"  缓存类别 {a} + {b} caches={count}")
            print(f"  类别榜外 rest={d.get('rest', '未知')}")


def measured(value):
    return '未测' if float(value) == -1 else value


def pair_key(row):
    return tuple(sorted((row['a'], row['b'])))


def clock_ms(prefix):
    stamp = re.search(r'\[(\d\d):(\d\d):(\d\d)\.(\d{3})\]', prefix)
    if stamp:
        h, m, s, ms = map(int, stamp.groups())
        return ((h * 60 + m) * 60 + s) * 1000 + ms
    return None


def show_burst(number, shots):
    first, last = shots[0], shots[-1]
    complete = first.data['phase'] == 'begin' and last.data['phase'] == 'end'
    if complete:
        start, end = clock_ms(first.time), clock_ms(last.time)
        duration = '未测' if None in (start, end) else f'{(end - start) % 86400000 / 1000:.3f} 秒'
        steps = int(last.data['step']) - int(first.data['step'])
        summary = f'时长 {duration}，相隔 {steps} 步'
    else:
        summary = '没拍到结束' if last.data['phase'] != 'end' else '没拍到开始'
    print(f'暴涨 {number}（{summary}）')
    for shot in shots:
        shot.show()
    if not complete:
        return
    candidates = [s for s in (shots[1:-1] or [first]) if int(s.data['caches']) >= 0]
    if not candidates or int(last.data['caches']) < 0:
        print('缓存差未测')
        return
    peak = max(candidates, key=lambda s: int(s.data['caches']))
    high, end_counts = peak.categories, last.categories
    delta = {key: high[key] - end_counts[key] for key in high.keys() & end_counts.keys()}
    change = int(peak.data['caches']) - int(last.data['caches'])
    print(f"缓存总差 {change:+d}（{peak.data['phase']} 步 {peak.data['step']} 减 end 步 {last.data['step']}）")
    print('  按类和 SGO 比较两张快照均列出的类别对，榜外缓存差未知。')
    for (a, b), count in sorted(delta.items(), key=lambda item: (-item[1], item[0])):
        print(f'  {a} + {b} 缓存差 {count:+d}')
    for a, b in sorted(high.keys() ^ end_counts.keys()):
        print(f'  {a} + {b} 缓存差 未知')


def ratio(n, d):
    return f'{100 * n / d:.2f}%' if d else '无样本'


def metrics(row, player):
    for key in ('total', 'broad', 'fixed', 'key', 'moving'):
        yield key, int(row[key])
    for key in ('active', 'still', 'reach', 'stillreach'):
        if not player and key in ('reach', 'stillreach'):
            continue
        names = ('fixed', 'key', 'moving') if key in ('active', 'still') else ('100', '300', '800', 'beyond')
        for name, value in zip(names, row[key].split('/'), strict=True):
            yield f'{key}.{name}', int(value)
    yield 'census_ms', float(row['census_ms'])


def segments(lines):
    number = 1
    for line in lines:
        if 'MISSION start:' in line or re.search(r'\bEDF6VehicleCrew \S+ loading\b', line):
            number += 1
        elif 'PERF BODIES ' in line or 'PERF BURST ' in line:
            yield number, line


def report(lines):
    found = False
    for number, rows in groupby(segments(lines), key=lambda item: item[0]):
        print(f'日志第 {number} 段')
        found |= report_segment(line for _, line in rows)
    if not found:
        print('没有 PERF BODIES 普查行，请检查 Debug=1 和 PerfProbe>=1。', file=sys.stderr)
        return 2
    return 0


def report_segment(lines):
    sums, peaks = Counter(), Counter()
    classes = defaultdict(Counter)
    bursts = []
    refused = False
    shot = None
    samples = valid = valid_active = valid_still = 0
    for line in lines:
        prefix, marker, text = line.partition('PERF ')
        if not marker or not text.startswith(('BODIES ', 'BURST ')):
            continue
        kind, *words = text.split()
        tag = words.pop(0) if words and '=' not in words[0] else ''
        row = dict(word.split('=', 1) for word in words if '=' in word)
        if kind == 'BURST':
            if tag == 'CACHES' and 'refused' in words:
                refused = True
            elif not tag:
                refused |= row.get('refused') == '1'
                shot = Snapshot(prefix.strip(), row)
                if row['phase'] == 'begin' or not bursts or bursts[-1][-1].data['phase'] == 'end':
                    bursts.append([])
                bursts[-1].append(shot)
            elif tag == 'OWNER' and shot:
                shot.owners.append(row)
            elif tag == 'PAIR' and shot:
                shot.pairs.append(row)
            elif tag == 'CACHE' and shot:
                shot.caches.append(row)
            elif tag == 'CACHECLASS' and shot and int(row['caches']) >= 0:
                shot.categories[pair_key(row)] = int(row['caches'])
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
                player = row.get('player') == '1'
                if player:
                    valid += 1
                    valid_active += int(row['active'].split('/')[-1])
                    valid_still += int(row['still'].split('/')[-1])
                values = metrics(row, player)
            else:
                values = ((q, int(n)) for q, n in row.items())
            for key, value in values:
                sums[key] += value
                peaks[key] = max(peaks[key], value)
    if samples:
        print(f'刚体普查（{samples} 次）  平均 / 最大')
        for key, value in sums.items():
            divisor = valid if key.startswith(('reach.', 'stillreach.')) else samples
            print(f'  {key} {value / divisor:.3f} / {peaks[key]:g}')
        active = sums['active.moving']
        still, distant, both = sums['still.moving'], sums['reach.beyond'], sums['stillreach.beyond']
        union = valid_still + distant - both
        print(f'活跃动态刚体累计 {active}，静止 {ratio(still, active)}（全部样本）')
        print(f'距离有效样本 {valid}/{samples}，活跃动态刚体累计 {valid_active}，静止 {ratio(valid_still, valid_active)}，'
              f'800 米外 {ratio(distant, valid_active)}，交集 {ratio(both, valid_active)}，并集 {ratio(union, valid_active)}')
        verdict = ('达到' if 5 * union >= valid_active else '未达到') if valid_active else '未知'
        print(f'并集 20% 判定 {verdict}')
        print('活跃最多的 12 类（按各次日志中的活跃数累计）')
        for (cls, sgo), stats in sorted(classes.items(), key=lambda item: (-item[1]['active'], item[0]))[:12]:
            print(f"  {cls}/{sgo} active={stats['active']} peak={stats['peak']} "
                  f"bodies={stats['bodies']} still={stats['still']}")
    print(f'暴涨快照（{sum(map(len, bursts))} 次，共 {len(bursts)} 组）')
    print('caches 是包围盒相交并进入窄相的活跃刚体对，不能证明实际接触。commands 是事件命令条数，未按接触去重。')
    print('box_depth 仅表示包围盒重叠深度，cluster 是活跃动态盒的最大重叠连通块，截断时为下限。')
    print('seen_steps 从普查首次看见刚体起算，可能晚一个普查间隔。form=4 表示变形中。')
    if refused:
        print('PERF BURST CACHES refused，缓存自检失败，本段缓存字段作废。')
    for number, shots in enumerate(bursts, 1):
        if refused:
            for snapshot in shots:
                snapshot.data['caches'] = '-1'
        show_burst(number, shots)
    return samples > 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    args = parser.parse_args()
    with args.log.open(encoding='utf-8-sig', errors='replace') as lines:
        return report(lines)


if __name__ == '__main__':
    sys.exit(main())
