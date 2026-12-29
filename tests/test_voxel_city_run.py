"""tests/autopilot/voxel_city_run.py without the game: which buildings of a map are looked at and where from, the mission made for it, what
the probe is told, and every answer of pylib/voxel_judge.py city."""
from __future__ import annotations

import math
import os
import re
import struct
import tempfile
import types
import unittest
from unittest.mock import patch

import numpy as np

import rmpa_legacy
import test_voxel_judge as lone
import voxel_city_run as city
import voxel_judge as judge

NO_TURN = (0., 0., 0.)


def house(record: int, x: float, z: float, w: float = 16., h: float = 20., d: float = 16., whole: bool = True, voxels: bool = True, turn=NO_TURN) -> city.House:  # noqa: ANN001
    return city.House(record, (x, 5., z), turn, (-w / 2, 0., -d / 2), (w / 2, h, d / 2), whole, voxels)


def town() -> list[city.House]:
    return [house(10, 0, 0), house(11, 70, 0, 12, 15, 12), house(12, 0, 80, 16, 30, 16), house(13, -70, 0, 12, 16, 12, whole=False), house(14, 60, 60, voxels=False),
            house(15, 0, 106, 16, 30, 16), house(16, -40, 60, 30, 90, 30)]


class Choice(unittest.TestCase):
    def test_five_places(self) -> None:
        field = city.choose(town(), [])
        self.assertEqual([h.record for h in field.houses], [10, 11, 12, 13, 14])
        self.assertEqual(len({h.record for h in field.houses}), 5)
        for h in field.houses:                        # nobody in a wall, and nobody next to one that falls
            self.assertGreater(math.dist(field.start[::2], h.centre()[::2]), h.reach() + 35)

    def test_nothing_of_the_stocks_on_the_one_measured(self) -> None:
        some = [house(9, 300, 0, whole=False), *town()]
        self.assertTrue(city.choose(some, []).houses[0].whole)

    def test_no_place_in_what_is_no_building(self) -> None:
        free = city.choose(town(), []).start
        field = city.choose(town(), [(free[0], free[2])])
        self.assertGreaterEqual(math.dist(field.start[::2], free[::2]), city.SMALL_M)

    def test_a_town_without(self) -> None:
        with self.assertRaises(SystemExit):
            city.choose([h for h in town() if h.voxels], [])
        with self.assertRaises(SystemExit):
            city.choose([], [])

    def test_the_ball_is_in_no_other(self) -> None:
        close = house(20, 0, 97, 12, 20, 12)           # half a metre from no. 12's ball
        field = city.choose([h for h in town() if h.record not in (12, 15)] + [house(12, 0, 80), close, house(21, 0, -120)], [])
        for h in field.houses[2:4]:
            ball, r = city.razed(h)
            self.assertGreater(r, h.plan[0] / 2)       # its walls are in it
            self.assertTrue(all(o.off(ball) > r for o in [*town()[:1], close] if o.record != h.record))
        self.assertEqual(field.houses[2].record, 21)

    def test_turned(self) -> None:
        h = house(1, 10, 20, 20, 10, 4, turn=(0., 90., 0.))
        self.assertAlmostEqual(h.off((10., 0., 20. + 12)), 2, 3)      # its long side lies along z now
        self.assertAlmostEqual(h.off((10. + 12, 0., 20.)), 10, 3)


def balcony(bars: float = .15, floor: bool = True, thick: float = .04) -> list[tuple[float, ...]]:
    """A floor out of a wall at z = 8, 5 m up, and a rail along its edge."""
    out = [(-3., 4.7, 8., 3., 5., 10.)] if floor else []
    return out + [(-2.9, 6., 9.88, 2.9, 6.1, 9.92), *((x, 5., 9.9 - thick / 2, x + thick, 6., 9.9 + thick / 2) for x in np.arange(-2.9, 2.85, bars))]


