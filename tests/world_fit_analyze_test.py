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

SIZE = {'stock': (3000, 3000), 'place': (20580, 32768), 'stream': (65636, 32768)}


def sized(kind, ini=0, half=None, top=None):
    want = (max(3000, ini),) * 2 if kind == 'stock' else SIZE[kind]
    return f'half={want[0] if half is None else half} top={want[1] if top is None else top} kind={kind} want={want[0]} want_top={want[1]} ini={ini}'


def standing(kind='place', why='none', **k):
    return f'[08:56:14.100] BIGWORLD standing {sized(kind, **k)} resized=1 why={why} bodies=0'


def world(kind='place', **k):
    return f'[08:56:33.400] BIGWORLD world filter=1 events=1 modifiers=3 layers=32 {sized(kind, **k)}'


STANDING, WORLD = standing(), world()
START = '[08:56:24.388] MISSION start: per-object state dropped, resources preloaded'
FRAME = "[08:56:33.500] STREAMWORLD live on AF_PLACE_SAKAE: the player's block (0,0) laid"
check(wf.worlds([STANDING, WORLD]) == [] and wf.worlds([WORLD]) == [], 'whole worlds, on a streamed map and on any other')
for key, was, now in (('the filter', 'filter=1', 'filter=0'), ('the event', 'events=1', 'events=0'), ('a modifier', 'modifiers=3', 'modifiers=2'),
                      ('the table', 'layers=32', 'layers=31'), ('nothing readable', 'filter=1', 'filter=-1')):
    check(len(wf.worlds([STANDING, WORLD.replace(was, now)])) == 1, f'{key} lost')
check(len(wf.worlds([STANDING])) == 1 and len(wf.worlds([STANDING, WORLD, STANDING, START, FRAME])) == 1 and len(wf.worlds([STANDING, STANDING, WORLD])) == 1, 'a map whose worlds were not looked at')
check(len(wf.worlds([])) == 1, 'no word at all')
# The eighth run's own row (2026-12-23): what is not whole is said behind the numbers, and must not spoil the last of them.
SAID = ('[13:40:38.614] BIGWORLD world filter=1 events=0 modifiers=3 layers=32 half=6000 top=6000 kind=stock want=6000 want_top=6000 '
        'ini=6000: NOT as the game leaves it: what meets what is wrong on this map')
check(all(wf.worlds([r], 6000.0) == [f'{wf.WHAT["events"]}: {r.partition(" ")[2]}'] for r in (SAID, SAID.replace('ini=6000:', 'ini=6000 whole=0'))) and
      wf.worlds([SAID.replace('ini=6000: NOT as the game leaves it: what meets what is wrong on this map', 'ini=6000 whole=1').replace('events=0', 'events=1')], 6000.0) == [],
      'the numbers of a row that is not whole')
check(len(wf.worlds([WORLD.replace('events=1', 'events=-1')])) == 1, 'a dispatcher that could not be read')
# The size: by the kind of map, a stock one's by the run's own ini.
check(all(wf.worlds([standing(k, ini=i), START, world(k, ini=i)], i) == [] for k in SIZE for i in (0, 3000, 8000)), 'each kind of map its size')
check(all(wf.worlds([standing(k, half=h, top=t), START, world(k)]) and wf.worlds([standing(k), START, world(k, half=h, top=t)])
          for k, h, t in (('place', 3000, 3000), ('place', 20580, 3000), ('stream', 20580, 32768), ('stock', 20580, 32768), ('stock', -1, -1))), 'another half or top')
check(bool(wf.worlds([standing('stock'), START, world('stock')], 8000.0)) and bool(wf.worlds([standing('stock', ini=8000), START, world('stock', ini=8000)], 0.0)),
      'the plugin\'s ini is not the run\'s')
check(bool(wf.worlds([STANDING.replace(' top=32768', '', 1), WORLD])) and bool(wf.worlds([STANDING, WORLD.replace(' kind=place', '')])), 'a field missing')
NAMED = '[1] STREAMWORLD map AF_PLACE_SAKAE: x.STREAM, 100 blocks (25 in the ring), a real place on site sakae'
check(bool(wf.worlds([NAMED, standing('stock'), START, world('stock')])) and wf.worlds([NAMED, STANDING, START, WORLD]) == [] and
      wf.worlds(['[1] STREAMWORLD map IG_X: no IG_X.STREAM: not streamed', standing('stock'), START, world('stock')]) == [], 'a place taken for a stock map')
