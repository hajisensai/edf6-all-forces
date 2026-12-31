"""Summarize PERF BODIES samples and the bounding-box candidates from PERF BURST."""
import _paths  # noqa: F401
import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from fractions import Fraction
from itertools import groupby
import math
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
    compounds: list = field(default_factory=list)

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


ROUTES = {
    'A': '飞机残骸', 'B': '机器人自身部件', 'C': '其它复合形状',
    'D': '未复现', 'E': '未见达到门槛的复合形状对', 'S': '飞行机体',
}
FATES = ('sleepable', 'island', 'written', 'alive', 'unknown')


def compound_route(pair):
    if pair is None or int(pair['product']) < 4096:
        return 'E'
    sides = pair['a'], pair['b']
    # Equal class names cannot establish identity. Prefer the pointer
    # comparison made inside the capture over a truncated reference tag.
    ref = sides[0].rpartition('#')[2]
    same = pair.get('same_owner', '1') == '1' and sides[0] == sides[1] and ref.strip('0')
    if same and 'UFOROBO401' in sides[0].upper() and pair['same_group'] == '1':
        return 'B'
    aircraft = [dead for label, dead in zip(sides, pair['dead'].split('/'), strict=True)
                if re.search('Helicopter|FixedWing', label.partition('/')[0], re.I)]
    if '1' in aircraft:
        return 'A'
    return 'S' if aircraft else 'C'


def show_commands(tallies):
    # PHYSBURST describes a particular event range. A BURST snapshot is
    # taken at a different point in the step, so do not pair them by
    # nearest timestamp or treat an event count as a contact count.
    for qpc, (summary, rows) in tallies.items():
        if not summary or summary.get('counted') != '1':
            print(f'命令范围 qpc={qpc} 未采样')
            continue
        walked, largest = summary.get('walked'), summary.get('largest')
        complete = walked == largest and summary.get('dropped') == '0'
        print(f"命令范围 qpc={qpc} 读取={walked}/{largest} 榜外未登记={summary.get('dropped')} "
              + ('完整' if complete else '仅部分'))
        for row in rows[:8]:
            if row.get('of') != largest:
                continue
            print(f"  刚体号 {row.get('ids')} 命令 {row.get('n')}/{largest} "
                  f"归属 {row.get('owner')} 层 {row.get('layer')} 形状 {row.get('shape')}")


def valid_compound(pair):
    try:
        a, b = map(int, pair['children'].split('/'))
        depth = float(pair['depth'])
        return (0 < a <= 0x7fffffff and 0 < b <= 0x7fffffff and a*b == int(pair['product'])
                and math.isfinite(depth) and depth >= 0 and pair['same_group'] in ('0', '1')
                and pair.get('same_owner', '0') in ('0', '1') and re.fullmatch('[01]/[01]', pair['dead'])
                and pair['a'] and pair['b'])
    except (KeyError, ValueError):
        return False


@dataclass
class Cohort:
    fates: Counter = field(default_factory=Counter)
    crowd: dict = field(default_factory=dict)
    writers: Counter = field(default_factory=Counter)
    files: set = field(default_factory=set)


