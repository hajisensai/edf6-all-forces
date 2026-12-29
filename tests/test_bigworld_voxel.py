"""The big world's voxel stages (tests/autopilot/bigworld_voxel.py) without the game: which three buildings of a place are looked at, what the
probe is told, that its items and the plugin's cases are the ones asked for, and every answer of voxel_judge.world, world_shift and
bigworld_analyze.room of the broken ones."""
from __future__ import annotations

import json
import math
import os
import re
import tempfile
import unittest
from dataclasses import replace
from unittest.mock import patch

import bigworld_analyze as ba
import bigworld_mission
import bigworld_run as big
import bigworld_voxel as bv
import streamworld_props as swp
import voxel_judge as judge
import voxel_recipe as vr
from test_voxel_city_run import photo, places, stretches

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def source(*path: str) -> str:
    with open(os.path.join(ROOT, *path), encoding='utf-8') as f:
        return f.read()


def begun(*items: str) -> str:
    return '\n'.join(f'VXPROBE begin {i}\nVXPROBE end {i} why=done' for i in items)


def depth(stage: str, *ats: str) -> str:
    return '\n'.join(f'VXACC depth stage={stage} at={a} flat=900 flat_p99=0.0200 flat_worst=0.0400 rough=300 rough_p99=0.0900 rough_worst=0.2000 bare=0 ghost=0 other=3 open=9' for a in ats)


def rays(when: str) -> str:
    return f'VXACC rays when={when} all=400 open=150 same=400 apart_p99=0.010 fallen=3 other=2'


SUM = 'sum failed=0 waited=3 taken=6 commit_worst=0.85 tick_worst=0.93 plain=0.90 plain_cpu=0.80 take=3.10 take_cpu=3.00 worker_worst=1063.2 gpu=0.8 cpu_mb=4.0 gpu_mb=41.6'
WORLD = '\n'.join([begun('whole', 'hole', 'fall', 'far'), 'VXCITY take ticks=69 stood=1 rays=240 missed=0 nearer=0.000', stretches('take', 200), depth('holed', 'close', 'mid', 'away'), places('own', .1), places('break', .7), places('break', .7, 0).replace(':0.2', ':0.8').replace(':0.3', ':0.9'),
                   'VXCITY fall sent=6 down=40 before=17.00 up=2.00 moving=9 still=1 sunk=0 ticks=900', stretches('fall', 300), 'VXWORLD away holed=1 felled=0 apart=0 ticks=700 at=900,100 off=950,960,970',
                   'VXWORLD far building=1 upper=5889 new=0 lower=4 away=280', 'VXWORLD far building=2 upper=210 lower=180 away=280', 'VXWORLD gone holed=0 felled=0 apart=0 ticks=700 at=3600,0 off=3500,3600,3700', 'VXWORLD back there=1 felled=0 ticks=400 moving=0',
                   'VXWORLD kept rays=560 kept=560 same=558 torn=70 aside=40 up=2.000 was=2.000 fell=0 apart=12.000 apart_was=12.000 apart_ours=0', depth('back', 'close', 'mid'), 'VXWORLD ' + SUM])
SHIFT = '\n'.join([begun('shift'), 'VXSHIFT out epoch=1 was=0 back=1', 'VXSHIFT holed ours=1', rays('before'), 'VXSHIFT moved epoch=2 was=1 by=6144,0 moving=17 kept=17 apart=0.420 sent=41', rays('shifted'),
                   'VXSHIFT back there=1 epoch=2', 'VXSHIFT lies bodies=60 sunk=0 moving=0 ours=1', rays('back'), depth('holed', 'close', 'mid', 'away'), 'VXSHIFT ' + SUM])
