"""tests/autopilot/bigworld_analyze.py on a made-up launch: every stage passing, then each rule of the whole run broken on its own
(a stage's own analyzer has its own test; here one breakage of each, to see its verdict counts). Also the parts of
tests/autopilot/bigworld_run.py that need no game: its missions, options and stage limits.
python tests/bigworld_analyze_test.py"""
import ast
import json
import math
import os
import re
import sys
import tempfile

import bigworld_analyze as ba

HERE = os.path.dirname(os.path.abspath(__file__))
failures = []
checks = 0


def check(ok, what):
    global checks
    checks += 1
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


def maker(file: str) -> dict:
    """The row makers of another analyzer's test: its imports, constants and functions, without running its checks."""
    with open(os.path.join(HERE, file), encoding='utf-8') as f:
        tree = ast.parse(f.read())
    keep = [n for n in tree.body if isinstance(n, (ast.Import, ast.ImportFrom, ast.FunctionDef)) or
            isinstance(n, ast.Assign) and isinstance(n.value, ast.Constant)]
    space = {'__name__': file}
    exec(compile(ast.Module(keep, []), file, 'exec'), space)
    return space


TRACK, SHIFT = maker('streamworld_analyze_test.py'), maker('streamworld_shift_analyze_test.py')
OBJECTS, PROPS = maker('streamworld_objects_analyze_test.py'), maker('streamworld_props_analyze_test.py')


