"""tests/autopilot/streamworld_props_analyze.py on made-up logs: a passing run, then each rule broken on its own.
Plain asserts: python tests/streamworld_props_analyze_test.py"""
import sys

import streamworld_props_analyze as pa
import world_fit

failures = []
checks = 0


def check(ok, what):
    global checks
    checks += 1
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


def good() -> list[str]:
    rows = ['[00:00:01] old run SWPROP gone block=(9,9) own_bodies=5',
            '[00:00:02] SWRUN request queued: racetrack',
            '[00:00:03] SWPROP table IG_HEIGEN601 templates=13 buckets=20 props=360 fars=120 (on=1 near=500 tick_us=1500)',
            '[00:00:04] SWPTEST start destroy=2 break=1 settle=60 walk=2',
            '[00:00:05] SWPTEST walk start props=90 free=12 walkers=4',
            '[00:00:30] SWPTEST walker id=11 arrived=1 lost=0 ordered=1 ms=21000 left=3.9 points=900 inside=0 deepest=0.30 navmesh=700 grid=20',
            '[00:00:30] SWPTEST walker id=11 arrived=1 lost=0 ordered=1 ms=22000 left=3.9 points=900 inside=0 deepest=-0.60 navmesh=0 grid=700',
            '[00:00:30] SWPTEST walker id=12 arrived=1 lost=0 ordered=1 ms=24000 left=3.8 points=900 inside=0 deepest=-0.70 navmesh=700 grid=0',
            '[00:00:30] SWPTEST walker id=12 arrived=1 lost=0 ordered=1 ms=25000 left=3.9 points=900 inside=0 deepest=-0.70 navmesh=700 grid=0',
            '[00:00:30] SWPTEST path asked=2 walkers=4 arrived=4 lost=0 points=3600 inside=0']
    commit = 4000.0
    for lap in range(1, 13):
        commit += 62.0 if lap == 3 else 0.2   # the one-time step
        rows.append(f'[00:01:{lap:02d}] SWMEM phase=lap n={lap} secs=27.0 s=10800 commit={commit:.1f} grew=0.2 pubs=4')
    rows += [
        '[00:01:09] SWPROP far in group=4 block=(1,0) ok=1',
        '[00:01:09] SWPROP far in group=5 block=(1,0) ok=1',
        '[00:01:10] SWPROP ready block=(1,0) props=20 singles=12 fars=2 skipped=1 failed=0 ms=300 attach_us=900 prefetched=1 own_bodies=40 obstacles=12 ticks=20 jump=0',
        '[00:01:11] SWPROP ready block=(0,1) props=10 singles=10 fars=0 skipped=0 failed=0 ms=250 attach_us=500 prefetched=1 own_bodies=20 obstacles=9 ticks=18 jump=1',
        '[00:01:12] SWPTEST frames n=600 p50=16.6 p99=40.0 max=80.0',
        '[00:01:13] SWPTEST obstacles held=10 in_world=0',
        '[00:01:13] SWPTEST near r=500 speed_max=30.0 frames=600 missing_frames=12 missing_max=3',
        '[00:01:20] SWPTEST destroyed id=7 block=(1,0) group=4 flag=1 gr=1 hull=8',
        '[00:01:20] SWPTEST destroyed id=8 block=(0,1) group=-1 flag=1 gr=0 hull=8',
        '[00:01:20] SWPTEST broke id=9 block=(1,0) group=5 part=3 tpart=5',
        '[00:01:20] SWPTEST armed destroyed=2 broke=1 asked_destroy=2 asked_break=1 player_block=(0,0)',
        '[00:01:20] SWPROP fell id=7 block=(1,0) obstacle=1',
        '[00:01:20] SWPROP fell id=8 block=(0,1) obstacle=1',
        '[00:01:21] SWPROP state id=7 kind=3 hp=0.0 parts=0x0 seq=4',
        '[00:01:21] SWPROP let go id=7 block=(1,0) fell=1 (its object went without our Delete)',
        '[00:01:21] SWPROP state id=8 kind=3 hp=0.0 parts=0x0 seq=5',
        '[00:01:21] SWPROP state id=9 kind=2 hp=0.0 parts=0x20 seq=6',
        '[00:01:21] SWPROP obstacle gone id=7 block=(1,0) why=destroyed',
        '[00:01:21] SWPROP obstacle gone id=8 block=(0,1) why=destroyed',
        '[00:01:22] SWPTEST frames n=600 p50=16.6 p99=30.0 max=70.0 tick_p99_us=900 tick_max_us=2500 slow=4 slow_tick=0 slow_worker=1 worker_frames=200',
        '[00:01:22] SWPTEST stall ms=260 tick_us=800 worker=0 top=attach:500',
        '[00:01:22] SWPTEST obstacles held=26 in_world=26',
        '[00:01:22] SWPTEST jump d=2509 missing_frames=40 missing_ms=900 cut=0',
        '[00:01:22] SWPTEST near r=500 speed_max=120.0 frames=600 missing_frames=0 missing_max=0',
        '[00:01:25] SWPROP summary blocks leasing=0 live=2 tearing=0 failed=0 stuck=0 singles=22 fars=2 going=0 obstacles_live=19 obstacles_in=21 obstacles_out=2 regs=12 reg_ids=12 reg_orphans=0 probe_regs=0 collapse_states=2',
        '[00:01:26] SWPROP far in group=6 block=(1,0) ok=1',
        '[00:01:30] SWPROP teardown block=(1,0) from=live deleted=19 obstacles_released=18',
        '[00:01:30] SWPROP teardown block=(0,1) from=live deleted=10 obstacles_released=8',
        '[00:01:45] SWPROP gone block=(1,0) props=20 ms=300 own_bodies=0 bodies_freed=40 bodies_vs_before_attach=0',
        '[00:01:45] SWPROP gone block=(0,1) props=10 ms=300 own_bodies=0 bodies_freed=20 bodies_vs_before_attach=0',
        '[00:02:10] SWPROP replay id=7 block=(1,0) destroyed=1 none=0 flag=1 hp=0.0 omit=0x0 parts=0 render=1 bodies=2 ok=1',
        '[00:02:10] SWPROP replay id=8 block=(0,1) destroyed=1 none=1',
        '[00:02:10] SWPROP replay id=9 block=(1,0) destroyed=0 none=0 flag=0 hp=-1.0 omit=0x20 parts=11 render=1 bodies=9 ok=1',
        '[00:02:11] SWPROP ready block=(1,0) props=20 singles=12 fars=1 skipped=1 failed=0 ms=400 attach_us=900 prefetched=1 own_bodies=38 obstacles=11',
        '[00:02:20] SWPROP summary blocks leasing=0 live=2 tearing=0 failed=0 stuck=0 singles=12 fars=2 going=0 obstacles_live=11 obstacles_in=32 obstacles_out=21 regs=12 reg_ids=12 reg_orphans=0 probe_regs=0 collapse_states=2',
        '[00:02:30] SWRUN done']
    return rows