PLUGIN = ['1 VOXEL havok: world filter=1', '1 FRAMERATE FrameRateCap=-1: frame gate=1', '1 VOXEL shown n=1 frame=100', '1 VOXEL DRAW frame=101 flip=101 buildings=1', '1 VOXEL DRAW frame=900 flip=101 buildings=1',
          '1 VOXEL ledger key=88 seq=3 hash=AB why=commit', '1 VOXEL ledger key=88 seq=3 hash=AB why=reload',
          '1 VOXEL volume key=88 was=6712 stands=401 blocks=835/8 rubble=0 lost=5476 shot=5009 dust=467 litter=310 ground=190/196', '1 VOXEL BUILD frame=50 done=1 failed=0 refused=0 left=0 ms=0.90', '2 VOXEL off: a new mission']


class Gone(unittest.TestCase):
    def test_the_three_stand_on_what_is_never_let_go(self) -> None:
        """So of them no state is taken up again, however far he is (vxbw3: 14 km, both still there)."""
        logic = source('src', 'streamworld_logic.h')
        low, high = map(int, re.search(r'kCoreLo=(-?\d+),kCoreHi=(-?\d+);', logic).groups())
        block = float(re.search(r'\bkBlock=([\d.]+)', logic)[1])
        self.assertEqual(-low, high + 1)
        for place, plan in bigworld_mission.plans().items():
            x, _, z = bigworld_mission.spots(plan)['player'][0]
            self.assertLess(max(abs(x), abs(z)) + bv.NEAR_M, -low * block, place)
        self.assertGreater(bv.GONE_M, -low * block + 1000)


