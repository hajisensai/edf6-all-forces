"""Review one continuous picture-mode experiment, without starting the game.

The mode in a rate record is the mode actually used. A requested ini setting
is not an observation. Drop the interval straddling every change (including
startup), but keep safety failures even in those intervals.
"""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass, field
import math
from pathlib import Path
import re
import sys

import _paths  # noqa: F401

LABELS = ('base', 'record', 'poses', 'camera', 'rounds', 'effects', 'ui', 'ring', 'app', 'thread')
COST = (0., .15, .50, .05, .30, .30, .10, .10, .50)
TIMING = ('gameMs', 'stepMs', 'windowMs', 'pictureMs', 'renderMs', 'waitMs')
COUNTS = ('presents', 'steps', 'windows', 'fenced', 'held', 'late')
CLOCK = re.compile(r'^\[(\d\d):(\d\d):(\d\d)\.(\d{3})\]\s+')
CHECKS = {
    'record': ('compared', 'wrong'),
    'poses': ('bound', 'total', 'wrong'),
    'camera': ('drawn', 'foreign', 'wrong'),
    'rounds': ('strips', 'skipped', 'wrong', 'sampled', 'issued', 'unsupported', 'unbound', 'frames'),
    'effects': ('cores', 'mismatch', 'skipped', 'wrong'),
    'ui': ('layers', 'composed', 'unknown'),
    'uipixels': ('same',),
    'ring': ('spilled', 'wrong'),
}


def number(raw: str) -> float:
    if not re.fullmatch(r'\d{1,12}(?:\.\d{1,12})?', raw):
        raise ValueError('invalid nonnegative measurement')
    return float(raw)


def integer(raw: str) -> int:
    if not re.fullmatch(r'\d{1,19}', raw):
        raise ValueError('invalid counter')
    return int(raw)


def fields(body: str) -> dict[str, str]:
    result = {}
    for word in body.split():
        key, eq, value = word.partition('=')
        if not eq or not value or not key.isidentifier() or key in result:
            raise ValueError('malformed or repeated field')
        result[key] = value
    return result


@dataclass
class Sample:
    start: float
    end: float
    values: dict
    gpu: list[float] = field(default_factory=list)


@dataclass
class Segment:
    level: int
    thread: int
    samples: list[Sample] = field(default_factory=list)


def mean(samples: list[Sample], key: str) -> float | None:
    weighted = 0.
    duration = 0.
    for s in samples:
        if key == 'gpu' and not s.gpu:
            continue
        value = sum(s.gpu)/len(s.gpu) if key == 'gpu' else s.values[key]
        weighted += s.values['s'] * value
        duration += s.values['s']
    return weighted / duration if duration else None


def values(samples: list[Sample]):
    totals = {k: sum(s.values[k] for s in samples) for k in (*COUNTS, 's')}
    return dict(fps=totals['presents']/totals['s'], hz=totals['steps']/totals['s'],
                rows=len(samples), seconds=totals['s'], fenced=100*totals['fenced']/totals['steps'],
                **{k: mean(samples, k) for k in (*TIMING, 'gpu')})