def verdict(rows):
    return pa.analyze(pa.this_run(rows))


r = verdict(good())
check(r['ok'], 'the made-up run passes: ' + '; '.join(r['why']))
check(any('largest step +62' in n for n in r['notes']), 'the one-time memory step reported, not judged')

late_stalled = verdict([x.replace('ms=300 attach_us=900 prefetched=1 own_bodies=40 obstacles=12 ticks=20',
                                  'ms=2010 attach_us=900 prefetched=1 own_bodies=40 obstacles=12 ticks=8') for x in good()])
check(late_stalled['ok'] and any('frames stalled' in n for n in late_stalled['notes']),
      'a block late in 8 ticks (stalled frames) is a note: ' + '; '.join(late_stalled['why']))
jump_ready = verdict([x.replace('ms=250 attach_us=500', 'ms=1900 attach_us=500') for x in good()])
check(jump_ready['ok'], 'a block after a jump ready in 1900 ms passes: ' + '; '.join(jump_ready['why']))


def _grow(row):
    if 'SWMEM phase=lap' not in row:
        return row
    n = int(row.split(' n=')[1].split()[0])
    c = float(row.split('commit=')[1].split()[0])
    return row.replace(f'commit={c:.1f}', f'commit={c + 3.0 * n:.1f}')


def _swing(row):
    # swprops8 (2026-12-15): the commit swings lap to lap (+1.7 / -1.3 / +1.3 / -1.2 ...) over a slow drift; its one-lap
    # median read +1.30 MB a lap though the commit rose 0.44 MB a lap from the fourth lap on
    if 'SWMEM phase=lap' not in row:
        return row
    n = int(row.split(' n=')[1].split()[0])
    c = float(row.split('commit=')[1].split()[0])
    return row.replace(f'commit={c:.1f}', f'commit={c + (1.5 if n % 2 else 0.0):.1f}')


def broken(what, change):
    rows = good()
    rows = change(rows)
    res = verdict(rows)
    check(res['why'], f'{what} fails ({"; ".join(res["why"])[:120]})')


def replace(old, new):
    return lambda rows: [x.replace(old, new) for x in rows]


STAND = '[00:00:05] SWPTEST stand buildings=40 parts=130 bodies=130 lacking=0 not_added=0 not_fixed=0 away=0 most_off=0.00 worst=0'
# Every layer's ray at a wall of layer 15, the ground (17) 9 m behind it, as the game's layer table has them.
MEETS = world_fit.table()
SIDE = ('[00:00:05] SWPTEST side id=21 side=0 sides=1 from=(80.0,1.0,20.0) fixed=3.00 wall=15 map=3.00 building=3.00 wrong=none layers=' +
        ','.join(f'{n}:3.0:15' if 15 in MEETS[n] else f'{n}:9.0:17' for n in range(32) if 15 in MEETS[n] or 17 in MEETS[n]))
