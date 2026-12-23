"""tests/autopilot/streamworld_analyze.py on made-up racetrack logs: the line parser, the run's slice of an appended log,
p99, a clean run, and each failing criterion (no ground, the ray off the surface, sinking, frame cost, no crater, a
crater never revisited after recycling or moved between passes, a dropped tank not resting on its block or drops missing, the tank resting / under / clamped off where it was
placed, the memory not settled before the flight or held too short, the laps past the first leaking (median, sum less the
largest, the largest lap's own publishes) while a one-time step of the game's own passes and is located, a towed soldier
or camera off past the ticks' travel while a long frame's offsets pass, a reference ride height out of its bounds, a drop
not at rest dropped again, a focus's block late or left behind, a short or stopped run)."""
import math
import re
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
            '[12:00:00.000] STREAMWORLD map IG_HEIGEN601: d:\\x\\IG_HEIGEN601.STREAM, 30 blocks (25 in the ring)',
            f'[12:00:00.000] SWRUN start dist=1000 speed=400 alt=150 xh=1700 zh=1000 r=600 slots=9 digs=1 lap=10800 '
            f'origin_y=12.5000 half_step={HALF:.5f}',
            f'[12:00:00.000] SWRUN mode tow={1 if bad.get("tow") else 0}',
            *(['[12:00:00.000] SWTOW at the start after 9.0 s'] if bad.get('tow') and not bad.get('never') else []),
            '[12:00:00.000] SWLATE key=(1,0) ms=900.0 phase=fill',   # the fill's own: not judged
            '[12:00:00.000] SWMEM phase=filled t=1.20 commit=6000.0 live=7 pubs=7',
            f'[12:00:00.000] SWMEM phase=hold secs={12.0 if bad.get("short_hold") else 41.3:.2f} commit=6050.0 grew=50.0 pubs=0 '
            f'settled={0 if bad.get("unsettled") else 1} '
            'window_mb=3.0 window_secs=5.0',
            '[12:00:00.000] SWPUB slot=7 from=parked(0,0) to=(1,-1) ms=3.914 first=1 commit=6050.0 grew=1.75',
            '[12:00:00.000] SWPUB slot=2 from=(-2,-2) to=(1,0) ms=3.593 first=0 commit=6050.0 grew=0.00']
    for k in range(40):
        ray = 'nan' if bad.get('hole') and k == 7 else f'{100.0 + 0.001 * k:.4f}'
        if bad.get('off') and k == 9:
            ray = f'{100.0 + 0.001 * k + 0.05:.4f}'
        ms = 7.0 if bad.get('slow') else (0.8 if k % 5 else 2.5)
        py = 50.0 - (1.0 if bad.get('sink') and k == 3 else 0.0)
        hitch = bad.get('hitch') and k == 6   # a 289 ms frame: the soldier 80 m behind (its lead 80), the camera 74 m off
        lag = 80.0 if hitch else 250.0 if bad.get('lagging') else 12.0
        lead = 80.0 if hitch else 13.3
        cam = '74.3' if hitch else '300.0' if bad.get('lost_cam') and k == 5 else '8.0'
        if k < bad.get('blind', 0) or k == bad.get('blind_at'):
            cam = 'nan'
        elif k == 0 and bad.get('first_cam'):
            cam = bad['first_cam']
        rows.append(f'[12:00:{k * 0.1:06.3f}] SWPROBE t={k * 0.1:.2f} s={k * 40.0:.1f} x={k * 40.0:.2f} z=0.00 y=250.00 ray={ray} '
                    f'surf={100.0 + 0.001 * k:.4f} height={100.02 + 0.001 * k:.4f} sample={100.02 + 0.001 * k:.4f} pool=1 '
                    f'live=9 ms={ms:.3f} pubs=1 player_y={py:.4f} player_surf=50.0000 '
                    f'commit={8000.0 + (63.0 if bad.get("step") and k >= 20 else 0.0):.1f} '
                    f'tow_lag={lag if bad.get("tow") else "nan"} lead={lead if bad.get("tow") else "nan"} '
                    f'cam={cam} '
                    f'tick_ms={289 if hitch else 17}')
        if k == 20:
            rows.append('[12:00:02.010] JET v=1 fighter chase')
        if k == 30:   # the flight's first lap ends; the second lap's publishes
            rows.append('[12:00:03.050] SWMEM phase=lap n=1 secs=20.00 s=500 commit=8000.0 grew=1870.0 pubs=12')
            for j in range(10 if bad.get('pub_leak') else 2):
                rows.append(f'[12:00:03.{100 + j:03d}] SWPUB slot=1 from=(0,0) to=(1,1) ms=2.0 first=0 commit=8000.0 '
                            f'grew={5.0 if bad.get("pub_leak") else 0.5:.2f}')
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
    # the first lap's one-time 1870 MB not judged (its row with the samples above); the later ones flat, or 40 MB / -40 MB a
    # lap off (a leak), or one 63 MB step of the game's own (passes)
    for n in range(1, 5):
        grew = (2.0, -3.0, 1.0, 4.0)[n - 1] + (40.0 if bad.get('leak') else -40.0 if bad.get('shrank') else 0.0)
        grew += 63.0 if bad.get('step') and n == 1 else 0.0
        rows.append(f'[12:00:09.000] SWMEM phase={"flown" if n == 4 else "lap"} n={n + 1} secs=20.00 s={500 * (n + 1)} '
                    f'commit=8000.0 grew={grew:.1f} pubs=12')
    for k in range(3 if bad.get('few_jumps') else 4):
        fell = bad.get('jump_fell') and k == 1
        rows.append(f'[12:00:00.000] SWJUMP key=({k},2) from=2900 live_before=0 live_next={0 if fell else 1} laid_now=1 '
                    f'x=1.00 z=2.00 y={(-30.0 if fell else 3.01):.4f} surf=3.0000 drop={(33.0 if fell else 0.0):.4f} '
                    f'ground={0 if fell else 1} pool=1 ok={0 if fell else 1}')
    if bad.get('retried'):
        rows.append('[12:00:00.000] SWDROP retry key=(0,-2) lap=0 ref=1 try=1: not still after 20000 ms (moved 0.0621 m over 500 ms)')
    if not bad.get('no_far'):
        rows.append('[12:00:00.000] SWFAR start from x=0.0 z=0.0 y=300.0 to x=5000.0 z=0.0 (5000 m) in 10 s, the window\'s half 2148 m')
        rows.append('[12:00:00.000] SWFAR take x=4998.20 z=0.00 t=5.60 radius=20.00 depth=6.000 host=1 queued=1 probe=1')
        rows.append('[12:00:00.000] SWDIG seq=4 x=4998.20 z=0.00 radius=20.00 depth=6.00 live=0 far=1')
        dug = not bad.get('far_kept')
        rows.append(f'[12:00:00.000] SWFAR done ok={1 if dug else 0} seq={4 if dug else 0} x=4998.20 z=0.00 key=(4,0) in_window=0 '
                    f'taken_at_x=2140.1 depth=6.000 before=10.0000 after={4.0 if dug else 10.0:.4f} q_before=8000 '
                    f'q_after={7900 if dug else 8000} late_ms=12 frame_ms=17 same_frame=1')
    if bad.get('far_fail'):
        rows.append('[12:00:00.000] SWFAR fail: the shot lands on the window\'s ground (at x=100.0 z=0.0)')
    if not bad.get('no_ref'):
        ride = 0.30 if bad.get('ref_off') else 0.150
        rows.append(f'[12:00:00.000] SWDROP key=(0,-2) lap=0 ref=1 slot=-1 moved_ms=0 placed_y=15.0000 x=200.00 z=-1280.00 '
                    f'y={12.0 + ride:.4f} surf=12.0000 gap={ride:.4f} expect=nan cos=1.00000 resid=0.0000 ray_off=0.0010 '
                    f'ray_gap={ride - 0.001:.4f} still=1 settle_ms=4800 moved=0.0010 pool=1 tries=1 ride_lo=0.120 ride_hi=0.170 '
                    f'ok={0 if bad.get("ref_off") else 1}')
    for k, lap in enumerate([0, 0, 0, 1, 2, 3, 4, 5][:7 if bad.get('few_drops') else 8]):
        expect = 0.150 / 0.98
        gap = expect + (0.2 if bad.get('drop_off') and k == 4 else 0.004)
        still = 0 if (bad.get('drop_moving') or bad.get('drop_turning')) and k == 2 else 1
        turning = 1 if bad.get('drop_turning') and k == 2 else 0
        ok = 1 if abs(gap - expect) < 0.03 else 0
        rows.append(f'[12:00:00.000] SWDROP key=({k},-1) lap={lap} ref=0 slot={k} moved_ms=120 placed_y=103.0000 x=512.00 '
                    f'z=-512.00 y={100.0 + gap:.4f} surf=100.0000 gap={gap:.4f} expect={expect:.4f} cos=0.98000 resid=0.0020 '
                    f'ray_off=0.0010 ray_gap={gap - 0.002:.4f} still={still} settle_ms=5200 moved={0.002 if still else 0.055:.4f} pool=1 '
                    f'turning={turning} turned={0.9 * turning:.4f} pivot_right=0.0010 pivot_ahead=1.0480 pivot_off=0.0007 ok={ok}')
    if bad.get('drop_fail'):
        rows.append('[12:00:00.000] SWDROP fail key=(9,9) lap=2: the tank did not appear within 30 s')
    if bad.get('one_lap'):
        rows = [r for r in rows if not re.search(r'n=[2-5] ', r)]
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