def drawn(boxes) -> np.ndarray:  # noqa: ANN001
    """The two sides of each box that look along z and along x, as a model has them."""
    out = []
    for x0, y0, z0, x1, y1, z1 in boxes:
        for z in (z0, z1):
            out += [[(x0, y0, z), (x1, y0, z), (x1, y1, z)], [(x0, y0, z), (x1, y1, z), (x0, y1, z)]]
        for x in (x0, x1):
            out += [[(x, y0, z0), (x, y0, z1), (x, y1, z1)], [(x, y0, z0), (x, y1, z1), (x, y1, z0)]]
    return np.array(out, float).reshape(-1, 3, 3)


class Rail(unittest.TestCase):
    WALLS = [(-8., 0., 7.5, 8., 20., 8.), (-8., 0., -8., 8., 20., -7.5)]

    def test_where_one_stands_and_what_is_beside(self) -> None:
        stand, out, top, beside, bars, gaps = city.rail_of(np.array(self.WALLS + balcony()), drawn(self.WALLS + balcony()))
        self.assertEqual(out, (0., 0., 1.))
        self.assertAlmostEqual(stand[1], 5.)
        self.assertAlmostEqual(stand[2], 8.9)
        self.assertAlmostEqual(top[1], 6.1)
        self.assertGreaterEqual(math.dist(beside, top), city.BLAST_M[0] - .6)
        self.assertEqual((len(bars), len(gaps)), (39, 38))
        for p, q, g in zip(bars, bars[1:], gaps):
            self.assertAlmostEqual(g[0], (p[0] + q[0]) / 2)

    def test_none(self) -> None:
        for what in (balcony(floor=False), balcony(bars=.6), balcony(thick=.2), [*balcony(), (-3., 5., 9., 3., 7., 9.2)], [*balcony(), (-3., 5., 10.3, 3., 7., 10.5)], []):
            self.assertIsNone(city.rail_of(np.array(self.WALLS + what), drawn(self.WALLS + what)))

    def test_what_is_drawn_and_not_met_is_chosen_too(self) -> None:
        """Nothing stops at any of it: of what is met there would be none to ask about, and nobody would know."""
        floor = self.WALLS + balcony()[:1]
        got = city.rail_of(np.array(floor), drawn(self.WALLS + balcony()))
        self.assertEqual((len(got[4]), len(got[5])), (39, 38))
        self.assertAlmostEqual(got[2][1], 6.1)
        self.assertIsNone(city.rail_of(np.array(self.WALLS + balcony()), drawn(floor)))

    def test_the_nearest_that_is_none_of_the_five(self) -> None:
        some = [*town(), house(17, -80, 120, turn=(0., 90., 0.)), house(18, -80, 900)]
        field = city.choose(town(), [])
        ids = {h.record: h.record for h in some}
        got = city.rail(some, field, ids, ids, lambda r: drawn(self.WALLS + (balcony() if r in (17, 18) else [])), lambda r: np.array(self.WALLS + balcony()))
        self.assertEqual(got.record, 17)
        self.assertAlmostEqual(abs(got.out[0]), 1.)      # it is turned with its building
        self.assertAlmostEqual(math.hypot(got.top[0] + 80, got.top[2] - 120), 9.9, 1)
        self.assertAlmostEqual(got.stand[1], 10.)
        rows = city.spec(field, got).splitlines()
        self.assertEqual(rows[5].split()[:4], ['rail', '17', '39', '38'])
        self.assertEqual(len(rows[5].split()), 4 + 11 + 3 * 77)
        self.assertIsNone(city.rail(some, field, ids, ids, lambda _: drawn(self.WALLS), lambda _: np.array(self.WALLS)))


def _piece(dug):  # noqa: ANN001, ANN202
    return {'ground': dug.Piece('ground', [], [], (0., 0., 0.), (1., 1., 1.), kind=dug.PIECE_MDX)}


