"""tests/autopilot/streamworld_objects_analyze.py on made-up SWOBJ logs: the line parser, the run's slice of an appended
log, a passing run, a failing unknown, a skipped model b, a run that died before its verdict, a run stopped before its
scene, and the launch's own rows read from the byte the log had when the launch began."""
import os
import sys
import tempfile

import streamworld_objects_analyze as sa

failures = []


def check(ok, what):
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


STATE = 'bodies=120 objects=40 ws_mb=3000.0 priv_mb={priv:.1f} frame_ms_max={frame:.2f}'


def run(u1='yes', u2='worker', u3='clean', u4='safe', u5='safe', verdict=True, stop=None):
    rows = ['[12:00:00.000] SWOBJ request queued: n=4 d=200',
            '[12:00:00.000] SWOBJ start: n=4 d=200 spacing=60 models=ab thread=both dur=50 dmg=100000 r=8.0 b=ksm_ym_parkbridge01',
            '[12:00:01.000] SWOBJ tag=scene records=209 stock_record=1 a=sk_rock601a_m.mosb a_part=sk_rock605a_m.hkt '
            'b=ksm_ym_parkbridge01.mosb b_part=ksm_ym_parkbridge01.hkt sgo=0000012345678000',
            '[12:00:01.000] SWOBJ tag=lookup model=b round=0 name=ksm_ym_parkbridge01.mdb type=mb hit=1 us=900',
            '[12:00:01.000] SWOBJ tag=lookup model=b round=0 name=ksm_ym_parkbridge01.hkt type=hkt hit=1 us=850']
    for model in 'ab':
        for rnd in (0, 1):
            thread = 'worker' if rnd == 0 else 'game'
            rows.append(f'[12:00:02.000] SWOBJ tag=begin model={model} round={rnd} n=4 thread={thread} '
                        + STATE.format(priv=2000.0 + rnd, frame=16.6))
            rows.append(f'[12:00:02.100] SWOBJ tag=built model={model} round={rnd} thread={thread} built=4/4 faults=0 '
                        f'us_sum=4000 us_max={1500 if rnd == 0 else 2500} vtbl=0x176C168 index=209 parts=1 '
                        + STATE.format(priv=2010.0, frame=18.0))
            for slot in range(4):
                rows.append(f'[12:00:02.200] SWOBJ tag=place model={model} round={rnd} slot={slot} ok=1 fault=0 '
                            f'obj=0000012300000000 vtbl=0x1769000 record=0x4000000{slot} hp=50.0 us=300 pos=(1.0,2.0,3.0)')
            rows.append(f'[12:00:03.700] SWOBJ tag=verify model={model} round={rnd} placed=4 alive=4 ray_down=4 '
                        f'ray_across=4 umbra=4 bodies0=120 bodies_delta=4 ' + STATE.format(priv=2020.0, frame=40.5))
            rows.append(f'[12:00:05.000] SWOBJ tag=released model={model} round={rnd} ray_down=0 own_attached=4 own_left=0 '
                        f'release_removed=4 bodies_delta=0 '
                        + STATE.format(priv=2005.0, frame=17.0))
    if stop:
        rows.append(f'[12:00:06.000] SWOBJ stop: {stop}')
    if verdict:
        rows.append(f'[12:00:06.000] SWOBJ verdict u1={u1} u2={u2} u3={u3} u4={u4} u5={u5} '
                    + STATE.format(priv=2004.0, frame=16.7))
        if not stop:
            rows.append('[12:00:06.000] SWOBJ done')
    return rows


f = sa.parse('[x] SWOBJ tag=place model=a round=0 slot=1 ok=1 vtbl=0x176C168 hp=50.0 pos=(1.0,2.0,3.0) obj=0000AB')
check(f['tag'] == 'place' and f['slot'] == 1 and f['vtbl'] == 0x176C168 and f['hp'] == 50.0 and f['pos'] == (1.0, 2.0, 3.0),
      'the parser: ints, hex, floats, tuples')