def over(**f):
    """The clean run, its eighth sample's ray stopped 16 m up, and the row that says by what."""
    rows = run()
    i = [k for k, r in enumerate(rows) if 'SWPROBE' in r][7]
    rows[i] = rows[i].replace('ray=100.0070', 'ray=116.1900').replace('pool=1', 'pool=0')
    x = {'slot': -1, 'under': 100.007, 'under_pool': 1, 'fixed': 0, 'object': '0x1799220', 'object_box': 0.0, **f}
    if f.get('said', True):
        rows.insert(i + 1, f'[12:00:00.700] SWOVER x=280.00 z=0.00 slot={x["slot"]} body=77 flags=0x2 fixed={x["fixed"]} top=116.1900 '
                           f'box=(270.00,99.00,-9.00..290.00,116.19,9.00) object={x["object"]} object_off=3.10 object_box={x["object_box"]} bodies=1 '
                           f'under={x["under"]:.4f} under_pool={x["under_pool"]}' + (
                               f' grown={x["grown"]} root_x={x.get("root_x", 280.04)} root_y={x.get("root_y", 100.147)} root_z=0.01' if 'grown' in x else ''))
    return sa.analyze(sa.this_run(rows), dist=1000.0, place=f.get('place', False))


r = over()
check(r['pass'] and len(r['over']) == 1 and r['over'][0]['body'] == 77 and any('body 77' in li for li in sa.table(r)[0]),
      'something standing over the ground is listed, the block under it judged')