class Ground(unittest.TestCase):
    def test_it_goes_in_with_the_run(self) -> None:
        """The one in the game's folder is the installed plugin's: this checkout's may read another version (city11)."""
        dug = city.make_destruct_data
        with open(re.sub(r'tests.autopilot.voxel_city_run\.py$', 'src/terrain_destruct_logic.h', city.__file__), encoding='utf-8') as f:
            self.assertEqual(int(re.search(r'kVersion=(\d+);', f.read())[1]), dug.VERSION)
        bare = dug.pack(1, [0., 0., 1., 1.], {}, [], [])
        data = dug.pack(1, [0., 0., 1., 1.], _piece(dug), [], [])
        with tempfile.TemporaryDirectory() as game, patch.object(dug, 'job', return_value=(data, False)) as job:
            self.assertEqual(city.ground(game, 'M'), {'MAP/M.DESTRUCT': data})
            job.assert_called_once_with(game, 'M', os.path.join(game, 'Mods'))
            job.reset_mock()
            os.mkdir(os.path.join(game, 'Mods-AllForces'))          # as it rests while nothing of it runs (city12: the game's own ground, none of it dug)
            city.ground(game, 'M')
            job.assert_called_once_with(game, 'M', os.path.join(game, 'Mods-AllForces'))
        with patch.object(dug, 'job', return_value=(bare, False)), self.assertRaises(SystemExit):
            city.ground('G', 'M')
        old = data[:4] + struct.pack('<I', dug.VERSION - 1) + data[8:]
        with patch.object(dug, 'job', return_value=(old, False)), self.assertRaises(ValueError):
            city.ground('G', 'M')

    def test_all_of_it_is_put_in(self) -> None:
        put = {}
        def written(_at: str, files: dict[str, bytes]) -> list[str]:
            put.update(files)
            return []
        with tempfile.TemporaryDirectory() as d:
            work = os.path.join(d, 'work')
            plan = types.SimpleNamespace(work=work, at=lambda n: os.path.join(work, n))
            with patch.object(city, 'baked', return_value='x.vxst'), patch.object(city, 'houses', return_value=(town(), [])), patch.object(city.vs, 'Reader'), \
                    patch.object(city, 'choose', return_value=city.choose(town(), [])), patch.object(city, 'ground', return_value={'MAP/M.DESTRUCT': b'1'}), \
                    patch.object(city, 'rail', return_value=city.Rail(17, *((0., 0., 0.),) * 4, (), ())), \
                    patch.object(city, 'models_of', return_value=lambda r: None), patch.object(city, 'model_bytes', return_value=b''), patch.object(city.make_voxel_fracture, 'build', return_value={}), \
                    patch.object(city.big, 'written', written), patch.object(city.probe, 'plugin_files', return_value=['a', 'b']):
                city.prepare('G', plan, 'M')
        self.assertEqual(put['MAP/M.DESTRUCT'], b'1')


class Mission(unittest.TestCase):
    def setUp(self) -> None:
        self.field = city.choose(town(), [])
        self.files = city.mission(self.field)

    def test_script(self) -> None:
        text = self.files['MISSION.AC'].decode()
        self.assertEqual(text.count(f'app:/Map/{city.MAP}.mac'), 1)
        self.assertNotIn('STREAM_RANGE', text)
        self.assertNotIn('cloudy', text)
        self.assertEqual(text.count(f'"{city.LIGHT}"'), 2)
        order = [text.index(s) for s in ('CreatePlayer("player")', f'Wait({city.RAZED_S}.0)', 'MapObjectDestroy2("raze0")', 'MapObjectDestroy4("raze1", 0)', 'while (true)')]
        self.assertEqual(order, sorted(order))

    def test_places(self) -> None:
        tree, _ = rmpa_legacy.decode6(self.files['MISSION.RMPA'])
        shapes = [z for s in tree['shapes']['list'] for i in s['items'] for z in i['items']]
        self.assertEqual([(s['name'], s['type'], s['typelen']) for s in shapes], [('raze0', 'Sphere', 6), ('raze1', 'Sphere', 6)])
        for s, h in zip(shapes, self.field.houses[2:4]):
            centre, r = city.razed(h)
            at = [struct.unpack('>f', v)[0] for v in s['data'][0]['v0'][:3]]
            for a, b in zip(at, centre):
                self.assertAlmostEqual(a, b, 2)
            self.assertAlmostEqual(struct.unpack('>f', s['data'][0]['f30'])[0], r, 4)

    def test_told(self) -> None:
        *said, last = city.spec(self.field).splitlines()
        self.assertEqual(last, 'rail -1')
        rows = [[float(v) for v in ln.split()] for ln in said]
        self.assertEqual([len(r) for r in rows], [9] * 5)
        for r, h in zip(rows, self.field.houses):
            self.assertEqual(r[0], h.record)
            self.assertAlmostEqual(r[1] + self.field.start[0], h.pos[0], 2)
            self.assertAlmostEqual(r[2] + self.field.start[2], h.pos[2], 2)
            self.assertEqual(r[3:], [*h.low, *h.high])

    def test_ini(self) -> None:
        self.assertIn('VoxelBuildings=1', city.INI)
        self.assertIn('TerrainDestruction=1', city.INI)