v = sa.parse('[x] SWOBJ verdict u1=yes u2=worker u3=clean u4=safe u5=safe bodies=1')
check(v['tag'] == 'verdict' and v['u1'] == 'yes' and v['u5'] == 'safe', 'the verdict line')
check(sa.parse('[x] SWSHIFT tag=pre') is None and sa.parse('[x] SWOBJ start: n=4') is None, 'other lines skipped')

rows = ['[x] SWOBJ request queued: old', '[x] SWOBJ verdict u1=no u2=no u3=no u4=no u5=no'] + run()
check(sa.this_run(rows)[0].endswith('n=4 d=200') and len(sa.this_run(rows)) == len(run()), 'the last run sliced off an appended log')
check(sa.this_run(['[x] other']) == [], 'no run')

result = sa.analyze(run())
lines, ok = sa.table(result, 'test')
check(ok and result['done'] and all(f' PASS ' in line for line in lines[2:7]), 'a clean run passes every unknown')
check(result['costs']['build_us_max'] == {'worker': 1500.0, 'game': 2500.0}, 'the build costs by thread')
check(result['costs']['frame_ms_max'] == 40.5 and result['costs']['place_us_max'] == 300.0, 'the worst frame and place')
check('lookup ksm_ym_parkbridge01.mdb mb hit=1' in lines[2] and 'lookup ksm_ym_parkbridge01.hkt hkt hit=1' in lines[2],
      'u1 shows the lookups')
check('a0: own 4 -> 0' in next(line for line in lines if line.startswith('u3')), 'u3 shows the own bodies')

for u, bad in (('u1', 'render_only'), ('u2', 'worker_short'), ('u3', 'doubled'), ('u4', 'stock_hit'), ('u5', 'no_end')):
    lines, ok = sa.table(sa.analyze(run(**{u: bad})))
    row = next(line for line in lines if line.startswith(u))
    check(not ok and ' FAIL ' in row and bad in row, f'{u}={bad} fails')

lines, ok = sa.table(sa.analyze(run(u1='skipped')))
check(ok and ' SKIP ' in lines[2], 'model b not asked: u1 skipped, the run still passes')
lines, ok = sa.table(sa.analyze(run(u1='yes_after_build')))
check(ok, 'u1 yes_after_build passes')

lines, ok = sa.table(sa.analyze(run(verdict=False)))
check(not ok and all(' FAIL ' in line and 'no_verdict' in line for line in lines[2:7]), 'no verdict: every unknown fails')
check('SWOBJ tag=released model=b round=1' in lines[2], 'no verdict: the last SWOBJ line shown')
lines, ok = sa.table(sa.analyze(run(stop='objects still alive 15 s after Delete', u3='not_expired')))
check(not ok and any(line.startswith('stopped: objects still alive') for line in lines), 'a stop fails the run')

# a stop before the scene (the first in-game run: 86 ms after start, before the camera): the detail names the stop and
# shows the last SWOBJ line before it, raw
early = ['[18:12:35.778] SWOBJ request queued: n=4 d=200 models=ab thread=both b=ksm_ym_parkbridge01',
         '[18:13:13.714] SWOBJ start: n=4 d=200 spacing=60 models=ab thread=both dur=50 dmg=100000 r=8.0 b=x',
         '[18:14:13.800] SWOBJ stop: waited 60 s for the camera']
result = sa.analyze(early)
lines, ok = sa.table(result)
check(not ok and result['last'].startswith('[18:13:13.714] SWOBJ start:'), 'early stop: the last non-stop SWOBJ line')
check('stop: waited 60 s for the camera' in lines[2] and 'last SWOBJ line: [18:13:13.714] SWOBJ start: n=4' in lines[2],
      'early stop: the detail has the stop and the raw last line')
check(sa.no_verdict_detail(sa.analyze([])) == 'no SWOBJ line in the log', 'no rows: said so')