def straight(dist=50000.0, shift=8192.0, half=65636.0, **bad):
    """The rows of one straight flight; `bad` spoils one thing."""
    rows = ['[12:00:00.000] SWRUN request queued: straight', f'[12:00:00.000] SWRUN straight start dist={dist:.0f} speed=400 alt=30 '
            f'shiftat=8192 x=-252.000 z=225.000 epoch=0 half={bad.get("half", half):.0f}',
            f'[12:00:08.000] SWLINE left x=-252.000 y={-590.0 if bad.get("sunk") else 11.200:.3f} z=245.000 yaw=0.0000 surf=10.000']

    def tank(share, epochs, on=False):   # its hull at `share` of the flight: it turns on the spot, 80 deg in all
        a = math.radians(bad.get('turn', 80.0)) * share
        off = (0.5 if bad.get('shoved') and epochs >= 2 else 0.0) + (0.5 * share if bad.get('slid') or on else 0.0)
        return -252.0 - 1.05 * math.sin(a) + off, 245.0 + 1.05 * (1.0 - math.cos(a)), a
    epoch, org, n = 0, 0.0, 1
    for k in range(int(dist / 100) + 1):
        s = k * 100.0
        x = -252.0 + s
        if shift and x - org > shift:
            epoch += 2 if bad.get('epoch') and epoch == 1 else 1
            was, org = org, float(int((x - org) / 1024) * 1024) + org
            hit = epoch == 2
            rows.append(f'[12:01:00.000] SWORIGIN epoch={epoch} from=({was:.0f},0) to=({org:.0f},0) player=({x:.4f},40.0000,225.0000) '
                        f'now=({x + (0.1 if bad.get("jump") and hit else 0.0):.4f},40.0000,225.0000) ray=10.0100 '
                        f'ray_now={"nan" if bad.get("no_ground") and hit else "10.2100" if bad.get("ground") and hit else "10.0100"} blocks=20 parked=5 '
                        f'objects=60 rounds=2 kept=1 out={3 if bad.get("out") and hit else 0} us=900 ms={80.0 if bad.get("slow") and hit else 6.0} '
                        f'late={1 if bad.get("late") and hit else 0}')
            if hit:
                rows.append(f'[12:01:00.010] STREAMWORLD laid now: block ({int(x // 1024) + (8 if bad.get("astray") else 0)},0) under the player in slot 9, 16.0 ms (built here)')
        put = x + (30.0 if bad.get('aside') and k == 9 else 0.0)
        pool = 0 if bad.get('hole') and k == 7 or bad.get('roof') and k == 5 else 1
        ray = 'nan' if bad.get('hole') and k == 7 else 10.2 if bad.get('off') and k == 11 else 60.0 if bad.get('roof') and k == 5 else 10.01
        rows.append(f'[12:01:00.000] SWLINE t={k * 0.25:.2f} s={s:.1f} x={x:.3f} y=40.000 z=225.000 put_x={put:.3f} put_z=225.000 lx={x - org:.1f} '
                    f'lz=225.0 epoch={epoch} ray={ray} surf=10.0000 pool={pool} live=60 ms={9.0 if bad.get("tick") else 1.5} tick_ms=17 commit=8000.0 ' + 'left_x={:.3f} left_z={:.3f} left_yaw={:.4f}'.format(*((math.nan,) * 3 if bad.get('unseen') and k == 3 else tank(s / dist, epoch))))
        n += 1
    if not bad.get('air'):
        rows.append(f'[12:03:00.000] SWLINE landed ground={0 if bad.get("fell") else 1} x=0.000 z=0.000 y={-400.0 if bad.get("fell") else 10.02} surf=10.0000')
    x, z, a = tank(1.0, epoch, bad.get('tank'))
    rows.append(f'[12:03:00.000] SWLINE tank there={0 if bad.get("no_tank") else 1} x={x:.3f} y={12.0 if bad.get("lifted") else 13.21} z={z:.3f} yaw={a:.4f} surf=12.000')
    if bad.get('cut'):
        return rows[:len(rows) // 2] + ['[12:03:00.000] SWRUN stop: straight: the player is gone or aboard something']
    return [*rows, f'[12:03:00.000] SWRUN straight done flown={dist * (0.5 if bad.get("short") else 1.0):.0f} shifts={epoch} epoch={epoch} samples={n}']


why, notes = ba.straight(straight(), 50000.0, ba.LEAST_SHIFTS)
check(why == [] and notes, f'50 km in one line with the origin moving passes: {why}')
for name in ('half', 'epoch', 'jump', 'no_ground', 'ground', 'out', 'slow', 'late', 'aside', 'hole', 'off', 'tick', 'air', 'fell', 'no_tank', 'tank', 'slid', 'shoved', 'lifted', 'unseen',
             'cut', 'short', 'sunk', 'astray'):
    why, _ = ba.straight(straight(**{name: 20580.0 if name == 'half' else True}), 50000.0, ba.LEAST_SHIFTS)
    check(bool(why), f'{name}: {why[:1]}')
    check(len(why) == 1 or name in ('cut', 'half', 'fell', 'epoch', 'shoved', 'sunk'), f'{name}: said once ({why})')
check(any('moved 0 times' in w for w in ba.straight(straight(shift=0.0), 50000.0, ba.LEAST_SHIFTS)[0]), 'the origin never moved')
check(bool(ba.straight(straight(roof=True), 50000.0, ba.LEAST_SHIFTS)[0]), 'open ground has no roofs')
why, notes = ba.straight(straight(), 50000.0, ba.LEAST_SHIFTS)
check(any('its body 1.350 m from where it was' in n for n in notes), 'its hull 1.35 m off by an 80 deg turn on the spot is no fault (the run of 2026-12-22: 1.44 m)')
check(any('move 2 of the origin moved the tank left at the start 0.5' in w for w in ba.straight(straight(shoved=True), 50000.0, ba.LEAST_SHIFTS)[0]),
      'a move of the origin that puts the tank 0.5 m off is told by its number')
SHORT = {'dist': 3000.0, 'shift': 0.0, 'half': 20580.0}
check(ba.straight(straight(**SHORT), 3000.0, 0)[0] == [], 'a place: 3 km, no move, landed')
check(ba.straight(straight(roof=True, **SHORT), 3000.0, 0)[0] == [], 'a place: a roof under the flight')
check(bool(ba.straight(straight(hole=True, **SHORT), 3000.0, 0)[0]), 'a place: a hole under the flight')
check(bool(ba.straight(straight(dist=3000.0, shift=1024.0, half=20580.0), 3000.0, 0)[0]), 'a place\'s origin that moved')
check(bool(ba.straight([], 50000.0, 4)[0]) and bool(ba.straight(['x SWRUN refused: a run is going'], 50000.0, 4)[0]), 'nothing flown')

WIN = ['1 SWRUN request queued: win', '2 SWWIN armed', *(x for n, foes in enumerate((38, 32, 22, 27), 1) for x in (f'[09:0{n}:00.000] SWWIN wave={n} foes={foes} hp=9000 allies=9', f'[09:0{n}:20.000] SWWIN hit wave={n} foes={foes} of {foes}')),
       '4 SWRUN stop: the scene ended during the run']
CLEAR = ['1 CYCLE armed: x', '2 CYCLE result=1 CLEAR']
check(ba.win(WIN, CLEAR, 'sakae')[0] == [], 'won')
check(bool(ba.win(WIN, CLEAR[:1], 'sakae')[0]), 'never ended')
check(bool(ba.win(WIN, ['2 CYCLE result=2 ABORT'], 'sakae')[0]) and bool(ba.win(WIN, ['2 CYCLE result=0 NON_CLEAR'], 'sakae')[0]), 'ended, not won')
check(bool(ba.win([WIN[0], *WIN[2:]], CLEAR, 'sakae')[0]) and bool(ba.win(WIN[:6], CLEAR, 'sakae')[0]), 'never armed; two waves')
check(bool(ba.win([*WIN, '5 SWRUN stop: win: x'], CLEAR, 'sakae')[0]), 'the probe gave up')

def waves_of(*foes):
    return [*WIN[:2], *(f'[23:59:{21 * n - 20:02d}.000] SWWIN wave={n} foes={k} hp=9000 allies=9' if n < 4 else f'[00:00:{21 * n - 80:02d}.000] SWWIN wave={n} foes={k} hp=9000 allies=9'
                         for n, k in enumerate(foes, 1)), WIN[-1]]


# 2026-12-23: 38, 32, 22, 27 were struck; the probe called the first three one wave.
check(bool(ba.win(waves_of(38, 27), CLEAR, 'sakae')[0]), 'the transports\' wave unseen')
check(ba.win(waves_of(38, 32, 22, 2, 27), CLEAR, 'sakae')[0] == [] and bool(ba.win(waves_of(38, 32, 22, 3, 27), CLEAR, 'sakae')[0]) and
      bool(ba.win(waves_of(38, 32, 1, 22, 27), CLEAR, 'sakae')[0]), 'what the two transports dropped as they fell is no wave missing; nobody else drops')
# Run 7 of 2026-12-23 (bigworld_run.log 14629-15472): 32 came and 8 of them were struck at once as the first wave's, in whose memory they
# were made; the transports' 22 grew by 2, 1 and 1. As the probe said it then: not the script's; as it says the same battle now: right.
RUN7 = [r for r in """[09:09:02.735] SWWIN armed
[09:09:02.735] SWWIN wave=1 foes=39 hp=19665 allies=14
[09:09:22.750] SWWIN hit wave=1 foes=39 of 39
[09:09:23.742] SWWIN hit wave=1 foes=8 of 32
[09:09:24.743] SWWIN wave=2 foes=24 hp=11322 allies=14
[09:09:44.797] SWWIN hit wave=2 foes=24 of 24
[09:09:45.798] SWWIN wave=3 foes=22 hp=9190 allies=14
[09:10:05.835] SWWIN hit wave=3 foes=26 of 26
[09:10:06.833] SWWIN wave=4 foes=27 hp=11165 allies=14
[09:10:26.871] SWWIN hit wave=4 foes=27 of 27""".splitlines()]
check(any('[39, 24, 22, 27]' in w for w in ba.win(RUN7, CLEAR, 'sakae')[0]), 'run 7 as it was said: a wave of 24')


def told(*rows):
    """As (wave, how many, landed on it or not[, s since the transports' wave was seen])."""
    return ['1 SWWIN armed', *(f'[09:{10 + int(s[0] if s else 0) // 60:02d}:{(s[0] if s else 0) % 60:06.3f}] SWWIN {"landed " if on else ""}wave={n} foes={k} hp=1.0 allies=14'
                               for n, k, on, *s in rows)]


DROPS = ((1, 39, 0), (2, 32, 0), (3, 22, 0), (3, 2, 1, 2.0), (3, 1, 1, 13.0), (3, 1, 1, 15.0), (4, 27, 0, 21.0))
check(ba.win(told(*DROPS), CLEAR, 'sakae')[0] == [] and '4 more landed' in ba.win(told(*DROPS), CLEAR, 'sakae')[1][0], 'run 7 told right: the drops apart from the wave')
check(all(ba.win(told(*r), CLEAR, 'sakae')[0] for r in (
    (*DROPS[:2], (2, 1, 1), *DROPS[2:]), (*DROPS, (4, 1, 1)), (*DROPS[:3], (3, 3, 1), DROPS[-1]), ((1, 39, 0), (2, 24, 0), (2, 8, 1), *DROPS[2:]))),
      'landed on another wave, more at a time than there are transports, a wave made up of two arrivals')
# No more in all than the generators had time for: the first at once, then one every 12 s of one and every 14 s of the other.
LAST = DROPS[-1]
check(all(ba.win(told(*DROPS[:3], *r, LAST), CLEAR, 'sakae')[0] for r in (
    [(3, 2, 1, float(s)) for s in range(1, 20)], [(3, 2, 1, 2.0), (3, 2, 1, 4.0)], [(3, 2, 1, 2.0), (3, 1, 1, 13.0), (3, 2, 1, 15.0)],
    [(n, 2, 0, float(n)) for n in range(4, 12)])), 'landings and small waves without end, the second and the fifth too early')
check(ba.win(told(*DROPS[:3], *[(3, 2, 1, 14.0 * n) for n in range(6)], (4, 27, 0, 80.0)), CLEAR, 'sakae')[0] == [], 'a whole round of both')
check(bool(ba.win(told(*DROPS[:3], *[(3, 2, 1, 14.0 * n) for n in range(7)], (4, 27, 0, 90.0)), CLEAR, 'sakae')[0]), 'the next round before its wait')
check(bool(ba.win(told((1, 27, 0), (1, 12, 1), (1, 12, 1), *DROPS[1:]), CLEAR, 'sakae')[0]) and bool(ba.win(told((1, 39, 0), (1, 12, 1), *DROPS[1:]), CLEAR, 'sakae')[0]),
      'site a\'s flying ones twice')
check(ba.win(told((1, 30, 0), (1, 12, 1), *DROPS[1:]), CLEAR, 'sakae')[0] == [] and bool(ba.win(told((1, 30, 0), (1, 11, 1), *DROPS[1:]), CLEAR, 'sakae')[0]),
      'site a\'s flying ones come while it is watched')
check(all(ba.win(waves_of(*w), CLEAR, 'sakae')[0] for w in ((30, 12, 32, 27), (38, 32, 22, 23), (38, 32, 20, 27), (38, 22, 32, 27))),
      'four waves, one of them not the script\'s: no transports, no leaders, the wrong order')
check(ba.win([*WIN, '5 MAPPACK scene over: closed=6 still_open=4 of 32 slots'], CLEAR, 'sakae')[0] != [], 'packs still open when it was over')
check(ba.win([*WIN, '5 MAPPACK scene over: closed=9 still_open=1 of 32 slots', '5 MAPPACK scene over: closed=1 still_open=0 of 32 slots',
              '6 MAPPACK request name=X opening'], CLEAR, 'sakae')[0] == [], 'the last one closed by the scene\'s next release')

def fit(kind, half, top):
    return f'1 BIGWORLD world filter=1 events=1 modifiers=3 layers=32 half={half} top={top} kind={kind} want={half} want_top={top} ini=0'


# The rows of tests/world_fit_analyze_test.py's far corners.
OUTER = {k: [f'1 SWPTEST outer spot={i} x={a} z={a} made=3 ray=10.00 want_ray=10.00 rest=0.500 want_rest=0.500 passed=77.0 other=1 own=0 forced=1 fixed=3.00 '
             f'wall=17 wrong=none layers={",".join(f"{n}:3.0:17" for n in range(32) if 17 in ba.world_fit.table()[n])}' for i, a in enumerate((at, -at))]
         for k, at in (('stream', 65000), ('place', 20000))}
PLACE = [r.replace('PRAGUE', 'SAKAE').replace('prague', 'sakae') for r in
         ["1 STREAMWORLD place AF_PLACE_PRAGUE: the script's PreloadMap is given app:/Map/AF_STREAM_RANGE.mac",
          "1 STREAMWORLD place AF_PLACE_PRAGUE: the script's Map is given app:/Map/AF_STREAM_RANGE.mac",
          '1 STREAMWORLD map AF_PLACE_PRAGUE: x.STREAM, 100 blocks (25 in the ring), a real place on site prague', '1 BIGWORLD standing half=20580 top=32768 kind=place want=20580 want_top=32768 ini=0 resized=0 why=none bodies=0', fit('place', 20580, 32768),
          "1 STREAMWORLD place AF_PLACE_PRAGUE: its base map's own plants are left out",
          '1 STREAMWORLD place prague: site prague\'s heights and cover read in 25 ms', "1 STREAMWORLD live on AF_PLACE_PRAGUE: the player's block (0,0) laid",
          '1 STREAMWORLD start: x=12.0 z=-12.0 y=200.700 surf=200.600 units=43 sunk=0 lowest=-0.1',
          *(f'1 STREAMWORLD far tile {n}: corner (-8,-8), 32 m cells, built in 8.0 ms' for n in range(5)),
          '1 SWPROP place AF_PLACE_PRAGUE: 93 files, 120.4 MB checked in 400 ms',
          '1 SWPROP table AF_PLACE_PRAGUE templates=690 buckets=30 props=3533 fars=670 (on=1 near=500 tick_us=800)',
          '1 SWPROP ready block=(0,0) props=90 singles=90 fars=20 skipped=0 failed=0 ms=40']]
FIGHT = '2 SWBATTLE complete=1 players=1 blocks=9 player=({0},{0}) allies={1} hp=900.0 enemies={2} hp=5000.0'
BATTLE = ['2 SWRUN request queued: away', *(f'2 STREAMWORLD navigation ({s} agents): app:/Map/AF_PLACE_SAKAE' for s in ('small', 'big')),
          FIGHT.format(0, 13, 30), '2 SWBATTLE departure to (1.0,3.0,1.0)', FIGHT.format(9, 13, 30), '2 SWBATTLE return to (0.0,3.0,0.0)',
          '2 SWPROP return away_ms=30000 d=6669 near=1340 missing=1340 missing_ms=750 bodies_ms=766 close=38 close_ms=50 whole=1', '2 SWBATTLE nudge moved=1.21 ms=2010 walked=118 ticks=120 ground=117 flags=00000000 at=(1.0,2.0,3.0)',
          '2 SWPROP summary blocks leasing=0 obstacles_owed=0 ai_behind_ms=83',
          '2 SWBATTLE quick out to (1.0,3.0,1.0)', '2 SWBATTLE quick back to (0.0,3.0,0.0)',
          '2 SWPROP return away_ms=1010 d=6669 near=1340 missing=3 missing_ms=60 bodies_ms=76 whole=1 held=0 held_ms=0', FIGHT.format(0, 12, 21), '2 SWBATTLE over']

ROOM_CASES = {'soldier': (1, 40), 'tank': (1, 50), 'foot': (1, 33), 'aboard': (0, 45016), 'bug': (1, 50)}


def room(done=True, **bad):
    """`probe swprops room=1` gone through; `bad`: a case's own rows changed by (what, for what)."""
    rows = ['2 SWROOM request queued', '2 SWROOM start cases=5']
    for i, (name, (out, ms)) in enumerate(ROOM_CASES.items()):
        mine = [f'2 SWROOM begin case={name} id={i} at=(1.0,2.0,3.0)',
                f'2 SWPROP out id={i} for=unit from=(1.0,2.0,3.0) to=(9.0,2.0,3.0)' if out else
                f'2 SWPROP waits id={i} block=(0,0) for=player at=(1.0,3.0)',
                *([] if out else [f'2 SWROOM left case={name} id={i} ms=45016 to=(9.0,2.0,3.0)', f'2 SWPROP out id={i} for=unit from=(1.0,2.0,3.0) to=(9.0,2.0,3.0)']),
                *([f'2 SWROOM put case={name} id={i} clear=1 over_ground=0.10 radius=2.00 at=(9.0,2.0,3.0)'] if name in ('soldier', 'bug') else []),
                f'2 SWROOM case={name} ok=1 id={i} placed=1 ms={ms} out={out} inside=0 left_ticks={-1 if out else 2} moved=8.0 over_ground=0.02']
        rows += [x.replace(*bad[name]) for x in mine] if name in bad else mine
    return [*rows, '2 SWROOM done cases=5 ok=5'] if done else rows


def props_and_track(**bad):
    """One run of the track with the props' probe in it: the props' rows before the track's end, the laps' memory the track's own."""
    laps = [r for r in PROPS['good']() if 'SWMEM' in r]
    props = [r for r in PROPS['good']()[1:] if 'SWMEM' not in r and 'SWRUN' not in r and 'SWPROP table' not in r]
    track = TRACK['run'](tow=1, **bad)
    first = next(i for i, r in enumerate(track) if 'phase=lap n=1 ' in r)
    head = [r for r in track if 'phase=lap' not in r and 'phase=flown' not in r]
    return head[:first] + laps + head[first:-1] + props + head[-1:]


# Run 14 of 2026-12-23: the racetrack FAILed on one sample without a camera, and neither the stage's rows nor the json said so.
def blind_place():
    rows = PLACE + props_and_track() + OUTER['place']
    at = [i for i, r in enumerate(rows) if 'SWPROBE ' in r][20]
    rows[at] = re.sub(r' cam=\S+', ' cam=nan', rows[at])
    return rows


GOOD_OBJECTS = OBJECTS['run']()
at = next(i for i, r in enumerate(GOOD_OBJECTS) if ' verdict ' in r)
GOOD_OBJECTS[1] += ' pack=EDF6BLDPK_SAMPLE cycles=20'
GOOD_OBJECTS[at:at] = ['[12:01:42.000] SWOBJ tag=settle stable=1 waited_ms=42000 samples=43 span_priv=1.2 span_heap=0.4 ws=1890.0 priv=2100.0 heap=1698.0',
                       *(f'[12:02:00.000] SWOBJ tag=cycle i={i} t_ms={i * 9000} built=4 placed=4 expired=4 closed=1 dtor=1 opened=1 '
                       f'priv_before=2100.0 priv_after=2100.0 heap_before=1700.3 heap_after=1699.8' for i in range(1, 21))]


def launch(**bad):
    """(the launch's rows, its stages): `bad` maps a stage to the rows it has instead, or None: never begun."""
    parts = {'objects': GOOD_OBJECTS, 'track': TRACK['run'](tow=1) + OUTER['stream'], 'straight': straight(), 'shift': SHIFT['run']('ABC', n=2),
             'swap': ['1 STREAMWORLD map IG_HEIGEN601: no IG_HEIGEN601.STREAM: not streamed', fit('stock', 3000, 3000)],
             'place': PLACE + props_and_track() + OUTER['place'], 'landing': straight(**SHORT), 'room': room(), 'battle': PLACE + BATTLE, 'win': WIN, **bad}
    rows, stages = ['0 BIGWORLD x', fit('stream', 65636, 32768)], {}
    for name in ba.STAGES:
        part = parts[name]
        if part is None:
            continue
        stages[name] = {'rows': [len(rows), len(rows) + len(part)], 'why': None, 'place': 'sakae', 'dist': {'track': 1000.0, 'place': 1000.0}.get(name, None) or
                        {'straight': 50000.0, 'landing': 3000.0}.get(name)}
        rows += part
    stages.get('objects', {})['shots'] = True
    stages.get('win', {}).update(pilot=CLEAR, place='sakae')
    return rows, stages


# A building's place with somebody in it as it comes up (bigworld_analyze.room): each case the other way round fails, and says which.
check(ba.room(room())[0] == [], f'who stood in a building\'s place: {ba.room(room())[0]}')
for name, change in {'soldier': ('inside=0', 'inside=1'), 'tank': ('out=1 inside=0', 'out=0 inside=1'), 'foot': ('over_ground=0.02', 'over_ground=-9.00'), 'bug': ('placed=1', 'placed=0'),
                     'aboard': ('left_ticks=2', 'left_ticks=9')}.items():
    why = ba.room(room(**{name: change}))[0]
    check(len(why) == 1 and why[0].startswith(name + ': '), f'{name} with {change[1]}: {why}')
check(ba.room(room(bug=('SWPROP out id=4 ', 'SWPROP none ')))[0] != [], 'the building\'s own rows have to say so too')
check(ba.room(room(aboard=('for=player', 'for=unit')))[0] != [] and ba.room(room(aboard=('SWROOM left', 'SWROOM went')))[0] != [], 'put out while the player sat there')
# Run 23 of 2026-12-24 (Prague), its rows as they were: the tank swallowed, the player read where they had been, the one aboard waited for for ever.
RUN23 = {'tank': '[08:06:51.659] SWROOM case=tank ok=1 id=1 placed=1 ms=10016 out=0 inside=1 moved=0.1 over_ground=0.13',
         'foot': '[08:06:54.777] SWROOM case=foot ok=1 id=2 placed=1 ms=16 out=1 inside=0 moved=0.0 over_ground=0.10',
         'aboard': '[08:07:44.926] SWROOM case=aboard ok=0 id=3 placed=0 ms=45031 out=1 inside=1 moved=0.0 over_ground=0.14'}
for name, row in RUN23.items():
    why = ba.room([row if f'SWROOM case={name} ' in x else x for x in room()])[0]
    check(any(w.startswith(name + ': ') for w in why), f'run 23, {name}: {why}')
# Run 24 of 2026-12-24 (Sakae): the tank never moved, nothing said why, and the probe stopped at the fourth with the ant never tried.
RUN24 = '[09:11:07.100] SWROOM case=tank ok=0 id=1 placed=0 ms=5016 out=0 inside=1 left_ticks=-1 moved=0.0 over_ground=0.13'
stopped = [RUN24 if 'SWROOM case=tank ' in x else x for x in room(done=False) if 'case=aboard' not in x and 'case=bug' not in x and 'id=3' not in x and 'id=4' not in x]
why = ba.room([*stopped, "[09:12:00.000] SWROOM stop: the player's tank could not be put beside the building"])[0]
check(all(any(w.startswith(n + ': ') for w in why) for n in ('tank', 'aboard', 'bug')) and any('SWROOM stop' in w for w in why), f'run 24: {why}')
STAY = '2 SWPROP stay id=1 for=vehicle at=(1.0,2.0,3.0) why=no way out within 128 m'
why = ba.room([STAY, *(RUN24 if 'SWROOM case=tank ' in x else x for x in room())])[0]
check(any(w.startswith('tank: ') and 'no way out within 128 m' in w for w in why), f'why it stayed is told: {why}')
failed = [x for x in room() if 'id=3' not in x]
failed.insert(-6, '2 SWROOM case=aboard ok=0 id=3 step=4 why=none of its bodies is in the world')
why = ba.room(failed)[0]
check(len(why) == 1 and why[0] == 'aboard: not gone through (step 4): none of its bodies is in the world', f'one not gone through, the next one was: {why}')
alone = ['2 SWROOM request queued', '2 SWROOM start cases=1', *(x for x in room() if 'id=1' in x), '2 SWROOM done cases=1 ok=1']
check(ba.room(alone, ('tank',))[0] == [] and ba._judge('tank', alone, {})[0] == [] and len(ba.room(alone)[0]) == 4, 'the tank alone: its own stage')
check(ba._judge('tank', [RUN24 if 'SWROOM case=tank ' in x else x for x in alone], {})[0] != [], 'and red when it stays')
# Run 25 of 2026-12-24: the ant put 0.6 m off the wall, its 2 m ball in it; pushed off it and up it (Sakae), and to a place in the building (Prague).
RUN25 = {'sakae': '[10:01:40.748] SWROOM case=bug ok=1 id=4 placed=1 ms=31 out=1 inside=0 left_ticks=-1 moved=16.2 over_ground=1.69',
         'prague': '[10:10:43.881] SWROOM case=bug ok=0 id=4 placed=1 ms=31 out=1 inside=1 left_ticks=-1 moved=8.8 over_ground=1.49'}
for place, row in RUN25.items():
    ran = [row if 'SWROOM case=bug ' in x else x for x in room()]
    check(len(ba.room([x for x in ran if 'SWROOM put case=bug' not in x])[0]) == 1, f'run 25, {place}: nothing said of where it was put')
    why = ba.room([x.replace('clear=1', 'clear=0') if 'case=bug' in x else x for x in ran])[0]
    check(len(why) == 1 and why[0].startswith('bug: '), f'run 25, {place}, put in the wall: {why}')
    check((ba.room(ran)[0] == []) == (place == 'sakae'), f'{place}: put clear and up the next wall by itself is no failure, inside the building is')
for bad in ('clear=0', 'over_ground=2.10', 'over_ground=nan'):
    was = 'clear=1' if 'clear' in bad else 'over_ground=0.10'
    check(ba.room(room(bug=(was, bad)))[0] != [] and ba.room(room(soldier=(was, bad)))[0] != [], f'put with {bad}: no pass')
mine = ['2 SWROOM request queued', '2 SWROOM start cases=1', *(x for x in room() if 'id=4' in x), '2 SWROOM done cases=1 ok=1']
check(ba._judge('bug', mine, {})[0] == [] and ba._judge('bug', alone, {})[0] != [], 'the ant alone: its own stage')
check(ba.room(room(foot=('over_ground=0.02', 'over_ground=nan')))[0] != [], 'nobody seen on the ground, no pass')
check(ba.room(room(done=False))[0] != [] and len(ba.room(['2 SWROOM request queued', '2 SWROOM stop: a session is on'])[0]) == 7, 'not gone through, no pass')

# Where a map's player begins. Rows of run 19 of 2026-12-22 (the ground at -600 is the pool's parked slot 87) and what the plugin says since.
LIVE19 = "[23:24:40.183] STREAMWORLD live on AF_STREAM_RANGE: the player's block (-1,0) laid in 12.4 ms under (-252.0, 225.0), origin y -0.100"
BEGAN = '[23:24:41.190] STREAMWORLD start: x=-252.0 z=225.0 y={} surf=0.724 units={} sunk={} lowest={}'
GOOD = BEGAN.format('0.824', 14, 0, '-0.1')
check(ba.starts([LIVE19, GOOD]) == [] and ba.starts([]) == [], 'the player and the units began on the ground')
check(any('-599.9' in w for w in ba.starts([LIVE19, BEGAN.format('-599.900', 14, 0, '-0.1')])), 'the player began under the world')
check(any('3 of 14 units' in w for w in ba.starts([LIVE19, BEGAN.format('0.824', 14, 3, '-600.7')])), 'units began under the world')
check(bool(ba.starts([LIVE19, BEGAN.format('nan', 14, 0, '0.0')])), 'no height, no pass')
rows, stages = launch(battle=[r.replace('sunk=0', 'sunk=2') for r in PLACE] + BATTLE)
check(not ba.judge(rows, stages)[1] and any('FAIL start: ' in x for x in ba.judge(rows, stages)[0]), 'units under the world fail the run')
check(len(ba.starts([LIVE19, LIVE19, GOOD])) == 1 and len(ba.starts([LIVE19, GOOD, LIVE19])) == 1, 'every map says it')


def failed(lines):
    return [m[1] for m in (re.match(r'FAIL (\w+)$', x) for x in lines) if m]


rows, stages = launch()
lines, ok = ba.judge(rows, stages)
check(ok and [x for x in lines if x.startswith('PASS ')] == [f'PASS {n}' for n in ba.STAGES], 'every stage passes')
if not ok:
    print('\n'.join(x for x in lines if 'FAIL' in x))

lines, ok = ba.judge(*launch(place=blind_place()))
said = lines[lines.index('FAIL place') + 1:]
check(not ok and said[0].startswith('  FAIL towed: no camera to compare') and ' and in 1 of the ' in said[0], f'the FAIL is followed by its reason: {said[0]}')
check(not any('see the table' in x for x in lines), 'no reason that sends one elsewhere')
check(ba._table((['a table', 'nothing said'], False)) == (['the table did not pass and gives no reason'], ['a table', 'nothing said']) and
      ba._table((['PASS a', 'B    FAIL   why'], False))[0] == ['B    FAIL   why'], 'a table without a reason: said so; one whose rows say it: those')
BROKEN = {'objects': OBJECTS['run'](u3='doubled'), 'track': TRACK['run'](tow=1, hole=True) + OUTER['stream'], 'straight': straight(jump=True),
          'shift': SHIFT['run']('ABC', n=2, h=1.0), 'landing': straight(fell=True, **SHORT), 'battle': PLACE + BATTLE[:-1],
          'win': WIN[:4], 'place': PLACE + props_and_track(hole=True) + OUTER['place'], 'swap': [fit('place', 20580, 32768)],
          'room': room(aboard=('ms=45016 out=0 inside=0', 'ms=10016 out=0 inside=1'))}
for name, part in BROKEN.items():
    lines, ok = ba.judge(*launch(**{name: part}))
    check(not ok and failed(lines) == [name], f'{name} broken: it alone fails ({failed(lines)})')
    lines, ok = ba.judge(*launch(**{name: []}))
    check(not ok and failed(lines) == [name] and any('never got the request' in x for x in lines), f'{name}: no request in its rows')
    lines, ok = ba.judge(*launch(**{name: None}))
    check(not ok and failed(lines) == [name] and any('never begun' in x for x in lines), f'{name} never begun')
    rows, stages = launch()
    stages[name]['why'] = 'not over in 300 s'
    check(failed(ba.judge(rows, stages)[0]) == [name], f'{name} not over in its time')
for what, part in (('a hole', PLACE + props_and_track(hole=True)), ('its load', PLACE[1:] + props_and_track() + OUTER['place']), ('no body at the far corners', PLACE + props_and_track()), ('a soldier through a building', PLACE + [
        r.replace('points=3600 inside=0', 'points=3600 inside=9') for r in props_and_track() + OUTER['place']]),
        ('nothing came back after a recycle', PLACE + [r for r in props_and_track() + OUTER['place'] if 'SWPROP replay' not in r])):
    check(failed(ba.judge(*launch(place=part))[0]) == ['place'], f'place: {what}')
check(failed(ba.judge(*launch(objects=OBJECTS['run']()))[0]) == ['objects'], 'the pack cycles not run: an unknown skipped')
for shots in (None, False):
    rows, stages = launch()
    stages['objects']['shots'] = shots
    check(failed(ba.judge(rows, stages)[0]) == ['objects'], f'the photos {shots}')
rows, stages = launch()
stages['objects']['shots'] = '原版碎块负载预算超额'
lines, ok = ba.judge(rows, stages)
check(not ok and failed(lines) == [] and ba.last_line(lines, ok) == ba.pa.INVALID, f'the photos void: to be run again, no pass: {lines}')
rows, stages = launch()
rows.append('18:38:55.001 CRASH unhandled exception: at EDF.dll+0x1170B7')
check(not ba.judge(rows, stages)[1], 'a crash after the last stage')
rows, stages = launch()
check(not ba.judge([ba.launch_log.LOST + ' x', *rows], stages)[1], 'rows lost: no verdict')
for what, change in (('the filter gone', lambda r: r.replace('filter=1', 'filter=0')), ('a modifier gone', lambda r: r.replace('modifiers=3', 'modifiers=2')),
                     ('built again', lambda r: r.replace('BIGWORLD x', 'BIGWORLD the physics world built again at +-20580 m')),
                     ('not looked at', lambda r: r.replace('BIGWORLD world', 'BIGWORLD other'))):
    rows, stages = launch()
    lines, ok = ba.judge([change(r) for r in rows], stages)
    check(not ok and failed(lines) == (['swap'] if what == 'not looked at' else []) and any(x.startswith('FAIL worlds: ') for x in lines) and ba.last_line(lines, ok) == 'FAIL', f'the worlds: {what}')
rows, stages = launch()
rows[1] = fit('place', 20580, 32768).replace('kind=place', 'kind=stock').replace('20580', '3000').replace('32768', '3000')
lines, ok = ba.judge(rows, stages)
check(not ok and any('no streamed map, then a stock one' in x for x in lines), 'no streamed map before the stock one')
check(not ba.judge(*launch(), ini=8000.0)[1], 'another BigWorld in the run\'s ini than the plugin read')
check(ba.judge(*launch(win=None), ba.STAGES[:-1])[1] and not ba.judge(*launch(win=None))[1], 'only what was asked')
with tempfile.TemporaryDirectory() as d:
    rows, stages = launch()
    log, saved = os.path.join(d, 'a.log'), os.path.join(d, 'a.json')
    with open(log, 'w', encoding='utf-8') as f:
        f.write('\n'.join(rows) + '\n')
    with open(saved, 'w', encoding='utf-8') as f:
        json.dump({'asked': ba.STAGES, 'stages': stages}, f)
    check(ba.main([log, saved]) == 0, 'judged again from what the run kept')

# --- creep: a diagnosis, only when asked for ---
def creep(stock=True, slope=True, cut=0, unmoved=False, **moving):
    """The rows of a creep run on both grounds; `moving`: ground_tank -> does it creep(condition, how many before it of that name)."""
    rows = ['1 SWCREEP request queued']
    for ground in ('streamed', 'stock') if stock else ('streamed',):
        rows += [f'2 SWCREEP ground={ground} player=(-252.0,1.00,225.0)', '2 SWCREEP spot=level at=(-236.0,1.00,225.0) slope=0.10 rough=0.010',
                 '2 SWCREEP spot=slope at=(300.0,9.00,725.0) slope=8.20 rough=0.050' if slope else '2 SWCREEP spot=slope none']
        for i, cond in enumerate(ba.CREEP_ORDER):
            for tank, x in (('level', -236.0), ('slope', 300.0)):
                if tank == 'slope' and not slope:
                    continue
                on = moving.get(f'{ground}_{tank}', lambda c, n: False)(cond, ba.CREEP_ORDER[:i].count(cond))
                away = 0.0 if unmoved else ba.CREEP_AWAY.get(cond, 0.0)
                rows.append(f'3 SWCREEP n={i} cond={cond} tank={tank} off=0x0 away={away:.0f} ticks=360 ms=6000 x={x + away:.4f} y=1.0000 z=1.0000 '
                            f'moved={0.054 if on else 0.0:.5f} rose=0.00000 path={0.3 if on else 0.0:.5f} turned={-2.0 if on else 0.0:.4f} '
                            f'lin=0.04000 ang=0.01000 physics=0.000100 step=-0.000100 awake={360 if on else 5} turret=0 fast=40 spinning=20 blocked=300 input=0 wheels=8..8 gear=0 traction=1.000')
                rows.append(f'3 SWCREEP hinge cond={cond} of={tank} hinge=1 type=2 moving=360/360 off_mean=0.002 off_most=0.003 rate_most=0.0 target=0.1 measured=0.1')
        rows.append('4 SWCREEP done conditions=11')
    return rows[:len(rows) - cut]


def said(ground, **k):
    why, lines = ba.creep(creep(**k))
    return why, next((x for x in lines if x.startswith(f'=> {ground}')), '')


AWAY = lambda c, n: c in ('away', 'further')   # noqa: E731
why, got = said('streamed level')
check(why == [] and 'no creep here' in got, f'nothing creeps: {got}')
why, got = said('streamed level', streamed_level=AWAY)
check(why == [] and 'at rest where it was put' in got and 'the distance' in got, f'the distance alone: {got}')
for switch in ba.CREEP_SWITCHES:
    why, got = said('stock slope', stock_slope=lambda c, n, s=switch: c not in (s, 'all', 'all_rest'))
    check(why == [] and f'STOPPED BY switching off {switch} (' in got and got.count('(') == 1, f'{switch}: {got}')
why, got = said('streamed slope', streamed_slope=lambda c, n: not c.startswith('all'))
check(why == [] and 'all of ours together' in got and 'STOCK' not in got, f'only all together: {got}')
why, got = said('streamed slope', streamed_slope=lambda c, n: not c.endswith('rest'))
check(why == [] and 'STOCK' in got and 'hinges off their targets' in got and '300 of 360' in got, f'the game\'s own, the turret alone: {got}')
why, got = said('streamed slope', streamed_slope=lambda c, n: True)
check(why == [] and 'STOCK' in got and 'speed over 0.01 m/s 40' in got, f'the game\'s own, the hull: {got}')
why, got = said('streamed slope', streamed_slope=lambda c, n: c == 'home' and n == 1)
check(why == [] and 'comes and goes' in got and 'STOPPED' not in got and 'STOCK' not in got, f'one home of four: {got}')
check(said('streamed level', slope=False)[0] == [], 'no slope round the player is no failure')
for what, k in (('no stock ground', {'stock': False}), ('cut short', {'cut': 3}), ('the worlds never moved', {'unmoved': True})):
    check(bool(ba.creep(creep(**k))[0]), f'creep: {what}')
check(bool(ba.creep([*creep(), '5 SWCREEP stop: a tank is gone'])[0]), 'creep: stopped')
rows = ['0 BIGWORLD world filter=1 events=1 modifiers=3 layers=32 half=65636 top=32768 kind=stream want=65636 want_top=32768 ini=0', *creep(streamed_level=AWAY)]
lines, ok = ba.judge(rows, {'creep': {'rows': [0, len(rows)], 'why': None}}, ('creep',))
check(ok and lines[0] == 'PASS creep' and any(x.lstrip().startswith('=> streamed level') for x in lines), 'the creep stage judged')
with open(os.path.join(HERE, '..', 'src', 'creep_probe_logic.h'), encoding='utf-8') as f:
    header = f.read()
table = re.findall(r'\{"(\w+)",[\w|]+,(\w+)\}', header)
metres = {'0': 0.0, **{k: float(v) for k, v in re.findall(r'(kAway|kFurther)=([\d.]+)', header)}}
check([n for n, _ in table] == list(ba.CREEP_ORDER) and all(metres[a] == ba.CREEP_AWAY.get(n, 0.0) for n, a in table), 'the conditions are the plugin\'s')

# --- the run script, no game ---
import bigworld_mission
import bigworld_run as run
import streamworld

for place in bigworld_mission.plans():
    files = run.missions(place)
    if len(files) != 8 or not all(files.values()):
        check(False, f'{place}: four missions of two files')
files = run.missions('sakae')
check(sorted({k.rsplit('/', 1)[0] for k in files}) == [f'MISSION/EDF6/{n}' for n in ('EDF6TR_PVP_HELI', 'EDF6TR_PVP_JET', 'EDF6TR_PVP_TANK', 'EDF6TR_RANGE')], 'in the first four rows')
scripts = [files[f'MISSION/{k}/MISSION.AC'].decode('utf-8-sig') for k in run.ROWS]
check(streamworld.RANGE_PATH in scripts[0] and all(streamworld.place_path('sakae') in s and streamworld.RANGE_PATH not in s for s in scripts[1:3]), 'one on open ground, two on the place')
check('ig_Heigen601' in scripts[3] and streamworld.RANGE_PATH not in scripts[3], 'the fourth on the stock plain')
check('CreateEnemy' not in scripts[0] + scripts[1] + scripts[3] and len(scripts[2]) > len(scripts[1]) * 2, 'the first two empty, the third the place\'s own')
check(run.options(['--stages', 'win,objects'])['stages'] == ('objects', 'win'), 'the stages in their order')
for bad in (['--stages', 'nope'], ['--place', 'nowhere'], ['--what']):
    try:
        run.options(bad)
        check(False, f'{bad} taken')
    except SystemExit:
        check(True, f'{bad} refused')
check(run.options([])['stages'] == ba.STAGES and run.options(['--stages', 'creep'])['stages'] == ('creep',), 'creep only when named')
import streamworld_props_analyze
LAP_M = 10801   # what the place's track is round, as its rows say (s= of SWMEM phase=lap)
check(run.PLACE_M // LAP_M >= streamworld_props_analyze.LEAST_LAPS + 2, 'the place is flown for as many laps as its memory rule wants')
# The game's priority: below normal unless asked, normal then, never above; set on the process itself and read back (a sleeper stands in).
import subprocess
import types

check(not run.options([])['normal'] and run.options(['--normal-priority', '--stages', 'place'])['normal'], 'normal priority only when named')
sleeper = subprocess.Popen([sys.executable, '-c', 'input()'], stdin=subprocess.PIPE, creationflags=0x40)   # started idle: what its starter runs at is no matter
default = run.drive.BELOW_NORMAL
try:
    said = []
    for normal in (False, True):
        run.drive.BELOW_NORMAL = not normal
        said.append(run.drive.set_priority(types.SimpleNamespace(handle=int(sleeper._handle))))
finally:
    run.drive.BELOW_NORMAL = default
    sleeper.kill()
    sleeper.wait()


def job_class() -> int:
    """The priority class a job holds this process at, whatever it asks for (tools/gentle.py's: idle); 0: none. Asked by asking for
    another: only the innermost job can be asked itself, and ctest puts its own round each test."""
    import ctypes
    k = ctypes.windll.kernel32
    k.GetCurrentProcess.restype = ctypes.c_void_p
    me = ctypes.c_void_p(k.GetCurrentProcess())
    was = k.GetPriorityClass(me)
    other = 0x4000 if was == 0x20 else 0x20   # below normal, normal
    k.SetPriorityClass(me, other)
    got = k.GetPriorityClass(me)
    k.SetPriorityClass(me, was)
    return 0 if got == other else got


held = job_class()
want = [run.drive.CLASSES[held]] * 2 if held else ['below normal', 'normal']
check(said == want, f'the class asked for is the class found (the job\'s, {held:#x}, when it holds one): {said}')
check(default and run.drive.run_options(['range', '--normal-priority'])[1]['normal_priority'], 'below normal is the default; drive.py takes the option too')

check(set(run.MISSION_OF) == set(ba.ALL) == set(ba.FIRST) | set(ba.VOXEL_PROBES) and [run.MISSION_OF[s] for s in ba.ALL] == [0, 0, 0, 0, 3, 0, 1, 1, 1, 1, 1, 2, 2, 0, 1, 1], 'every stage has its mission, in order')

# --- a stage that can no longer come to its end ---
import machine_load
import bigworld_watch as bw

NAMES = run.map_names('sakae')
check(NAMES == ('AF_STREAM_RANGE', 'AF_PLACE_SAKAE', 'AF_PLACE_SAKAE', 'IG_HEIGEN601'), f'the missions\' maps {NAMES}')
QUEUED = '[23:42:20.618] SWRUN request queued: away'
HUD = '[23:42:20.834] PERFHUD frames=54 steps=25 calls 25/25/25/25/25/54/0'
MAP = '[23:27:32.285] STREAMWORLD map AF_PLACE_SAKAE: x.STREAM, 100 blocks (25 in the ring), a real place on site sakae'
LIVE = '[23:28:13.153] STREAMWORLD live on AF_PLACE_SAKAE: the player\'s block (-1,0) laid in 29.8 ms'


def given_up(stage: str, at, seconds: int, name: str = 'AF_PLACE_SAKAE', streamed: bool = True):  # noqa: ANN001, ANN201
    """(when, Stuck) of a stage whose rows t s in are at(t), else None after `seconds`; the log itself grows by a row a second."""
    watch, noise = bw.Watch(stage, name, streamed, ba.FIRST[stage]), []
    for t in range(seconds):
        noise.append(HUD)
        rows = at(t)
        got = watch.look([*rows, *noise], rows, float(t))
        if got:
            return t, got
    return None


got = given_up('battle', lambda t: [QUEUED], 400)     # 2026-12-22: the mission's script did not compile
check(got is not None and got[0] == 31 and got[1].rest == 'mission' and 'its map never came' in got[1].why, f'no map after 30 s: {got}')
got = given_up('battle', lambda t: [QUEUED, MAP], 400)
check(got is not None and got[0] == 181 and got[1].rest == 'mission' and 'did not go live' in got[1].why, f'a map that does not go live: {got}')
got = given_up('battle', lambda t: [QUEUED, MAP, '[23:28:00.000] STREAMWORLD refused: AF_PLACE_SAKAE: its heights were not read within 30 s'], 400)
check(got is not None and got[0] == 0 and got[1].rest == 'mission' and 'heights were not read' in got[1].why, f'a refused ground: {got}')
got = given_up('win', lambda t: [MAP, LIVE], 400)
check(got is not None and got[0] == 31 and got[1].rest == '' and 'never got the probe' in got[1].why, f'a probe that never came: {got}')
swwin = '[00:00:01.000] SWWIN wave=1 foes=30 hp=100 allies=20'
got = given_up('win', lambda t: [MAP, LIVE, QUEUED, *[swwin] * min(t, 100)], 1200)
check(got is not None and got[0] == 221 and 'wrote nothing for 120 s' in got[1].why and swwin in got[1].why, f'a fight that stands still: {got}')
check(given_up('win', lambda t: [MAP, LIVE, QUEUED, *[swwin] * (t // 45)], 1200) is None, 'a fight with a wave every 45 s goes on')
props = '[23:30:00.000] SWPROP ready block=(1,0) ms=900'
got = given_up('place', lambda t: [MAP, LIVE, QUEUED, *[props] * t], 1200)
check(got is not None and got[0] == 241, f'the props\' own rows are not the probe\'s: {got}')
# the longest there was in a good run: live 45 s after the start, then 181 s until the memory has settled
settle = '[23:32:00.000] SWMEM phase=hold secs=180.00 commit=8692.0 settled=0'
check(given_up('place', lambda t: [QUEUED, MAP, *([LIVE] if t >= 45 else []), *[settle] * (t // 181)], 900) is None, 'slow, but going on')
STOCK = '[23:25:28.185] STREAMWORLD map IG_HEIGEN601: no IG_HEIGEN601.STREAM: not streamed'
CREEP = '[23:25:29.000] SWCREEP request queued'
check(given_up('creep', lambda t: [STOCK, CREEP], 100, 'IG_HEIGEN601', False) is None, 'the stock plain does not go live')
got = given_up('creep', lambda t: [MAP, CREEP], 100, 'IG_HEIGEN601', False)
check(got is not None and got[1].rest == 'mission' and 'AF_PLACE_SAKAE' in got[1].why, f'another map than the mission\'s: {got}')
watch = bw.Watch('win', NAMES[2], True, ba.FIRST['win'])
stood = [watch.look([MAP, LIVE, QUEUED, swwin], [QUEUED, swwin], float(t)) for t in (0, 119, 121)]
check(stood[:2] == [None, None] and stood[2] is not None and stood[2].rest == 'game', f'a log that stands still: {stood}')


class Played(run.Stages):
    """The stages against a game that is not there: `ends` stage -> how its probe goes ('' well)."""

    def __init__(self, stages: tuple[str, ...], ends: dict[str, bw.Stuck]) -> None:
        super().__init__('', {'stages': stages, 'place': 'sakae'}, '', {}, '', None, None)
        self.ends, self.asked_for = ends, []

    def rows(self) -> list[str]:
        return []

    def enter(self, mission: int) -> str | None:
        self.mission = mission
        return self.dead.get(mission)

    def ask(self, name: str, first: int) -> str | None:
        self.asked_for.append(name)
        got = self.ends.get(name)
        return self.wait(lambda: got is None, 5.0, lambda: got)


keep, keep_build, kept_in = run.drive.game_pids, run.BUILD, tempfile.TemporaryDirectory()
run.drive.game_pids, run.BUILD = lambda: [1], kept_in.name
try:
    late = Played(('track', 'battle', 'win'), {'battle': bw.Stuck('its map never came', 'mission')})
    late()
    check(late.asked_for == ['track', 'battle'] and late.done['win'] == {'rows': [0, 0], 'skipped': 'its map never came'}, f'win needs the battle\'s map: {late.done}')
    check(late.done['track']['why'] is None and late.done['battle']['why'] == 'its map never came', 'each with its own reason')
    late = Played(('place', 'battle', 'win'), {'place': bw.Stuck('the probe wrote nothing', '')})
    late()
    check(late.asked_for == ['place', 'battle', 'win'], 'a probe that hangs costs its own stage alone')
    late = Played(('place', 'landing', 'win'), {'place': bw.Stuck('stands still', 'game')})
    late()
    check(late.asked_for == ['place'] and all('skipped' in late.done[n] for n in ('landing', 'win')), 'a game that hangs costs the rest')

    class Stopping(Played):
        """Every stage's own request refused while something runs; `probe streamworld stop` ends it (answers) or is never taken."""

        def __init__(self, stages: tuple[str, ...], ends: dict[str, bw.Stuck], answers: bool = True) -> None:
            super().__init__(stages, ends)
            self.log_rows, self.answers = [], answers

        def rows(self) -> list[str]:
            return self.log_rows

    sent = []

    def command(_game, line, _gate) -> None:  # noqa: ANN001
        sent.append(line)
        if stopping.answers:
            stopping.log_rows.append('1 SWRUN stop: asked')

    kept_command, run.drive.command = run.drive.command, command
    stopping = Stopping(('battle', 'win'), {'battle': bw.Stuck('not over in 300 s', '')})
    stopping()
    check(sent == ['probe streamworld stop'] and stopping.asked_for == ['battle', 'win'] and stopping.done['win']['why'] is None, f'what a failed stage left running is stopped before the next: {sent} {stopping.done}')
    sent.clear()
    stopping = Stopping(('battle', 'win'), {})
    stopping()
    check(sent == [], 'nothing to stop after a stage that came to its end')
    stopping = Stopping(('landing', 'battle'), {'landing': bw.Stuck('not over in 300 s', '')})
    stopping()
    check(sent == [], 'nor in another mission')
    fresh = []

    class Entering(Played):
        def enter(self, mission: int) -> str | None:
            if mission != self.mission:
                fresh.append(mission)
            return super().enter(mission)

    Entering(('place', 'landing', 'room', 'battle'), {})()
    Entering(('room', 'battle'), {})()
    check(fresh == [1, 1, 2, 1, 2], f'room begins in its mission anew, once: {fresh}')
    keep_s, run.STOP_S = run.STOP_S, 0.0
    stopping = Stopping(('battle', 'win'), {'battle': bw.Stuck('not over in 300 s', '')}, answers=False)
    stopping()
    check(stopping.asked_for == ['battle'] and 'could not be stopped' in stopping.done['win']['why'], f'one that does not stop: said, not refused stoppingr: {stopping.done["win"]}')
    run.STOP_S, run.drive.command = keep_s, kept_command
finally:
    run.drive.game_pids, run.BUILD = keep, keep_build
    kept_in.cleanup()
machine = late.done['place']['machine']
check(set(machine) == {'before', 'over'} and machine['before']['ram_gb'] > 0 and machine['before']['commit_free_gb'] <= machine['before']['commit_gb'] and machine['before']['top'], f'the machine {machine}')
a = {'at': 0.0, 'ram': (1 << 30, 4 << 30), 'commit': (0, 8 << 30), 'processes': {(0, 0): ('idle', 0.0), (4, 1): ('game', 5.0), (5, 1): ('cl.exe', 1.0), (6, 1): ('gone', 9.0)}}
b = {**a, 'at': 10.0, 'processes': {(0, 0): ('idle', 9.0), (4, 1): ('game', 15.0), (5, 2): ('cl.exe', 3.0), (7, 1): ('cl.exe', 5.0)}}
check(machine_load.between(a, b, 2)['top'] == [['game', 1, 50.0], ['cl.exe', 2, 40.0]], f'who took the processor: {machine_load.between(a, b, 2)}')
lines, ok = ba.judge([], {'win': {'rows': [0, 0], 'skipped': 'its map never came'}}, ('win',))
check(not ok and lines == ['NOT RUN（未跑） win: its map never came'], f'a stage not run is no pass: {lines}')
def loaded(rows):   # a window whose ticks were pushed aside
    return [x.replace('tick_p99_us=900', 'tick_p99_us=8793').replace('worker_frames=200', 'worker_frames=200 tick_cpu_p99_us=700 machine_cpu=61 '
            'machine_cpu_peak=97 commit_free_mb=430 commit_grew_mb=0 others_cpu=55 others_cpu_peak=91 game_grew_mb=0 tick_held_ms=0.0 feet_ms=0.0') for x in rows]


lines, ok = ba.judge(*launch(place=loaded(PLACE + props_and_track() + OUTER['place'])))
check(not ok and f'{ba.pa.INVALID} place' in lines and failed(lines) == [] and ba.last_line(lines, ok) == ba.pa.INVALID, f'times of an overloaded machine: to be run again {lines}')
lines, ok = ba.judge(*launch(place=loaded(PLACE + props_and_track() + OUTER['place']), win=WIN[:4]))
check(not ok and failed(lines) == ['win'] and ba.last_line(lines, ok) == 'FAIL', 'beside a failure the run failed')
lines, ok = ba.judge(*launch(place=loaded(PLACE + props_and_track(hole=True) + OUTER['place'])))
check(failed(lines) == ['place'], 'and one that fails otherwise too is a failure')
rows, stages = launch()
for what, end in (('unsaid', False), ('said', True)):
    more = ['3 STREAMWORLD map AF_PLACE_SAKAE: x.MAC', '3 MAPPACK request name=X opening', *(['4 MAPPACK game over: asked_in_scene=1 open=1'] if end else [])]
    lines, ok = ba.judge([*rows, *more], stages)
    check(ok == end and any('map packs asked for' in x for x in lines) != end, f'a scene\'s packs asked for, its end {what}: {[x for x in lines if "FAIL" in x]}')
OWN = {'before': machine_load.between(a, b, 2), 'over': machine_load.between(a, b, 2)}
for text, says in (('SWRUN stop: a tick p99 9.1 ms > 4.0', True), ('SWRUN stop: the player is gone', False)):
    lines, ok = ba.judge([QUEUED, 'x ' + text], {'straight': {'rows': [0, 2], 'why': None, 'machine': OWN, 'secs': 12.0}}, ('straight',))
    check(not ok and any('the machine over the stage' in x and 'cl.exe x2 40.0%' in x for x in lines) == says, f'{text}: the machine {"said" if says else "not said"}: {lines}')
    check('seconds each stage took (12 in all): straight 12' in lines, 'the times')

print(f'bigworld_analyze: {checks} checks, {len(failures)} failed')
sys.exit(1 if failures else 0)
