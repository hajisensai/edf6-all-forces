"""No game, account, remote agents, production folders or real log files."""
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import net_accept as net


def stamp(seconds):
    ms = int(round(seconds * 1000)) % 86_400_000
    return f'[{ms//3_600_000:02d}:{ms//60_000%60:02d}:{ms//1000%60:02d}.{ms%1000:03d}] '


INSTALL = ('BULLETSTEP installed', 'TEAMWAKE installed')
BULLET = ('PERF BULLETSTEP 113 frames: 150 steps, 576 segments, 2 barriers, 4325 swept, 73 parallel segments, '
          '23211 rows, 723 worker rows, 0.0504 wall ms a frame, 152 checked, 0 mismatched, 14 resyncs')
WAKE = ('PERF TEAMWAKE 113 frames: broadcasts 8, members 210, visited 173, rebuilds 4, '
        'shadow checked/mismatched 89/0, wall 0.0015 ms/frame')


def battle(start=3600, duration=240, players=lambda t: 2, complete=lambda t: True,
           enemy=lambda t: 0, health=lambda t: 1, ally=lambda t: 0):
    rows = [stamp(start-1) + message for message in INSTALL]
    for elapsed in range(0, duration+1, 2):
        # A nonperiodic track, so a time shift cannot exactly cancel damage drift.
        hp = (8_000_000 + (elapsed * 7643) % 731_425 + (elapsed**2 * 947) % 753_199) * health(elapsed)
        rows.append(stamp(start + elapsed) +
                    f'SWBATTLE complete={int(complete(elapsed))} players={players(elapsed)} '
                    f'blocks=172 player=(0,-200) allies={120+ally(elapsed)} hp=126.0 '
                    f'enemies={1500+enemy(elapsed)} hp={hp:.1f}')
        if elapsed == 18:
            rows.extend(stamp(start + elapsed + .005) + row for row in (BULLET, WAKE))
    return '\n'.join(rows) + '\n'