# model b not in the map's resource pack: skipped with the reason, u1 fails on it, the run still ends
rows = run(u1='not_in_pack')
rows.insert(4, '[12:00:01.000] SWOBJ tag=skip model=b reason=not_in_pack missing=ksm_ym_parkbridge01.mdb')
lines, ok = sa.table(sa.analyze(rows))
check(not ok and ' FAIL ' in lines[2] and 'not_in_pack' in lines[2] and 'skipped: not_in_pack' in lines[2],
      'u1 not_in_pack: fails with the skip reason')

# model b found in an extra pack: its open and close in the table, u1 detail names it
rows = run()
rows.insert(3, '[12:00:01.000] SWOBJ tag=pack model=b name=EDF6SWPK_PARKBRIDGE state=opening')
rows.insert(4, '[12:00:01.500] SWOBJ tag=pack model=b name=EDF6SWPK_PARKBRIDGE state=open open_us=120000 warm_us=30000 '
               'wait_ms=180 ws_before=3000.0 ws_after=3050.0 priv_before=2000.0 priv_after=2040.0 '
               + STATE.format(priv=2040.0, frame=16.6))
rows.insert(-2, '[12:00:20.000] SWOBJ tag=pack_close model=b name=EDF6SWPK_PARKBRIDGE close_us=9000 ws_before=3050.0 '
                'ws_after=3010.0 priv_before=2040.0 priv_after=2005.0 ' + STATE.format(priv=2005.0, frame=16.6))
lines, ok = sa.table(sa.analyze(rows))
check(ok and 'pack EDF6SWPK_PARKBRIDGE open open 120000 us warm 30000 us' in lines[2],
      'u1 through an extra pack: passes, the pack in the detail')
check(any(ln.startswith('pack EDF6SWPK_PARKBRIDGE: open, open 120000 us') for ln in lines) and
      any(ln.startswith('pack EDF6SWPK_PARKBRIDGE closed: 9000 us, private 2040.0 -> 2005.0 MB') for ln in lines),
      'the pack open and close costs printed')

# the game died mid-run: the plugin's CRASH line named, with the last SWOBJ line
died = run(verdict=False)[:-2] + [
    '[18:34:12.523] SWOBJ tag=enter what=worker model=b round=0 slot=-1',
    'CRASH unhandled exception: exception C0000005 at EDF.dll+0x172EDD, reading 0x90, thread 36952; dump x.dmp']
lines, ok = sa.table(sa.analyze(died), 'test', 3)
check(not ok and 'the game process died mid-run: CRASH unhandled exception: exception C0000005 at EDF.dll+0x172EDD' in lines[2]
      and 'last SWOBJ line: [18:34:12.523] SWOBJ tag=enter what=worker' in lines[2], 'a crash: said so, with the last line')
check(any(line.startswith('game died: CRASH') for line in lines), 'a crash: its own row')
# no CRASH line (killed from outside), drive.py's exit code not 0: said so
lines, ok = sa.table(sa.analyze(died[:-1]), 'test', 3)
check(not ok and 'the game process ended mid-run (drive.py rc 3)' in lines[2], 'rc not 0 and no verdict: the death said')
lines, ok = sa.table(sa.analyze(died[:-1]), 'test', 0)
check('ended mid-run' not in lines[2], 'rc 0: no death claimed')

# the pack cycles (u6): the probe waits for the memory to settle, the analyzer fits the raw values of the second half
def cycled(n=6, per_cycle=0.0, closed=1, settle=1, asked=None, step_at=None, step=0.0):
    rows = run()
    rows[1] = rows[1] + f' pack=EDF6SWPK_PARKBRIDGE cycles={n if asked is None else asked}'
    priv = 9300.0
    rows.insert(-1, f'[12:01:00.000] SWOBJ tag=settle_start t_ms=0 samples_needed=11 span_mb=4.0 most_ms=180000 '
                    f'ws=1900.0 priv=7500.0 heap=2100.0')
    if settle is not None:
        waited = 42000 if settle else 180000
        rows.insert(-1, f'[12:01:42.000] SWOBJ tag=settle stable={settle} waited_ms={waited} samples=43 span_priv=1.2 '
                        f'span_heap=0.4 ws=1890.0 priv={priv:.1f} heap=1698.0')
    for i in range(1, (n if settle != 0 else 0) + 1):
        t = 42000 + i * 7000
        p = priv + per_cycle * i + (0.7 if i % 2 else -0.7) + (step if step_at is not None and i >= step_at else 0.0)
        rows.insert(-1, f'[12:02:00.000] SWOBJ tag=cycle i={i} t_ms={t} built=4 placed=4 expired=4 closed={closed} dtor={closed} '
                        f'close_us=400 drain_ms=0 referencers=0 base=0 archive_refs=4 ws_before=1896.0 ws_after=1896.0 '
                        f'priv_before={p:.1f} priv_after={p:.1f} heap_before=1700.3 heap_after={1699.8 + per_cycle * i:.1f}')
    return sa.table(sa.analyze(rows), 'test')