class Audit:
    def __init__(self):
        self.segments: list[Segment] = []
        self.checks = defaultdict(Counter)
        # The camera and round recorders emit totals since activation.
        # The pose recorder, by contrast, publishes successive intervals.
        self.last = {}
        self.bad, self.missing, self.notes = [], [], []
        self.gpu = []
        self.clock = self.day = 0
        self.last_rate = None
        self.mode = None
        self.transitions = False
        self.starts = self.loads = 0
        self.threaded = False

    def when(self, stamp) -> float:
        if not stamp:
            raise ValueError('missing log timestamp')
        hh, mm, ss, ms = map(int, stamp.groups())
        if hh > 23 or mm > 59 or ss > 59:
            raise ValueError('bad log time')
        now = hh*3600 + mm*60 + ss + ms/1000 + self.day
        if now < self.clock - 43200:
            self.day += 86400
            now += 86400
        if now < self.clock - 1:
            raise ValueError('log order changed')
        self.clock = max(now, self.clock)
        return now

    def check(self, name, body):
        if name == 'poses':
            body = re.sub(r'\bbound=(\d+) of (\d+)\b', r'bound=\1 total=\2', body)
        f = fields(body)
        c = self.checks[name]
        prior = self.last.get(name, {})
        counts = {}
        for key in CHECKS.get(name, ('wrong',)):
            if key == 'same':
                q = number(f[key])
                if q > 1:
                    raise ValueError('invalid UI ratio')
                if q < .999:
                    self.bad.append(f'ui pixel agreement {q:.5f} < 0.999')
            else:
                counts[key] = integer(f[key])
        if name in ('rounds', 'camera', 'record'):
            if any(v < prior.get(k, 0) for k,v in counts.items()):
                self.missing.append(f'{name} counters reset within one activation')
                prior = {}
            self.last[name] = counts
        for k,v in counts.items():
            c[k] += v - prior.get(k, 0)
        if 'wrong' not in CHECKS.get(name, ()) and name in CHECKS and 'wrong' in f:
            c['wrong'] += integer(f['wrong'])
        if c['wrong'] or any(integer(f.get(k, '0')) for k in ('faults', 'spilled', 'unknown', 'failed')):
            self.bad.append(f'{name} check failed')
        if name == 'poses' and integer(f['bound']) > integer(f['total']):
            raise ValueError('impossible binding count')
        if name == 'record' and integer(f.get('refused', '0')):
            self.missing.append('not every requested camera was verified')
        if name == 'effects' and integer(f['skipped']):
            self.bad.append('effects skipped')

    def rate(self, f, stamp):
        when = self.when(stamp)
        level, app, thread = (integer(f[k]) for k in ('level','app','thread'))
        if (thread, app) not in ((0,0),(0,1),(1,1)) or level > 9 or app != (level >= 8) or (level == 9 and not thread):
            raise ValueError('inconsistent mode')
        self.threaded |= bool(thread)
        if self.mode is not None and (self.mode[:8] != tuple(int(i < level) for i in range(8))
                                      or (thread and not self.mode[8])):
            self.transitions = True
            return  # cannot borrow a mixed row for a requested combination
        v = {k: integer(f[k]) for k in COUNTS}
        v.update((k, number(f[k])) for k in (*TIMING, 's'))
        if not v['s'] or not v['presents'] or not v['steps'] or not v['windows']:
            self.transitions = True
            return
        if v['fenced'] > v['steps']:
            raise ValueError('impossible fenced count')
        if self.last_rate is not None and when - self.last_rate < v['s'] - .05:
            raise ValueError('duplicate or overlapping rate')
        if self.last_rate is not None and when - self.last_rate > v['s'] + 1:
            self.transitions = True
        start = max(when-v['s'], self.last_rate if self.last_rate is not None else -1e12)
        self.last_rate = when
        if (not self.segments or self.transitions or
                (level,thread) != (self.segments[-1].level,self.segments[-1].thread)):
            self.segments.append(Segment(level,thread))
            self.transitions = False
            return
        self.segments[-1].samples.append(Sample(start,when,v))

    def read(self, lines):
        for n, line in enumerate(lines, 1):
            row = line.strip()
            stamp = CLOCK.match(row)
            body = row[stamp.end():] if stamp else row
            try:
                if body.startswith('EDF6VehicleCrew ') and ' loading ' in body:
                    self.loads += 1
                    if self.loads > 1:
                        self.missing.append('more than one launch')
                elif body.startswith('MISSION start:'):
                    self.starts += 1
                    if self.starts > 1:
                        self.missing.append('more than one mission')
                elif body.startswith(('PICTURE refused', 'PICTURE stuck', 'PICTURE shadow fault')):
                    self.bad.append(f'line {n} recording refused, stalled or faulted')
                elif body.startswith(('PICTURE unavailable', 'PICTURE original view=unknown')):
                    self.missing.append(f'line {n} requested capability unavailable')
                elif body.startswith('PICTURE modes '):
                    f = fields(body[14:])
                    self.mode = tuple(integer(f[k]) for k in LABELS[1:])
                    for i, feature in enumerate(LABELS[1:], 1):
                        if not self.mode[i-1]:
                            self.last.pop(feature, None)
                    if any(x > 1 for x in self.mode):
                        raise ValueError('invalid active modes')
                    self.transitions = True
                elif body.startswith('PICTURE check '):
                    name, _, content = body[14:].partition(' ')
                    self.check(name, content)
                elif body.startswith('PICTURE rate '):
                    self.rate(fields(body[13:]), stamp)
                elif body.startswith('PERF GPU CHECK '):
                    match = re.search(r'(?:^|\s)process=(\S+)', body)
                    if match and match[1] != '?':
                        self.gpu.append((self.when(stamp), number(match[1])))
                elif 'log turned over' in body:
                    self.missing.append('start of log lost')
            except (KeyError, ValueError) as error:
                self.missing.append(f'line {n} {error}')
        # GPU and CPU reporters use different clocks and may be interleaved.
        # A timestamp in the discarded transition or an unsampled gap has no owner.
        windows = [s for seg in self.segments for s in seg.samples]
        cursor = 0
        for t, cost in sorted(self.gpu):
            while cursor < len(windows) and t > windows[cursor].end:
                cursor += 1
            if cursor < len(windows) and t > windows[cursor].start:
                windows[cursor].gpu.append(cost)

    def safety(self):
        for name in CHECKS:
            if name not in self.checks:
                self.missing.append(f'missing {name} check')
        for name, top, total, limit in (('poses','bound','total',.95), ('camera','foreign','drawn',.01),
                                        ('rounds','skipped','strips',.01), ('effects','mismatch','cores',.01)):
            if name not in self.checks:
                continue
            c = self.checks[name]
            if not c[total]:
                self.missing.append(f'no observed {name}')
            else:
                ratio = c[top] / c[total]
                if (ratio < limit if name == 'poses' else ratio > limit):
                    self.bad.append(f'{name} {top}={c[top]}/{c[total]}')
        if 'rounds' in self.checks:
            rounds = self.checks['rounds']
            self.notes.append('rounds ' + ' '.join(f'{k}={rounds[k]}' for k in
                                                  ('issued', 'sampled', 'unbound', 'unsupported')))
            if rounds['unbound'] or rounds['unsupported']:
                self.missing.append('some round receivers still require the original object')
        for name, field in (('record','compared'), ('ui','layers'), ('ui','composed'),
                            ('rounds','issued'), ('rounds','sampled'), ('rounds','frames')):
            if name in self.checks and not self.checks[name][field]:
                self.missing.append(f'{name}: no {field}')

    def decide(self, gain, step, fenced):
        self.safety()
        threaded = self.threaded
        sections = defaultdict(list)
        for s in self.segments:
            if threaded and s.level < 8:
                continue
            if s.samples:
                sections[s.thread if threaded else s.level].append(s.samples)
        table = {}
        for key in range(2 if threaded else 9):
            samples = [s for group in sections[key] for s in group]
            if len(samples) < (4 if threaded or key == 8 else 2):
                self.missing.append(f'insufficient rows at {key}')
                continue
            row = table[key] = values(samples)
            if row['fenced'] > fenced:
                self.bad.append(f'{key} fenced {row["fenced"]:.3f}% > {fenced:g}%')
        if threaded:
            if 0 in table and 1 in table:
                a,b = table[0], table[1]
                if a['stepMs'] <= 0:
                    self.missing.append('missing step baseline')
                if b['fps'] + 1e-9 < a['fps']*(1+gain/100):
                    self.bad.append(f'presentation gain below {gain:g}%')
                if b['stepMs'] > a['stepMs']*(1+step/100)+1e-9:
                    self.bad.append(f'step CPU rose over {step:g}%')
                if b['hz'] + 1e-9 < a['hz']*.95:
                    self.bad.append('simulation rate fell by more than 5%')
        else:
            for n in range(1, 9):
                if n not in table or n-1 not in table:
                    continue
                delta = table[n]['gameMs'] - table[n-1]['gameMs']
                bands = sections[min(n,7)]
                noise = abs(mean(bands[0], 'gameMs') - mean(bands[-1], 'gameMs'))
                state = 'PASS'
                if delta > COST[n]+1e-9:
                    if delta > COST[n]+noise+1e-9:
                        state = 'FAIL'
                        self.bad.append(f'{LABELS[n]} cost above limit')
                    else:
                        state = 'UNCLEAR'
                self.notes.append(f'{LABELS[n]} {delta:+.4f} ms limit {COST[n]:.2f} ms {state}')
            if 8 in table and 0 in table and table[8]['gameMs'] - table[0]['gameMs'] > 1.20+1e-9:
                self.bad.append('total game CPU increase over 1.20 ms')
            if 4 in table and 5 in table and table[5]['windowMs'] - table[4]['windowMs'] > .4+1e-9:
                self.bad.append('effects window increase over 0.40 ms')
            if 5 in table and 6 in table:
                if table[5]['gpu'] is None or table[6]['gpu'] is None:
                    self.missing.append('missing paired GPU measurement')
                elif table[6]['gpu'] - table[5]['gpu'] > .2+1e-9:
                    self.bad.append('UI GPU increase over 0.20 ms')
        return threaded, table


