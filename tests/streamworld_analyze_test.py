"""tests/autopilot/streamworld_analyze.py on made-up racetrack logs: the line parser, the run's slice of an appended log,
p99, a clean run, and each failing criterion (no ground, the ray off the surface, sinking, frame cost, no crater, a
crater never revisited after recycling or moved between passes, the tank resting / under / clamped off where it was
placed, the flight's memory past the hold's rate, a focus's block late or left behind, a short or stopped run)."""
import math
import sys

import streamworld_analyze as sa

failures = []


def check(ok, what):
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


HALF = 0.03052


def run(**bad):
    """One run's rows; `bad` spoils one thing."""
    rows = ['[12:00:00.000] SWRUN request queued: racetrack dist=1000',
            f'[12:00:00.000] SWRUN start dist=1000 speed=400 alt=150 xh=1700 zh=1000 r=600 slots=9 digs=1 lap=10800 '
            f'origin_y=12.5000 half_step={HALF:.5f}',
            '[12:00:00.000] SWLATE key=(1,0) ms=900.0 phase=fill',   # the fill's own: not judged
            '[12:00:00.000] SWMEM phase=filled t=1.20 commit=6000.0 live=7 pubs=7',
            '[12:00:00.000] SWMEM phase=hold secs=10.00 commit=6050.0 grew=50.0 pubs=0']
    for k in range(40):
        ray = 'nan' if bad.get('hole') and k == 7 else f'{100.0 + 0.001 * k:.4f}'
        if bad.get('off') and k == 9:
            ray = f'{100.0 + 0.001 * k + 0.05:.4f}'
        ms = 7.0 if bad.get('slow') else (0.8 if k % 5 else 2.5)
        py = 50.0 - (1.0 if bad.get('sink') and k == 3 else 0.0)
        rows.append(f'[12:00:00.000] SWPROBE t={k * 0.1:.2f} s={k * 40.0:.1f} x={k * 40.0:.2f} z=0.00 y=250.00 ray={ray} '
                    f'surf={100.0 + 0.001 * k:.4f} height={100.02 + 0.001 * k:.4f} sample={100.02 + 0.001 * k:.4f} pool=1 '
                    f'live=9 ms={ms:.3f} pubs=1 player_y={py:.4f} player_surf=50.0000')
    after = 97.0 if not bad.get('flat') else 99.9
    rows.append(f'[12:00:00.000] SWDIG seq=1 x=500.00 z=0.00 radius=20.00 depth=6.00 live=0 ray_before=nan '
                f'surf_before=100.0000 surf_after={after:.4f}')
    rows.append('[12:00:00.000] SWDIG seq=2 x=9.00 z=9.00 radius=4.00 depth=1.00 live=1 blast=1')   # a blast's: not judged
    passes = 1 if bad.get('once') else 3
    for v in range(passes):
        ray = 97.0 + (0.05 if bad.get('moved') and v == 2 else 0.0)
        recycled = 0 if bad.get('kept') else (1 if v else 0)
        rows.append(f'[12:00:00.000] SWREVISIT seq=1 visit={v + 1} x=500.00 z=0.00 ray={ray:.4f} surf=97.0000 height=100.0 '
                    f'pool=1 recycled={recycled}')
    late = 900.0 if bad.get('late') else 40.0
    rows.append(f'[12:00:00.000] SWLATE key=(2,0) ms={late:.1f} phase=fly')
    if bad.get('left'):
        rows.append('[12:00:00.000] SWLATE key=(3,0) ms=-1 left=1 phase=fly')
    for n in range(2):   # 5 MB/s, the hold's rate, plus 300 MB in the second lap when it leaks
        grew = 100.0 + (300.0 if bad.get('leak') and n else 0.0)
        rows.append(f'[12:00:00.000] SWMEM phase={"lap" if n == 0 else "flown"} n={n + 1} secs=20.00 s={500 * (n + 1)} '
                    f'commit={6050.0 + grew * (n + 1):.1f} grew={grew:.1f} pubs=12')
    rows.append('[12:00:00.000] SWRUN flown ' + ('900' if bad.get('short') else '1000') + ' m in 2.5 s, 40 samples')
    rows.append('[12:00:00.000] SWTANK found 1.2 m from where it was placed px=540.50 pz=0.00 py=98.0000 psurf=97.5000')
    for k in range(40):
        y = 98.5 + (0.5 if bad.get('rolling') and k > 35 else 0.0) + (-2.0 if bad.get('under') else 0.0)
        if bad.get('fell') and k < 20:
            y = 98.5 - 0.5 * k   # fell through, came back up (the game's put-back) and rests
        x = 995.0 if bad.get('clamped') else 540.0
        rows.append(f'[12:00:00.000] SWTANK t={k * 0.1:.2f} x={x:.2f} z=0.00 y={y:.4f} surf=97.5000')
    rows.append('[12:00:00.000] MEMORY streamworld racetrack end: the game 5300 MB committed (peak 5400), 4100 MB in RAM; '
                'the machine 1 of 2 MB RAM free, 3 of 4 MB commit free')
    rows.append('[12:00:00.000] SWRUN stop: the tank is gone' if bad.get('stop') else '[12:00:00.000] SWRUN done')
    return rows