GROUPS = '[00:00:05] SWPTEST groups body=000123 layer=6 filter=00038006 other=1 own=0 forced=1 tried=1'
FALL = ['[00:00:31.000] SWPTEST storeys id=21 parts=5 record=900 registered=1 hit=1 at=(80.0,9.5,20.0) d=82',
        '[00:00:31.100] BUILDING CRACK record=900 parts=2 band=1/2 tips=0 due=+200ms y=3.10',
        '[00:00:31.100] BUILDING FX record=900 kind=0 at=(80.0,12.0,20.0) mass=900 speed=0.0',
        '[00:00:31.100] BUILDING CRACK record=900 parts=2 band=2/2 tips=0 due=+350ms y=9.30',
        '[00:00:31.300] BUILDING RELEASE record=900 parts=2 tips=0 shatter',
        '[00:00:31.300] BUILDING DEBRIS spawn at=(80.0,12.0,20.0) crash=1234 pieces=14',
        '[00:00:31.500] SWPROP state id=21 kind=2 hp=0.0 parts=0x1f seq=1',
        '[00:00:43.000] SWPTEST storeys over']


def with_fall(change=lambda rows: rows):
    rows = [x.replace('settle=60 walk=2', 'settle=60 walk=2 storeys=1') for x in good()]
    at = next(i for i, x in enumerate(rows) if 'SWPTEST path' in x) + 1
    return rows[:at - 6] + [STAND, SIDE, GROUPS] + rows[at - 6:at] + change(list(FALL)) + rows[at:]


fell = verdict(with_fall())
check(fell['ok'] and any('fell in 2 batches' in n for n in fell['notes']), 'a building of storeys down in batches passes: ' + '; '.join(fell['why']))
for what, change in (('no building of storeys', lambda rows: ['[00:00:31.000] SWPTEST storeys id=0 parts=0 record=0 hit=0 why: none']),
                     ('no word of the building', lambda rows: []),
                     ('a building not registered with the storey collapse', lambda rows: [x.replace('registered=1', 'registered=0') for x in rows]),
                     ('a hit nothing came of', lambda rows: [x for x in rows if 'BUILDING' not in x]),
                     ('storeys down in one batch', lambda rows: [x for x in rows if 'band=2/2' not in x]),
                     ('storeys down the highest first', lambda rows: [x.replace('y=9.30', 'y=1.30') for x in rows]),
                     ('nothing loose', lambda rows: [x for x in rows if 'RELEASE' not in x]),
                     ('no dust', lambda rows: [x for x in rows if ' FX ' not in x]),
                     ('no native pieces', lambda rows: [x.replace('pieces=14', 'pieces=0') for x in rows]),
                     ('a fall of another building', lambda rows: [x.replace('record=900 parts=2', 'record=901 parts=2') for x in rows]),
                     ('a fall never recorded', lambda rows: [x for x in rows if 'SWPROP state' not in x])):
    got = verdict(with_fall(change))
    check(not got['ok'], f'{what} fails ({"; ".join(got["why"])[:120]})')
for what, old, new in (('buildings 16 m off their place', 'away=0 most_off=0.00', 'away=40 most_off=16.00'), ('bodies not in the world', 'not_added=0', 'not_added=3'),
                       ('bodies that move', 'not_fixed=0', 'not_fixed=3'), ('buildings without a body', 'bodies=130 lacking=0', 'bodies=0 lacking=40'),
                       ('one building short of two bodies, another with two more', 'lacking=0', 'lacking=1'), ('no word of each building\'s', ' lacking=0', ''), ('no building standing', 'buildings=40', 'buildings=0'),
                       ('no word of where they stand', 'SWPTEST stand', 'SWPTEST none')):
    got = verdict([x.replace(old, new) if x == STAND else x for x in with_fall()])
    check(not got['ok'] and len(got['why']) == 1, f'{what} fails ({"; ".join(got["why"])[:120]})')
for what, was, now in (('a layer that meets a wall it should pass', ',4:9.0:17', ',4:3.0:15'), ('no layer cast', 'SWPTEST side', 'SWPTEST none'), ('no word of the layers that are off', ' wrong=none', ''), ('no word of the wall\'s ray', ' fixed=3.00', ''),
                       ('a ray of its own group that meets a body', 'own=0', 'own=1'), ('no group looked at', 'SWPTEST groups', 'SWPTEST none')):
    got = verdict([x.replace(was, now) if x in (SIDE, GROUPS) else x for x in with_fall()])
    check(not got['ok'] and len(got['why']) == 1, f'{what} fails ({"; ".join(got["why"])[:120]})')
# Hit again at another wall after a hit that did nothing: its fall is not the first's.
AGAIN = '[00:00:31.050] SWPTEST storeys again id=21 hit=1 at=(70.0,9.5,20.0) side=2 wall=0.00: nothing came of the first'
again = verdict(with_fall(lambda rows: rows[:1] + [AGAIN] + rows[1:]))
check(not again['ok'] and any('at another it fell' in w for w in again['why']), 'a fall only the second hit made fails, and says so')
neither = verdict(with_fall(lambda rows: [rows[0], AGAIN, rows[-1]]))
check(not neither['ok'] and any('did not fall either' in w for w in neither['why']), 'no fall of either hit fails, and says so')
broken('no SWRUN done', lambda rows: [x for x in rows if 'SWRUN done' not in x])
broken('a crash', lambda rows: rows + ['[00:03:00] CRASH 0xC0000005 at EDF.dll+0x1234'])
broken('a path through a prop', lambda rows: [
    x.replace('points=3600 inside=0', 'points=3600 inside=7').replace('ms=24000 left=3.8 points=900 inside=0 deepest=-0.70', 'ms=24000 left=3.8 points=900 inside=7 deepest=4.10')
    for x in rows])