class Judge(unittest.TestCase):
    def answers(self, says, text: str, *change: tuple[str, str], plugin: list[str] | None = None) -> dict[str, str]:  # noqa: ANN001
        for old, new in change:
            self.assertEqual(text.count(old), 1, old)
            text = text.replace(old, new)
        got = says(text.splitlines(), PLUGIN if plugin is None else plugin, photo())
        self.assertEqual(len({v.item for v in got}), len(got))
        return {v.item: v.answer for v in got}

    def test_good(self) -> None:
        for says, text in ((judge.world, WORLD), (judge.world_shift, SHIFT)):
            self.assertEqual({k: a for k, a in self.answers(says, text).items() if a != judge.YES}, {'break': judge.NODATA})

    def test_each_no_of_a_place(self) -> None:
        for item, old, new in (('taken', 'ticks=69 stood=1', 'ticks=69 stood=0'), ('gap', 'missed=0', 'missed=1'), ('fall', 'down=40', 'down=0'), ('far', 'new=0', 'new=190'),
                               ('back', 'rays=560 kept=560', 'rays=560 kept=559'), ('back', 'same=558', 'same=400'), ('back', 'up=2.000', 'up=17.000'), ('back', 'apart=12.000', 'apart=0.000'),
                               ('back', 'apart_ours=0', 'apart_ours=1'), ('memory', 'gpu_mb=41.6', 'gpu_mb=400.0'), ('memory', 'cpu_mb=4.0', 'cpu_mb=60.0'), ('sync', 'take=3.10 take_cpu=3.00', 'take=5.10 take_cpu=5.00'),
                               ('picture.back', 'stage=back at=mid flat=900 flat_p99=0.0200', 'stage=back at=mid flat=900 flat_p99=0.9000')):
            with self.subTest(item=item, new=new):
                got = self.answers(judge.world, WORLD, (old, new))
                self.assertEqual({k for k, a in got.items() if a == judge.NO}, {item})

    def test_each_no_of_the_shift(self) -> None:
        for item, old, new in (('falling', 'kept=17', 'kept=16'), ('falling', 'apart=0.420', 'apart=6144.000'), ('rays.shifted', 'when=shifted all=400 open=150 same=400', 'when=shifted all=400 open=150 same=250'),
                               ('rays.back', 'when=back all=400 open=150 same=400', 'when=back all=400 open=150 same=250'), ('lies', 'sunk=0', 'sunk=2'), ('lies', 'moving=0 ours=1', 'moving=3 ours=1')):
            with self.subTest(item=item, new=new):
                self.assertEqual({k for k, a in self.answers(judge.world_shift, SHIFT, (old, new)).items() if a == judge.NO}, {item})

    def test_the_flight_with_a_block_in_the_air_counts(self) -> None:
        """voxel_probe.cpp AccShift flies again when all of it was down as the origin moved."""
        moved = next(r for r in SHIFT.splitlines() if 'VXSHIFT moved' in r)
        none = moved.replace('moving=17 kept=17 apart=0.420', 'moving=0 kept=0 apart=0.000')
        rest = SHIFT.split(moved + '\n')

        def says(*tries: str, back: str = '') -> dict[str, str]:
            return self.answers(judge.world_shift, rest[0] + '\n'.join(tries) + '\n' + back + rest[1])
        bad = rays('shifted').replace('same=400', 'same=250')
        self.assertEqual({k for k, a in says(none, rays('shifted'), moved).items() if a != judge.YES}, {'break'})
        self.assertEqual(says(none, rays('shifted'), none)['falling'], judge.NODATA)
        self.assertEqual(says(none, rays('shifted'), moved.replace('kept=17', 'kept=16'))['falling'], judge.NO)
        self.assertEqual(says(moved.replace('kept=17', 'kept=16'), rays('shifted'), moved)['falling'], judge.NO)          # however it went the next time
        self.assertEqual(says(none, bad, moved)['rays.shifted'], judge.NO)
        self.assertEqual(says(moved, rays('shifted'), none, bad, none)['rays.shifted'], judge.NO)
        self.assertEqual(says(moved, back=rays('back').replace('same=400', 'same=250') + '\n')['rays.back'], judge.NO)

    def test_nothing_seen_is_no_pass(self) -> None:
        for item, old, new in (('far', 'away holed=1 felled=0 apart=0', 'away holed=1 felled=0 apart=1'), ('far', 'upper=5889 new=0 lower=4 away=280', 'none why=no-picture-as-felled'), ('far', 'building=2 upper=210', 'building=2 upper=3'), ('back', 'rays=560', 'rays=12'), ('back', 'torn=70', 'torn=0'),
                               ('memory', 'taken=6', 'taken=0')):
            self.assertEqual(self.answers(judge.world, WORLD, (old, new))[item], judge.NODATA, new)
        for old, new in (('moving=17 kept=17', 'moving=0 kept=0'), ('moved epoch=2', 'moved epoch=1'), ('VXSHIFT moved', 'VXSHIFT none')):
            self.assertEqual(self.answers(judge.world_shift, SHIFT, (old, new))['falling'], judge.NODATA, new)
        for says in (judge.world, judge.world_shift):
            for v in says([], []):
                self.assertNotEqual(v.answer, judge.YES if v.item != 'kept' else '', v.item)

    def test_the_plugins_ledger(self) -> None:
        for says, text in ((judge.world, WORLD), (judge.world_shift, SHIFT)):
            self.assertEqual(self.answers(says, text, plugin=[r for r in PLUGIN if 'reload' not in r])['ledger'], judge.NODATA)
            if says is judge.world:              # they stayed, as they should: nothing to take up again
                stayed = ('VXWORLD gone holed=0 felled=0', 'VXWORLD gone holed=1 felled=1')
                self.assertEqual(self.answers(says, text, stayed, plugin=[r for r in PLUGIN if 'reload' not in r])['reload'], judge.NODATA)
                self.assertNotIn('ledger', self.answers(says, text, stayed, plugin=[r for r in PLUGIN if 'reload' not in r]))
                self.assertEqual(self.answers(says, text, stayed, plugin=[r.replace('hash=AB why=reload', 'hash=AC why=reload') for r in PLUGIN])['ledger'], judge.NO)
            self.assertEqual(self.answers(says, text, plugin=[r.replace('hash=AB why=reload', 'hash=AC why=reload') for r in PLUGIN])['ledger'], judge.NO)

    def test_the_world_before_it(self) -> None:
        """Prague, 2026-12-24 15:41:11: `VOXEL off: its world goes` was the test ground's, left as this stage's mission was entered."""
        off, own = '1 VOXEL off: its world goes', '[1] STREAMWORLD map AF_PLACE_PRAGUE: a'
        rows = [r for r in PLUGIN if 'VOXEL off' not in r]

        def kept(*said: str) -> str:
            return next(v.answer for v in bv.verdicts('voxel', {'pilot': WORLD.splitlines()}, list(said)) if v.item == 'kept')
        self.assertEqual(kept(off, own, *rows), judge.YES)
        self.assertEqual(kept(own, *rows, off), judge.NO)
        self.assertEqual(kept(off, own, *rows, off), judge.NO)
        self.assertEqual(kept(off, *rows), judge.NO, 'no map of its own came: nothing says whose it was')

    def test_what_its_world_says_as_it_goes(self) -> None:
        """Said in the next stage's rows, before that one's map: neither stage's judge read it."""
        def run(*said: str) -> list[str]:
            own = '[1] STREAMWORLD map AF_PLACE_PRAGUE: a'
            rows = [own, *(r for r in PLUGIN if 'VOXEL off' not in r)]
            launch = [*rows, *said, own, *rows[1:], '9 VOXEL off: the game is over']
            stages = {'voxelshift': {'rows': [0, len(rows)], 'why': None, 'pilot': SHIFT.splitlines()},
                      'voxel': {'rows': [len(rows), len(launch) - 1], 'why': None, 'pilot': WORLD.splitlines()}}
            with tempfile.TemporaryDirectory() as d, patch.object(big, 'BUILD', d):
                for name in stages:
                    os.makedirs(big.folder('prague', name))
                big.tails('prague', stages, launch)
                with open(os.path.join(big.folder('prague', 'voxelshift'), 'stage.json'), encoding='utf-8') as f:
                    self.assertEqual(json.load(f)['stages']['voxelshift']['tail'], stages['voxelshift']['tail'])
            return [next(v.answer for v in bv.verdicts(n, s, launch[s['rows'][0]:s['rows'][1]]) if v.item == 'kept') for n, s in stages.items()]
        gone = '5 VOXEL off: its world goes'
        self.assertEqual(run(gone), [judge.YES, judge.YES])
        for bad in ('5 VOXEL off: the draws failed', '5 VOXEL BUILDING refused at 1: x: it stays the stock\'s', '5 VOXEL MODEL refused: x'):
            self.assertEqual(run(bad, gone), [judge.NO, judge.YES], bad)
        self.assertEqual(run(gone, '5 VOXEL ledger key=1 seq=1 hash=1 why=x'), [judge.NO, judge.YES], 'it went on after it was over')

    def test_a_stage(self) -> None:
        """The run's own words for it: a no fails the stage, what a person looks at does not; the cap's row is the launch's, not the stage's."""
        rows = [r for r in PLUGIN if 'FRAMERATE' not in r]
        cap = [r for r in PLUGIN if 'FRAMERATE' in r]
        why = [w for w in ba._judge('voxelshift', rows, {'pilot': SHIFT.splitlines(), 'cap': cap})[0]]
        self.assertEqual(why, [])
        self.assertEqual(len(ba._judge('voxelshift', rows, {'pilot': SHIFT.replace('kept=17', 'kept=3').splitlines(), 'cap': cap})[0]), 1)
        self.assertTrue(ba._judge('voxel', [], {})[0])


