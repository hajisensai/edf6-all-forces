"""tests/autopilot/streamworld_shift_analyze.py on made-up SWSHIFT logs: the line parser, the run's slice of an appended
log, p99, and each failing criterion (height, ground, bounds, cost, pingpong's return and rest, an incomplete run)."""
import math
import sys

import streamworld_shift_analyze as sa

failures = []


def check(ok, what):
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


def sample(tag, mode, k, tank=(10.0, 5.0, 20.0), h=1.2, vy=0.0, oob=0, bflags=0x0, ground=True):
    th = f'{h:.3f}' if ground else 'none'
    return (f'[12:00:00.000] SWSHIFT tag={tag} mode={mode} k={k} d=2000 tank=({tank[0]:.3f},{tank[1]:.3f},{tank[2]:.3f}) '
            f'tank_h={th} vy={vy:.4f} bflags=0x{bflags:04X} aabbi=(1,2,3) aabbf=(0.00,0.00,0.00,1.00,1.00,1.00) '
            f'player=(0.000,0.000,0.000) player_h=1.000 cam=(0.000,2.000,0.000) cam_h=3.000 '
            f'w0min=(-3000.0,-3000.0,-3000.0) w0max=(3000.0,3000.0,3000.0) w0oob={oob} w0or=0x{0x10 if oob else 0:04X} '
            f'w1min=(-3000.0,-3000.0,-3000.0) w1max=(3000.0,3000.0,3000.0) w1oob=0 w1or=0x0000 isu=00FF')


def shift(mode, k, us=900.0):
    return (f'[12:00:00.000] SWSHIFT tag=shift mode={mode} k={k} d=2000 off=(2000.0,0.0,2000.0) us={us:.0f} us_havok=500 '
            f'us_game=300 us_rebuild=0 w0before=(-3000.0,-3000.0,-3000.0..3000.0,3000.0,3000.0) '
            f'w0after=(-1000.0,-3000.0,-1000.0..5000.0,3000.0,5000.0) w0final=(-3000.0,-3000.0,-3000.0..3000.0,3000.0,3000.0) '
            f'w1=none roots=40 others=3 ghostcams=1 eyecams=3 movearea=1 rebuilt=0')


def run(modes='A', n=2, **bad):
    """One run's rows; `bad` spoils one thing: h (post600 height), ground, oob, us, ret (A's tank at the -d post600),
    vy, short (one shift fewer), stop."""
    rows = ['[12:00:00.000] SWSHIFT request queued: mode=' + modes, '[12:00:00.000] SWSHIFT start: 1 mode(s)']
    for mode in modes:
        shifts = n - 1 if bad.get('short') else n
        for k in range(shifts):
            at = (10.0, 5.0, 20.0) if k % 2 == 0 else (2010.0, 5.0, 2020.0)
            back = (2010.0, 5.0, 2020.0) if k % 2 == 0 else (10.0 + bad.get('ret', 0.0), 5.0, 20.0)
            rows.append(sample('pre', mode, k, tank=at))
            rows.append(shift(mode, k, us=bad.get('us', 900.0)))
            rows.append(sample('post0', mode, k, tank=back))
            rows.append(sample('post1', mode, k, tank=back))
            rows.append(sample('post60', mode, k, tank=back))
            rows.append(sample('post600', mode, k, tank=back, h=1.2 + bad.get('h', 0.0), vy=bad.get('vy', 0.0),
                               oob=bad.get('oob', 0), ground=not bad.get('ground')))
        rows.append(f'[12:00:00.000] SWSHIFT mode done mode={mode} n={n}')
    rows.append('[12:00:00.000] SWSHIFT stop: the tank is gone' if bad.get('stop') else '[12:00:00.000] SWSHIFT done')
    return rows


def verdict(rows):
    return sa.table(sa.analyze(rows))[1]


f = sa.parse(sample('post600', 'B', 3, tank=(1.5, -2.25, 3.0), h=0.75, oob=2, bflags=0x10))
check(f['tag'] == 'post600' and f['mode'] == 'B' and f['k'] == 3, 'the tag, mode and shift index')
check(f['tank'] == (1.5, -2.25, 3.0) and f['tank_h'] == 0.75 and f['w0oob'] == 2 and f['bflags'] == 0x10,
      'a point, a height, a count and hex flags')
g = sa.parse(shift('C', 0))
check(g['w0before'] == (-3000.0, -3000.0, -3000.0, 3000.0, 3000.0, 3000.0) and g['us'] == 900 and g['w1'] is None,
      'a box (lo..hi) is six numbers; none is None')
check(sa.parse(sample('pre', 'A', 0, ground=False))['tank_h'] is None, 'no ground parses as None')
check(sa.parse('[x] SWSHIFT mode done mode=A n=2') is None and sa.parse('nothing') is None, 'other lines are not samples')

log = ['old', *run('A', n=2, h=1.0), 'between', *run('A', n=2)]
check(len(sa.this_run(log)) == len(run('A', n=2)) and sa.this_run(['nothing']) == [], 'only the last run of an appended log')
check(sa.p99([1.0] * 99 + [50.0]) == 1.0 and sa.p99([1.0] * 98 + [50.0, 60.0]) == 50.0 and math.isnan(sa.p99([])),
      'nearest-rank p99')

check(verdict(run('ABC', n=4)), 'a clean run passes, all three modes')
check(not verdict(run('A', h=0.06)), 'a 6 cm height change fails')
check(verdict(run('A', h=0.04)), 'a 4 cm height change passes')
check(not verdict(run('B', ground=True)), 'no ground under the tank fails')
check(not verdict(run('C', oob=1)), 'a body out of bounds fails')
check(not verdict(run('A', us=4500.0)), 'a 4.5 ms shift fails the p99')
check(not verdict(run('A', ret=0.02)), 'pingpong: 2 cm off after the round trip fails')
check(verdict(run('B', ret=0.02)), 'recentre: the round trip is reported, not judged')
check(not verdict(run('A', vy=0.1)), 'pingpong: still moving at post600 fails')
check(not verdict(run('A', short=True)), 'a shift missing fails')
check(not verdict(run('A', stop=True)), 'a stopped run fails')
check(not verdict([]), 'no run fails')

lines, _ = sa.table(sa.analyze(run('AB', n=2, h=0.06)), 'BigWorld=3000')
check(lines[0] == 'SWSHIFT BigWorld=3000' and lines[2].startswith('A    FAIL') and 'height 0.060 m' in lines[2],
      'the table: a row a mode, with why')

print(f'{len(failures)} failed')
sys.exit(1 if failures else 0)