# What kept the worlds from their size: the four ways it does not come to it, and an unpatched box from the game's start on.
for why in ('in_use', 'no_world', 'unwritable', 'fault', 'unread', 'unpatched'):
    check(bool(wf.worlds([standing(why=why), START, WORLD])), f'why={why}')
for said in ('the physics world stays +-3000 m, not +-20580: 7 bodies are in it already', 'fault while changing the physics world\'s size',
             'the physics world stays +-3000 m, not +-20580: its bounds cannot be written'):
    check(bool(wf.worlds([f'[1] BIGWORLD {said}', STANDING, START, WORLD])), said)
check(bool(wf.worlds(['[1] BIGWORLD: unexpected EDF.dll code: the physics world stays +-3000 m', standing('stock'), START, world('stock')])), 'never patched')
# Every mission its own row: another's of the same launch does not stand for it.
check(wf.worlds([STANDING, START, WORLD, START, WORLD]) == [], 'the same map again without another load: its own row')
check(len(wf.worlds([STANDING, START, WORLD, START, FRAME])) == 1 and len(wf.worlds([STANDING, START, STANDING, START, WORLD])) == 1 and
      len(wf.worlds([STANDING, START, START, WORLD])) == 1, 'a mission without its own')
check(wf.worlds([STANDING, START, WORLD, STANDING, START]) == [] and len(wf.worlds([STANDING, START, WORLD, STANDING, START, FRAME])) == 1,
      'a load the game was closed in is no mission')
check(wf.turns([world(k) for k in ('stream', 'stock', 'place')]) == [] and
      all(len(wf.turns([world(k) for k in ks])) == 1 for ks in ((), ('stream', 'place'), ('stream', 'stock'), ('stock', 'place'))), 'streamed, stock, streamed')
check([wf.big_world(x) for x in (0, 100, 8000, 99999, '[VehicleCrew]\nBigWorld=8000 ; m\n', b'\xef\xbb\xbf;BigWorld=9000\n', b'bigworld = 6000')] ==
      [0, 3000, 8000, 20000, 8000, 0, 6000], 'the ini\'s number as the plugin takes it')


def outer(kind='place', sign=1, **bad):
    at = sign * {'place': 20000, 'stream': 65000}[kind]
    hits = ','.join(f'{n}:3.0:17' for n in range(32) if 17 in meets[n])
    p = {'spot': 0 if sign > 0 else 1, 'x': at, 'z': at, 'made': 3, 'ray': '10.00', 'want_ray': '10.00', 'rest': '0.498', 'want_rest': '0.500', 'passed': 77.0,
         'other': 1, 'own': 0, 'forced': 1, 'fixed': '3.00', 'wall': 17, 'wrong': 'none', 'layers': hits, **bad}
    return '[1] SWPTEST outer ' + ' '.join(f'{k}={v}' for k, v in p.items() if v is not None)


check(all(wf.outer([outer(k), outer(k, -1)], k) == [] for k in ('place', 'stream')), 'the far corners as anywhere')
check(bool(wf.outer([], 'place')) and bool(wf.outer(['[1] SWPTEST outer refused: x'], 'place')) and bool(wf.outer([outer()], 'place')) and
      bool(wf.outer([outer(), outer()], 'place')) and bool(wf.outer([outer(), outer('place', -1)], 'stream')), 'no row, refused, one corner, another map\'s')
for bad in ({'made': 2}, {'ray': '-1.00'}, {'rest': '-90.0'}, {'rest': '3.5'}, {'rest': 'nan'}, {'passed': -0.5}, {'other': 0}, {'own': 1}, {'forced': 0}, {'forced': -1}, {'wall': 15},
            {'wrong': '4'}, {'layers': ','.join(f'{n}:3.0:17' for n in range(32))}, {'layers': 'none'}, {'fixed': '-1.00', 'wall': -1, 'layers': 'none'}):
    check(len(wf.outer([outer(**bad), outer('place', -1)], 'place')) >= 1, f'a far corner: {bad if len(str(bad)) < 60 else "every layer meets the slab"}')
for key in ('x', 'made', 'ray', 'rest', 'passed', 'other', 'own', 'forced', 'fixed', 'wall', 'wrong', 'layers'):
    check(bool(wf.outer([outer(**{key: None}), outer('place', -1)], 'place')), f'a far corner without its {key}')


def side(layers, wall=15, wrong='none', fixed=3.0, k=0, sides=1):
    return f'[1] SWPTEST side id=7 side={k} sides={sides} from=(-29.1,1.0,44.8) fixed={fixed:.2f} wall={wall} map=3.00 building=3.00 wrong={wrong} layers={layers}'