def stretches(what: str, frames: int) -> str:
    """What the probe says of a building broken four times over; every number of `what`'s its own, by the frames in a stretch."""
    rows = [f'VXACC ten what={what} base_p50=8.000 base_p95=8.600 base_frames={3 * frames} limit=16.600']
    for i, kind in enumerate(['whole'] * 3 + ['breaks', 'lies'] * 4):
        rows.append(f'VXACC ten seg={i} kind={kind} frames={frames} p50=8.000 p95=9.{i:02}0 worst=12.000 own_p95=0.200 own_worst=0.900 over=0')
        rows += [f'VXACC others seg={i} when={when} secs=2.0 who=a.exe:0.25' for when in ('before', 'during')]
    return '\n'.join(rows)


def places(of: str, x: float, lit: int = 1) -> str:
    at = ','.join(f'{x + .01 * (i % 10):.4f}:{.2 + .01 * (i // 10):.4f}' for i in range(60))
    return f'VXCITY tone of={of} way=2 lit={lit} n=60 sky=0.40 at={at}'


def photo(roof: int = 150, broken: int = 140) -> dict[str, np.ndarray]:
    img = np.full((200, 300, 3), roof, np.uint8)
    img[:, 150:] = broken
    img[150:, 150:] = round(broken * .6)                # the shadow on it
    return {'city-hole': img}