class Compare(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.host, self.guest = [Path(temp.name) / side for side in ('host', 'guest')]
        self.meta = dict(scenario='bench:1500', crew_sha256='a'*64, turret_sha256='b'*64, mission_sha256='c'*64)
        for root in (self.host, self.guest):
            root.mkdir()
            (root / net.META).write_text(json.dumps(self.meta), encoding='utf-8')

    def run_pair(self, first, second, expected=0):
        for root, log in ((self.host, first), (self.guest, second)):
            (root / 'session.log').write_text(log, encoding='utf-8')
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = net.main(['compare', str(self.host), str(self.guest)])
        self.assertEqual(code, expected, out.getvalue())
        self.assertTrue(out.getvalue().startswith(('过', '不过', '不算数')[code]))
        return out.getvalue()

    def test_same_battle_with_a_clock_offset(self):
        a, b = battle(), battle(3637.5)
        self.assertEqual(net.align(net.parse(a.splitlines()), net.parse(b.splitlines())), (-37.5, 0))
        self.run_pair(a, b)
        run = subprocess.run([sys.executable, '-B', str(Path(net.__file__).resolve()), 'compare',
                              str(self.host), str(self.guest)], capture_output=True,
                             env=dict(os.environ, PYTHONIOENCODING='utf-8', EDF6_DIR='missing'))
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertIn('-37.5', run.stdout.decode('utf8'))

    def test_enemy_counts_drift(self):
        for trend in (lambda t: 75, lambda t: 300 if t < 24 else 0):
            text = self.run_pair(battle(), battle(enemy=trend), 1)
            self.assertIn('未通过  敌人数', text)

    def test_hp_drift(self):
        # Even a shift at the edge of the search must leave 180 seconds.
        text = self.run_pair(battle(duration=320), battle(duration=320, health=lambda t: .95), 1)
        self.assertIn('未通过  敌人血量', text)

    def test_end_differs(self):
        text = self.run_pair(battle(), battle(enemy=lambda t: int(t >= 230)), 1)
        self.assertEqual(text.count('未通过'), 1)
        self.assertIn('未通过  收尾', text)

    def test_near_boundary(self):
        # 101 samples, the first five bad still leave at least 95%, six do not.
        self.run_pair(battle(duration=200), battle(duration=200, ally=lambda t: 4 if t < 10 else 0))
        text = self.run_pair(battle(duration=200), battle(duration=200, ally=lambda t: 4 if t < 12 else 0), 1)
        self.assertIn('未通过  友军数', text)
        self.run_pair(battle(duration=180), battle(duration=180))
        self.run_pair(battle(duration=178), battle(duration=178), 2)

    def test_no_fight_or_never_online(self):
        flat = '\n'.join(row.split(' enemies=')[0] + ' enemies=1500 hp=400.0' if ' enemies=' in row else row
                         for row in battle().splitlines())
        for other in (flat, battle(players=lambda _: 1), battle(complete=lambda _: False), battle(start=4000)):
            with self.subTest(head=other[:50]):
                self.run_pair(battle(), other, 2)

    def test_other_build_and_absent_evidence(self):
        for field in net.IDENTITY:
            meta = self.guest / net.META
            meta.write_text(json.dumps(self.meta | {field: 'd'*64}))
            self.run_pair(battle(), battle(), 2)
        meta.write_text('{}')
        self.run_pair(battle(), battle(), 2)
        meta.write_text(json.dumps(self.meta))
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(net.compare(self.host, self.host), 2)
            (self.guest / 'session.log').unlink()
            self.assertEqual(net.compare(self.host, self.guest), 2)
            meta.unlink()
            self.assertEqual(net.compare(self.host, self.guest), 2)

    def test_unusable_rows_and_copied_receipts(self):
        self.run_pair(battle(), battle().replace('0 mismatched', 'truncated'), 2)
        self.run_pair(battle(), battle().replace('checked/mismatched 89/0', 'cut'), 2)
        self.run_pair(battle(), battle().replace('blocks=172', 'blocks=unknown'), 2)
        self.run_pair(battle(), battle().replace(stamp(3614), stamp(3612)), 2)
        for root in (self.host, self.guest):
            (root / net.META).write_text(json.dumps(self.meta | {'log_ino': 83, 'prepared_at': 'before'}))
        self.run_pair(battle(), battle(), 2)

    def test_metrics_and_flags(self):
        for before, after, fail in (
            ('0 mismatched', '1 mismatched', '客人子弹多核'), ('73 parallel', '0 parallel', '客人子弹多核'),
            ('89/0', '89/1', '客人受伤通知'), (WAKE, '', '客人受伤通知'),
            (INSTALL[0], '', '客人子弹多核'), (INSTALL[1], '', '客人受伤通知'),
        ):
            with self.subTest(before=before):
                text = self.run_pair(battle(), battle().replace(before, after), 1)
                self.assertIn('未通过  ' + fail, text)
        errors = '\n'.join(stamp(500) + reason + ' extra' for reason in net.ERRORS)
        text = self.run_pair(errors + '\n' + battle(), battle(), 1)
        for reason in net.ERRORS:
            self.assertIn(reason, text)

    def test_midnight(self):
        for t in (86_340, 86_389, 7):
            a, b = battle(t), battle(t+37.5)
            self.assertEqual(len(net.parse(a.splitlines()).samples), 121)
            self.assertIn('-37.5', self.run_pair(a, b))

    def test_alignment_interpolates_between_guest_rows(self):
        a = net.parse(battle().splitlines())
        row = net.Sample
        guest = [row(3599000, True, 2, 105, 1, 1470, 77000),
                 row(3601000, True, 2, 135, 1, 1530, 83000)]
        frame = row(a.samples[0].ms, True, 2, 120, 1, 1500, 80000)
        self.assertEqual(list(net._pairs([frame], guest, 0)), [(frame, 0, 0, 0)])

    def test_player_gaps(self):
        for first, last, expected in ((80, 100, 0), (80, 140, 0), (80, 150, 1),
                                       (230, 250, 0), (224, 250, 1)):
            with self.subTest(gap=(first, last)):
                peer = battle(players=lambda t: 1 if first <= t < last else 2)
                parsed = net.parse(peer.splitlines())
                self.assertEqual(len(parsed.samples), 121)
                self.assertIn('240 秒', self.run_pair(battle(), peer, expected))

    def test_disconnect_outside_overlap(self):
        peer = battle(duration=300, players=lambda t: 1 if t >= 200 else 2)
        text = self.run_pair(battle(duration=200), peer, 1)
        self.assertIn('未通过  客人联机未断', text)
        self.assertEqual(text.count('未通过'), 1)

    def test_session_selection_and_partial_rows(self):
        old = battle(start=100).replace('0 mismatched', '2 mismatched')
        latest = battle(complete=lambda t: not 20 <= t <= 38, enemy=lambda t: 200 if 20 <= t <= 38 else 0)
        offline = battle(4000, players=lambda t: 1)
        data = net.parse((old + latest + offline).splitlines())
        self.assertEqual([x.ms for x in data.samples], list(range(3600000, 3840001, 2000)))
        self.assertEqual((data.parallel, data.bullet_bad, data.wake_bad), (73, 0, 0))
        self.run_pair(old + latest + offline, battle())

    def test_unscored_notes(self):
        extra = ['NET session on, this machine is the host', 'BULLETSTEP RESYNC 8', 'BULLETSTEP RESYNC 7',
                 "TEAMWAKE AA carries EDF6Coop's damage pre-filter: wakes pass it untouched",
                 'DAMAGESTATS so far: first', 'DAMAGESTATS so far: second', 'ROOM join refused']
        text = self.run_pair(battle() + '\n'.join(stamp(3880) + s for s in extra), battle())
        self.assertIn('BULLETSTEP RESYNC × 2', text)
        self.assertIn('TEAMWAKE carries EDF6Coop', text)
        self.assertNotIn('so far: first', text)
        self.assertIn('so far: second', text)


class Placement(unittest.TestCase):
    def setUp(self):
        import ctypes
        from unittest.mock import Mock
        with patch.object(ctypes, 'WinDLL', create=True, side_effect=lambda *a, **kw: Mock()):
            import drive
        import gen

        self.drive, self.gen = drive, gen
        scope = contextlib.ExitStack()
        self.addCleanup(scope.close)
        base = Path(scope.enter_context(tempfile.TemporaryDirectory()))
        self.game = base / 'game'
        self.plugins = self.game / 'Mods' / 'Plugins'
        self.plugins.mkdir(parents=True)
        self.out = base / 'result'
        self.build = base / 'candidate'
        self.build.mkdir()
        self.mission = Path(gen.mission_dir(str(self.game), gen.RANGE_MISSION))
        self.mission.mkdir(parents=True)
        self.log = self.plugins / net.LOG
        self.ini = self.plugins / 'EDF6VehicleCrew.ini'
        self.ini.write_bytes(b'[VehicleCrew]\r\nDebug=0\r\nPerfProbe=0\r\nCommandHintShown=0\r\n')
        for name in ('EDF6.exe', 'Root.cpk'):
            (self.game / name).write_bytes(b'fake')
        for name in net.PLUGINS:
            (self.plugins / name).write_bytes(b'installed')
            (self.build / name).write_bytes(b'candidate ' + name.encode())
        for name in gen.SCENARIO_FILES[:-1]:
            (self.mission / name).write_bytes(b'original ' + name.encode())
        self.originals = {p: (p.read_bytes(), p.stat().st_mtime_ns)
                          for directory in (self.mission, self.plugins) for p in directory.iterdir()}
        scope.enter_context(patch.dict(os.environ, EDF6_DIR=str(self.game), EDF6_QUEUE_DIR=str(base/'queue')))
        scope.enter_context(patch.object(net, 'BUILD', self.build))
        self.pids = scope.enter_context(patch.object(drive, 'game_pids', return_value=[]))
        scope.enter_context(patch.object(gen, 'installed', return_value=True))

        # Replace only the archive-backed looks at game content. The actual entry
        # point, plan, folder swaps, scenario generation and both backups run.
        stock = Mock()
        stock.read.return_value = b'{}'
        self.inputs = scope.enter_context(patch.object(gen, '_scenario_files', side_effect=lambda game, plan:
            (stock, plan, [], str(plan.waves.max_alive), b'points')))
        scope.enter_context(contextlib.redirect_stdout(io.StringIO()))
        scope.enter_context(contextlib.redirect_stderr(io.StringIO()))

    def finish(self):
        return net.main(['finish', str(self.out)])

    def assert_restored(self):
        for path, (data, stamp) in self.originals.items():
            self.assertEqual(path.read_bytes(), data)
            self.assertEqual(path.stat().st_mtime_ns, stamp)
        game = str(self.game)
        self.assertFalse(self.drive.anything_left(game))
        self.assertFalse(Path(self.gen.scenario_backup(game)).exists())
        self.assertFalse((self.mission / self.gen.MARKER).exists())
        self.assertFalse((self.plugins / net.META).exists())

    def rotate(self, n):
        for i in range(n):
            one = self.plugins / (net.LOG + '.1')
            if one.exists():
                one.replace(self.plugins / (net.LOG + '.2'))
            self.log.rename(one)
            self.log.write_bytes(f'part-{i}'.encode())

    def metadata(self):
        return json.loads((self.plugins / net.META).read_bytes())

    def test_cli_round_trip_with_both_dlls(self):
        self.assertEqual(net.main(['prepare']), 0)
        self.assertEqual(self.inputs.call_args.args[1].waves.max_alive, 1500)
        receipt = self.metadata()
        self.assertEqual(receipt['log_offset'], 0)
        self.assertEqual(receipt['log_ino'], self.log.stat().st_ino)
        self.assertEqual(receipt['scenario'], 'bench:1500')
        for name, k in zip(net.PLUGINS, ('crew_sha256', 'turret_sha256')):
            data = (self.build / name).read_bytes()
            self.assertEqual((self.plugins / name).read_bytes(), data)
            self.assertEqual(receipt[k], hashlib.sha256(data).hexdigest())
        self.assertEqual(receipt['mission_sha256'], net._mission_hash(self.mission))
        self.assertIn(b'Debug=1', self.ini.read_bytes())
        self.assertIn(b'PerfProbe=1', self.ini.read_bytes())
        self.log.write_text(battle(), encoding='utf8')
        (self.plugins / 'EDF6Coop.log').write_bytes(b'coop')
        self.assertEqual(self.finish(), 0)
        self.assertEqual((self.out / 'session.log').read_text(encoding='utf8'), battle())
        self.assertEqual((self.out / 'EDF6Coop.log').read_bytes(), b'coop')
        self.assertEqual(json.loads((self.out / net.META).read_bytes()), receipt)
        self.assert_restored()

    def test_existing_plugins_and_old_log_excluded(self):
        self.log.write_bytes(b'[00:00:00.000] BULLETSTEP installed\n[00:00:00.001] TEAMWAKE installed\n'
                             b'[00:00:00.002] BULLETSTEP MISMATCH\n[00:00:00.003] TEAMWAKE REFUSED\n')
        old = self.log.stat().st_size
        self.assertEqual(net.main(['prepare', 'bench:180', '--installed']), 0)
        self.assertEqual(self.inputs.call_args.args[1].waves.max_alive, 180)
        for name in net.PLUGINS:
            self.assertEqual((self.plugins / name).read_bytes(), b'installed')
        self.assertEqual(self.metadata()['log_offset'], old)
        with self.log.open('a', encoding='utf8') as out:
            out.write('\n'.join(battle().splitlines()[2:]))
        self.assertEqual(self.finish(), 0)
        parsed = net.parse((self.out / 'session.log').read_text(encoding='utf8').splitlines())
        self.assertFalse(parsed.installed)
        self.assertFalse(parsed.errors)
        self.assertEqual([x.name for x in net.judge(parsed, parsed, 0) if not x.ok],
                         ['房主子弹多核', '房主受伤通知', '客人子弹多核', '客人受伤通知'])
        self.assert_restored()

    def test_rotated_log(self):
        for moves in (1, 2):
            self.out = self.out.parent / f'result-{moves}'
            self.log.write_bytes(b'old')
            self.assertEqual(net.main(['prepare']), 0)
            receipt = self.metadata()
            with self.log.open('ab') as append:
                append.write(b'tail')
            self.rotate(moves)
            expected = b'tailpart-0' + (b'part-1' if moves == 2 else b'')
            self.assertEqual(net.since_prepare(self.plugins, receipt), expected)
            self.assertEqual(self.finish(), 0)
            self.assertEqual((self.out / 'session.log').read_bytes(), expected)
            self.assert_restored()

    def test_rotated_away(self):
        self.log.write_bytes(b'old')
        self.assertEqual(net.main(['prepare']), 0)
        self.rotate(3)
        self.assertIsNone(net.since_prepare(self.plugins, self.metadata()))
        self.assertEqual(self.finish(), 2)
        self.assertFalse((self.out / 'session.log').exists())
        for name in net.LOGS:
            self.assertEqual((self.plugins / name).read_bytes(), (self.out / name).read_bytes())
        self.assert_restored()

    def test_partial_rotation_and_truncation(self):
        self.log.write_bytes(b'old')
        self.assertEqual(net.main(['prepare']), 0)
        self.log.write_bytes(b'x')
        self.assertIsNone(net.since_prepare(self.plugins, self.metadata()))
        self.rotate(2)
        (self.plugins / (net.LOG + '.1')).unlink()
        self.assertIsNone(net.since_prepare(self.plugins, self.metadata() | {'log_offset': 0}))
        self.assertEqual(self.finish(), 2)
        self.assert_restored()

    def test_prepare_rollback(self):
        place = self.drive.place_file
        def interrupted(game, dest, data, **kw):
            if dest.endswith(net.PLUGINS[1]):
                raise OSError('simulated disk failure')
            place(game, dest, data, **kw)
        with patch.object(self.drive, 'place_file', side_effect=interrupted):
            with self.assertRaisesRegex(OSError, 'simulated disk failure'):
                net.prepare(str(self.game))
        self.assert_restored()

    def test_failure_to_restore_overrides_missing_evidence(self):
        self.assertEqual(net.main(['prepare']), 0)
        self.rotate(3)
        with patch.object(self.drive, 'restore_placed', side_effect=OSError('locked')) as restore, \
                patch.object(self.gen, 'restore_scenario', wraps=self.gen.restore_scenario) as undo:
            self.assertEqual(self.finish(), 1)
            restore.assert_called_once()
            undo.assert_called_once()
        self.assertTrue(self.drive.restore_placed(str(self.game)))
        self.assert_restored()

    def test_capture_precedes_restore(self):
        self.assertEqual(net.main(['prepare']), 0)
        self.log.write_bytes(b'captured')
        restore = self.drive.restore_placed
        steps = []

        def after_copy(game):
            steps.append((self.out / 'session.log').read_bytes())
            self.assertTrue((self.out / net.META).exists())
            return restore(game)
        with patch.object(self.drive, 'restore_placed', side_effect=after_copy):
            self.assertEqual(self.finish(), 0)
        self.assertEqual(steps, [b'captured'])
        self.assert_restored()

    def test_copy_failure_still_restores(self):
        self.assertEqual(net.main(['prepare']), 0)
        copy = net.shutil.copyfile
        def full(src, dest, *args, **kw):
            if Path(src).name == net.META:
                raise OSError('no space')
            return copy(src, dest, *args, **kw)
        with patch.object(net.shutil, 'copyfile', side_effect=full):
            self.assertEqual(self.finish(), 1)
        self.assert_restored()

    def test_running_game_is_never_touched(self):
        self.pids.return_value = [999]
        self.assertEqual(net.main(['prepare']), 1)
        self.inputs.assert_not_called()
        self.assert_restored()
        self.pids.return_value = []
        self.assertEqual(net.main(['prepare']), 0)
        self.pids.return_value = [999]
        self.assertEqual(self.finish(), 1)
        self.assertFalse(self.out.exists())
        self.assertTrue((self.plugins / net.META).is_file())
        self.pids.return_value = []
        self.assertEqual(self.finish(), 0)
        self.assert_restored()

    def test_preflight_and_foreign_placement(self):
        for scenario in ('M045', 'bench:0', 'stress:bad'):
            self.assertEqual(net.main(['prepare', scenario]), 2)
        (self.build / net.PLUGINS[1]).unlink()
        self.assertEqual(net.main(['prepare']), 1)
        self.inputs.assert_not_called()
        self.assert_restored()
        self.drive.place_file(str(self.game), 'Plugins/another-test', b'leave me')
        self.assertEqual(net.main(['prepare', '--installed']), 1)
        self.assertEqual(self.finish(), 2)
        self.assertEqual((self.plugins / 'another-test').read_bytes(), b'leave me')
        self.assertTrue(self.drive.restore_placed(str(self.game)))
        self.assert_restored()

    def test_finish_refuses_to_overwrite(self):
        self.assertEqual(net.main(['prepare']), 0)
        self.out.mkdir()
        (self.out / 'prior').write_bytes(b'keep')
        self.assertEqual(self.finish(), 2)
        self.assertEqual((self.out / 'prior').read_bytes(), b'keep')
        self.assertEqual(net.main(['prepare']), 1)
        self.out = self.out.parent / 'empty'
        self.out.mkdir()
        self.assertEqual(self.finish(), 0)
        self.assert_restored()

    def test_foreign_ini_is_preserved_and_original_kept(self):
        self.assertEqual(net.main(['prepare']), 0)
        self.ini.write_bytes(b'edited independently')
        self.assertEqual(self.finish(), 1)
        self.assertEqual(self.ini.read_bytes(), b'edited independently')
        manifest = self.drive._manifest(str(self.game))
        self.assertEqual(len(manifest), 1)
        kept = Path(self.drive.placed_dir(str(self.game))) / manifest[0]['kept']
        self.assertEqual(kept.read_bytes(), self.originals[self.ini][0])
        self.assertFalse(Path(self.gen.scenario_backup(str(self.game))).exists())

    def test_bad_capture_offset_cannot_read_old_logs(self):
        self.log.write_bytes(b'not part of the test')
        self.assertEqual(net.main(['prepare']), 0)
        meta = self.metadata()
        (self.plugins / net.META).write_text(json.dumps(meta | {'log_offset': 0}))
        self.assertEqual(self.finish(), 1)
        self.assertFalse(self.out.exists())
        self.assertEqual(self.log.read_bytes(), b'not part of the test')

    def test_cli_uses_explicit_game_dir_even_when_invalid(self):
        with patch.dict(os.environ, EDF6_DIR=str(self.game / 'not a game')), \
                patch.object(net.gamedir, 'find', side_effect=AssertionError('would inspect a real installation')):
            self.assertEqual(net.main(['prepare']), 2)
        self.assert_restored()

    def test_wrong_installed_plugin_cannot_be_certified(self):
        self.assertEqual(net.main(['prepare', '--installed']), 0)
        (self.plugins / net.PLUGINS[0]).write_bytes(b'changed in between')
        self.assertEqual(self.finish(), 2)
        self.assertFalse((self.out / 'session.log').exists())
        self.assertEqual((self.plugins / net.PLUGINS[0]).read_bytes(), b'changed in between')

    def test_separate_profile_and_vanilla_survive_both_mounts(self):
        mods, isolated = self.game / 'Mods', self.game / 'Mods-AllForces'
        mods.rename(isolated)
        mods.mkdir()
        (mods / 'private').write_bytes(b'vanilla')
        (self.game / 'ModLoader.ini').write_bytes(b'[ModLoader]\nRedirect=False\n')
        self.assertEqual(net.main(['prepare']), 0)
        self.assertEqual((mods / 'private').read_bytes(), b'vanilla')
        self.assertFalse(self.plugins.exists())
        (isolated / 'Plugins' / net.LOG).write_bytes(b'only this session')
        self.assertEqual(self.finish(), 0)
        self.assertEqual((self.out / 'session.log').read_bytes(), b'only this session')
        self.assertEqual((self.game / 'ModLoader.ini').read_bytes(), b'[ModLoader]\nRedirect=False\n')
        self.assertEqual((mods / 'private').read_bytes(), b'vanilla')
        for path, (data, _) in self.originals.items():
            self.assertEqual((isolated / path.relative_to(mods)).read_bytes(), data)


if __name__ == '__main__':
    unittest.main()