GOOD = {n: '3.0:15' if 15 in meets[n] else '9.0:17' for n in range(32) if 15 in meets[n] or 17 in meets[n]}
row = lambda **k: side(','.join(f'{n}:{v}' for n, v in sorted({**GOOD, **{int(a[1:]): b for a, b in k.items()}}.items()) if v))   # noqa: E731
check(wf.sides([row()]) == [], 'the rays as the table says')
check(len(wf.sides([row(n17='3.0:15')])) == 1 and '17' in wf.sides([row(n17='3.0:15')])[0], 'the ground\'s layer meets a house')
check(len(wf.sides([row(n22=None)])) == 1 and len(wf.sides([row(n22='9.0:17')])) == 1, 'the map\'s ray passes a house')
check(wf.sides([row(n22='2.0:20')]) == [] and len(wf.sides([row(n2='2.0:20')])) == 1, 'a tree before the wall: for the layers that meet it')
check(len(wf.sides([row().replace('wrong=none', 'wrong=5')])) == 1, 'the plugin\'s own word counts')
check(len(wf.sides([])) == 1 and len(wf.sides([side('none', wall=-1, fixed=-1.0)])) == 1, 'no ray, or no wall')
check(len(wf.sides([row(), side('none', wall=-1, fixed=-1.0, k=1, sides=2)])) == 1, 'one side of two without a wall')
check(len(wf.sides([row().replace('sides=1', 'sides=2')])) == 1 and '1 were not looked at' in wf.sides([row().replace('sides=1', 'sides=2')])[0], 'a side never looked at')
GROUPS = '[1] SWPTEST groups body=000123 layer=6 filter=00038006 other=1 own=0 forced=1 tried=1'
check(wf.groups([GROUPS]) == [], 'a group\'s body as the rules say')
# None of the game's own bodies could be met (run 8 of 2026-12-23: 18 tried): the probe's own box.
BOX = '[1] SWPTEST groups body=0 layer=24 filter=00810438 other=1 own=0 forced=1 tried=18 out=40 box=1'
check(wf.groups([BOX]) == [], 'the box as the rules say')
check(len(wf.groups(['[13:41:18.758] SWPTEST groups body=0 layer=0 filter=0 other=0 own=0 forced=0 tried=18'])) == 1, 'run 8: nothing met')
check(len(wf.groups([BOX.replace('own=0', 'own=1')])) == 1 and len(wf.groups([BOX.replace('other=1 own=0 forced=1', 'other=0 own=0 forced=0').replace('box=1', 'box=0')])) == 1, 'the box met wrongly, or not there')
for was, now in (('own=0', 'own=1'), ('forced=1', 'forced=0'), ('other=1', 'other=0'), ('groups', 'none')):
    check(len(wf.groups([GROUPS.replace(was, now)])) == 1, f'groups: {now}')

# The seventh run's own rows, the first mission on the place (bigworld_run.log 446, 447, 1020, 1023-1026).
ALL = ','.join(f'{n}:3.0' for n in range(32))
RUN7 = ['[08:56:14.147] BIGWORLD the physics world built again at +-20580 m, up to 32768 (was +-6000): a streamed place',
        '[08:56:14.147] BIGWORLD standing half=20580 top=32768 want=20580 rebuilt=1: a streamed place',
        '[08:56:49.738] SWPTEST body id=4921610209571322778 part=1 body=00057C added=1 kind=fixed layer=15 filter=0000000F at=(-27.92,0.00,57.26) off=0.00',
        *(f'[08:56:49.738] SWPTEST side id=4921610209571322778 side={k} from=({at}) fixed=3.00 map=3.00 building=3.00 layers={ALL}'
          for k, at in enumerate(('-29.1,1.0,44.8', '-18.2,1.0,56.4', '-26.8,1.0,69.7', '-37.6,1.0,58.2')))]
got = wf.worlds(RUN7)
check(any('built again behind' in x for x in got) and any('no top, ' in x or 'kind' in x for x in got), f'the seventh run: built again, of no known size: {got}')
check(any('never looked at' in x for x in wf.worlds([*RUN7, START, FRAME])), 'the seventh run: its mission without a row of its own')
got = wf.sides(RUN7)
passes = ','.join(str(n) for n in range(32) if 15 not in meets[n])
check(sum(passes in x for x in got) == 4 and sum('no sides, wall, wrong in its row' in x for x in got) == 4 and len(got) == 8,
      f'the seventh run: four sides met by the layers that pass a house, and no word of it in their rows: {got[:2]}')
check(len(wf.groups(RUN7)) == 1, 'the seventh run: no group looked at')
print(f'{len(failures)} failed')
sys.exit(1 if failures else 0)
