"""tools/install_acceptance.py over a stand-in game folder: the installer stood in for, the renames, the list and the way back real."""
from __future__ import annotations

import contextlib
import io
import os
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

import install_acceptance as ia
import installer
import ledger
import modfiles

RUN = '0' * 32


class Cut(BaseException):
    """The process is gone here."""


class StandIn(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.game = str(Path(temp.name, 'game'))
        self.files = {'EDF6.exe': b'exe', 'Root.cpk': b'root', 'ModLoader.ini': b'[ModLoader]\n', ia.vanilla_launch.LAUNCHER: b'old launcher',
                      'Mods/Plugins/player.dll': b'the player', 'Mods-AllForces/Plugins/EDF6VehicleCrew.dll': b'the 12-21 build',
                      'Mods-AllForces/.edf6vc_files.json': b'{}'}
        for rel, data in self.files.items():
            modfiles.atomic_write(os.path.join(self.game, rel), data)
        os.makedirs(os.path.join(self.game, 'Mods-AllForces', 'MAP'))
        self.was = ia.listing(self.game)
        self.running = False
        self.during = lambda mode: None
        for target, name, value in (
                (ia, 'run_root', lambda: str(Path(temp.name, 'runs'))), (ia, 'FREE_NEEDED', 0), (ia, '_running', lambda: self.running),
                (ia.allforces_launch, 'edf6_running', lambda: self.running), (ia, '_child', self.child), (ia, 'verify', lambda _game: []),
                (ia.gamedir, 'edf_stamp', lambda _game: ia.gamedir.EDF_STAMP),
                (ia.vanilla_launch, 'save_root', lambda: str(Path(temp.name, 'saves'))),
                (ia, 'others', lambda _game, run: {ia.MARKER: run.encode(), 'Plugins/OTHERMOD.dll': b'another mod'})):
            patch = mock.patch.object(target, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        import call_weapons
        patch = mock.patch.multiple(call_weapons, stock=lambda *_a: b'', row_ids=lambda _data: ['stock'])
        patch.start()
        self.addCleanup(patch.stop)
        patch = mock.patch.dict(os.environ, {ia.gamelease.DIR_ENV: str(Path(temp.name, 'queue'))})
        patch.start()
        self.addCleanup(patch.stop)

    def child(self, mode: str, game: str, state: dict, _answers: str, _warm: bool) -> tuple[int, float]:
        """An installer that puts one file in the profile and one beside EDF6.exe, and takes them out again."""
        with ia.allforces_launch.mounted(game):
            dll, launcher = Path(game, 'Mods/Plugins/EDF6VehicleCrew.dll'), Path(game, ia.vanilla_launch.LAUNCHER)
            if mode == 'install':
                dll.write_bytes(b'this build')
                launcher.write_bytes(b'new launcher')
            elif mode == 'uninstall':
                dll.unlink()
                launcher.unlink()
            self.during(mode)
        return 0, 0.0

    def run_it(self, *argv: str) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = ia.main([*argv, '--game', self.game])
        return rc, out.getvalue()

    def assert_as_before(self) -> None:
        now = ia.listing(self.game)
        self.assertEqual(ia.differences(self.was, now), [])
        times = [k for k in self.was if not k.endswith('/') and self.was[k][1] != now[k][1]]
        self.assertEqual(times, [])                       # renamed and put back with its time, nothing written again


class Acceptance(StandIn):
    def test_a_clean_run_passes_and_leaves_the_folder_as_it_was(self) -> None:
        rc, out = self.run_it('run')
        self.assertEqual(rc, 0, out)
        self.assertIn('PASS', out)
        self.assert_as_before()

    def test_what_the_uninstall_does_to_another_mod_or_leaves_fails(self) -> None:
        def during(mode: str) -> None:
            if mode == 'uninstall':
                Path(self.game, 'Mods/Plugins/OTHERMOD.dll').write_bytes(b'touched')
                Path(self.game, 'Mods/MAP').mkdir()
                Path(self.game, 'Mods/MAP/AF_PLACE_X.PROPS').write_bytes(b'left')
        self.during = during
        rc, out = self.run_it('run')
        self.assertEqual(rc, 1)
        for line in ("FAIL changed, another mod's: Plugins/OTHERMOD.dll", 'FAIL left: MAP/', 'FAIL left: MAP/AF_PLACE_X.PROPS'):
            self.assertIn(line, out)
        self.assert_as_before()

    def test_ctrl_c_in_the_install_puts_everything_back(self) -> None:
        def during(_mode: str) -> None:
            raise KeyboardInterrupt
        self.during = during
        rc, out = self.run_it('run')
        self.assertEqual(rc, 1)
        self.assertIn('KeyboardInterrupt', out)
        self.assert_as_before()

    def test_a_run_killed_at_any_rename_is_put_back_by_restore(self) -> None:
        """No `finally` runs: the state as a power cut leaves it, then again cut inside the way back."""
        real = os.rename
        for had in (True, False):
            if not had:
                ia.shutil.rmtree(os.path.join(self.game, 'Mods-AllForces'))
                self.was = ia.listing(self.game)
            most = 0
            for at in range(40):
                for after in (False, True):               # before the rename, or just after it
                    count = [0]

                    def cut(src: str, dst: str) -> None:
                        count[0] += 1
                        if count[0] == at + 1 and not after:
                            raise Cut
                        real(src, dst)
                        if count[0] == at + 1:
                            raise Cut
                    with self.subTest(had=had, at=at, after=after), contextlib.redirect_stdout(io.StringIO()):
                        with mock.patch.object(ia.allforces_launch, 'unmount', lambda _g: False), mock.patch.object(os, 'rename', cut), \
                                contextlib.suppress(Cut):
                            state = ia.begin(self.game)
                            ia.swap(self.game, state)
                            ia.allforces_launch.mount(self.game)
                        most = max(most, count[0])
                        count[0] = at - 1                  # and the way back cut at one of its first renames
                        after = False
                        with mock.patch.object(os, 'rename', cut), contextlib.suppress(Cut):
                            ia.restore(self.game)
                        self.assertEqual(ia.restore(self.game), [])
                        self.assert_as_before()
                if at >= most:
                    break
            self.assertGreaterEqual(most, 3)

    def test_a_profile_that_is_not_the_runs_is_never_deleted(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()):
            ia.swap(self.game, ia.begin(self.game))
        os.remove(os.path.join(self.game, 'Mods-AllForces', ia.MARKER))
        rc, out = self.run_it('restore')
        self.assertEqual(rc, 1)                            # told: a folder more than before
        left = [n for n in os.listdir(self.game) if n.startswith(ia.LEFT)]
        self.assertEqual(len(left), 1)
        self.assertEqual(Path(self.game, left[0], 'Plugins/OTHERMOD.dll').read_bytes(), b'another mod')
        self.assertEqual(Path(self.game, 'Mods-AllForces/Plugins/EDF6VehicleCrew.dll').read_bytes(), b'the 12-21 build')

    def test_the_game_running_stops_it(self) -> None:
        self.running = True
        with mock.patch.object(ia.gamelease, 'lease', side_effect=AssertionError('queued')):
            self.assertEqual(self.run_it('run')[0], 1)
        self.assert_as_before()

    def test_the_game_started_during_the_run_is_left_alone(self) -> None:
        def during(mode: str) -> None:
            self.running = mode == 'install'
        self.during = during
        rc, out = self.run_it('run')
        self.assertEqual(rc, 1)
        self.assertIn('restore --game', out)
        self.running = False
        self.assertEqual(self.run_it('run')[0], 1)         # nothing new over a run that is not put back
        self.assertEqual(self.run_it('restore')[0], 0)
        self.assert_as_before()

    def test_dry_writes_nothing_and_does_not_queue(self) -> None:
        with mock.patch.object(ia.gamelease, 'lease', side_effect=AssertionError('queued')):
            self.assertEqual(self.run_it('dry')[0], 0)
            self.assertEqual(self.run_it('run', '--dry')[0], 0)
        self.assert_as_before()
        self.assertFalse(os.path.exists(ia.run_root()))


class Update(StandIn):
    """--profile: an older version's profile, a player's files in it, updated, uninstalled."""
    OLD = {'.edf5campaign.json': b'{"files": {"MISSION/OURS/MISSION.BVM": "x"}}',
           '.edf6vc_mappool.json': b'{"MAP/PLAYER.MAC": 1}', 'Plugins/EDF6VehicleCrew.dll': b'old', 'Plugins/EDF6VehicleCrew.log': b'log',
           'MAP/OLD.MAC': b'old map', 'MISSION/OURS/MISSION.BVM': b'old mission', 'MAP/PLAYER.MAC': b'the player\'s map',
           'OBJECT/LANDSHIP.SGO': b'a separate tool\'s', 'Plugins/EDF6VehicleCrew_ult_beam.wav': b'a recording',
           'Plugins/EDF6VehicleCrew.outfit41.ini': b'chosen', 'Plugins/EDF6VehicleCrew.hang.dmp': b'dump',
           'Plugins/EDF6Coop.dll': b'coop', 'Plugins/EDF6Coop.ini.bak-ip': b'coop ini'}
    OURS = {'.edf6vc_files.json', '.edf5campaign.json', '.edf6vc_mappool.json', 'Plugins/EDF6VehicleCrew.dll',
            'Plugins/EDF6VehicleCrew.log', 'Plugins/EDF6VehicleCrew.hang.dmp', 'MAP/OLD.MAC', 'MISSION/OURS/MISSION.BVM'}

    def setUp(self) -> None:
        super().setUp()
        self.old = os.path.join(os.path.dirname(self.game), 'old')
        self.stay: set[str] = set()
        for rel, data in self.OLD.items():
            modfiles.atomic_write(os.path.join(self.old, rel), data)
        with tempfile.TemporaryDirectory() as root:        # a ledger as the old version kept it
            led = ledger.Ledger(root)
            led.put('worldmap', 'MAP/OLD.MAC', b'old map')
            led.put('land-battleship', 'OBJECT/LANDSHIP.SGO', b'a separate tool\'s')
            led.compact()
            for path in Path(root, 'Mods').glob('.edf6vc_files.*'):
                modfiles.atomic_write(os.path.join(self.old, path.name), path.read_bytes())
        os.makedirs(os.path.join(self.old, 'UI', 'PLAYERS_EMPTY'))

    def child(self, mode: str, game: str, state: dict, answers: str, warm: bool) -> tuple[int, float]:
        rc = super().child(mode, game, state, answers, warm)
        profile = Path(game, 'Mods-AllForces')
        if mode == 'install':
            if not (profile / '.edf6vc_files.json').is_file():
                modfiles.atomic_write(str(profile / '.edf6vc_files.json'), b'{}')
        elif mode == 'uninstall':
            with ia.allforces_launch.mounted(game):
                led = ledger.Ledger(game)
                for rel in self.OURS - self.stay - {'.edf6vc_files.json'}:
                    Path(game, 'Mods', rel).unlink(missing_ok=True)
                if 'MAP/OLD.MAC' in led.files and 'MAP/OLD.MAC' not in self.stay:
                    led.release('worldmap')
                if not led.files:
                    for path in Path(game, 'Mods').glob('.edf6vc_files.*'):
                        path.unlink()
            installer.remove_empty(str(profile), {'MISSION/OURS'})
        return rc

    def test_an_update_that_leaves_nothing_and_touches_nobody_passes(self) -> None:
        kept = os.path.join(os.path.dirname(self.game), 'kept')
        rc, out = self.run_it('run', '--profile', self.old, '--keep', kept)
        self.assertEqual(rc, 0, out)
        self.assertIn('没有登记的 6 个', out)
        self.assertFalse(os.path.exists(self.old))         # used up, what is left of it kept beside
        self.assertEqual(self.left()['Plugins/EDF6Coop.dll'], b'coop')
        self.assertEqual(Path(kept, 'Plugins/EDF6VehicleCrew.dll').read_bytes(), b'this build')
        self.assert_as_before()
        rc, out = self.run_it('run', '--profile', self.old, '--keep', kept)
        self.assertEqual(rc, 1)                            # no such profile, and the copy is there already
        self.assert_as_before()

    def test_a_kept_profile_is_run_again(self) -> None:
        kept = os.path.join(os.path.dirname(self.game), 'kept')
        rc, out = self.run_it('run', '--profile', self.old, '--keep', kept)     # with a player's files in it
        self.assertEqual(rc, 0, out)
        was = Path(kept, ia.MARKER).read_bytes()
        rc, out = self.run_it('run', '--profile', kept)
        self.assertEqual(rc, 0, out)
        self.assertNotIn(was.decode(), out)                # it is this run's now, and cleared as such
        self.assertFalse(os.path.exists(kept))
        self.assert_as_before()

    def test_a_profile_whose_install_fails_goes_back_where_it_was(self) -> None:
        """Hours of generated files are in it. Cut off too, at any rename; from the uninstall on it is used up."""
        def fails(mode: str) -> None:
            if mode == 'install':
                raise KeyboardInterrupt
        self.during = fails
        rc, out = self.run_it('run', '--profile', self.old)
        self.assertEqual(rc, 1, out)
        self.assert_as_before()
        self.assertEqual(Path(self.old, 'MAP/OLD.MAC').read_bytes(), b'old map')
        real = os.rename
        for at in range(1, 4):                             # killed at each of the way in's
            count = [0]

            def cut(src: str, dst: str) -> None:
                count[0] += 1
                if count[0] == at:
                    raise Cut
                real(src, dst)
            with self.subTest(at=at), contextlib.redirect_stdout(io.StringIO()):
                with mock.patch.object(os, 'rename', cut), contextlib.suppress(Cut):
                    ia.swap(self.game, ia.begin(self.game), self.old)
                self.assertEqual(ia.restore(self.game), [])
                self.assert_as_before()
                self.assertEqual(Path(self.old, 'MAP/OLD.MAC').read_bytes(), b'old map')
        self.during = lambda mode: None
        rc, out = self.run_it('run', '--profile', self.old)     # and it still tells whose is what
        self.assertEqual(rc, 0, out)
        self.assertFalse(os.path.exists(self.old))
        self.assert_as_before()

    def left(self) -> dict[str, bytes]:
        """The one profile kept beside --profile's path."""
        at, = Path(self.old).parent.glob('old.left-*')
        return {f.relative_to(at).as_posix(): f.read_bytes() for f in at.rglob('*') if f.is_file()}

    def test_a_profile_is_never_deleted(self) -> None:
        """It may not have been a copy: with its uninstall begun, or something else at its path by then, it stays under another name."""
        def cut_off(mode: str) -> None:
            if mode == 'uninstall':
                raise KeyboardInterrupt
        self.during = cut_off
        rc, out = self.run_it('run', '--profile', self.old)
        self.assertEqual(rc, 1, out)
        self.assertFalse(os.path.exists(self.old))
        self.assertEqual(self.left()['MAP/PLAYER.MAC'], b'the player\'s map')
        self.assertIn('old.left-', out)
        self.assert_as_before()

    def test_a_profile_whose_path_is_taken_by_then_is_never_deleted(self) -> None:
        def taken(mode: str) -> None:
            if mode == 'install':
                modfiles.atomic_write(os.path.join(self.old, 'x.txt'), b'another')
                raise KeyboardInterrupt
        self.during = taken
        rc, out = self.run_it('run', '--profile', self.old)
        self.assertEqual(rc, 1, out)
        self.assertEqual(os.listdir(self.old), ['x.txt'])
        left = self.left()
        self.assertEqual(left['MAP/PLAYER.MAC'], b'the player\'s map')
        self.assertIn(ia.THEIRS, left)                     # it can be run again from there
        self.assert_as_before()

    def test_staged_with_its_path_taken_is_never_deleted(self) -> None:
        real = os.rename

        def cut(src: str, dst: str) -> None:
            real(src, dst)
            if dst.endswith(ia.STAGED):
                raise Cut
        with contextlib.redirect_stdout(io.StringIO()):
            with mock.patch.object(os, 'rename', cut), contextlib.suppress(Cut):
                ia.swap(self.game, ia.begin(self.game), self.old)
            modfiles.atomic_write(os.path.join(self.old, 'x.txt'), b'another')
            self.assertEqual(ia.restore(self.game), [])
        self.assertEqual(self.left()['MAP/OLD.MAC'], b'old map')
        self.assert_as_before()

    def test_a_separate_tools_map_stays_and_stays_that_tools(self) -> None:
        """Its maps get and lose our layers, each under its name in the ledger; other bytes than the ledger's, or none, fail."""
        rel = 'OBJECT/LANDSHIP.SGO'

        def layers(mode: str) -> None:
            ledger.Ledger(self.game).put('land-battleship', rel, mode.encode())

        def behind_its_back(mode: str) -> None:
            Path(self.game, 'Mods', rel).write_bytes(mode.encode())

        def gone(mode: str) -> None:
            Path(self.game, 'Mods', rel).unlink(missing_ok=True)
        for during, want in ((layers, None), (behind_its_back, 'changed'), (gone, 'gone')):
            spare = self.old + during.__name__
            ia.shutil.copytree(self.old, spare)
            self.during = lambda mode, during=during: during(mode) if mode != 'install' else None
            rc, out = self.run_it('run', '--profile', spare)
            self.assertEqual([line for line in out.splitlines() if line.startswith('FAIL ')],
                             [] if want is None else [f"FAIL {want}, another mod's: {rel}"], out)
            self.assertEqual(rc, int(want is not None))
            self.assert_as_before()

    def test_an_old_file_left_and_a_players_file_gone_fail(self) -> None:
        self.stay = {'MAP/OLD.MAC', 'MISSION/OURS/MISSION.BVM'}
        self.during = lambda mode: Path(self.game, 'Mods/Plugins/EDF6Coop.dll').unlink() if mode == 'uninstall' else None
        rc, out = self.run_it('run', '--profile', self.old)
        self.assertEqual(rc, 1)
        for line in ("FAIL gone, another mod's: Plugins/EDF6Coop.dll", "FAIL left, the old version's: MAP/OLD.MAC",
                     "FAIL left, the old version's: MISSION/OURS/MISSION.BVM"):
            self.assertIn(line, out)
        self.assert_as_before()

    def test_the_machines_own_profile_is_not_used_up(self) -> None:
        modfiles.atomic_write(os.path.join(self.game, 'Mods-AllForces', '.edf6vc_files.json'), b'{}')
        self.was = ia.listing(self.game)
        rc, out = self.run_it('run', '--profile', os.path.join(self.game, 'Mods-AllForces'))
        self.assertEqual(rc, 1)
        self.assertIn('在游戏目录里', out)
        self.assert_as_before()


class EmptyFolders(unittest.TestCase):
    def test_a_folder_in_use_is_left_and_said_and_the_others_go(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            for d in ('MAP/OPEN', 'MISSION/OURS', 'WEAPON'):
                os.makedirs(os.path.join(root, d))
            Path(root, 'WEAPON/theirs.sgo').write_bytes(b'x')
            real = os.rmdir

            def busy(path: str, *a: object, **k: object) -> None:
                if os.path.basename(path) == 'OPEN':
                    raise PermissionError(13, 'in use', path)
                real(path, *a, **k)
            out = io.StringIO()
            with mock.patch.object(os, 'rmdir', busy), contextlib.redirect_stdout(out):
                installer.remove_empty(root, {'MAP/OPEN', 'MISSION/OURS', 'WEAPON', 'GONE'})
            self.assertEqual(sorted(os.listdir(root)), ['MAP', 'WEAPON'])
            self.assertEqual(len(out.getvalue().splitlines()), 1)
            self.assertIn('OPEN', out.getvalue())


class Verify(unittest.TestCase):
    def test_a_pack_that_is_not_what_its_list_says_is_reported(self) -> None:
        """One byte of a pack of objects turned over, its size kept; the pack beside it whole."""
        import worldbuildings_pack as wb
        with tempfile.TemporaryDirectory() as root:
            maps, packs = Path(root, 'Mods', 'MAP'), {'EDF6BLD_SAKAE_0000.RAB': b'the first pack', 'EDF6BLD_SAKAE_0001.RAB': b'the second pack'}
            for name, data in packs.items():
                modfiles.atomic_write(str(maps / name), data)
            modfiles.atomic_write(str(maps / 'AF_PLACE_SAKAE.PACKS'), wb.pack_list({n: (len(d), zlib.crc32(d)) for n, d in packs.items()}))

            def said() -> list[str]:
                with mock.patch.object(wb, 'installed', lambda _root: {'SAKAE': ''}), contextlib.redirect_stdout(io.StringIO()):
                    return [w for w in ia.verify(root) if 'is not what its PACKS lists' in w]
            self.assertEqual(said(), [])
            modfiles.atomic_write(str(maps / 'EDF6BLD_SAKAE_0001.RAB'), b'the Second pack')
            self.assertEqual(said(), ['SAKAE: EDF6BLD_SAKAE_0001.RAB is not what its PACKS lists'])


    def test_a_block_pool_of_an_old_install_is_reported(self) -> None:
        """The plugin refuses a STREAM of another version, and one whose blocks the MAC and MAD of another install put elsewhere."""
        import streamworld
        with tempfile.TemporaryDirectory() as root:
            self.assertIn('AF_STREAM_RANGE.STREAM', ia.pool_problems(root)[0])
            stream = streamworld.pack_stream()
            for kind, data in (('STREAM', stream[:4] + b'\2' + stream[5:]), ('MAC', b'mac'), ('MAD', b'mad')):
                modfiles.atomic_write(os.path.join(root, 'Mods', 'MAP', f'AF_STREAM_RANGE.{kind}'), data)
            for k in range(streamworld.POOL):
                modfiles.atomic_write(os.path.join(root, 'Mods', 'MAP', streamworld.file_name(k)), b'fmb')
            self.assertIn('version 2', ia.pool_problems(root)[0])
            modfiles.atomic_write(os.path.join(root, 'Mods', 'MAP', 'AF_STREAM_RANGE.STREAM'), stream)
            with mock.patch.object(streamworld, 'problems', side_effect=lambda files: [f'{n} {files[n]!r}' for n in ('IG_HEIGEN601.MAC', 'IG_HEIGEN601.MAD')]):
                self.assertEqual(ia.pool_problems(root), ["the block pool: IG_HEIGEN601.MAC b'mac'", "the block pool: IG_HEIGEN601.MAD b'mad'"])


class Gentle(unittest.TestCase):
    def test_the_installer_takes_no_more_workers_than_its_cores(self) -> None:
        """Under tools/gentle.py (EDF6_GENTLE_CORES=4) it started as many as for the whole machine, on four cores."""
        import edf41_maps
        import model_workers
        with mock.patch('procpriority.usable_cores', return_value=4), mock.patch('os.cpu_count', return_value=16), \
                mock.patch.object(model_workers, 'available_memory', return_value=64 << 30):
            self.assertEqual((model_workers.worker_count(), model_workers.group_workers(), edf41_maps.workers()), (2, 1, 2))


class Killed(unittest.TestCase):
    def test_its_installer_ends_with_it(self) -> None:
        """Killed alone, it left its installer writing into the game's folder with nobody to put it back."""
        sleeper = "import subprocess, sys; p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(120)']); print(p.pid, flush=True); p.wait()"
        code = (f'import install_acceptance as ia\nia.gamedir.is_game = lambda _g: True\nia.run = lambda *_a: exec({sleeper!r}) or 0\n'
                "ia.main(['run', '--game', '.'])")
        script = subprocess.Popen([sys.executable, '-c', code], stdout=subprocess.PIPE)
        self.addCleanup(script.stdout.close)
        child = int(script.stdout.readline())
        self.assertTrue(ia._alive(child))
        script.kill()
        script.wait()
        for _ in range(100):
            if not ia._alive(child):
                return
        subprocess.run(['taskkill', '/PID', str(child), '/F'], capture_output=True)
        self.fail('the installer outlived the script')


if __name__ == '__main__':
    unittest.main()