GOOD = '\n'.join([*(f'VXPROBE begin {i}\nVXPROBE end {i} why=done' for i in judge.CITY_ITEMS), '''\
VXCITY take ticks=69 stood=1 rays=240 missed=0 nearer=0.000
''' + stretches('take', 200) + '''
VXACC depth stage=holed at=close flat=900 flat_p99=0.0200 flat_worst=0.0400 rough=300 rough_p99=0.0900 rough_worst=0.2000 bare=0 ghost=0 other=3 open=9
VXACC depth stage=holed at=mid flat=700 flat_p99=0.0200 flat_worst=0.0400 rough=200 rough_p99=0.0900 rough_worst=0.2000 bare=0 ghost=0 other=3 open=9
VXACC depth stage=holed at=away flat=500 flat_p99=0.0200 flat_worst=0.0400 rough=100 rough_p99=0.0900 rough_worst=0.2000 bare=0 ghost=0 other=3 open=9
''' + places('own', .1) + '\n' + places('break', .7) + '\n' + places('break', .7, 0).replace(':0.2', ':0.8').replace(':0.3', ':0.9') + '''
VXCITY fall sent=6 down=40 before=17.00 up=2.00 moving=9 still=1 sunk=0 ticks=900
''' + stretches('fall', 300) + '''
VXCITY sum failed=0 waited=3 taken=6 commit_worst=0.85 tick_worst=0.93 plain=0.90 plain_cpu=0.80 take=3.10 take_cpu=3.00 worker_worst=1063.2 gpu=0.8 cpu_mb=4.0 gpu_mb=41.6
VXCITY razed stood=100 held=0.98 down=4520 gone=4500 pile=0.31 whole_voxels=0 ticks=4520
VXCITY stock told=1 gone=1 voxels=0 ticks=60
VXCITY rail when=whole ours=0 bars=9 hit=9 top=9 gaps=8 shut=8 told=180 seen=180 foot=0.300 reach=-0.310 low=0.000 over=40 sunk=0.010 aside=0.010
VXCITY rail sent=1
VXCITY rail when=holed ours=1 bars=9 hit=9 top=9 gaps=8 shut=0 told=180 seen=180 foot=0.300 reach=-0.310 low=0.000 over=41 sunk=0.010 aside=0.010'''])
WALKED = 'foot=0.300 reach=-0.310 low=0.000'
FALL = 'seg=5 kind=breaks frames=300 p50=8.000'
PLUGIN = ['1 VOXEL havok: world filter=1', '1 FRAMERATE FrameRateCap=-1: frame gate=1', '1 VOXEL CITY map=NW_KITAGUNICITY rows=1029 in=1026 absent=0 other=0 none=3 odd=0', '1 VOXEL shown n=1 frame=100', '1 VOXEL DRAW frame=101 flip=101 buildings=1', '1 VOXEL DRAW frame=900 flip=101 buildings=1',
          '1 VOXEL volume key=88 was=6712 stands=401 blocks=835/8 rubble=0 lost=5476 shot=5009 dust=467 litter=310 ground=190/196', '1 VOXEL BUILD frame=50 done=1 failed=0 refused=0 left=0 ms=0.90',
          '1 TERRAINDIG map NW_KITAGUNICITY: 0 FMB pieces (0 placed once, dug), 4 model blocks (4 placed once, dug), 4 placements, hash 9f0a5b7f0fc87e93',
          '2 VOXEL off: a new mission']