def u6_of(lines):
    return next(ln for ln in lines if ln.startswith('u6'))


lines, ok = sa.table(sa.analyze(run()), 'test')
check(ok and any(ln.startswith('u6   SKIP') for ln in lines), 'u6 skipped when no cycles are asked')
lines, ok = cycled(n=20)
u6 = u6_of(lines)
check(ok and 'PASS' in u6 and 'no_growth' in u6 and 'settled after 42 s' in u6 and 'cycles 10..20' in u6,
      'u6: settled, flat raw values over the second half: passes, the wait and the cycles judged said')
lines, ok = cycled(n=20, step_at=6, step=63.0)
u6 = u6_of(lines)
check(ok and 'no_growth' in u6 and '+61.6 MB at cycle 6' in u6,
      'u6: a one-off step in the first half (the sixth run\'s +63 MB at cycle 6) passes, the step said')
lines, ok = cycled(n=20, step_at=15, step=20.0)
check(not ok and 'grows' in u6_of(lines), 'u6: a step in the second half fails')
lines, ok = cycled(n=20, per_cycle=2.0)
u6 = u6_of(lines)
check(not ok and 'grows' in u6 and '+2.00 MB/cycle' in u6, 'u6: 2 MB a cycle left behind: fails with the slope')
lines, ok = cycled(n=20, per_cycle=-2.0)
check(not ok and 'grows' in u6_of(lines), 'u6: the slope judged by its size (a fall the same as a rise)')
lines, ok = cycled(closed=0)
check(not ok and 'not_closed' in u6_of(lines), 'u6: a close without its dtor fails')
lines, ok = cycled(n=3, asked=20)
check(not ok and '3 of 20 cycles' in u6_of(lines), 'u6: fewer cycles than asked: incomplete')
lines, ok = cycled(settle=None)
check(not ok and 'incomplete' in u6_of(lines) and 'no memory wait' in u6_of(lines), 'u6: no memory wait logged: incomplete')
lines, ok = cycled(settle=0)
u6 = u6_of(lines)
check(not ok and u6.startswith('u6   INVAL') and 'unstable' in u6 and 'not settled in 180 s' in u6,
      'u6: the memory never settled: INVALID, not a pass')

# rows_since: only what the launch appended, across a rotation (tests/autopilot/launch_log.py)
with tempfile.TemporaryDirectory() as d:
    path = os.path.join(d, 'EDF6VehicleCrew.log')
    check(sa.log_size(path) == (0, 0) and sa.rows_since(path, sa.log_size(path)) == [], 'no log: no mark, no rows')
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('[a] SWOBJ request queued: old\n[a] SWOBJ done\n')
    start = sa.log_size(path)
    with open(path, 'a', encoding='utf-8', newline='\n') as f:
        f.write(early[0] + '\n' + early[1] + '\n')
    check(sa.rows_since(path, start) == early[:2], 'rows since the launch began: the old run left out')
    os.replace(path, path + '.1')   # rotated (common/log.cpp): the launch's rows go on in a new log
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(early[2] + '\n')
    check(sa.rows_since(path, start) == early[:3], 'rows since the launch began, across the rotation to .log.1')

if failures:
    print(f'{len(failures)} failed')
    sys.exit(1)
print('all passed')