class Names(unittest.TestCase):
    """What is asked for here is what the plugins have."""

    def test_the_probes_items(self) -> None:
        text = source('tests', 'autopilot', 'voxel_probe.cpp')
        for table, text_of in (('kWorldItems', WORLD), ('kShiftItems', SHIFT)):
            said = re.search(table + r'\[\]=\{(.*?)\};', text, re.S)
            self.assertIsNotNone(said)
            self.assertEqual(re.findall(r'\{"(\w+)",60\*', said[1]), re.findall(r'VXPROBE begin (\w+)', text_of))
            longest = sum(int(n) for n in re.findall(r'60\*(\d+)', said[1]))
            self.assertLessEqual(longest, {'kWorldItems': 900, 'kShiftItems': 420}[table])
        for mode in bv.MODES.values():
            self.assertIn(f' mode={mode}"', text)

    def test_the_plugins_rooms(self) -> None:
        text = source('src', 'streamworld_props.cpp')
        table = re.search(r'kRoomCases\[\]=\{(.*?)\};', text, re.S)
        self.assertIsNotNone(table)
        names = re.findall(r'\{"(\w+)",(?:"|nullptr)', table[1])
        self.assertEqual(names, [*ba.ROOM, *ba.ROOM_BROKEN])
        first = re.search(r'kRoomSpans\[\]=\{\{(\d),(\d)\},\{(\d),(\d)\},\{(\d),(\d)\},\{(\d),', text)
        self.assertIsNotNone(first)
        a = [int(v) for v in first.groups()]
        self.assertEqual((names[a[0]:a[1]], names[a[2]:a[3]], names[a[4]:a[5]], names[a[6]:]), (list(ba.ROOM), ['tank'], ['bug'], list(ba.ROOM_BROKEN)))
        self.assertEqual(big.ROOMS, {'room': 1, 'tank': 2, 'bug': 3, 'voxelroom': 4})

    def test_a_launch_of_their_own(self) -> None:
        o = big.options(['--place', 'prague', '--stages', 'voxel,voxelshift,voxelroom'])
        self.assertEqual(o['stages'], ('voxelshift', 'voxel', 'voxelroom'))
        self.assertIn('FrameRateCap=-1', big.settings_of(o))
        self.assertIn('VoxelBuildings=1', big.settings_of(o))
        self.assertEqual(big.settings_of(big.options([])), big.INI)
        self.assertFalse(set(ba.STAGES) & set(ba.VOXEL))
        with self.assertRaises(SystemExit):
            big.options(['--stages', 'voxel,place'])
        self.assertGreater(big.longest(o, {}), sum(bv.LONGEST[n] for n in bv.PROBES))
        for n in bv.PROBES:
            self.assertEqual(big.limits({})[n], bv.LONGEST[n])