broken('a walker that never got round', lambda rows: [x.replace('walkers=4 arrived=4', 'walkers=4 arrived=3').replace(
    'arrived=1 lost=0 ordered=1 ms=25000', 'arrived=0 lost=0 ordered=1 ms=90000') for x in rows])
broken('nobody to walk', replace('walkers=4 arrived=4 lost=0 points=3600', 'walkers=0 arrived=0 lost=0 points=0'))
broken('a walk that never ended', lambda rows: [x for x in rows if 'SWPTEST path' not in x])
broken('a slow pop-in (no ticks)', replace('ms=300 attach_us=900 prefetched=1 own_bodies=40 obstacles=12 ticks=20 jump=0',
                                             'ms=1600 attach_us=900 prefetched=1 own_bodies=40 obstacles=12'))
broken('a failed place', replace('singles=10 fars=0 skipped=0 failed=0', 'singles=9 fars=0 skipped=0 failed=1'))
broken('a near single missing', replace('speed_max=120.0 frames=600 missing_frames=0', 'speed_max=120.0 frames=600 missing_frames=2'))
broken('no near window after the first', lambda rows: [x for x in rows if 'speed_max=120.0' not in x])
broken('no far model ever attached', lambda rows: [x for x in rows if 'SWPROP far in' not in x])
broken('a marked group\'s far model back', lambda rows: rows[:-1] + ['[00:02:25] SWPROP far in group=4 block=(1,0) ok=1'] + rows[-1:])
broken('a slow frame window (no split)', replace('p99=30.0 max=70.0 tick_p99_us=900 tick_max_us=2500 slow=4 slow_tick=0 slow_worker=1 worker_frames=200',
                                                'p99=90.0 max=70.0'))
broken('a slow window not in the props\' tick, on a machine not said to be overloaded', replace('p99=30.0', 'p99=90.0'))
broken('slow frames in the props\' tick', lambda rows: [
    x.replace('p99=30.0', 'p99=90.0').replace('slow_tick=0', 'slow_tick=3') for x in rows])
broken('slow frames with the worker', lambda rows: [
    x.replace('p99=30.0', 'p99=90.0').replace('slow_worker=1', 'slow_worker=4').replace('worker_frames=200', 'worker_frames=100') for x in rows])
# Run 11 of 2026-12-23, 16:32:37: 27 of 33 slow frames with a batch out. Without the threads' own word it stays a failure; with it, that decides.
RUN11 = ('n=325 p50=15.91 p99=1913.39 max=3499.86 tick_p99_us=1290 tick_max_us=84964 slow=33 slow_tick=3 slow_worker=27 worker_frames=123 '
         'tick_cpu_p99_us=1071 tick_cpu_max_us=1284 machine_cpu=98 machine_cpu_peak=100 commit_free_mb=9328 commit_grew_mb=0 faults=6052 '
         'others_cpu=97 others_cpu_peak=100 game_grew_mb=8')


def slow_window(told: str):
    old = 'n=600 p50=16.6 p99=30.0 max=70.0 tick_p99_us=900 tick_max_us=2500 slow=4 slow_tick=0 slow_worker=1 worker_frames=200'
    return replace(old, RUN11 + told)


def quiet(told: str):
    """Run 11's window on a machine nobody else had anything to do on."""
    return lambda rows: [x.replace('others_cpu=97 others_cpu_peak=100', 'others_cpu=9 others_cpu_peak=20') for x in slow_window(told)(rows)]


broken('run 11\'s window as it was logged', slow_window(''))
broken('its slow frames the worker\'s: within the limit without it', slow_window(' slow_ms=21400 slow_held=5 p99_free=48.00 slow_unseen_ms=100'))
broken('most of its slow frames the worker\'s', slow_window(' slow_ms=21400 slow_held=20 p99_free=900.00 slow_unseen_ms=100'))
broken('the slow frames not seen', slow_window(' slow_ms=21400 slow_held=0 p99_free=1900.00 slow_unseen_ms=9000'))
NOT_OURS = ' slow_ms=21400 slow_held=1 p99_free=1890.00 slow_unseen_ms=100 tick_held_ms=0.0 feet_ms=0.0'
r = pa.analyze(pa.this_run(slow_window(NOT_OURS)(good())))
check(not r['ok'] and not r['why'] and len(r['invalid']) == 1 and '1890.0 without the plugin' in r['invalid'][0],
      f'over the limit, not by the workers, on an overloaded machine: neither passed nor failed, {r}')
broken('the same frames on a machine nobody else had anything to do on', quiet(NOT_OURS))