class Evidence:
    """Never mix a reused body ID or a round number across mission loads."""
    def __init__(self):
        self.groups = defaultdict(Cohort)
        self.rounds = set()
        self.subjects = set()
        self.expected = {}
        self.observed = Counter()
        self.routes = Counter()
        self.windows = {}
        self.records = Counter()
        self.faults = set()
        self.recorded = False
        self.bursts = 0
        self.skipped = 0
        self.warnings = set()
        self.epoch = 0

    def observe(self, segment, prefix, kind, tag, row, words):
        if tag == 'FAULT' or 'FAULT' in words:
            self.faults.add(segment)
            return
        stamp = clock_ms(prefix)
        if kind == 'BODIES' and not tag and stamp is not None and int(row['broad']) > 0:
            self.windows.setdefault(segment, []).append(stamp)
        if tag == 'WATCH' and row.get('round') == '1':
            self.epoch += 1
        if kind != 'BODIES' or tag not in ('WAKE', 'WATCH'):
            return
        if 'unavailable' in words:
            self.warnings.add('写入观察入口未安装')
            return
        self.recorded = True
        try:
            number = int(row['round'])
            if number < 1:
                raise ValueError
            cohort = segment, self.epoch, number
            if tag == 'WATCH':
                total = int(row['count'])
                if not 0 <= total <= 64 or cohort in self.expected:
                    raise ValueError
                self.expected[cohort] = total
                if total == 0:
                    self.rounds.add(cohort)
                return
            steps, population = int(row['steps']), int(row['crowd'])
            cls, fate = row['class'], row['fate']
            if (not 0 <= steps <= 120 or not 0 < population <= 0x1000000 or fate not in FATES
                    or row['dead'] not in ('0', '1') or row['owned'] not in ('0', '1')):
                raise ValueError
            spent = row['dead'] == '1' or row['owned'] == '0'
            writers = {int(w, 16) for w in row['writers'].split(',')}
            key = cohort, int(row['id'], 16)
            if key in self.subjects:
                self.warnings.add('同一轮有重复刚体编号')
                return
            self.subjects.add(key)
            self.observed[cohort] += 1
            self.rounds.add(cohort)
            self.records[segment] += 1
            if stamp is not None:
                self.windows.setdefault(segment, []).append(stamp)
            if steps < 60:
                self.skipped += 1
                return
            group = self.groups[cls, spent]
            if population != group.crowd.setdefault(cohort, population):
                self.warnings.add('同类同轮的总体数量相互矛盾')
            group.fates[fate] += 1
            group.writers.update(writers - {0})
            group.files.add(row['sgo'])
        except (KeyError, ValueError):
            self.warnings.add('休眠记录字段不完整')

    def inspect(self, segment, bursts, refused):
        for number, shots in enumerate(bursts, 1):
            self.bursts += 1
            eligible = [s for s in shots if s.data['phase'] in ('begin', 'hold')]
            if not eligible or not all(s.compounds or 'compounds' in s.data for s in eligible):
                # An old trace lacks a compound inventory. Never infer
                # route E merely because the older plugin did not emit it.
                self.warnings.add('快照缺少复合形状普查')
                continue
            if refused or any(int(s.data['caches']) < 0 or s.data.get('compounds', str(len(s.compounds)))
                              != str(len(s.compounds)) or not all(map(valid_compound, s.compounds)) for s in eligible):
                self.warnings.add('暴涨缓存拒读、截断或配对记录不完整')
                continue
            best = max(((s, p) for s in eligible for p in s.compounds),
                       key=lambda pair: int(pair[1]['product']), default=(eligible[0], None))
            snapshot, pair = best
            route = compound_route(pair)
            self.routes[route] += 1
            details = (f"{pair['a']} + {pair['b']} children={pair['children']} product={pair['product']}"
                       f" depth={pair['depth']} layers={pair.get('layers', '-')} dead={pair['dead']}"
                       f" form={pair.get('form', '-')} same_group={pair['same_group']}" if pair else '无复合形状对')
            print(f"  归因候选 {segment}.{number} {snapshot.time} ms={measured(snapshot.data['ms'])} "
                  f"postsolve={measured(snapshot.data['postsolve'])} {details} {route} {ROUTES[route]}")

    def summary(self):
        if any(k in self.expected and self.expected[k] != count for k, count in self.observed.items()):
            self.warnings.add('休眠记录有缺行')
        if not self.bursts and self.recorded and self.rounds:
            self.routes['D'] = 1
        if self.routes:
            print('暴涨归因：' + ' '.join(f'{key}={self.routes[key]}' for key in ROUTES))
            print('归因是按已观测到的复合形状对选择排查路线，不能单独证明耗时来自该对。')
        else:
            print('暴涨归因：本日志没有该项数据')
        if not self.rounds:
            print('不睡的原因：本日志没有该项数据')
        else:
            print(f'不睡的原因（{len(self.rounds)} 轮，观察不足 60 步的 {self.skipped} 个样本排除）')
            estimate = Fraction()
            allowed = []
            for (cls, spent), values in sorted(self.groups.items()):
                n = sum(values.fates.values())
                population = Fraction(sum(values.crowd.values()), len(self.rounds))
                likely = values.fates['sleepable'] + values.fates['island']
                fractions = ' '.join(f'{k}={ratio(values.fates[k], n)}' for k in FATES)
                caller = min(values.writers, key=lambda r: (-values.writers[r], r), default=0)
                mode = '已死或无主' if spent else '存活参考'
                print(f"  {cls} {mode} n={n} crowd={float(population):.2f} {fractions} "
                      f"writer={caller:X} sgo={','.join(sorted(values.files))}")
                if spent and cls not in ('?', 'other') and n >= 4 and 5*likely >= 4*n:
                    allowed.append(cls)
                    estimate += population*likely/n
            print('白名单类名：' + (','.join(allowed) or '无'))
            value = str(int(estimate)) if estimate.denominator == 1 else f'{float(estimate):.3f}'
            print(f"可停用估计 {value} 个；门槛 300：" + ('达到' if estimate >= 300 else '未达到'))
        if self.faults:
            self.warnings.add('记录包含 FAULT')
        for warning in sorted(self.warnings):
            print(f'证据不足，不能据此改变物理行为。{warning}')
        # Do not add elapsed times or line counts from different missions.
        # A completed sample interval is a conservative lower bound on play.
        valid = False
        for segment, times in self.windows.items():
            if not self.records[segment]:
                continue
            intervals = [(b-a) % 86400000 for a, b in zip(times, times[1:])]
            if any(delta > 43200000 for delta in intervals):
                print(f'日志第 {segment} 段时间戳倒退，不能核实时长')
                continue
            elapsed = sum(intervals)
            print(f'日志第 {segment} 段 WAKE {self.records[segment]} 条，实战记录相隔 {elapsed/1000:.3f} 秒')
            valid |= elapsed >= 300000 and self.records[segment] >= 200
        # The summaries above are allowed to compare several missions,
        # but a decision must come from a single qualified run.
        return valid and len(self.records) == 1 and bool(self.routes) and not self.warnings