class Kept(unittest.TestCase):
    def test_each_stage_of_each_place_by_itself(self) -> None:
        """2026-12-24: sakae's rows were gone once prague had run."""
        self.assertEqual(len({big.folder(p, s) for p in ('sakae', 'prague') for s in ba.ALL}), 2 * len(ba.ALL))
        for name in bv.PROBES:
            self.assertEqual(bv.plan_of('prague', name).work, big.folder('prague', name))
        with tempfile.TemporaryDirectory() as d, patch.object(big, 'BUILD', d):
            big.keep('sakae', 'voxelshift', {'rows': [40, 40 + len(PLUGIN)], 'why': None, 'pilot': SHIFT.splitlines()}, PLUGIN, SHIFT.splitlines())
            big.keep('prague', 'voxelshift', {'rows': [0, 1], 'why': 'x'}, ['other'], [])
            here = big.folder('sakae', 'voxelshift')
            self.assertEqual(sorted(os.listdir(here)), ['autopilot.log', 'plugin.log', 'stage.json'])
            with open(os.path.join(here, 'plugin.log'), encoding='utf-8') as f:
                rows = f.read().splitlines()
            with open(os.path.join(here, 'stage.json'), encoding='utf-8') as f:
                saved = json.load(f)
            self.assertEqual(rows, PLUGIN)
            lines, _ = ba.judge(rows, saved['stages'], tuple(saved['asked']))
            self.assertIn('PASS voxelshift', lines)

    def test_of_a_stage(self) -> None:
        said = ['PASS voxelshift', '  a', 'FAIL voxel', '  FAIL b', '    c', 'NOT RUN（未跑） voxelroom: gone', 'seconds each stage took']
        self.assertEqual([ba.of_stage(said, n) for n in ('voxelshift', 'voxel', 'voxelroom', 'room')], [said[:2], said[2:5], said[5:6], []])