class Judge(unittest.TestCase):
    def answers(self, *change: tuple[str, str], plugin: list[str] | None = None) -> dict[str, str]:
        text = GOOD
        for old, new in change:
            self.assertEqual(text.count(old), 1, old)
            text = text.replace(old, new)
        got = {v.item: v.answer for v in judge.city(text.splitlines(), PLUGIN if plugin is None else plugin, photo())}
        self.assertEqual(len(got), 20)
        return got

    def test_good(self) -> None:
        got = self.answers()
        self.assertEqual({k: a for k, a in got.items() if a != judge.YES}, {'break': judge.NODATA})
        verdicts = judge.city(GOOD.splitlines(), PLUGIN, photo())
        self.assertEqual(judge.conclude(verdicts, False)[0], 0)
        self.assertEqual(judge.conclude(verdicts, False, ['the game died'])[0], 1)

    def test_each_no(self) -> None:
        for item, old, new in (('taken', 'ticks=69 stood=1', 'ticks=69 stood=0'), ('gap', 'missed=0', 'missed=1'),
                               ('picture', 'at=mid flat=700 flat_p99=0.0200', 'at=mid flat=700 flat_p99=0.9000'), ('picture', 'rough=100 rough_p99=0.0900 rough_worst=0.2000 bare=0', 'rough=100 rough_p99=0.0900 rough_worst=0.2000 bare=4'),
                               ('fall', 'down=40', 'down=0'), ('sync', 'plain=0.90 plain_cpu=0.80', 'plain=3.93 plain_cpu=3.81'), ('sync', 'take=3.10 take_cpu=3.00', 'take=5.10 take_cpu=5.00'), ('sync', 'failed=0', 'failed=1'), ('fall', 'still=1', 'still=0'), ('fall', 'still=1 sunk=0', 'still=1 sunk=2'), ('frames.take', 'seg=3 kind=breaks frames=200 p50=8.000 p95=9.030', 'seg=3 kind=breaks frames=200 p50=8.000 p95=39.030'),
                               ('frames.fall', f'{FALL} p95=9.050 worst=12.000 own_p95=0.200 own_worst=0.900', f'{FALL} p95=9.050 worst=12.000 own_p95=0.200 own_worst=8.900'), ('razed.ours', 'down=4520', 'down=0'), ('razed.ours', 'pile=0.31', 'pile=0.86'), ('razed.whole', 'gone=4500', 'gone=0'), ('razed.whole', 'whole_voxels=0', 'whole_voxels=1'),
                               ('stock', 'gone=1 voxels=0', 'gone=0 voxels=0'), ('stock', 'gone=1 voxels=0', 'gone=1 voxels=1'),
                               ('rail', 'ours=1 bars=9 hit=9', 'ours=1 bars=9 hit=8'), ('rail', 'hit=9 top=9 gaps=8 shut=0', 'hit=9 top=8 gaps=8 shut=0'), ('rail', 'shut=0', 'shut=1'), ('rail', f'{WALKED} over=41', f'{WALKED.replace("reach=-0.310", "reach=0.900")} over=41'),
                               ('rail', f'{WALKED} over=41', f'{WALKED.replace("low=0.000", "low=-4.000")} over=41'), ('rail', 'over=41 sunk=0.010', 'over=41 sunk=0.900')):
            with self.subTest(item=item, new=new):
                got = self.answers((old, new))
                self.assertEqual(got[item], judge.NO)
                self.assertEqual({k for k, a in got.items() if a == judge.NO}, {item})

    def test_nobody_at_the_rail_says_nothing(self) -> None:
        for old, new in (('ours=1 bars=9', 'ours=0 bars=9'), (f'{WALKED} over=41', f'{WALKED.replace("-0.310", "-0.900")} over=41'), ('over=41', 'over=0'), ('when=whole', 'when=never')):
            with self.subTest(new=new):
                self.assertEqual(self.answers((old, new))['rail'], judge.NODATA)

    def test_a_tick_is_judged_as_the_lone_building_is(self) -> None:
        """The wall's clock over the limit is ours only when the processor's is too: the same numbers, the same answer of both runs."""
        for wall, cpu, says in ((.9, .8, judge.YES), (8.95, .69, judge.NODATA), (2.4, 2.2, judge.NO)):
            with self.subTest(wall=wall, cpu=cpu):
                now = f'plain={wall:.3f} plain_cpu={cpu:.3f}'
                self.assertEqual(self.answers(('plain=0.90 plain_cpu=0.80', now))['sync'], says)
                self.assertEqual(lone.Accept().verdicts(('plain=0.800 plain_cpu=0.700', now))['sync'].answer, says)

    def test_a_break_is_no_lighter_than_the_roof(self) -> None:
        def tone(photos: dict | None, text: str = GOOD) -> str:
            return next(v.answer for v in judge.city(text.splitlines(), PLUGIN, photos) if v.item == 'tone')
        self.assertEqual(tone(photo(150, 150)), judge.YES)
        self.assertEqual(tone(photo(160, 213)), judge.NO)             # city-hole.png, 2026-12-24
        self.assertEqual(tone(None), judge.NODATA)
        self.assertEqual(tone(photo(), GOOD.replace('of=break', 'of=else')), judge.NODATA)
        self.assertEqual(tone(photo(160, 213), GOOD.replace('of=break way=2 lit=1', 'of=break way=2 lit=0')), judge.NODATA)      # one in the sun, one not
        self.assertEqual(tone(photo(), GOOD.replace(' lit=1', '')), judge.NODATA)

    def test_a_shadow_falls_on_a_break_too(self) -> None:
        def tone(shade: int) -> judge.Verdict:
            seen = photo()
            seen['city-hole'][100:, 150:] = shade
            low = places('break', .7, 0)
            low = re.sub(r':(0\.\d+)', lambda m: f':{float(m[1]) + .5:.4f}', low)
            return next(v for v in judge.city((GOOD + '\n' + low).splitlines(), PLUGIN, seen) if v.item == 'tone')
        self.assertEqual(tone(80).answer, judge.YES, tone(80).why)                       # as the pavement: a third is left
        self.assertEqual(tone(138).answer, judge.NO)                                      # as light as in the sun
        self.assertEqual(tone(115).answer, judge.NO)                                      # two thirds of it is left: nothing else is so light
        alone = '\n'.join(r for r in GOOD.splitlines() if not ('of=break' in r and 'lit=0' in r))
        got = next(v for v in judge.city(alone.splitlines(), PLUGIN, photo()) if v.item == 'tone')
        self.assertEqual(got.answer, judge.NODATA)                                        # no break in a shadow: nobody knows
        self.assertIn('not known', got.why)

    def test_what_was_broken_off_lies_there(self) -> None:
        def litter(*rows: str) -> str:
            return self.answers(plugin=[*(r for r in PLUGIN if 'volume' not in r), *rows])['litter']
        row = next(r for r in PLUGIN if 'volume' in r)
        self.assertEqual(litter(row.replace('litter=310', 'litter=0')), judge.NO)                 # the run of 2026-12-24
        self.assertEqual(litter(row.replace('190/196', '0/196')), judge.NO)
        self.assertEqual(litter(row.replace('litter=310', 'litter=0'), row), judge.YES)           # by the last of each
        self.assertEqual(litter(row, row.replace('key=88', 'key=41').replace('litter=310', 'litter=0')), judge.NO)
        self.assertEqual(litter(row.replace('lost=5476', 'lost=90').replace('litter=310', 'litter=0')), judge.NODATA)

    def test_the_ground_is_of_this_plugin(self) -> None:
        """city11: the installed DESTRUCT was another version's, and all of the litter was said to lie nowhere."""
        row = next(r for r in PLUGIN if 'TERRAINDIG' in r)
        rest = [r for r in PLUGIN if r != row]
        other = '1 TERRAINDIG map NW_KITAGUNICITY: X/NW_KITAGUNICITY.DESTRUCT unusable (other version): nothing dug on this map'
        self.assertEqual(self.answers(plugin=[*rest, other])['ground'], judge.NO)
        self.assertEqual(self.answers(plugin=rest)['ground'], judge.NODATA)
        # city12: read, and nothing of it is dug; and none of what broke found any.
        for old, new in (('0 FMB pieces (0 placed once, dug), 4 model blocks', '0 FMB pieces (0 placed once, dug), 0 model blocks'), ('4 placements', '0 placements'), ('ground=190/196', 'ground=0/5625')):
            self.assertEqual(self.answers(plugin=[r.replace(old, new) for r in PLUGIN])['ground'], judge.NO, new)
        self.assertEqual(self.answers(plugin=[r for r in PLUGIN if ' volume ' not in r])['ground'], judge.NODATA)

    def test_nothing_seen_is_no_pass(self) -> None:
        for v in judge.city([], []):
            self.assertNotEqual(v.answer, judge.YES if v.item != 'kept' else '', v.item)
        self.assertEqual(self.answers(('rays=240', 'rays=3'))['gap'], judge.NODATA)
        self.assertEqual(self.answers(('razed stood=100', 'razed stood=0'))['razed.ours'], judge.NODATA)           # hit before it was ours
        self.assertEqual(self.answers(('down=4520', 'down=600'))['razed.ours'], judge.NODATA)                        # it fell long before: not of the script
        self.assertEqual(self.answers(('stock told=1', 'stock told=0'))['stock'], judge.NODATA)
        self.assertEqual(self.answers(('flat=500', 'flat=5'))['picture'], judge.NODATA)
        self.assertEqual(self.answers(('end fall why=done', 'end fall why=time'))['fall'], judge.NODATA)

    def test_the_plugins_word(self) -> None:
        for item, row in (('loaded', '1 VOXEL CITY map=X rows=1029 in=800 absent=226 other=0 none=3 odd=0'), ('loaded', '1 VOXEL CITY map=X rows=1029 in=1020 absent=0 other=6 none=3 odd=0'),
                          ('loaded', '1 VOXEL CITY map=X rows=1029 in=1020 absent=0 other=0 none=3 odd=6')):
            self.assertEqual(self.answers(plugin=[*PLUGIN[:2], row, PLUGIN[-1]])[item], judge.NO, row)
        self.assertEqual(self.answers(plugin=[*PLUGIN[:-1], '2 VOXEL BUILDING refused at 1: x: it stays the stock\'s'])['kept'], judge.NO)
        self.assertEqual(self.answers(plugin=[*PLUGIN[:-1], '2 VOXEL off: this machine cannot'])['kept'], judge.NO)
        goes = '2 VOXEL off: its world goes'                                       # the mission's end is no refusal; in the middle of it, it is
        self.assertEqual(self.answers(plugin=[*PLUGIN[:-1], goes])['kept'], judge.YES)
        self.assertEqual(self.answers(plugin=[*PLUGIN[:-1], goes, '3 VOXEL on: 583 buildings'])['kept'], judge.NO)
        void = self.answers(plugin=['1 VOXEL havok: world filter=0', *PLUGIN[1:]])
        self.assertEqual(void.pop('filter'), judge.NO)
        self.assertEqual(set(void.values()), {judge.NODATA})

    LONG = ('VXACC long seg=5 ms=60.00 ours=0.40 own=0.40 unsure=0.00 run=9.00 held=0.00 kept=48.00 wait=3.00 unseen=0.00 busy=0 taking=0 gpu=0.500 tick=0.100 commit=0.000 moving=0 '
            'game=5.0,20.0,0.0,0.0,35.0 render=4.0,55.0,0.0,0.0,1.0 why=0:35/- step=1.20 drawn=0.30 present=2.00 late=-1 mine=-1 others=-1 cores=16 stepped=1.20')

    def test_whose_lock_it_was_is_said_with_the_frames(self) -> None:
        locks = 'VXACC stuck n=0 who=game lock=EDF.dll+10 owner=12 ours=1 start=x state=0 why=-1 priority=8\nVXACC stuck n=0 waits=a,b'
        text = GOOD.replace('\nVXACC depth stage=holed at=close', f'\n{self.LONG}\n{locks}\nVXACC depth stage=holed at=close')
        said = '\n'.join(next(v for v in judge.city(text.splitlines(), PLUGIN) if v.item == 'frames.take').facts)
        for part in ('kind=whole', 'own=0.40', 'owner=12', 'waits=a,b'):
            self.assertIn(part, said)

    def test_long_frames_are_their_own(self) -> None:
        """One long frame of either: what the threads did in the one is no excuse for the other. A cap on the frames hides both."""
        def one(frames: int) -> tuple[str, str]:
            row = f'seg=5 kind=breaks frames={frames} p50=8.000 p95=9.050 worst=12.000 own_p95=0.200 own_worst=0.900 over='
            return row + '0', row + '1'
        got = self.answers(one(200), one(300), ('\nVXACC depth stage=holed at=close', f'\n{self.LONG}\nVXACC late n=0 age=6.0 who=-\nVXACC depth stage=holed at=close'))
        self.assertEqual((got['frames.take'], got['frames.fall']), (judge.YES, judge.NODATA))
        got = self.answers(plugin=[PLUGIN[0], *PLUGIN[2:]])
        self.assertEqual((got['frames.take'], got['frames.fall']), (judge.NODATA, judge.NODATA))

    def test_items(self) -> None:
        with open(re.sub(r'voxel_city_run\.py$', 'voxel_probe.cpp', city.__file__), encoding='utf-8') as f:
            said = re.search(r'kCityItems\[\]=\{(.*?)\};', f.read(), re.S)
        self.assertIsNotNone(said)
        self.assertEqual(tuple(re.findall(r'"(\w+)"', said[1])), judge.CITY_ITEMS)


if __name__ == '__main__':
    unittest.main()
