"""tests/autopilot/world_fit.py on made-up rows and on what the seventh big world run wrote (2026-12-23: the worlds built again
by 0x11AD340, every layer's ray met every wall). python tests/world_fit_analyze_test.py"""
import sys

import world_fit as wf

failures = []


def check(ok, what):
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


meets = wf.table()
check(len(meets) == 32 and all((a in meets[b]) == (b in meets[a]) for a in range(32) for b in range(32)), 'the table is the same both ways')
check(meets[0] == frozenset(range(32)) and meets[15] == {0, 1, 2, 3, 6, 7, 8, 9, 10, 12, 13, 21, 22, 24, 27, 28}, 'a house\'s row, and the layer that meets all')
check({1, 2, 3, 4, 6, 7, 8, 9, 10, 12, 21, 22, 24, 28} <= meets[17] and 20 not in meets[24], 'whatever moves meets the ground; debris passes a tree')

STANDING = '[08:56:14.100] BIGWORLD standing half=20580 top=32768 want=20580 resized=1: a streamed place'
WORLD = '[08:56:33.400] BIGWORLD world filter=1 events=1 modifiers=3 layers=32 half=20580 top=32768'
check(wf.worlds([STANDING, WORLD]) == [] and wf.worlds([WORLD]) == [], 'whole worlds, on a streamed map and on any other')
for key, was, now in (('the filter', 'filter=1', 'filter=0'), ('the event', 'events=1', 'events=0'), ('a modifier', 'modifiers=3', 'modifiers=2'),
                      ('the table', 'layers=32', 'layers=31'), ('nothing readable', 'filter=1', 'filter=-1')):
    check(len(wf.worlds([STANDING, WORLD.replace(was, now)])) == 1, f'{key} lost')
check(len(wf.worlds([STANDING])) == 1 and len(wf.worlds([STANDING, WORLD, STANDING])) == 1 and len(wf.worlds([STANDING, STANDING, WORLD])) == 1, 'a map whose worlds were not looked at')
check(len(wf.worlds([])) == 1, 'no word at all')


def side(layers, wall=15, wrong='none', fixed=3.0):
    return f'[1] SWPTEST side id=7 side=0 from=(-29.1,1.0,44.8) fixed={fixed:.2f} wall={wall} map=3.00 building=3.00 wrong={wrong} layers={layers}'


GOOD = {n: '3.0:15' if 15 in meets[n] else '9.0:17' for n in range(32) if 15 in meets[n] or 17 in meets[n]}
row = lambda **k: side(','.join(f'{n}:{v}' for n, v in sorted({**GOOD, **{int(a[1:]): b for a, b in k.items()}}.items()) if v))   # noqa: E731
check(wf.sides([row()]) == [], 'the rays as the table says')
check(len(wf.sides([row(n17='3.0:15')])) == 1 and '17' in wf.sides([row(n17='3.0:15')])[0], 'the ground\'s layer meets a house')
check(len(wf.sides([row(n22=None)])) == 1 and len(wf.sides([row(n22='9.0:17')])) == 1, 'the map\'s ray passes a house')
check(wf.sides([row(n22='2.0:20')]) == [] and len(wf.sides([row(n2='2.0:20')])) == 1, 'a tree before the wall: for the layers that meet it')
check(len(wf.sides([row().replace('wrong=none', 'wrong=5')])) == 1, 'the plugin\'s own word counts')
check(len(wf.sides([])) == 1 and len(wf.sides([side('none', wall=-1, fixed=-1.0)])) == 1, 'no ray, or no wall')
GROUPS = '[1] SWPTEST groups body=000123 layer=6 filter=00038006 other=1 own=0 forced=1 tried=1'
check(wf.groups([GROUPS]) == [], 'a group\'s body as the rules say')
for was, now in (('own=0', 'own=1'), ('forced=1', 'forced=0'), ('other=1', 'other=0'), ('groups', 'none')):
    check(len(wf.groups([GROUPS.replace(was, now)])) == 1, f'groups: {now}')

# The seventh run's own rows, the first mission on the place (bigworld_run.log 446, 447, 1020, 1023-1026).
ALL = ','.join(f'{n}:3.0' for n in range(32))
RUN7 = ['[08:56:14.147] BIGWORLD the physics world built again at +-20580 m, up to 32768 (was +-6000): a streamed place',
        '[08:56:14.147] BIGWORLD standing half=20580 top=32768 want=20580 rebuilt=1: a streamed place',
        '[08:56:49.738] SWPTEST body id=4921610209571322778 part=1 body=00057C added=1 kind=fixed layer=15 filter=0000000F at=(-27.92,0.00,57.26) off=0.00',
        *(f'[08:56:49.738] SWPTEST side id=4921610209571322778 side={k} from=({at}) fixed=3.00 map=3.00 building=3.00 layers={ALL}'
          for k, at in enumerate(('-29.1,1.0,44.8', '-18.2,1.0,56.4', '-26.8,1.0,69.7', '-37.6,1.0,58.2')))]
check(len(wf.worlds(RUN7)) == 2, f'the seventh run: built again, never looked at: {wf.worlds(RUN7)}')
got = wf.sides(RUN7)
passes = ','.join(str(n) for n in range(32) if 15 not in meets[n])
check(sum(passes in x for x in got) == 4 and sum('no wall, wrong in its row' in x for x in got) == 4 and len(got) == 8,
      f'the seventh run: four sides met by the layers that pass a house, and no word of it in their rows: {got[:2]}')
check(len(wf.groups(RUN7)) == 1, 'the seventh run: no group looked at')
print(f'{len(failures)} failed')
sys.exit(1 if failures else 0)