for f in ({'fixed': 1}, {'object': '0x0'}, {'object_box': 40.0}, {'object_box': 'inf'}, {'fixed': 'gone'}):
    r = over(**f)
    check(not r['pass'] and len(r['over']) == 1 and any('no business there' in w for w in r['why']),
          f'a fixed body, or one that is no object\'s, over open ground fails: {f}')
# The trunk of run 16 (2026-12-23, x=1212.4 z=-1000): a tree of the range's own, rooted in its ground. The game's table says so, no number.
check(over(fixed=1, grown='tree')['pass'], 'a tree the map grew, rooted in the ground under it, may stand there')
for f in ({'grown': 'none'}, {}, {'grown': 'small_object'}, {'grown': 'tree', 'root_y': 97.2}, {'grown': 'tree', 'root_y': 106.4}, {'grown': 'tree', 'root_x': 290.0},
          {'grown': 'tree', 'root_y': 'nan'}):
    r = over(fixed=1, **f)
    check(not r['pass'] and any('no business there' in w for w in r['why']), f'no plant of the map\'s, or one off its ground, fails: {f}')
r = over(fixed=1, place=True, grown='tree')
check(any('no business there' in w for w in r['why']), 'a plant of the base map fails on a real place, wherever it stands')
check(over(fixed=1, place=True, grown='none')['why'] == over(place=True)['why'], 'a place\'s own tree is none of the base map\'s')
check(over(fixed=1, place=True)['why'] == over(place=True)['why'], 'a real place\'s building is fixed and may stand there')
check(not over(said=False)['pass'], 'a ray off the ground with nothing said fails')
check(not over(under=100.057)['pass'], 'the block under it 5 cm off fails as anywhere')
check(not over(under_pool=0)['pass'] and not over(under=math.nan)['pass'], 'no block under it fails')
check(not over(slot=5)['pass'], 'a pool block at the wrong height is no other thing')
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
check(not verdict(run(leak=True)), 'every lap past the first committing 40 MB more fails')
check(not verdict(run(shrank=True)), 'every lap giving back 40 MB fails too (either way)')
r = sa.analyze(sa.this_run(run(step=True)), dist=1000.0)
check(r['pass'] and r['worst_lap'] == 2 and r['worst_lap_mb'] == 65.0 and r['step']['mb'] == 63.0
      and not r['step']['publish'] and 'JET' in r['step']['tags'] and r['step']['when'] == '[12:00:02.000]',
      'a one-time 63 MB step of the game\'s own passes; the largest lap and step located: ' + '; '.join(r['why']))