def report(lines, *, gain=25., step=10., fenced=20.):
    audit = Audit()
    audit.read(lines)
    threaded, table = audit.decide(gain, step, fenced)
    label = 'thread' if threaded else 'level'
    print(f'{label:8s} rows  frames/s  steps/s   gameMs   stepMs windowMs pictureMs renderMs  GPUms  fenced%')
    for key, row in table.items():
        gpu = 'n/a' if row['gpu'] is None else f'{row["gpu"]:.3f}'
        print(f'{key:8} {row["rows"]:4} {row["fps"]:9.2f} {row["hz"]:8.2f} {row["gameMs"]:8.3f} '
              f'{row["stepMs"]:8.3f} {row["windowMs"]:8.3f} {row["pictureMs"]:9.3f} '
              f'{row["renderMs"]:8.3f} {gpu:>6} {row["fenced"]:8.3f}')
    for note in audit.notes:
        print(note)
    for name, counts in sorted(audit.checks.items()):
        print(f'{name} wrong={counts["wrong"]}')
    problems = [*dict.fromkeys(audit.bad), *dict.fromkeys(audit.missing)]
    if problems:
        print('RESULT FAIL: ' + ', '.join(problems[:20]))
        return 1 if audit.bad else 2
    print('RESULT PASS')
    return 0


def percentage(raw):
    value = float(raw)
    if not math.isfinite(value) or not 0 <= value <= 100:
        raise argparse.ArgumentTypeError('expected a finite percentage in 0..100')
    return value


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('log', type=Path)
    p.add_argument('--stop-gain', type=percentage, default=25.)
    p.add_argument('--stop-step', type=percentage, default=10.)
    p.add_argument('--stop-fenced', type=percentage, default=20.)
    a = p.parse_args(argv)
    try:
        with a.log.open(encoding='utf-8-sig', errors='replace') as stream:
            return report(stream, gain=a.stop_gain, step=a.stop_step, fenced=a.stop_fenced)
    except OSError as exc:
        p.error(str(exc))


if __name__ == '__main__':
    sys.exit(main())
