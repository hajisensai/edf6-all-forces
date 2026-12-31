"""tests/autopilot/voxel_probe_run.py and voxel_run.py without the game: the photo handshake, how a run ends, the mission, the names
looked up in the map, the places the C++ and the Python both name."""
from __future__ import annotations

import contextlib
import io
import math
import hashlib
import os
import re
import struct
import sys
import tempfile
import unittest
from unittest import mock

import numpy as np
from PIL import Image

import building_gen as bg
import gamedir
import voxel_judge as judge
import voxel_probe_run as probe
import voxel_run


class FakeGame:
    """The driver's side of a launch: the rows it gives, one more batch each time it is asked, and the commands it got."""

    def __init__(self, *batches: list[str], dies: bool = False) -> None:
        self.batches, self.dies, self.said, self.commands = list(batches), dies, [], []

    def rows(self, _: str) -> list[str]:
        if self.commands and self.batches:
            self.said += self.batches.pop(0)
        return list(self.said)

    def command(self, _: str, text: str, gate: object = None) -> None:
        self.commands.append(text)

    def pids(self) -> list[int]:
        return [] if self.dies and not self.batches else [1]


def watch(game: FakeGame, folder: str, capture=None) -> tuple[probe.Watch, probe.Plan]:  # noqa: ANN001
    plan = probe.Plan(folder, probe.FIELD, True, ' items=P2')
    w = probe.Watch('game', plan, mock.Mock())
    with mock.patch.multiple(probe.drive, rows=game.rows, command=game.command, game_pids=game.pids, game_window=lambda: 7,
                             capture=capture or (lambda hwnd: Image.new('RGB', (64, 36), (hwnd, 0, 0)))), mock.patch.object(probe.time, 'sleep'), mock.patch('builtins.print'):
        w()
    return w, plan


class Launch(unittest.TestCase):
    def setUp(self) -> None:
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def test_photos_are_taken_and_answered(self) -> None:
        game = FakeGame(['x VXPROBE begin P2'], ['x VXPROBE shot p2-off'], ['x VXPROBE shot p2-copy', 'x VXPROBE end P2 why=done'], ['x VXPROBE done'])
        w, plan = watch(game, self.dir.name)
        self.assertIsNone(w.why)
        self.assertEqual(game.commands, [f'probe voxel start out={self.dir.name} items=P2', 'probe voxel ack p2-off', 'probe voxel ack p2-copy'])
        self.assertEqual(sorted(plan.photos), ['p2-copy', 'p2-off'])
        self.assertTrue(os.path.isfile(plan.at('p2-off.png')))

    def test_a_photo_that_fails_is_answered_all_the_same(self) -> None:
        def broken(_: int) -> None:
            raise RuntimeError('no client area')
        game = FakeGame(['x VXPROBE shot a'], ['x VXPROBE done'])
        w, plan = watch(game, self.dir.name, broken)
        self.assertIsNone(w.why)
        self.assertEqual(game.commands[1:], ['probe voxel ack a'])
        self.assertEqual(plan.photos, {})

    def test_a_missed_photo_row_is_not_a_request(self) -> None:
        game = FakeGame(['x VXPROBE shot-missed a'], ['x VXPROBE done'])
        w, _ = watch(game, self.dir.name)
        self.assertEqual(len(game.commands), 1, game.commands)

    def test_refused_and_dead(self) -> None:
        self.assertIn('refused', watch(FakeGame(['x VXPROBE refused: no out=']), self.dir.name)[0].why)
        self.assertEqual(watch(FakeGame(['x VXPROBE begin P1'], dies=True), self.dir.name)[0].why, 'the game exited')