lines, _ = sa.table(r, 'x')
check(any('lap 2 65.0 MB; its 12 publishes x 0.33 MB a re-publish = 4.0 MB, its publishes\' own grew 1.0 MB' in li for li in lines)
      and any('largest step: +63.0 MB at [12:00:02.000], no publish within 1 s of it; there: JET' in li for li in lines),
      'the table: the largest lap against its publishes, the largest step and who logged there')
check(not verdict(run(step=True, pub_leak=True)), 'the largest lap\'s own publishes committing 50 MB fails')
check(not verdict(run(unsettled=True)), 'a flight started before the memory settled fails')
check(not verdict(run(short_hold=True)), 'a hold of 12 s (< 30 s) fails')
check(not verdict(run(one_lap=True)), 'no lap past the first fails (nothing to judge)')
check(not verdict(run(drop_off=True)), 'a dropped tank 0.2 m off its ride height over the slope fails')
check(not verdict(run(drop_moving=True)), 'a dropped tank never still fails')
r = sa.analyze(sa.this_run(run(drop_turning=True)), dist=1000.0)
check(r['pass'] and r['turning'] == [0.0007], 'a dropped tank that only turns on the spot is judged by its height like one at rest: ' + '; '.join(r['why']))
check(any('turning on the spot' in x for x in sa.table(r)[0]), 'and said')
check(not verdict([*run(), '[12:00:00.000] SWDROP fail key=(-6,5) lap=1: never at rest']), 'a tank that went on sliding through every drop fails')
check(not verdict(run(no_ref=True)), 'no reference drop fails')
check(not verdict(run(few_jumps=True)), 'three warps checked of four fails')
check(not verdict(run(jump_fell=True)), 'a warp onto a block not laid in time (the soldier fell) fails')
check(not verdict(run(ref_off=True)), 'a reference ride height of 0.30 m (outside 0.12..0.17) fails')
r = sa.analyze(sa.this_run(run(retried=True)), dist=1000.0)
check(r['pass'] and len(r['retries']) == 1, 'a reference not at rest in time, dropped again and judged then, passes')
check(not verdict(run(drop_fail=True)), 'a drop that never ran (SWDROP fail) fails')
check(not verdict(run(few_drops=True)), 'a lap without a drop fails')
check(not verdict([r for r in run() if 'lap=0' not in r]), 'no drops before the flight fails')
r = sa.analyze(sa.this_run(run(tow=True)), dist=1000.0)
check(r['pass'] and r['tow'] and r['tow_lag'] == 12.0, 'a towed run passes: ' + '; '.join(r['why']))
r = sa.analyze(sa.this_run(run(tow=True, hitch=True)), dist=1000.0)
check(r['pass'] and r['cam'] == 74.3 and r['worst_tick_ms'] == 289,
      'towed: a 289 ms frame\'s 80 m behind / 74 m camera (within the tick\'s travel) passes: ' + '; '.join(r['why']))
check(not verdict([x.replace(' lead=13.3', '') for x in run(tow=True)]), 'towed: samples without the lead fail')
check(not verdict(run(tow=True, lagging=True)), 'towed: the soldier 250 m behind the track point fails')
check(not verdict(run(tow=True, lost_cam=True)), 'towed: the camera 300 m off the soldier fails')
# Run 8 of 2026-12-23: the first sample after the warp to the track's start read the view drawn before it (6314 m), the other 1057 were right.
lost = sa.analyze(sa.this_run(run(tow=True, first_cam='6314.0')), dist=1000.0)
check(not lost['pass'] and any('in 1 of 40 samples' in w for w in lost['why']), f'towed: the view before the warp fails and is counted: {lost["why"]}')
check(verdict(run(tow=True, first_cam='nan')), 'towed: no view drawn yet at the first sample passes')
check(not verdict(run(tow=True, first_cam='nan', blind=6)), 'towed: six samples without a view fail')
check(not verdict(run(tow=True, blind_at=20)), 'towed: a camera lost on the way fails')
check(not verdict(run(tow=True, blind=99)), 'towed: never a camera fails')
check(not verdict(run(tow=True, never=True)), 'towed: never at the track\'s start fails')
check(verdict(run(lagging=True)) and not sa.analyze(sa.this_run(run()), dist=1000.0)['tow'], 'not towed: no tow criteria')
check(not verdict(run(late=True)), 'a focus\'s block 900 ms late fails')
check(not verdict(run(no_far=True)), 'no shell past the window judged fails')
check(not verdict(run(far_kept=True)), 'a shell past the window whose crater is not in the table fails')
check(not verdict(run(far_fail=True)), 'a far shot that failed (SWFAR fail) fails')
r = sa.analyze(sa.this_run(run()), dist=1000.0)
check(len(r['far']) == 1 and any('a shell past the window: taken at x=2140.1, crater seq 4' in li for li in sa.table(r, 'x')[0]),
      'the table reports the far shot')