class Room(unittest.TestCase):
    def rows(self, *change: tuple[str, str]) -> str:
        out = ['2 SWROOM request queued', '2 SWROOM start cases=4']
        for i, (name, (gone, *_)) in enumerate(ba.ROOM_BROKEN.items()):
            out += [f'2 SWROOM begin case={name} id={i} at=(1.0,2.0,3.0)', f'2 SWROOM broken case={name} id={i} shots=3 open={int(gone is None)}']
            if name in ba.ROOM_BY_SIZE:
                out.append(f'2 SWROOM who case={name} id={i} half=2.25 tall=3.00 open=1 at=(1.0,2.0,3.0)')
            if gone:
                out.append(f'2 SWPROP out id={i} for=unit from=(1.0,2.0,3.0) to=(9.0,2.0,3.0)')
            if name.startswith(('soldier', 'bug')):
                out.append(f'2 SWROOM put case={name} id={i} clear=1 over_ground=0.10 radius=2.00 at=(9.0,2.0,3.0)')
            out.append(f'2 SWROOM case={name} ok=1 id={i} placed=1 ms=40 out={int(bool(gone))} inside={int(not gone)} left_ticks=-1 moved={8.0 if gone else 0.0} over_ground=0.02')
        text = '\n'.join([*out, '2 SWROOM done cases=4 ok=4'])
        for old, new in change:
            self.assertEqual(text.count(old), 1, old)
            text = text.replace(old, new)
        return text

    def test_who_can_walk_out_stays(self) -> None:
        def why(*change: tuple[str, str]) -> list[str]:
            return ba._judge('voxelroom', self.rows(*change).splitlines(), {})[0]
        self.assertEqual(why(), [])
        for old, new in (('case=soldier_way ok=1 id=0 placed=1 ms=40 out=0', 'case=soldier_way ok=1 id=0 placed=1 ms=40 out=1'), ('case=tank_way ok=1 id=1 placed=1', 'case=tank_way ok=1 id=1 placed=0'),
                         ('id=1 placed=1 ms=40 out=0 inside=1 left_ticks=-1 moved=0.0', 'id=1 placed=1 ms=40 out=0 inside=1 left_ticks=-1 moved=3.0'),
                         ('case=soldier_roof ok=1 id=3 placed=1 ms=40 out=1 inside=0', 'case=soldier_roof ok=1 id=3 placed=1 ms=40 out=0 inside=1'),
                         ('SWROOM broken case=bug_way', 'SWROOM begins case=bug_way'), ('broken case=soldier_roof id=3 shots=3 open=0', 'broken case=soldier_roof id=3 shots=3 open=1'), ('SWROOM done', 'SWROOM stop: x')):
            self.assertTrue(why((old, new)), new)
        # what a man walks out through is no way for a tank: put out, and only then
        shut = ('SWROOM who case=tank_way id=1 half=2.25 tall=3.00 open=1', 'SWPROP out id=1 for=vehicle\n2 SWROOM who case=tank_way id=1 half=2.25 tall=3.00 open=0')
        gone = ('case=tank_way ok=1 id=1 placed=1 ms=40 out=0 inside=1 left_ticks=-1 moved=0.0', 'case=tank_way ok=1 id=1 placed=1 ms=40 out=1 inside=0 left_ticks=-1 moved=33.3')
        self.assertEqual(why(shut, gone), [])
        self.assertTrue(why(shut))
        self.assertTrue(why(gone))
        self.assertTrue(why(('SWROOM who case=tank_way', 'SWROOM whom case=tank_way')))
        lost = why(('case=soldier_way ok=1 id=0', 'lost case=soldier_way units=3 nearest=41.0\n2 SWROOM case=soldier_way ok=0 id=0 step=3 why=the step was not over in 60 s'))
        self.assertTrue(any('nearest=41.0' in w for w in lost), lost)