# Runs 14 and 15 of 2026-12-23: whole hours of flight void for a window or three of other processes' making. Thirteen laps of 60 s (the memory wants
# twelve whole ones), a window every 10 s, but 20 s into a lap in the first nine alone; the one 20 s into the sixth over the limit on an overloaded machine.
def flown(at=(5, 20), over=(), laps=13, held=0, beside=0, more='', waits=True, load='others_cpu=97 others_cpu_peak=100', none=()):
    rows = [r for r in good() if 'SWMEM phase' not in r]
    clock = lambda s: f'[01:{s // 60:02d}:{s % 60:02d}.000]'   # noqa: E731
    out = []
    for lap in range(laps):
        for s in range(10, 61, 10):
            t = 60 * lap + s
            bad = (lap, s) == at or (lap, s) in over
            if s == 20 and (lap in none or lap > 8):
                continue
            slow = f'slow=9 slow_tick=0 slow_worker=0 worker_frames=9 {load} slow_ms=900 slow_held=0 p99_free=70.0 slow_unseen_ms=0 tick_held_ms=0.0 feet_ms=0.0{more}'
            out.append(f'{clock(t)} SWPTEST frames n=600 p50=17.5 p99={70.0 if bad else 20.0 + lap} max=99.0 tick_p99_us=900 tick_max_us=990 tick_cpu_p99_us=800 '
                       + (slow if bad else 'slow=0 slow_tick=0 slow_worker=0 worker_frames=9'))
            if bad:
                out.append(f'{clock(t)} SWPTEST slow frames=9 ms=900 game_run=60 game_ready=100 held={held}')
                if waits:
                    out.append(f'{clock(t)} SWPTEST waits frames=9 ms=900 beside={beside}')
        out.append(f'{clock(60 * lap + 60)} SWMEM phase={"flown" if lap == laps - 1 else "lap"} n={lap + 1} secs=60.00 s=1 commit={4000 + lap * 0.1:.1f} grew=0.1 pubs=4')
    return rows[:-1] + out + rows[-1:]


def ruled(**how):
    return pa.analyze(pa.this_run(flown(**how)))


r = ruled()
check(r['ok'] and len(r['excused']) == 1 and '20 s into lap 6' in r['excused'][0] and ': 8 windows of other laps' in r['excused'][0]
      and '(5 before it, 3 after), the worst p99 28.0 ms; 0 others' in r['excused'][0], f'a window its own run answers for: {r["excused"]} {r["why"]} {r["invalid"]}')
check(any(x.strip().startswith(pa.EXCUSED + ' 01:05:20.000') for x in pa.table(r)[0]) and pa.table(r)[1], 'said with its time, and the run passes')
for what, how in (('nine laps, four with a window there', {'none': range(4)}), ('the place next to it over in three laps', {'over': ((1, 20), (3, 20))}),
                  ('waited beside a worker', {'beside': 30}), ('held by a worker', {'held': 30}), ('the waits not said', {'waits': False})):
    r = ruled(**how)
    check(not r['ok'] and not r['excused'] and r['invalid'] and not r['why'], f'{what}: still void, {r["excused"]} {r["why"]}')
r = ruled(load='others_cpu=9 others_cpu_peak=20')
check(r['why'] and not r['excused'], f'the machine not overloaded: a failure whatever the controls, {r["why"]}')
r = ruled(more=' tick_held_ms=9.0')
check(not r['ok'] and not r['excused'], 'the props\' tick in a wait of ours: not excused')
# Run 12 of 2026-12-23, bigworld_run.log 9044: the props' tick 139 ms in a wait for its own build thread's end, on a machine overloaded all along.
RUN12 = ('[17:17:25.089] SWPTEST stall ms=201 tick_us=151250 worker=1 top=batch:149416 game_run=5 game_ready=58 game_page=0 game_lock=0 game_wait=139 '
         'unseen=0 tick_run=5 tick_ready=16 tick_page=0 tick_lock=0 tick_wait=139 worker_at=201 worker_run=0 worker_ready=0 held=139')
at_end = lambda *more: (lambda rows: rows[:-1] + list(more) + rows[-1:])   # noqa: E731
WAITS = ('SWPTEST waits frames=6 ms=408 game_why=6:262 render_run=10 render_ready=20 render_page=0 render_lock=200 render_wait=178 render_unknown=0 '
         'render_why=37:200,15:178 beside=30 render_priority=9 game_base=8 render_base={} worker_base={}')
said = verdict(at_end(WAITS.format(8, 9), WAITS.format(8, 9))(good()))
check(any('6:262' in n and '37:200,15:178' in n and 'at a lock 200' in n for n in said['notes']) and not said['why'], 'both threads\' waits said by their reasons')
broken('the build worker below the render thread', at_end(WAITS.format(9, 8)))
grew = verdict(at_end('SWMEM grown n=23 since=4 bytes=16 begins= blocks=9 kb=0.1', 'SWMEM grown n=24 since=4 bytes=24 begins=EDF+1A3B8E0 blocks=90000 kb=2109.4')(good()))
check(any('90000 more of 24 bytes (EDF+1A3B8E0)' in n and 'of 16 bytes' not in n for n in grew['notes']), 'the kinds that grew by the last lap said')
left = verdict(at_end('SWMEM traced n=8 bytes=184 stacks=1 unnoted=90 lost=0', 'SWMEM leak n=7 bytes=184 blocks=796 first=0 by=EDF.dll+1',
                      'SWMEM leak n=8 bytes=184 blocks=1592 first=EDF.dll+2,0 by=ucrtbase.dll+5<EDF.dll+12D85B0')(good()))