check(not verdict(run(left=True)), 'a focus\'s block left behind unlaid fails')
check(not verdict([r for r in run() if 'SWMEM' not in r]), 'no SWMEM rows fails')
r = sa.analyze(sa.this_run(run()), dist=1000.0)
check(r['worst_lap_mb'] == 4.0 and r['settle_secs'] == 41.3 and r['first_pubs'] == [1.75] and r['again_pubs'] == [0.0, 0.5, 0.5]
      and r['late_ms'] == 40.0 and r['lap_median_mb'] == 2.5 and r['rest_mb'] == 0.0,
      'the worst lap from the second, the median, the rest, the settling time, the publishes\' cost, the worst late block')
lines, ok = sa.table(r, 'x')
check(ok and r['drops'] == 8 and any('rigid-body drops: 8' in li for li in lines)
      and any('a slot\'s first 1.75 MB (1 slots' in li for li in lines) and any('after 41.3 s to settle' in li for li in lines),
      'the table reports the first publishes and the settling')
check(any('own resident memory: 30 slots x 1.75 MB = 52.5 MB' in li for li in lines) and r['ride'] == 0.15
      and any('ride height on the airfield 0.1500' in li for li in lines), 'the table: the blocks\' resident memory, the ride height')
check(not verdict(run(stop=True)), 'a stopped run fails')
check(not verdict([]), 'no run fails')
lines, ok = sa.table(sa.analyze(sa.this_run(run(off=True)), dist=1000.0), 'x')
check(not ok and lines[0] == 'STREAMWORLD x' and lines[2].startswith('FAIL') and any('ray against' in li for li in lines),
      'the table: a result row, memory, why')

# a crash: the CRASH row and the last streamed-world row before it, not a row of nan
crashed = run()[:10] + ['18:38:54.598 TEXPOOL map APP:\\MAP\\IG_HEIGEN601.rab: groups 0x82009 open',
                       '18:38:55.001 CRASH unhandled exception: exception C0000005 at EDF.dll+0x1170B7, reading 0x4']
lines, ok = sa.table(sa.analyze(sa.this_run(crashed), dist=1000.0), 'x')
check(not ok and any('EDF.dll+0x1170B7' in li for li in lines) and not any('nan' in li for li in lines),
      'a crash fails with its CRASH row and no nan')
before = ['18:38:53.834 STREAMWORLD map IG_HEIGEN601: 30 blocks (25 in the ring)',
          '18:38:54.598 TEXPOOL map open', '18:38:55.001 CRASH unhandled exception: at EDF.dll+0x1170B7']
c = sa.crash(before)
check(len(c) == 2 and 'EDF.dll+0x1170B7' in c[0] and 'STREAMWORLD map IG_HEIGEN601' in c[1] and sa.crash(run()) == [],
      'crash(): the CRASH row and the last STREAMWORLD / SWRUN row before it; none without a crash')
def on_place(rows, **kw):
    return sa.analyze(sa.this_run(rows), dist=1000.0, place=True, **kw)