def segments(lines):
    number = 1
    for line in lines:
        if 'MISSION start:' in line or re.search(r'\bEDF6VehicleCrew \S+ loading\b', line):
            number += 1
        elif ('PERF BODIES ' in line or 'PERF BURST ' in line or 'PERF PHYSBURST ' in line
              or re.search(r'\bFAULT\b', line)):
            yield number, line


def report(lines, require_sim02=False):
    found = False
    evidence = Evidence()
    for number, rows in groupby(segments(lines), key=lambda item: item[0]):
        print(f'日志第 {number} 段')
        found |= report_segment((line for _, line in rows), number, evidence)
    accepted = evidence.summary()
    if not found:
        print('没有 PERF BODIES 普查行，请检查 Debug=1 和 PerfProbe>=1。', file=sys.stderr)
        return 2
    if require_sim02 and not accepted:
        print('sim-02 证据不足，需同一任务的完整记录、至少 300 秒、200 条 WAKE 且无故障。', file=sys.stderr)
        return 1
    return 0


def report_segment(lines, segment, evidence):
    sums, peaks = Counter(), Counter()
    classes = defaultdict(Counter)
    bursts = []
    commands = defaultdict(lambda: [None, []])
    refused = False
    shot = None
    samples = valid = valid_active = valid_still = 0
    for line in lines:
        if re.search(r'\bFAULT\b', line):
            evidence.faults.add(segment)
        prefix, marker, text = line.partition('PERF ')
        if not marker or not text.startswith(('BODIES ', 'BURST ', 'PHYSBURST ')):
            continue
        kind, *words = text.split()
        tag = words.pop(0) if words and '=' not in words[0] else ''
        row = dict(word.split('=', 1) for word in words if '=' in word)
        if kind == 'PHYSBURST':
            if tag == 'TALLY' and 'qpc' in row:
                commands[row['qpc']][0] = row
            elif tag == 'PAIR' and 'qpc' in row:
                commands[row['qpc']][1].append(row)
            continue
        evidence.observe(segment, prefix, kind, tag, row, words)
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
            elif tag == 'COMPOUND' and shot:
                shot.compounds.append(row)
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
    show_commands(commands)
    evidence.inspect(segment, bursts, refused)
    return samples > 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--require-sim02', action='store_true', help='要求同一任务满足连续物理归因的实机观察要求')
    args = parser.parse_args()
    with args.log.open(encoding='utf-8-sig', errors='replace') as lines:
        return report(lines, args.require_sim02)


if __name__ == '__main__':
    sys.exit(main())
