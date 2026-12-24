"""tests/autopilot/streamworld_shift_analyze.py on made-up SWSHIFT logs and the first live runs (tests/data/streamworld_shift):
the line parser, the run's slice of an appended log, p99, and each failing criterion (height, ground, out of the world,
cost, pingpong's return and rest, an incomplete run)."""
import math
import os
import sys

import streamworld_shift_analyze as sa

failures = []


def check(ok, what):
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


def sample(tag, mode, k, tank=(10.0, 5.0, 20.0), h=1.2, vy=0.0, oob=0, bflags=0x0410, ground=True, turn=0.0, at=0):
    """The probe's sample line now (w0out, aabb lo..hi); bflags 0x0410 / w0f10 as the live runs had them (not judged)."""
    th = f'{h:.3f}' if ground else 'none'
    box_x, box_z = tank[0] + sa.TANK_ARM * math.sin(turn), tank[2] + sa.TANK_ARM * math.cos(turn)
    return (f'[12:{at // 60:02d}:{at % 60:02d}.000] SWSHIFT tag={tag} mode={mode} k={k} d=2000 tank=({tank[0]:.3f},{tank[1]:.3f},{tank[2]:.3f}) '
            f'tank_h={th} vy={vy:.4f} bflags=0x{bflags:04X} aabbi=(1,2,3) '
            f'aabb=({box_x - 4:.2f},1.70,{box_z - 4:.2f}..{box_x + 4:.2f},3.26,{box_z + 4:.2f}) '
            f'player=(0.000,0.000,0.000) player_h=1.000 cam=(0.000,2.000,0.000) cam_h=3.000 '
            f'w0min=(-3000.0,-3000.0,-3000.0) w0max=(3000.0,3000.0,3000.0) w0live=900 w0out={oob} w0f10=450 w0or=0x8EBD '
            f'w1min=(-3000.0,-3000.0,-3000.0) w1max=(3000.0,3000.0,3000.0) w1live=0 w1out=0 w1f10=0 w1or=0x0000 isu=00FF')


def shift(mode, k, us=900.0):
    d = 2000.0 if k % 2 == 0 else -2000.0
    return (f'[12:00:00.000] SWSHIFT tag=shift mode={mode} k={k} d=2000 off=({d:.1f},0.0,{d:.1f}) us={us:.0f} us_havok=500 '
            f'us_game=300 us_rebuild=0 w0before=(-3000.0,-3000.0,-3000.0..3000.0,3000.0,3000.0) '
            f'w0after=(-1000.0,-3000.0,-1000.0..5000.0,3000.0,5000.0) w0final=(-3000.0,-3000.0,-3000.0..3000.0,3000.0,3000.0) '
            f'w1=none roots=40 others=3 ghostcams=1 eyecams=3 movearea=1 rebuilt=0')


def run(modes='A', n=2, **bad):
    """One run's rows; `bad` spoils one thing: h (post600 height), ground, oob, us, ret (A's tank at the -d post600),
    vy, short (one shift fewer), stop, move (each +d shift puts it that far off its offset), turn (radians a 10 s wait: on the spot)."""
    rows = ['[12:00:00.000] SWSHIFT request queued: mode=' + modes, '[12:00:00.000] SWSHIFT start: 1 mode(s)']
    for mode in modes:
        shifts = n - 1 if bad.get('short') else n
        for k in range(shifts):
            here, there = (10.0, 2010.0) if k % 2 == 0 else (2010.0, 10.0)
            slip = 0.0 if k % 2 == 0 else bad.get('ret', 0.0)
            wrong = bad.get('move', 0.0) if k % 2 == 0 else 0.0
            turn, less = bad.get('turn', 0.0) * k, bad.get('turn', 0.0) * (k + 1)

            def stands(base, a, aside=0.0):   # its body's origin as it turns round the point ahead of it
                return base + aside + sa.TANK_ARM * (0.0 - math.sin(a)), 5.0, base + 10.0 + sa.TANK_ARM * (1.0 - math.cos(a))
            before, after, last = stands(here, turn), stands(there, turn, wrong), stands(there, less, wrong + slip)
            rows.append(sample('pre', mode, k, tank=before, turn=turn, at=10 * k))
            rows.append(shift(mode, k, us=bad.get('us', 900.0)))
            rows.append(sample('post0', mode, k, tank=after, turn=turn, at=10 * k))
            rows.append(sample('post1', mode, k, tank=after, turn=turn, at=10 * k))
            rows.append(sample('post60', mode, k, tank=after, turn=turn, at=10 * k + 1))
            rows.append(sample('post600', mode, k, tank=last, turn=less, at=10 * k + 10, h=1.2 + bad.get('h', 0.0), vy=bad.get('vy', 0.0),
                               oob=bad.get('oob', 0), ground=not bad.get('ground')))
        rows.append(f'[12:00:00.000] SWSHIFT mode done mode={mode} n={n}')
    rows.append('[12:00:00.000] SWSHIFT stop: the tank is gone' if bad.get('stop') else '[12:00:00.000] SWSHIFT done')
    return rows