probe = next(i for i, r in enumerate(run()) if 'SWPROBE' in r)
roof = run()
roof[probe] = re.sub(r'ray=\S+', 'ray=131.5', roof[probe]).replace('pool=1', 'pool=0')
under = [*roof]
under[probe] = under[probe].replace('ray=131.5', 'ray=80.0')
check(on_place(roof)['pass'] and on_place(roof)['roofs'] == 1 and not sa.analyze(sa.this_run(roof), dist=1000.0)['pass'], 'a roof under the flight: a place\'s, not the open ground\'s')
check(not on_place(under)['pass'] and not on_place(run(hole=True))['pass'] and not on_place(run(off=True))['pass'], 'a place: under the ground, no ground, or off it fails')
check(on_place(run(ref_off=True))['pass'] == on_place(run())['pass'], 'a place: the reference tank on something')
check(not on_place(run(jump_fell=True))['pass'], 'a place: a soldier warped through the ground')
place = ["1 STREAMWORLD place AF_PLACE_PRAGUE: the script's PreloadMap is given app:/Map/AF_STREAM_RANGE.mac",
         '2 STREAMWORLD map AF_PLACE_PRAGUE: x.STREAM, 100 blocks', '3 BIGWORLD standing half=20580 top=32768 want=20580 resized=1: a streamed place',
         "4 STREAMWORLD place prague: site prague's heights and cover read in 25 ms (0.9 MB + 2.2 MB of the packs)",
         "5 STREAMWORLD place AF_PLACE_PRAGUE: the script's Map is given app:/Map/AF_STREAM_RANGE.mac",
         "5 STREAMWORLD place AF_PLACE_PRAGUE: its base map's own plants are left out",
         "6 STREAMWORLD live on AF_PLACE_PRAGUE: the player's block (0,0) laid",
         *(f'7 STREAMWORLD far tile {n}: corner (-8,-8), 32 m cells, built in 8.0 ms' for n in range(5)),
         '8 SWPROP place AF_PLACE_PRAGUE: 93 files, 120.4 MB checked in 400 ms',
         '8 SWPROP table AF_PLACE_PRAGUE templates=690 buckets=30 props=3533 fars=670 (on=1 near=500 tick_us=800)',
         '9 SWPROP ready block=(0,0) props=90 singles=90 fars=20 skipped=0 failed=0 ms=40']
check(sa.place_problems(place, 'prague') == [], 'a place loaded: nothing missing')
check(all(len(sa.place_problems(place[:i] + place[i + 1:], 'prague')) == 1 for i in (0, *range(2, len(place)))), 'each missing row is said')
check(len(sa.place_problems(place, 'sakae')) == 7, 'another place\'s rows do not count')
check(sa.place_problems(place + ['7 STREAMWORLD refused: x'], 'prague') == ['STREAMWORLD refused: x'], 'a refusal is said')
check(len(sa.place_problems(place + ['9 SWPROP ready block=(1,0) props=2 singles=1 fars=0 skipped=0 failed=1 ms=4'], 'prague')) == 1, 'a tree that failed is said')
# A place after a place finds the worlds its size already: `resized=0` is as good, another size is not, whatever was wanted of them.
def stood(row):
    return sa.place_problems([r if 'BIGWORLD' not in r else row for r in place], 'prague')


check(stood('3 BIGWORLD standing half=20580 top=32768 want=20580 resized=0: a streamed place') == [], 'the last place\'s worlds serve')
check(all(len(stood(r)) == 1 for r in ('3 BIGWORLD standing half=65636 top=32768 want=20580 resized=0: a streamed place',
                                       '3 BIGWORLD standing half=20580 top=20580 want=20580 resized=0: a streamed place',
                                       "3 BIGWORLD standing half=-1 top=-1 want=20580: the worlds' own bounds cannot be read: a streamed place",
                                       '3 BIGWORLD the physics world\'s bounds are +-20580 m, up to 32768 (were +-3000): a streamed place')),
      'worlds of another size, unreadable, or only said to be changed')
check(len(sa.place_problems([*place[:2], '2 BIGWORLD standing half=20580 top=32768 want=20580 resized=1: x', *place[3:], '9 BIGWORLD standing half=65636 top=32768 want=20580 resized=0: x'],
                            'prague')) == 1, 'the last reading counts')
over = '5 MAPPACK scene over: closed=6 still_open={} of 32 slots'
check(sa.packs_left([over.format(4), over.format(0), '6 MAPPACK request name=A opening']) == [] == sa.packs_left([]), 'packs: all closed by the scene\'s end')
check(len(sa.packs_left([over.format(4), over.format(4), '6 MAPPACK request name=A taken back while closing', over.format(0)])) == 1 and
      len(sa.packs_left([over.format(4)])) == 1, 'packs: four left open (the run of 2026-12-23)')
ask = '7 MAPPACK request name=A opening'
scene = ['7 STREAMWORLD map AF_PLACE_SAKAE: d:/x.MAC', ask, ask]
check(sa.packs_unsaid([]) == [] == sa.packs_unsaid([*scene, over.format(0), '8 STREAMWORLD scene over: 40 blocks parked', *scene, '9 MAPPACK game over: asked_in_scene=1 open=10']),
      'packs asked for: each scene says its end, the last the game\'s')
check(all(len(sa.packs_unsaid(rows)) == 1 for rows in (
    [*scene, '8 STREAMWORLD scene over: 40 blocks parked'], [*scene, '8 STREAMWORLD map AF_PLACE_TAMA: d:/y.MAC', ask, over.format(0)], scene, [*scene, over.format(0), ask, '9 STREAMWORLD map AF_PLACE_TAMA: d:/y.MAC'])),
    'packs asked for and the scene over / another map / the rows\' end with no word of them')