class Stands(unittest.TestCase):
    """The game stood for 23 minutes once, and nobody ended it (2026-12-23)."""

    def run_still(self, *batches: list[str], mine: int | None = 1, step: float = 1., plugin=lambda s: []) -> tuple[probe.Watch, list, list]:
        game, clock, asked, ended = FakeGame(*batches), [0.], [], []

        def tick(_: float = 0.) -> None:
            clock[0] += step

        def debug(argv: list[str], **kw: object) -> None:
            asked.append(argv)
            kw['stdout'].write('0  Id: 1.2 Suspend: 0\n')
        gate = mock.Mock()
        gate.started = mock.Mock(pid=mine) if mine else None
        self.started = gate.started
        with tempfile.TemporaryDirectory() as d:
            plan = probe.Plan(d, probe.FIELD, True, build='B:/b')
            w = probe.Watch('game', plan, gate)
            w.plugin_rows = lambda: plugin(clock[0])
            fake = mock.Mock(monotonic=lambda: clock[0], sleep=tick)
            with mock.patch.multiple(probe.drive, rows=game.rows, command=game.command, game_pids=game.pids), mock.patch.object(probe, 'time', fake), \
                    mock.patch.object(probe.subprocess, 'run', debug), mock.patch.object(probe.gamelaunch, 'abandon', lambda *a: ended.append(a)), mock.patch('builtins.print'):
                w()
            self.clock, self.kept = clock[0], os.path.isfile(plan.at('stacks.txt'))
        return w, asked, ended

    def test_its_stacks_are_kept_and_it_is_ended(self) -> None:
        w, asked, ended = self.run_still(['x VXPROBE beat n=1 ticks=1', 'x VXPROBE begin P1'])
        self.assertIn('stood still', w.why)
        self.assertTrue(probe.STILL_S < self.clock < probe.STILL_S + 10, self.clock)
        self.assertTrue(self.kept)
        self.assertEqual([a[0] for a in asked], [probe.CDB])
        self.assertIn('-pv', asked[0])                                          # from outside: nothing of it is held
        self.assertEqual(asked[0][asked[0].index('-p') + 1], '1')
        self.assertEqual(ended, [('game', self.started, None)])

    def test_one_that_goes_on_is_left_alone(self) -> None:
        w, asked, ended = self.run_still(*(b for i in range(20) for b in ([f'x VXPROBE beat n={i} ticks={i * 300}'], *([[]] * 4))), ['x VXPROBE done after=9'], step=5.)
        self.assertEqual((w.why, asked, ended), (None, [], []))

    def test_a_game_that_is_not_this_runs_is_never_ended(self) -> None:
        for mine in (None, 2):
            w, asked, ended = self.run_still(['x VXPROBE begin P1'], mine=mine)
            self.assertIn('stood still', w.why)
            self.assertEqual((asked, ended), ([], []))

    def test_the_probe_alone_stands(self) -> None:
        """Third launch of the city: the command did not return, the game went on, and it was said to have stood still."""
        def frames(s: float) -> list[str]:
            return [f'[1] FRAMERATE 5.0 s: ticks 59.90/s, frames 143.4/s n={i}' for i in range(int(s // 5))]
        w, asked, ended = self.run_still(['x VXPROBE doing reads the city'], plugin=frames)
        self.assertNotIn('stood still', w.why)
        for said in ('the game went on (59.9 ticks/s)', 'doing reads the city'):
            self.assertIn(said, w.why)
        self.assertTrue(self.kept)                                             # whose stack says where it is
        self.assertEqual((len(asked), len(ended)), (1, 1))
        self.assertIn('not even that it was asked', self.run_still(plugin=frames)[0].why)
        w, _, _ = self.run_still(['x VXPROBE beat n=1 ticks=1 waits for the player'], plugin=lambda s: frames(min(s, 7.)))
        self.assertIn('stood still', w.why)                                    # what it still said just after the beat is no going on
        self.assertIn('waits for the player', w.why)

    def test_a_probe_that_waits_to_the_end_says_for_what(self) -> None:
        w, asked, ended = self.run_still(*([f'x VXPROBE beat n={i} ticks={i * 300} waits for the ground under the player held=0 of 60'] for i in range(400)), step=5.)
        self.assertIn('not over in 900 s', w.why)
        self.assertIn('waits for the ground', w.why)
        self.assertEqual((asked, ended), ([], []))
        w, _, _ = self.run_still(['x VXPROBE stop: no player in two minutes', 'x VXPROBE done'])
        self.assertIn('no player in two minutes', w.why)

    def test_the_probe_beats_by_the_clock(self) -> None:
        with open(probe.SOURCE, encoding='utf-8') as f:
            every = int(re.search(r'now-beatAt>=(\d+)\)', f.read())[1])
        self.assertLessEqual(every * 4, probe.STILL_S * 1000)


class Shapes(unittest.TestCase):
    """What the probe takes the sample's buildings for (voxel_probe.cpp): its block was once an L, its middle open to the sky, and every
    ray at its front from the right of it went on for twelve metres."""

    @classmethod
    def setUpClass(cls) -> None:
        with open(probe.SOURCE, encoding='utf-8') as f:
            cls.source = f.read()
        cls.shapes = {}
        for name in (probe.BLOCK, probe.HOUSE):
            shape = bg.place(bg.sample_footprints()[int(name[-4:])], 'eu', None).shape
            cls.shapes[name] = np.concatenate([bg.collision_triangles([p]) for p in bg.model_parts(shape) if len(p.tris)]).reshape(-1, 3, 3).astype(float)

    def met(self, name: str, start: tuple, way: tuple, far: float = 40.) -> np.ndarray | None:
        t, o, d = self.shapes[name], np.array(start, float), np.array(way, float)
        e1, e2 = t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]
        h = np.cross(d, e2)
        det = (e1 * h).sum(1)
        with np.errstate(divide='ignore', invalid='ignore'):
            s = o - t[:, 0]
            u = (s * h).sum(1) / det
            q = np.cross(s, e1)
            v, at = (q @ d) / det, (e2 * q).sum(1) / det
            hit = (np.abs(det) > 1e-9) & (u >= 0) & (v >= 0) & (u + v <= 1) & (at > 0) & (at <= far)
        return o + d * at[hit].min() if hit.any() else None

    def test_the_block_is_a_plain_box(self) -> None:
        w, h, d = (float(v) for v in re.search(r'kBlock\[3\]=\{(.*?)\}', self.source)[1].split(','))
        for x in np.linspace(-w / 2 + .3, w / 2 - .3, 13):
            for y in np.linspace(.3, h - .5, 9):
                np.testing.assert_allclose(self.met(probe.BLOCK, (x + .003, y, -d / 2 - 14), (0, 0, 1)), (x + .003, y, -d / 2), atol=.01)
            for z in np.linspace(-d / 2 + .3, d / 2 - .3, 9):                   # the roof's hole is made in the middle
                np.testing.assert_allclose(self.met(probe.BLOCK, (x + .003, h + 20, z + .001), (0, -1, 0)), (x + .003, h, z + .001), atol=.01)

    def test_nothing_of_either_is_outside_its_outline(self) -> None:
        """voxel_probe.cpp takes what is drawn outside it before any damage for somebody else's."""
        text = re.search(r'kOutline\[2\]\[2\]\[3\]=\{(.*?)\};', self.source)[1]
        n = np.array([float(v) for v in re.findall(r'-?[\d.]+', text)]).reshape(2, 2, 3)
        for k, name in enumerate((probe.BLOCK, probe.HOUSE)):
            p = self.shapes[name].reshape(-1, 3)
            self.assertTrue((p.min(0) >= n[k, 0] - 1e-3).all() and (p.max(0) <= n[k, 1] + 1e-3).all(), (name, p.min(0), p.max(0)))
            np.testing.assert_allclose(p.max(0), n[k, 1], atol=.01)             # and no wider than it is
            np.testing.assert_allclose(p.min(0)[[0, 2]], n[k, 0][[0, 2]], atol=.01)

    def test_every_side_hole_is_made_in_something(self) -> None:
        text = re.search(r'kSides\[\]=\{(.*?)\n\};', self.source, re.S)[1]
        rows = re.findall(r'\{(0|kTurned),((?:\{[^{}]*\},?){6})\}', text)
        self.assertEqual(len(rows), 5)
        for which, vectors in rows:
            low, high, _, _, start, way = ([float(v.rstrip('f')) for v in g.split(',')] for g in re.findall(r'\{([^{}]*)\}', vectors))
            hit = self.met(probe.BLOCK if which == '0' else probe.HOUSE, start, way, 20.)
            self.assertIsNotNone(hit, (which, start, way))
            if which == '0':                                                    # what is looked at there; the turned one's box is in the world's axes
                self.assertTrue((hit >= np.array(low) - .6).all() and (hit <= np.array(high) + .6).all(), (hit, low, high))


class Flight(unittest.TestCase):
    def watched(self, *plugin: list[str]) -> list[str]:
        """The commands of a launch in which the probe asks for the flight and the plugin's log grows by `plugin`, a batch a look."""
        said, more = [], list(plugin)

        def rows(_log: str, _start: object) -> list[str]:
            if more:
                said.extend(more.pop(0))
            return list(said)
        game = FakeGame(['x VXPROBE fly away'], *([[]] * len(plugin)), ['x VXPROBE done after=9'])
        with tempfile.TemporaryDirectory() as d, mock.patch.object(probe.launch_log, 'launch_rows', rows):
            self.assertIsNone(watch(game, d)[0].why)
        return game.commands[1:]

    def test_flown_then_answered(self) -> None:
        self.assertEqual(self.watched([], ['SWRUN straight start dist=6000'], ['SWRUN straight done flown=6001'], []), [probe.FLIGHT, 'probe voxel ack away'])

    def test_a_flight_that_cannot_be_is_answered_too(self) -> None:
        for row in ('SWRUN refused: the origin does not move on this map', 'SWRUN stop: straight: the player is gone', 'SWRUN request refused: x'):
            self.assertEqual(self.watched([], [row]), [probe.FLIGHT, 'probe voxel ack away'], row)

    def test_still_flying_is_not_answered(self) -> None:
        self.assertEqual(self.watched([], ['SWRUN straight start dist=6000']), [probe.FLIGHT])


class Ends(unittest.TestCase):
    """voxel_run.py's own exit code and last line, the launch and the verdicts given."""
    ITEMS = ('idle', 'rays', 'person', 'vehicle', 'bullets', 'fall', 'settled', 'sync', 'ten', 'kept', 'room', 'look', *judge.NOT_HERE)

    def run_with(self, *red: str, left: tuple = (), broke: tuple = (), peer: bool = False) -> tuple[int, list[str]]:
        told = [judge.Verdict(i, judge.NODATA if i in judge.NOT_HERE or i == 'room' and not peer else judge.NO if i in red else judge.YES, 'x')
                for i in self.ITEMS]
        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()) as out, \
                mock.patch.object(voxel_run.big, 'BUILD', d), mock.patch.object(voxel_run.gamedir, 'find_or_dev', lambda: 'game'), \
                mock.patch.object(probe, 'ready', lambda *a: []), mock.patch.object(probe, 'running', lambda: False), \
                mock.patch.object(probe, 'go', lambda *a: probe.Ended([], list(broke), list(left))), mock.patch.object(judge, 'acceptance', lambda *a: told):
            os.makedirs(os.path.join(d, 'voxel_run'))
            log = os.path.join(d, 'peer.log')
            with open(log, 'w', encoding='utf-8'):
                pass
            code = voxel_run.main(['--peer', log] if peer else [])
        return code, out.getvalue().splitlines()

    def test_all_green_is_0(self) -> None:
        for peer in (False, True):
            code, said = self.run_with(peer=peer)
            self.assertEqual(code, 0, said[-1])
            self.assertRegex(said[-1], r'^PASS')
            self.assertTrue(any(ln.split()[:1] and 'look' in ln for ln in said[:-1]), said)      # printed all the same

    def test_any_real_red_is_1(self) -> None:
        for item in self.ITEMS[:10]:
            with self.subTest(item):
                code, said = self.run_with(item)
                self.assertEqual(code, 1)
                self.assertRegex(said[-1], rf'^FAIL.*{item} NO')
        self.assertEqual(self.run_with('room', peer=True)[0], 1)
        self.assertEqual(self.run_with('look')[0], 1)

    def test_a_launch_that_broke_off_is_1(self) -> None:
        code, said = self.run_with(broke=('the game is gone',))
        self.assertEqual((code, 'the game is gone' in said[-1], '还原' in said[-1]), (1, True, False), said[-1])
        code, said = self.run_with(left=('a file',))
        self.assertEqual((code, '未全部还原' in said[-1], '中断' in said[-1]), (1, True, False), said[-1])


class Crashes(unittest.TestCase):
    """The city's first two launches (2026-12-24) died as they were closed, all of it answered, and no verdict said so."""
    ROW = 'CRASH unhandled exception: exception C0000005 at EDF.dll+0x17E734, reading 0x20, thread 57796; dump C:\\x\\EDF6.exe.92564.plugin.dmp'

    def go(self, autopilot: list[str], plugin: list[str]) -> probe.Ended:
        with tempfile.TemporaryDirectory() as d:
            plan = probe.Plan(d, probe.FIELD, True)

            def launch(*_: object) -> tuple[int, None, list[str]]:
                for name, rows in (('autopilot.log', autopilot), ('plugin.log', plugin)):
                    with open(plan.at(name), 'w', encoding='utf-8') as f:
                        f.write('\n'.join(rows) + '\n')
                return 0, None, []
            with mock.patch.object(probe.gamelease, 'lease', lambda *a: contextlib.nullcontext()), mock.patch.multiple(probe.allforces_launch, mount=mock.Mock(), unmount=mock.Mock()), \
                    mock.patch.object(probe.os.path, 'isdir', lambda p: True), mock.patch.object(probe.drive, 'game_pids', lambda: []), mock.patch.object(probe, 'launch', launch), mock.patch('builtins.print'):
                return probe.go('game', plan, [], 'x')

    def test_a_crash_fails_the_run_with_its_address(self) -> None:
        for where in (([], ['1 VOXEL off: the game is over', self.ROW, 'CRASH dump written: x']), ([f'[1 s] {self.ROW}'], [self.ROW])):
            ended = self.go(*where)
            self.assertEqual(len(ended.broke), 1, ended.broke)
            self.assertIn('EDF.dll+0x17E734', ended.broke[0])
            code, last = judge.conclude([judge.Verdict('fall', judge.YES, 'x')], False, ended.broke, ended.left)
            self.assertEqual(code, 1)
            self.assertIn('EDF.dll+0x17E734', last)

    def test_none(self) -> None:
        self.assertEqual(self.go([], ['[1] CRASHDUMP installed: x', '[1] CRASHDUMP stack overflow guarantee']).broke, [])


class Made(unittest.TestCase):
    def setUp(self) -> None:
        with open(probe.SOURCE, encoding='utf-8') as f:
            self.source = f.read()

    def places(self, name: str) -> list[tuple[float, float]]:
        text = re.search(name + r'\[k\w+\]\[2\]=\{(.*?)\};', self.source)[1]
        return [(float(a), float(b)) for a, b in re.findall(r'\{(-?\d+),(-?\d+)\}', text)]

    def test_the_buildings_stand_where_the_probe_looks(self) -> None:
        self.assertEqual(self.places('kProbeField'), [(x, z) for _, x, z in probe.FIELD])
        self.assertEqual(self.places('kAcceptField'), [(x, z) for _, x, z, *_ in (*voxel_run.FIELD[:3], voxel_run.FIELD[-2], voxel_run.FIELD[-3])])
        self.assertEqual(tuple(int(v) for v in re.search(r'kSelfField\[2\]=\{(.*?)\}', self.source)[1].split(',')), voxel_run.FIELD[-1][1:])
        self.assertLess(probe.SQUAD_AFTER_S, 45)
        lanes = re.search(r'kLaneX\[2\]=\{(.*?)\}', self.source)[1]
        self.assertEqual(tuple(int(v) for v in lanes.split(',')), probe.LANES)

    def test_the_front_building_hides_the_one_behind(self) -> None:
        """P6 asks whether what stands behind a hole is drawn: from the probe's eye the whole house must be behind the closed block."""
        sizes = {probe.HOUSE: (10., 9., 8.), probe.BLOCK: (24., 18., 22.)}      # tools/worldmap_buildings.py sample; test_sizes
        eye = [float(v) for v in re.search(r'kTallEye\[3\]=\{(.*?)\}', self.source)[1].split(',')]
        (front, fx, fz), (behind, bx, bz) = probe.FIELD[1:3]
        w, h, d = sizes[front]
        eye = (fx + eye[0], eye[1], fz + eye[2])
        turned = max(sizes[behind][0], sizes[behind][2])                        # its outline may be turned: a square round it, and a metre
        half = turned / 2 ** .5 + 1
        open_ = []
        for x in (bx - half, bx + half):
            for z in (bz - half, bz + half):
                for y in (0., sizes[behind][1] + 1):
                    ways = []
                    for lo, hi, a, b in ((fx - w / 2, fx + w / 2, eye[0], x), (0., h, eye[1], y), (fz - d / 2, fz + d / 2, eye[2], z)):
                        t = sorted((v - a) / (b - a) for v in (lo, hi)) if a != b else [0., 1.] if lo <= a <= hi else [2., 2.]
                        ways.append(t)
                    if max(t[0] for t in ways) >= min(t[1] for t in ways):
                        open_.append((x, y, z))
        self.assertEqual(open_, [])
        self.assertGreater(bz - half, fz + d / 2)                               # behind it, not in it

    def test_sizes(self) -> None:
        size = {k: tuple(float(v) for v in re.search(rf'{k}\[3\]=\{{(.*?)\}}', self.source)[1].split(',')) for k in ('kSmallSize', 'kTallSize', 'kBlock')}
        self.assertEqual(size, {'kSmallSize': (10., 9., 8.), 'kTallSize': (24., 18., 22.), 'kBlock': (24., 18., 22.)})

    def test_what_is_blown_at_stands_square_to_the_way(self) -> None:
        self.assertEqual([m for m, *_ in voxel_run.FIELD[:2]], [probe.BLOCK] * 2)
        self.assertEqual(len(voxel_run.FIELD), 15)
        self.assertEqual(voxel_run.FIELD[-2][3], 30.)
        self.assertEqual(voxel_run.FIELD[-1][0], probe.BLOCK)            # the self-check's own: as the first two, and out of every other item's way
        self.assertTrue(all(math.hypot(voxel_run.FIELD[-1][1] - x, voxel_run.FIELD[-1][2] - z) > 40 for _, x, z, *_ in voxel_run.FIELD[:-1]))
        self.assertEqual(sorted((x, z) for _, x, z in voxel_run.FIELD[2:-3]), [(-90 + 20 * i, 90) for i in range(10)])

    def test_the_acceptance_runs_uncapped(self) -> None:
        self.assertIn('FrameRateCap=-1', voxel_run.INI)
        self.assertEqual(set(probe.INI) - set(voxel_run.INI), {'VoxelBuildings=0'})
        self.assertIn('VoxelBuildings=1', voxel_run.INI)

    def test_the_probe_is_told_every_part(self) -> None:
        self.assertEqual(probe.asked(('P3', 'P2B')), ' items=P3,P3C,P2B')
        self.assertEqual(probe.asked(('P1',)), ' items=P1,P1V,P1B')

    def test_mission(self) -> None:
        made = probe.mission(probe.Plan('w', probe.FIELD, True))
        script = made['MISSION.AC'].decode()
        self.assertEqual(script.count('CreateFriendSquad('), 2)
        self.assertLess(script.index('CreatePlayer('), script.index('CreateVehicle2('))
        self.assertLess(script.index('Preload("' + probe.SOLDIERS[0]), script.index('WaitPreload()'))
        for name in ('squad0', 'squad1', 'tank', 'player', 'lane1_0'):
            self.assertIn(name.encode('utf-16-le'), made['MISSION.RMPA'], name)
        self.assertNotIn('CreateFriendSquad', probe.mission(probe.Plan('w', probe.FIELD, False))['MISSION.AC'].decode())

    def test_the_tank_waits_for_the_ground(self) -> None:
        for squads in (True, False):
            script = probe.mission(probe.Plan('w', probe.FIELD, squads))['MISSION.AC'].decode()
            waits = [float(x) for x in re.findall(r'Wait\((\d+)\.0\);\n    Create', script)]
            self.assertEqual(waits, [probe.TANK_AFTER_S, probe.SQUAD_AFTER_S - probe.TANK_AFTER_S] if squads else [probe.TANK_AFTER_S])
            self.assertGreaterEqual(waits[0], 6)             # the ground was down 4.4 s after the player's own tile

    def test_no_grass_where_the_buildings_are_looked_at(self) -> None:
        import numpy as np
        free = probe.bare(probe.Plan('w', ((probe.BLOCK, 0, 25), (probe.HOUSE, 115, 90, 30.)), False))
        x = np.array([-252., -252. + 115, -263.72, -252. - 61, -252.])
        z = np.array([225., 225. + 90, 237.98, 225., 225. - 61])
        self.assertEqual(free(x, z).tolist(), [True, True, True, False, False])

    def test_symbols(self) -> None:
        both = set(probe.symbols(True)) - set(probe.symbols(False))
        self.assertEqual(len(both), len(probe.RUNTIME))
        self.assertTrue(all('@voxel@crew@@' in n for n in both))

    def test_the_broken_faces_are_this_checkouts(self) -> None:
        with tempfile.TemporaryDirectory() as d:
            made = {'MAP/VOXEL_FRACTURE.RAB': b'new', 'MAP/VOXEL_FRACTURE.MAC': b'mac'}
            items = probe.big.written(d, {**made, 'MAP/OTHER.RAB': b'x'})
            said = probe.broken_faces(items, made)
            self.assertEqual([ln.split()[0] for ln in said], sorted(made))
            self.assertIn('sha256=' + hashlib.sha256(b'new').hexdigest(), said[1])
            for bad in ({**made, 'MAP/VOXEL_FRACTURE.RAB': b'old'}, {**made, 'MAP/VOXEL_FRACTURE.MAD': b'none'}):
                with self.assertRaises(SystemExit):
                    probe.broken_faces(items, bad)

    def code(self, name: str, index: str = '') -> int:
        """A constant of the probe's, by its name in the source."""
        m = re.search(rf'\b{name}(?:\[\d\])?=(\{{[^}}]*\}}|0x[0-9A-Fa-f]+)', self.source)
        self.assertIsNotNone(m, name)
        return int(m[1].strip('{}').split(',')[int(index or 0)], 16)

    def prints(self) -> list[tuple[int, bytes]]:
        table = re.search(r'constexpr Print kPrints\[\]=\{(.*?)\n\};', self.source, re.S)[1]
        out = []
        for name, more, listed, size in re.findall(r'\{(k\w+)(?:\+(0x[0-9A-Fa-f]+))?,\{([^}]*)\},(\d+)\}', table):
            out.append((self.code(name) + int(more or '0', 16), bytes(int(b, 16) for b in listed.split(','))))
            self.assertEqual(len(out[-1][1]), int(size), name)
        self.assertEqual(len(out), table.count('{k'), 'an entry of kPrints was not read')
        return out

    @unittest.skipUnless(gamedir.edf_stamp(gamedir.find_or_dev()) == gamedir.EDF_STAMP, 'the supported EDF.dll is not here')
    def test_what_the_probe_holds_the_game_to_is_what_the_game_is(self) -> None:
        """Every address the probe checks, hooks or calls, against the file: one that differs refuses a whole launch, or takes it down."""
        import pefile
        pe = pefile.PE(os.path.join(gamedir.find_or_dev(), 'EDF.dll'), fast_load=True)
        self.addCleanup(pe.close)
        pe.parse_data_directories([pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
        img, base = pe.get_memory_mapped_image(), pe.OPTIONAL_HEADER.ImageBase
        imports = {i.address - base: i.name for d in pe.DIRECTORY_ENTRY_IMPORT for i in d.imports}
        text = next(s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text')
        def is_code(at: int) -> bool:
            return text.VirtualAddress <= at < text.VirtualAddress + text.Misc_VirtualSize
        prints = self.prints()
        self.assertGreater(len(prints), 18)
        for at, want in prints:
            with self.subTest(f'EDF+{at:X}'):
                self.assertEqual(img[at:at + len(want)].hex(' '), want.hex(' '))
        calls = re.findall(r'\bChain\((k\w+)(?:\[(\d)\])?,(k\w+),', self.source)
        self.assertEqual(len(calls), 6)
        for site, index, stock in calls:
            with self.subTest(f'{site}[{index}]'):
                at = self.code(site, index)
                self.assertEqual(img[at], 0xE8)
                self.assertEqual(at + 5 + int.from_bytes(img[at + 1:at + 5], 'little', signed=True), self.code(stock))
        slots = re.findall(r'\bChainSlot\((k\w+)(?:\+(\d+)\*8)?,', self.source)
        self.assertEqual(len(slots), 6)
        for table, slot in slots:
            with self.subTest(f'{table}+{slot}'):
                at = self.code(table) + 8 * int(slot or 0)
                if table == 'kSetProperties':     # Umbra's, by the import table
                    self.assertEqual(imports.get(at), b'?setProperties@Camera@Umbra@@QEAAXI@Z')
                else:
                    self.assertTrue(is_code(int.from_bytes(img[at:at + 8], 'little') - base))
        called = set(re.findall(r'\bFn<[^;]*?>\((k\w+)\)', self.source))
        self.assertIn('kSetTurn', called)
        self.assertGreater(len(called), 15)
        for name in sorted(called):
            with self.subTest(name):              # where a function begins: after another's end, or the filling between two
                at = self.code(name)
                self.assertTrue(is_code(at))
                self.assertIn(img[at - 1], (0xCC, 0xC3, 0x90))

    def test_a_build_that_is_not_whole(self) -> None:
        with tempfile.TemporaryDirectory() as d:
            plan = probe.Plan(d, (), False, '', ('?a@@YAXXZ',), d)
            self.assertIn('missing', probe.build_problems(plan)[0])
            os.makedirs(os.path.join(d, 'Mods', 'Plugins'))
            with mock.patch.object(probe, 'plugin_files', lambda p: [os.path.join(d, 'x.dll'), os.path.join(d, 'x.map'), os.path.join(d, 'y.dll')]):
                for name in ('x.dll', 'y.dll'):
                    with open(os.path.join(d, name), 'wb') as f:
                        f.write(struct.pack('<60xI', 64) + b'PE\0\0' + struct.pack('<HHI', 0x8664, 3, 0x1234ABCD) + bytes(64))
                def write(stamp: str, name: str) -> list[str]:
                    with open(os.path.join(d, 'x.map'), 'w', encoding='utf-8') as f:
                        f.write(f' x\n\n Timestamp is {stamp} (now)\n 0001:00000010       {name}      0000000180001010 f   x.obj\n')
                    return probe.build_problems(plan)
                self.assertEqual(write('1234abcd', '?a@@YAXXZ'), [])
                self.assertIn('no ?a@@YAXXZ', write('1234abcd', '?b@@YAXXZ')[0])
                self.assertIn('not the map', write('1234abce', '?a@@YAXXZ')[0])


if __name__ == '__main__':
    sys.exit(unittest.main())