check(any('1592 by ucrtbase.dll+5<EDF.dll+12D85B0' in n and '796' not in n for n in left['notes']), 'whose the blocks are that stay')
broken('run 12\'s frame: the tick waited for its own worker', at_end(RUN12))
broken('the same, by the plugin\'s own word', at_end(RUN12 + ' tick_held=139 feet_ms=0.0'))
r = pa.analyze(pa.this_run(at_end(RUN12.replace('tick_wait=139', 'tick_wait=48') + ' tick_held=48 feet_ms=49.6')(good())))
check(r['ok'], f'a landing\'s own wait, within its time: {r}')
r = pa.analyze(pa.this_run(at_end(RUN12.replace('tick_wait=139', 'tick_wait=0') + ' tick_held=0 feet_ms=0.0')(good())))
check(r['ok'], f'a wait outside the props\' tick is not its own: {r}')
OVER, LOADED = 'tick_p99_us=8793', 'machine_cpu=61 machine_cpu_peak=97 commit_free_mb=430 commit_grew_mb=0 faults=9000 others_cpu=55 others_cpu_peak=91 game_grew_mb=0'


def window(tick: str, cpu: str, machine: str = 'machine_cpu=46 machine_cpu_peak=60 commit_free_mb=12000 commit_grew_mb=0 faults=900'):
    return lambda rows: [x.replace('tick_p99_us=900', tick).replace('worker_frames=200', f'worker_frames=200 {cpu} {machine}') for x in rows]


broken('the props\' tick p99 over', replace('tick_p99_us=900', 'tick_p99_us=2500'))
broken('the props\' tick p99 over by its own work', window(OVER, 'tick_cpu_p99_us=2100'))
broken('the props\' tick p99 over by its own work on an overloaded machine', window(OVER, 'tick_cpu_p99_us=2100', LOADED))
broken('the props\' tick waiting on a machine not overloaded', window(OVER, 'tick_cpu_p99_us=700'))
broken('the props\' processor time not measured on an overloaded machine', window(OVER, 'tick_cpu_p99_us=-1', LOADED))
for name, machine in (('processors', 'machine_cpu=97 machine_cpu_peak=99 commit_free_mb=9000 commit_grew_mb=0 others_cpu=60 others_cpu_peak=91 game_grew_mb=0'),
                      ('commit', 'machine_cpu=40 machine_cpu_peak=50 commit_free_mb=430 commit_grew_mb=0 others_cpu=20 others_cpu_peak=30 game_grew_mb=100'),
                      ('page file', 'machine_cpu=40 machine_cpu_peak=50 commit_free_mb=9000 commit_grew_mb=4096 others_cpu=20 others_cpu_peak=30 game_grew_mb=100')):
    r = pa.analyze(pa.this_run(window(OVER, 'tick_cpu_p99_us=700', machine + ' tick_held_ms=52.0 feet_ms=52.4')(good())))
    check(not r['ok'] and not r['why'] and len(r['invalid']) == 1, f'pushed aside on an overloaded machine ({name}): neither passed nor failed, {r}')
broken('pushed aside on an overloaded machine, a tick in a wait for the plugin\'s own worker', window(OVER, 'tick_cpu_p99_us=700', LOADED + ' tick_held_ms=139.0 feet_ms=0.0'))
broken('the same, the plugin not saying whether it waited', window(OVER, 'tick_cpu_p99_us=700', LOADED))
# The game's own doing is no excuse: its threads on every processor, its commit the one that ran the machine short, or a plugin that does not say whose.
for name, machine in (('its own processor time', 'machine_cpu=97 machine_cpu_peak=100 commit_free_mb=9000 commit_grew_mb=0 others_cpu=12 others_cpu_peak=30 game_grew_mb=0'),
                      ('its own commit', 'machine_cpu=40 machine_cpu_peak=50 commit_free_mb=430 commit_grew_mb=3000 others_cpu=12 others_cpu_peak=30 game_grew_mb=4000'),
                      ('no word of the others', 'machine_cpu=97 machine_cpu_peak=100 commit_free_mb=430 commit_grew_mb=4096')):
    broken(f'the props\' tick p99 over, the machine overloaded by {name}', window(OVER, 'tick_cpu_p99_us=700', machine))
r = pa.analyze(pa.this_run(window('tick_p99_us=900', 'tick_cpu_p99_us=700', LOADED)(good())))
check(r['ok'] and not r['invalid'], 'within the limit on an overloaded machine passes')
broken('bodies left after teardown', replace('props=10 ms=300 own_bodies=0', 'props=10 ms=300 own_bodies=3'))
broken('obstacles not released', replace('obstacles_live=11 obstacles_in=32', 'obstacles_live=10 obstacles_in=32'))
# Run 10 of 2026-12-23, the commit at each lap's end, going on as it went for the laps a verdict takes.
PRAGUE = (9974.0, 9964.7, 9967.4, 9970.1, 9972.4, 9974.2, 9975.4, 9975.0, 9977.7, 9979.4, 9980.6, 9982.2)