def verdict(rows):
    return sa.analyze(sa.this_run(rows), dist=1000.0)['pass']


f = sa.parse('[x] SWPROBE t=1.00 ray=-nan(ind) pool=1 ms=0.500', 'SWPROBE')
check(f['t'] == 1.0 and f['pool'] == 1 and isinstance(f['ray'], str), 'fields; an MSVC nan stays a string (not finite)')
check(sa.parse('[x] SWDIGPUB seq=1', 'SWDIG') is None and sa.parse('nothing', 'SWPROBE') is None, 'other lines are not it')
log = ['old', *run(off=True), 'between', *run()]
check(len(sa.this_run(log)) == len(run()) and sa.this_run(['nothing']) == [], 'only the last run of an appended log')
check(sa.p99([1.0] * 99 + [50.0]) == 1.0 and math.isnan(sa.p99([])), 'nearest-rank p99')

r = sa.analyze(sa.this_run(run()), dist=1000.0)
check(r['pass'], 'a clean run passes: ' + '; '.join(r['why']))
check(r['digs'] == 1 and r['passes'] == 3 and abs(r['ray_sample'] - 0.02) < 1e-6 and r['memory'][0][1] == '5300',
      'the blast dig is not judged; ray against the base ground and memory reported')
check(not verdict(run(hole=True)), 'a sample without ground fails')
check(not verdict(run(off=True)), 'the ray 5 cm off the surface fails')
check(not verdict(run(sink=True)), 'the player 1 m under the surface fails')
check(not verdict(run(slow=True)), 'a 7 ms p99 fails')
check(not verdict(run(flat=True)), 'a dig that made no crater fails')
check(not verdict(run(kept=True)), 'a crater never passed after its block was recycled fails')
check(not verdict(run(moved=True)), 'a crater 5 cm off on a later pass fails')
check(not verdict(run(rolling=True)), 'the tank still moving fails')
check(not verdict(run(under=True)), 'the tank under the surface fails')
check(not verdict(run(short=True)), 'a short flight fails')
check(not verdict(run(fell=True)), 'the tank under the surface on the way fails though it rests at the end')
check(not verdict(run(clamped=True)), 'the tank 455 m off where it was placed (the move area) fails')
check(not verdict(run(leak=True)), 'the flight 300 MB past the hold\'s rate fails')
check(not verdict(run(late=True)), 'a focus\'s block 900 ms late fails')
check(not verdict(run(left=True)), 'a focus\'s block left behind unlaid fails')
check(not verdict([r for r in run() if 'SWMEM' not in r]), 'no SWMEM rows fails')
r = sa.analyze(sa.this_run(run()), dist=1000.0)
check(abs(r['own_mb_s'] - 5.0) < 1e-9 and abs(r['excess_mb']) < 1e-6 and r['late_ms'] == 40.0,
      'the hold\'s rate, the excess and the worst late block (the fill\'s not judged)')
check(not verdict(run(stop=True)), 'a stopped run fails')
check(not verdict([]), 'no run fails')
lines, ok = sa.table(sa.analyze(sa.this_run(run(off=True)), dist=1000.0), 'x')
check(not ok and lines[0] == 'STREAMWORLD x' and lines[2].startswith('FAIL') and any('ray against' in li for li in lines),
      'the table: a result row, memory, why')

# a crash: the CRASH row and the last streamed-world row before it, not a row of nan
crashed = run()[:6] + ['18:38:54.598 TEXPOOL map APP:\\MAP\\IG_HEIGEN601.rab: groups 0x82009 open',
                       '18:38:55.001 CRASH unhandled exception: exception C0000005 at EDF.dll+0x1170B7, reading 0x4']
lines, ok = sa.table(sa.analyze(sa.this_run(crashed), dist=1000.0), 'x')
check(not ok and any('EDF.dll+0x1170B7' in li for li in lines) and not any('nan' in li for li in lines),
      'a crash fails with its CRASH row and no nan')
before = ['18:38:53.834 STREAMWORLD map IG_HEIGEN601: 30 blocks (25 in the ring)',
          '18:38:54.598 TEXPOOL map open', '18:38:55.001 CRASH unhandled exception: at EDF.dll+0x1170B7']
c = sa.crash(before)
check(len(c) == 2 and 'EDF.dll+0x1170B7' in c[0] and 'STREAMWORLD map IG_HEIGEN601' in c[1] and sa.crash(run()) == [],
      'crash(): the CRASH row and the last STREAMWORLD / SWRUN row before it; none without a crash')
import os, tempfile
with tempfile.TemporaryDirectory() as d:
    log = os.path.join(d, 'x.log')
    with open(log, 'w', encoding='utf-8', newline='\n') as f:
        f.write('18:23:00.000 SWOBJ old launch\n')
    start = sa.log_size(log)
    with open(log, 'a', encoding='utf-8', newline='\n') as f:
        f.write('18:38:53.834 STREAMWORLD new launch\n')
    check(sa.rows_since(log, start) == ['18:38:53.834 STREAMWORLD new launch'], 'rows_since keeps only this launch')
    check(sa.rows_since(os.path.join(d, 'none.log'), 0) == [] and sa.log_size(os.path.join(d, 'none.log')) == 0,
          'no log: nothing')

print(f'{len(failures)} failed')
sys.exit(1 if failures else 0)