def table() -> swp.Table:
    """Boxes of one shape each on a grid 60 m wide, out to 1.6 km: all that choose() reads of a place's table."""
    part = swp.Part(1, ('', '', '', 'x', '', ''))
    base = swp.Template('t', '', 1, 100., b'', ('', '', ''), 0., (part,), b'')

    def recipe(w: float, d: float, storeys: int) -> bytes:
        a, b = int(w * 128), int(d * 128)
        return vr.pack(vr.Recipe([[(-a, b), (a, b), (a, -b), (-a, -b)]], -256, 0, 3 * 256, storeys))
    sizes = ((16, 18, 5), (12, 12, 4), (6, 6, 2), (60, 60, 9))
    templates = tuple(replace(base, name=f't{i}', recipe=recipe(w, d, n), hull=((-w / 2, 0., -d / 2), (w / 2, 0., -d / 2), (w / 2, 0., d / 2))) for i, (w, d, n) in enumerate(sizes))
    buckets: dict = {}
    n = 0
    for i in range(-27, 28):
        for k in range(-27, 28):
            n += 1
            x, z = 60. * i + 30, 60. * k
            buckets.setdefault(swp.block_of(x, z), []).append(swp.Prop(n, x, 0., z, 0., (i + 2 * k) % 4, far=0))
    return swp.Table(templates, {k: tuple(v) for k, v in buckets.items()})


class Choice(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.table = table()
        cls.scene = bv.choose(cls.table, (0., 0.))

    def test_three(self) -> None:
        a, b, c = self.scene.houses
        self.assertEqual(len({a.id, b.id, c.id}), 3)
        self.assertGreaterEqual(a.plan[0], 10)
        self.assertLessEqual(b.plan[1], 24.5)
        for h, g in ((a, b), (a, c), (b, c)):
            self.assertGreaterEqual(math.dist((h.x, h.z), (g.x, g.z)), bv.APART_M + h.reach() + g.reach())
        for h in (a, b, c):
            self.assertTrue(self.table.templates[h.template].recipe)
            self.assertLessEqual(math.dist((h.x, h.z), (0, 0)), bv.NEAR_M)
            self.assertGreaterEqual(math.dist((h.x, h.z), self.scene.far), bv.FAR_M)         # merged there, all three (streamworld_props.cpp: 500 m)
            # let go there, whatever became of it: three blocks off, and the ring round the player is two
            blocks = [swp.block_of(*p) for p in ((h.x, h.z), self.scene.gone)]
            self.assertGreaterEqual(max(abs(a - b) for a, b in zip(*blocks)), 3)
            self.assertLess(max(map(abs, self.scene.gone)), 20480 - 1024)                    # in the physics worlds (BIGWORLD world want=20580)

    def test_none(self) -> None:
        bare = replace(self.table, templates=tuple(replace(t, recipe=b'') for t in self.table.templates))
        with self.assertRaises(SystemExit):
            bv.choose(bare, (0., 0.))

    def test_told(self) -> None:
        rows = [ln.split() for ln in bv.spec(self.scene).splitlines()]
        self.assertEqual([len(r) for r in rows], [9, 9, 9, 4])
        for r, h in zip(rows, self.scene.houses):
            self.assertEqual(int(r[0], 16), h.id | 1 << 63)
            self.assertAlmostEqual(float(r[1]), h.x, 2)
            self.assertEqual([float(v) for v in r[3:]], [round(v, 3) for v in (*h.low, *h.high)])

    def test_box(self) -> None:
        low, high = bv.box(self.table.templates[0].recipe)
        for got, want in ((low[0], -8.), (high[0], 8.), (low[2], -9.), (high[2], 9.)):
            self.assertAlmostEqual(got, want, delta=.6)
        self.assertTrue(-1.6 <= low[1] <= 0. and 15. <= high[1] <= 17.)


if __name__ == '__main__':
    unittest.main()