def verdict(rows):
    return sa.table(sa.analyze(rows))[1]


f = sa.parse(sample('post600', 'B', 3, tank=(1.5, -2.25, 3.0), h=0.75, oob=2, bflags=0x10))
check(f['tag'] == 'post600' and f['mode'] == 'B' and f['k'] == 3, 'the tag, mode and shift index')
check(f['tank'] == (1.5, -2.25, 3.0) and f['tank_h'] == 0.75 and f['w0out'] == 2 and f['bflags'] == 0x10,
      'a point, a height, a count and hex flags')
check(sa.tank_aabb(f) == ((-2.5, 1.7, 0.05), (5.5, 3.26, 8.05)), 'the tank AABB, lo..hi')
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
check(not verdict(run('C', oob=1)), 'a body out of the world fails')
check(verdict(run('B', n=2)) and verdict([r.replace('bflags=0x0410', 'bflags=0x0638') for r in run('C', n=2)]),
      'body +0x58 bit 0x10 (an AABB rewritten for the broadphase) is not judged')
spoiled = [r.replace('aabb=(2006.00,', 'aabb=(-3001.00,').replace('aabb=(6.00,', 'aabb=(-3001.00,') if 'tag=post60 ' in r else r for r in run('A', n=2)]
check(not verdict(spoiled), 'the tank AABB past the bounds fails')

# The first live runs (2026-12-14, BigWorld 3000 / 10000; the SWSHIFT rows only, without isu / player / cam): that
# probe build logged w0oob (bit 0x10, 381-484 bodies at a pre) and aabbf (raw floats, the last the shape pointer's low half:
# 99094.88 at 10000). Judged by the tank AABB, every mode of both passed.
data = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'data', 'streamworld_shift')
for world in ('3000', '10000'):
    with open(os.path.join(data, f'run{world}.txt'), encoding='utf-8') as fh:
        real = sa.this_run(fh.read().splitlines())
    result = sa.analyze(real)
    names = [m['mode'] for m in result['modes']]
    check(names == ['A', 'B', 'C'] and result['done'] and all(m['pass'] for m in result['modes'])
          and all(m['old'] and m['shifts'] == 6 for m in result['modes']), f'the live run at {world}: A, B and C pass')
    check(max(m['height_diff'] for m in result['modes']) < 0.001 and result['modes'][0]['return_miss'] < 0.001,
          f'the live run at {world}: no height change, back exactly')
    check(all(m['p99_us'] < 400 for m in result['modes']), f'the live run at {world}: p99 under 0.4 ms')
    w0oob = [sa.parse(r).get('w0oob') for r in real if 'SWSHIFT tag=pre ' in r]
    check(len(w0oob) == 18 and min(w0oob) > 350, f'the live run at {world}: bit 0x10 on 350+ bodies at every pre')
check(not verdict(run('A', us=4500.0)), 'a 4.5 ms shift fails the p99')
check(not verdict(run('A', ret=0.5)) and not verdict(run('A', n=60, ret=0.5)), 'pingpong: 0.5 m off after the round trip fails, however long it took')
check(not verdict(run('A', ret=0.2)) and verdict(run('A', ret=0.1)), 'pingpong: 0.2 m in 20 s is more than a tank drifts, 0.1 m is not')
check(verdict(run('B', ret=0.2)), 'recentre: the round trip is reported, not judged')
for mode in 'ABC':
    check(not verdict(run(mode, move=0.5)) and not verdict(run(mode, move=0.02)), f'{mode}: a shift that puts the tank 0.5 m or 2 cm off fails')
turned = sa.analyze(run('A', n=6, turn=math.radians(6.0)))
check(turned['modes'][0]['pass'] and turned['modes'][0]['return_miss'] < 0.02, 'a tank turning on the spot, 36 deg in the run, passes')
check(not verdict(run('A', n=6, turn=math.radians(6.0), ret=0.5)), '... and 0.5 m off besides fails')
check(verdict(run('A', vy=0.143)), 'pingpong: the tremble of an empty tank')
check(not verdict(run('A', vy=0.25)), 'pingpong: still moving at post600 fails')
check(not verdict(run('A', short=True)), 'a shift missing fails')
check(not verdict(run('A', stop=True)), 'a stopped run fails')
check(not verdict([]), 'no run fails')

lines, _ = sa.table(sa.analyze(run('AB', n=2, h=0.06)), 'BigWorld=3000')
check(lines[0] == 'SWSHIFT BigWorld=3000' and lines[2].startswith('A    FAIL') and 'height 0.060 m' in lines[2],
      'the table: a row a mode, with why')

print(f'{len(failures)} failed')
sys.exit(1 if failures else 0)