# Begun again: no resource group is released, the script loads its map anew; the scene's one end speaks for both.
check(sa.packs_unsaid([*scene, *scene, over.format(0)]) == [] and len(sa.packs_unsaid([*scene, *scene])) == 1 and
      len(sa.packs_unsaid([*scene, *scene, '8 STREAMWORLD scene over: 40 blocks parked'])) == 1, 'the same map loaded again is the same scene')
fight = '12 SWBATTLE complete=1 players=1 blocks=9 player=({0},{0}) allies={1} hp=900.0 enemies={2} hp=5000.0'
ai = '12 SWPROP summary blocks leasing=0 live=20 obstacles_owed={} owed_most=9 ai_behind_ms={}'
battle = [*place, '10 STREAMWORLD navigation (small agents): app:/Map/AF_PLACE_PRAGUE', '10 STREAMWORLD navigation (big agents): app:/Map/AF_PLACE_PRAGUE',
          fight.format(0, 13, 30), ai.format(3, 33), '13 SWBATTLE departure to (4720.0,3.0,4720.0)', fight.format(4720, 13, 30), ai.format(0, 700),
          '14 SWBATTLE return to (0.0,3.0,0.0)', '14 SWPROP return away_ms=30000 d=6669 near=1340 missing=1340 missing_ms=750 bodies_ms=766 close=38 close_ms=50 whole=1 held=3 held_ms=3125', '14 SWBATTLE nudge moved=1.21 ms=2010 walked=118 ticks=120 ground=117 flags=00000000 at=(1.0,2.0,3.0)', ai.format(9, 700), ai.format(0, 83),
          '15 SWBATTLE quick out to (4720.0,3.0,4720.0)', '16 SWBATTLE quick back to (0.0,3.0,0.0)',
          '17 SWPROP return away_ms=1010 d=6669 near=1340 missing=3 missing_ms=60 bodies_ms=76 whole=1 held=0 held_ms=0', fight.format(0, 12, 21), '18 SWBATTLE over']
check(sa.battle_problems(battle, 'prague') == [], 'a battle fought on: nothing to say')
check(all(sa.battle_problems(battle[:i] + battle[i + 1:], 'prague') for i in range(len(place), len(battle) - 2) if 'SWPROP summary' not in battle[i]) and sa.battle_problems(battle[:-1], 'prague'), 'each missing row of a battle is said')
for what, old, new in (('no building near', 'near=1340', 'near=0'), ('never whole again', 'bodies_ms=76 whole=1', 'bodies_ms=76 whole=0'), ('the buildings missing for 750 ms', 'missing_ms=60', 'missing_ms=750'),
                       ('the collision for 210', 'bodies_ms=76', 'bodies_ms=210'), ('its time not said', ' bodies_ms=76', ''), ('one kept back for 900 ms', 'whole=1 held=0 held_ms=0', 'whole=1 held=1 held_ms=900')):
    got = sa.battle_problems([x.replace(old, new) for x in battle], 'prague')
    check(len(got) == 1, f'right back: {what}: {got}')
for what, old, new in (('60 m round for 216 ms', 'close_ms=50', 'close_ms=216'), ('nothing within 60 m', 'close=38', 'close=0'), ('its time not said', ' close_ms=50', ''),
                       ('never whole', 'close_ms=50 whole=1', 'close_ms=50 whole=0'), ('stuck', 'moved=1.21', 'moved=0.12'), ('the walk never taken', 'walked=118', 'walked=0')):
    got = sa.battle_problems([x.replace(old, new) for x in battle], 'prague')
    check(len(got) == 1, f'back after 30 s: {what}: {got}')
# Run 21 of 2026-12-24, Sakae: collision within 60 m after 15 ms, four buildings never back in the 10 s; the row said "for 15 ms > 200".
got = sa.battle_problems([x.replace('close_ms=50 whole=1 held=3 held_ms=3125', 'close_ms=15 whole=0 held=4 held_ms=10006').replace('missing_ms=750', 'missing_ms=332') for x in battle], 'prague')
check(len(got) == 1 and '60 m' not in got[0] and '15 ms' not in got[0] and '4 were kept back' in got[0], f'the way back not whole, its collision in time: {got}')
# The AI: run 22 of 2026-12-24. Sakae's steps took 3 to 6 s and it had 720 buildings to hear of 17 s after the player came back; Prague's 83 ms.
plain = [r for r in battle if 'SWPROP summary' not in r]
def summaries(before, away, back):
    rows = []
    for r in plain:
        rows += [r] + [ai.format(*x) for key, xs in (('SWBATTLE complete=1 players=1 blocks=9 player=(0,0) allies=13', before), ('SWBATTLE departure', away), ('SWBATTLE nudge', back)) if key in r for x in xs]
    return sa.battle_problems(rows, 'prague')