def _laps(commits, used=None, heap=2600.0):
    """The laps' rows with these commits; `used`: the commit but for the heap's free room at each lap's end, told by heap= / heap_commit=."""
    def change(rows):
        out = [r for r in rows if 'SWMEM' not in r]
        new = []
        for n, c in enumerate(commits, 1):
            told = '' if used is None else f' heap={heap:.1f} heap_commit={heap + c - used[n - 1]:.1f} walk_ms=90'
            new.append(f'[00:01:{n:02d}] SWMEM phase=lap n={n} secs=54.0 s=10800 commit={c:.1f} grew=0.2 pubs=24{told}')
            if told:
                new.append(f'[00:01:{n:02d}] SWMEM props n={n} blocks=24 singles=300 fars=400 ready=80 obstacles=300 regs=8 slots=900 retired=0')
        return out[:10] + new + out[10:]
    return change


broken('run 10\'s laps with no word of what is in use', _laps(PRAGUE))
broken('run 10\'s laps, what is in use flat: the free room still growing in the later half', _laps(PRAGUE, [9900.0] * 12))
LEVELS = (9974.0, 9964.7, 9968.7, 9971.7, 9973.2, 9973.9, 9974.2, 9974.4, 9974.4, 9974.6, 9974.5, 9974.6)
levels = verdict(_laps(LEVELS, [9900.0] * 12)(good()))
check(levels['ok'] and any('held at each lap\'s end: obstacles 300 300' in n for n in levels['notes']),
      'laps with what is in use flat and the free room levelling off pass: ' + '; '.join(levels['why']))
broken('the same laps, what is in use growing', _laps(PRAGUE, [9900.0 + 2.0 * k for k in range(12)]))
broken('the heap\'s free room growing on and on', _laps([9900.0 + 2.0 * k for k in range(12)], [9900.0] * 12))
broken('the same with one low reading at the end', _laps([9900.0 + 2.0 * k for k in range(11)] + [9918.0], [9900.0] * 12))
broken('a lap that does not say what is in use, the commit growing', lambda rows: [
    r.partition(' heap=')[0] if 'phase=lap n=5 ' in r else r for r in _laps(PRAGUE, [9900.0] * 12)(rows)])
# Run 17 of 2026-12-23, 88 km: eight laps, the commit a step of 16.8 MB up in the sixth (the probe's own table, heap_trace.h Reserve) and
# flat but for it. Eight say nothing either way; the same with the laps a verdict takes passes, and growing on after the step does not.
RUN17 = (10022.2, 10016.9, 10016.7, 10020.6, 10022.5, 10039.3, 10041.1, 10040.1)
USED17 = (9808.2, 9800.7, 9800.2, 9801.2, 9802.2, 9819.1, 9819.5, 9817.7)
short = verdict(_laps(RUN17, USED17)(good()))
check(not short['why'] and not short['ok'] and any('memory not judged: 6 lap-to-lap changes < 10' in w for w in short['invalid']),
      f'run 17\'s eight laps are INVALID, no verdict: {short["why"]} {short["invalid"]}')
eleven = verdict(_laps((*RUN17, 10040.4, 10040.6, 10040.9), (*USED17, 9817.8, 9817.9, 9818.0))(good()))
check(eleven['invalid'] and not eleven['why'], 'one lap short of enough: INVALID')
whole = verdict(_laps((*RUN17, 10040.4, 10040.6, 10040.9, 10041.0), (*USED17, 9817.8, 9817.9, 9818.0, 9818.0))(good()))
check(whole['ok'], 'one step in twelve laps is no growth: ' + '; '.join(whole['why'] + whole['invalid']))
RISING = (*RUN17, *(10040.1 + 3.0 * k for k in range(1, 5)))
on = verdict(_laps(RISING, (*USED17, *(9817.7 + 0.1 * k for k in range(1, 5))))(good()))
check(any('the memory committed grows on: ' in w and 'free room +' in w for w in on['why']), f'the row says what grew, and which part of it: {on["why"]}')


broken('obstacles not in the AI world', replace('held=26 in_world=26', 'held=26 in_world=3'))
broken('no obstacle at all', lambda rows: [x for x in rows if 'SWPROP summary' not in x or 'stuck=0 singles=12' not in x] +
       ['[00:02:21] SWPROP summary blocks leasing=0 live=2 tearing=0 failed=0 stuck=0 singles=0 fars=2 going=0 obstacles_live=0 obstacles_in=0 obstacles_out=0 regs=12 reg_ids=12 reg_orphans=0 probe_regs=0 collapse_states=2'])
broken('a destroyed prop rebuilt standing', replace('id=7 block=(1,0) destroyed=1 none=0 flag=1', 'id=7 block=(1,0) destroyed=1 none=0 flag=0'))
broken('a destroyed prop\'s _gr not drawn', replace('parts=0 render=1', 'parts=0 render=0'))
broken('no destroyed event', lambda rows: [x for x in rows if 'SWPROP state id=7' not in x])
broken('a destroyed prop never back', lambda rows: [x for x in rows if 'SWPROP replay id=7' not in x])
broken('the collapse hook missed a fall', lambda rows: [x for x in rows if 'SWPROP fell id=7' not in x])
broken('an object let go that never fell', replace('id=7 block=(1,0) fell=1', 'id=7 block=(1,0) fell=0'))
broken('a destroyed prop\'s block never recycled', lambda rows: [x for x in rows if 'SWPROP gone block=(1,0)' not in x])
broken('a destroyed prop\'s block let go but wanted again before it was gone (never built anew)', lambda rows: [
    '[00:01:31] SWPROP back block=(1,0) after_ms=40 stand=12 built=0 going=3 other_origin=0 leased=1' if 'SWPROP gone block=(1,0)' in x else x for x in rows])