check(summaries([(0, 17)], [(0, 0), (0, 17), (0, 33)], [(0, 83), (0, 33)]) == [], 'Prague of run 22')
got = summaries([(0, 4117)], [(0, 4983), (45, 5533), (0, 6100)], [(1017, 3733), (720, 3033)])
check(len(got) == 3 and '4117 ms > 450' in got[0] and '6100 ms > 1500' in got[1] and '1017' in got[2] and '720' in got[2], f'Sakae of run 22: {got}')
check(len(summaries([(0, 17)], [], [])) == 1 and len(summaries([], [], [(0, 83), (0, 451)])) == 1 and len(summaries([], [(0, 1501)], [(0, 83)])) == 1 and
      summaries([], [], [(9, 1500), (0, 450)]) == [], 'the AI: nothing said after the way back; a step too long in the town and out of it')
# The far corner's own return (20 s after it was left) is broken off by the way back: not the quick one's.
corner = '16 SWPROP return away_ms=20000 d=6669 near=12 missing=9 missing_ms=980 bodies_ms=980 close=3 close_ms=980 whole=0'
quick = next(i for i, r in enumerate(battle) if 'quick back' in r) + 1
check(sa.battle_problems([*battle[:quick], corner, *battle[quick:]], 'prague') == [] and sa.battle_problems([*battle[:quick], corner, *battle[-2:]], 'prague') != [],
      'the return the way back broke off is not judged for the quick one')
check(len(sa.battle_problems([*battle[:-2], fight.format(0, 12, 0), battle[-1]], 'prague')) == 1, 'enemies gone while nobody was there is said')
import streamworld_place
import streamworld
src = f'\tPreloadMap("{streamworld.RANGE_PATH}", "fine", -1);\n\tMap("{streamworld.RANGE_PATH}", "fine");\n'.encode()
check(streamworld_place.on_place(src, 'prague').count(b'"app:/Map/AF_PLACE_PRAGUE.mac"') == 2, 'the script names the place in both calls')

import os, tempfile
with tempfile.TemporaryDirectory() as d:
    log = os.path.join(d, 'x.log')
    with open(log, 'w', encoding='utf-8', newline='\n') as f:
        f.write('18:23:00.000 SWOBJ old launch\n')
    start = sa.log_size(log)
    with open(log, 'a', encoding='utf-8', newline='\n') as f:
        f.write('18:38:53.834 STREAMWORLD new launch\n')
    check(sa.rows_since(log, start) == ['18:38:53.834 STREAMWORLD new launch'], 'rows_since keeps only this launch')
    none = os.path.join(d, 'none.log')
    check(sa.rows_since(none, sa.log_size(none)) == [] and sa.log_size(none) == (0, 0), 'no log: nothing')
    # Rotation (common/log.cpp: .log -> .log.1 -> .log.2): the marked file followed by its identity.
    def rotate(text):
        if os.path.exists(log + '.1'):
            os.replace(log + '.1', log + '.2')
        os.replace(log, log + '.1')
        with open(log, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
    rotate('a\n')
    check(sa.read_launch(log, start) == (['18:38:53.834 STREAMWORLD new launch', 'a'], None), 'one rotation: .log.1 from the mark, then .log')
    rotate('b\n')
    check(sa.read_launch(log, start) == (['18:38:53.834 STREAMWORLD new launch', 'a', 'b'], None), 'two rotations: .log.2 on')
    rotate('c\n')
    rows, lost = sa.read_launch(log, start)
    check(lost is not None and 'rotated past' in lost and rows == ['a', 'b', 'c'], 'three rotations: the start lost, said')
    check(sa.launch_rows(log, start)[0].startswith('LAUNCHLOG lost:'), 'launch_rows: the lost row first (the run fails on it)')
    fresh = os.path.join(d, 'fresh.log')
    m = sa.log_size(fresh)
    with open(fresh, 'w', encoding='utf-8', newline='\n') as f:
        f.write('x\n')
    check(sa.read_launch(fresh, m) == (['x'], None), 'no log at the mark: all of the new one')

print(f'{len(failures)} failed')
sys.exit(1 if failures else 0)