def _replay_early(rows):
    rep = [r for r in rows if 'SWPROP replay id=7' in r][0]
    out = []
    for r in rows:
        if r == rep:
            continue
        out.append(r)
        if 'SWPROP state id=7 ' in r:
            out.append(rep)
    return out


broken('a destroyed prop back only before its block recycled', _replay_early)
broken('a jump\'s pop-in too long', replace('missing_ms=900', 'missing_ms=3000'))
broken('a jump\'s pop-in cut but already too long', replace('missing_ms=900 cut=0', 'missing_ms=2600 cut=1'))
broken('a block ready late in many ticks', replace('ms=300 attach_us=900 prefetched=1 own_bodies=40 obstacles=12 ticks=20',
                                                   'ms=1600 attach_us=900 prefetched=1 own_bodies=40 obstacles=12 ticks=120'))
broken('a block after a jump past its limit', replace('ms=250 attach_us=500 prefetched=1 own_bodies=20 obstacles=9 ticks=18',
                                                     'ms=2600 attach_us=500 prefetched=1 own_bodies=20 obstacles=9 ticks=200'))
broken('a broken part back', replace('omit=0x20', 'omit=0x0'))
broken('memory growing a lap', lambda rows: [_grow(x) for x in rows])
broken('a registration without its item', replace('reg_orphans=0', 'reg_orphans=1'))
broken('the registrations and the id index apart', replace('reg_ids=12', 'reg_ids=13'))
broken('collapse states past the registrations', replace('collapse_states=2', 'collapse_states=90'))
broken('a summary without its registration counts', replace(' regs=12 reg_ids=12 reg_orphans=0 probe_regs=0 collapse_states=2', ''))
few = verdict([x for x in good() if 'SWMEM' not in x or ' n=1 ' in x or ' n=2 ' in x])
check(few['invalid'] and not few['ok'] and not few['why'], 'too few laps: INVALID')
broken('a stuck block', replace('stuck=0', 'stuck=1'))
broken('the probe destroyed fewer than asked', replace('armed destroyed=2', 'armed destroyed=1'))



# A destroyed prop with no far group is built near only (§8.1): after its block is recycled it is judged by whether it
# came near again (the watch's want= / dist=), not by a replay it never needed (the live run's ids 164 / 260: built
# destroyed at once, then never on the track's way again).
def _ungrouped_off_track(watch):
    def change(rows):
        out = [r for r in rows if 'SWPROP replay id=8 ' not in r]
        at = next(i for i, r in enumerate(out) if 'SWPROP gone block=(0,1)' in r)
        return out[:at + 1] + [f'[00:01:50] SWPTEST watch id=8 st=0 alive=0 flag=-1 hp=-1.0 held=0 state_destroyed=1 state_parts=0x0 '
                               f'records=1 fell=0 {w}' for w in watch] + out[at + 1:]
    return change


far_off = verdict(_ungrouped_off_track(['want=0 dist=900', 'want=0 dist=1400'])(good()))
check(far_off['ok'] and any('id 8' in n and 'not near again' in n for n in far_off['notes']),
      'a destroyed prop with no far group not near again after its block recycled passes with a note: ' + '; '.join(far_off['why']))
broken('a destroyed prop with no far group wanted again but never built', _ungrouped_off_track(['want=0 dist=900', 'want=1 dist=300']))
broken('a destroyed prop with no far group near again but not wanted', _ungrouped_off_track(['want=0 dist=400']))
broken('a destroyed prop with no far group, its watch without want= (not judged as off the way)', _ungrouped_off_track(['']))
broken('a destroyed prop with no far group, a watch\'s dist=-1 (no distance given, swprops6: its block\'s record gone) '
       'not taken as off the way', _ungrouped_off_track(['st=-1 want=0 dist=-1', 'want=0 dist=1205']))
broken('a destroyed prop with a far group never back (built marked, near or not)',
       lambda rows: [x for x in rows if 'SWPROP replay id=7' not in x] +
       ['[00:02:21] SWPTEST watch id=7 st=0 alive=0 flag=-1 hp=-1.0 held=0 state_destroyed=1 state_parts=0x0 records=1 fell=0 want=0 dist=900'])

swung = verdict([_swing(x) for x in good()])
check(swung['ok'], 'a lap-to-lap swing over a flat commit passes: ' + '; '.join(swung['why']))
ended = verdict(good())
check(any('registrations at the end 12' in n for n in ended['notes']), 'the registrations at the end reported')

print(f'streamworld_props_analyze: {checks} checks, {len(failures)} failed')
sys.exit(1 if failures else 0)
