"""A real-game test goes to a laptop when there is one (pylib/live_place.py), with the local files its command names
(tools/remote_live.py localize). Offline: no laptop, no game."""
import contextlib
import io
import json
import os
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import Mock, patch

import live_place
import remote_live
import remote_live_agent

SCRIPT = os.path.join(live_place.ROOT, 'tests', 'autopilot', 'drive.py')


class HandOver(unittest.TestCase):
    def go(self, args, laptops, env=None, launches=None):
        """(ran here, the command handed over)"""
        with tempfile.TemporaryDirectory() as d:
            config = os.path.join(d, 'remote-live.json')
            if laptops is not None:
                with open(config, 'w', encoding='utf-8') as f:
                    json.dump(laptops, f)
            here, child = Mock(return_value=0), Mock(return_value=Mock(returncode=live_place.NOT_RUN))
            base = {k: v for k, v in os.environ.items() if k != live_place.HERE}
            with patch.object(live_place, 'CONFIG', config), patch.object(live_place.subprocess, 'run', child), \
                    patch.object(sys, 'argv', ['x', *args]), patch.dict(os.environ, base | (env or {}), clear=True):
                rc = live_place.run(here, SCRIPT, launches)
        self.assertEqual(rc, 0 if here.called else live_place.NOT_RUN)
        return here.called, child.call_args and child.call_args[0][0][2:]

    def test_goes_to_the_laptop(self):
        self.assertEqual(self.go(['run', 'range'], {'a': {}}), (False, ['run', 'tests/autopilot/drive.py', 'run', 'range']))

    def test_stays_here(self):
        for args, laptops, env, launches in (
                (['run'], None, None, None), (['run'], {}, None, None), (['run'], {'a': {}}, {live_place.HERE: '1'}, None),
                (['--help'], {'a': {}}, None, None), (['--report=x'], {'a': {}}, None, None), (['restore'], {'a': {}}, None, lambda a: a[:1] == ['run'])):
            with self.subTest(args=args, laptops=laptops, env=env):
                self.assertEqual(self.go(args, laptops, env, launches), (True, None))


class Localize(unittest.TestCase):
    def test_paths(self):
        with tempfile.TemporaryDirectory() as root, tempfile.TemporaryDirectory() as other:
            def make(folder, *names):
                for name in names:
                    path = os.path.join(folder, *name.split('/'))
                    os.makedirs(os.path.dirname(path), exist_ok=True)
                    with open(path, 'w', encoding='utf-8') as f:
                        f.write(name)
                return os.path.join(folder, *names[0].split('/'))
            case = make(root, 'tmp/case.json')
            dll = make(other, 'EDF6VehicleCrew.dll', 'EDF6AutoTurret.dll', 'notes.txt')
            make(other, 'assets/a/b.sgo')
            with patch.object(remote_live, 'ROOT', root):
                args, files = remote_live.localize([
                    's.py', 'run', 'range:8', '--ini', 'KEY=1', case, f'{dll}=Plugins/EDF6VehicleCrew.dll',
                    os.path.join(other, 'assets'), os.path.join(root, 'build', 'new'), os.path.join(other, 'run.log'), 'run.log'])
        self.assertEqual(args, ['s.py', 'run', 'range:8', '--ini', 'KEY=1', 'tmp/case.json',
                                'inputs/1/EDF6VehicleCrew.dll=Plugins/EDF6VehicleCrew.dll', 'inputs/3/assets', 'build/new',
                                'out/run.log', 'run.log'])
        self.assertEqual(sorted(files), ['inputs/1/EDF6AutoTurret.dll', 'inputs/1/EDF6VehicleCrew.dll',
                                         'inputs/3/assets/a/b.sgo', 'tmp/case.json'])


    def test_a_build_folder_sends_only_what_is_read(self):
        with tempfile.TemporaryDirectory() as build:
            for name in ('Mods/Plugins/EDF6VehicleCrew.dll', 'EDF6VehicleCrew.map', 'huge.obj'):
                path = os.path.join(build, *name.split('/'))
                os.makedirs(os.path.dirname(path), exist_ok=True)
                open(path, 'w').close()
            args, files = remote_live.localize(['s.py', '--build', build])
        at = 'inputs/0/' + os.path.basename(build)
        self.assertEqual(args, ['s.py', '--build', at])
        self.assertEqual(sorted(files), [f'{at}/EDF6VehicleCrew.map', f'{at}/Mods/Plugins/EDF6VehicleCrew.dll'])

    def test_this_builds_plugins_whatever_folder_it_is_typed_in(self):
        args = remote_live.with_plugins(['tests/autopilot/drive.py', 'run', 'range'])
        self.assertIn(os.path.join(remote_live.ROOT, remote_live.CREW) + '=Plugins/EDF6VehicleCrew.dll', args)
        self.assertEqual(remote_live.under(args[4].partition('=')[0], remote_live.ROOT), remote_live.CREW)

    def test_drive_plugins_by_destination(self):
        start = ['tests/autopilot/drive.py', 'run', 'range']
        crew = os.path.join(remote_live.ROOT, remote_live.CREW) + '=Plugins/EDF6VehicleCrew.dll'
        turret = os.path.join(remote_live.ROOT, remote_live.TURRET) + '=Plugins/EDF6AutoTurret.dll'
        for options, append in (
                (['--installed'], []),
                (['--installed', '--place', 'local=OBJECT/example'], []),
                (['--place', r'local.dll=plugins\EDF6vehicleCrew.dll'], ['--place', turret]),
                (['--place', r'local.dll=Plugins\EDF6AutoTurret.dll'], ['--place', crew]),
                (['--place', 'EDF6VehicleCrew.dll=OTHER/something'], ['--place', crew, '--place', turret]),
                (['--cmd', 'EDF6VehicleCrew.dll'], ['--place', crew, '--place', turret]),
                (['--cmd', '--installed'], ['--place', crew, '--place', turret])):
            with self.subTest(options):
                self.assertEqual(remote_live.with_plugins(start + options), start + options + append)
        with self.assertRaisesRegex(SystemExit, '--installed.*--place'):
            remote_live.with_plugins(start + ['--installed', '--place', turret])
        for invalid in (['--place'], ['--place', 'local.dll']):
            with self.assertRaisesRegex(SystemExit, '--place'):
                remote_live.with_plugins(start + invalid)
        for args in (['tests/autopilot/drive.py', 'restore'], ['tools/perfrun.py', 'run']):
            self.assertEqual(remote_live.with_plugins(args), args)


class DriveUpload(unittest.TestCase):
    """Enter remote_live at the CLI. Package a scratch job, without connecting to a laptop."""

    script = 'tests/autopilot/drive.py'

    def package(self, built, *options):
        def capture(cfg, archive, dest):
            with tarfile.open(archive) as job:
                self.spec = json.loads(job.extractfile('job.json').read())

        self.spec = None
        with tempfile.TemporaryDirectory() as root:
            for name in (self.script, *built):
                path = os.path.join(root, name)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, 'wb') as f:
                    f.write(name.encode('utf-8'))
            with patch.object(remote_live, 'ROOT', root), \
                    patch.object(remote_live, 'OUT', os.path.join(root, 'out')), \
                    patch.object(remote_live, 'config', return_value={'test': {}}), \
                    patch.object(remote_live, 'laptop', return_value={}), \
                    patch.object(remote_live, 'probe', return_value=0), \
                    patch.object(remote_live, 'ensure_python'), \
                    patch.object(remote_live, 'fetch', return_value=0), \
                    patch.object(remote_live, 'unpack', side_effect=capture), \
                    patch.object(remote_live.subprocess, 'run', return_value=Mock(stdout=self.script.encode() + b'\0')):
                self.assertEqual(remote_live.main(['run', self.script, 'run', 'RM015', *options]), 0)
        return self.spec

    def test_default_drive_package_includes_both_plugins(self):
        job = self.package(remote_live.BUILT)
        self.assertEqual(job['args'], [self.script, 'run', 'RM015',
                                       '--place', remote_live.CREW + '=Plugins/EDF6VehicleCrew.dll',
                                       '--place', remote_live.TURRET + '=Plugins/EDF6AutoTurret.dll'])
        self.assertEqual(set(job['sha256']), set(remote_live.BUILT))

    def test_drive_packages_local_map_codec_without_installing_it(self):
        job = self.package((*remote_live.BUILT, remote_live.NATIVE))
        self.assertIn(remote_live.NATIVE, job['sha256'])
        self.assertFalse(any(remote_live.NATIVE in arg for arg in job['args']))

    def test_missing_plugin_blocks_transfer(self):
        for missing in remote_live.BUILT:
            with self.subTest(missing), self.assertRaisesRegex(SystemExit, 'build first.*' + missing):
                self.package([name for name in remote_live.BUILT if name != missing])
            self.assertIsNone(self.spec)

    def test_missing_explicit_candidate_never_sent(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = os.path.join(tmp, 'candidate.dll')
            with self.assertRaisesRegex(SystemExit, 'missing --place source .*candidate.dll'):
                self.package(remote_live.BUILT, '--place', source + '=Plugins/EDF6VehicleCrew.dll')
        self.assertIsNone(self.spec)

    def test_installed_package_needs_only_the_probe(self):
        job = self.package([remote_live.AUTOPILOT], '--installed')
        self.assertEqual(job['args'], [self.script, 'run', 'RM015', '--installed'])
        self.assertEqual(set(job['sha256']), {remote_live.AUTOPILOT})
        with self.assertRaisesRegex(SystemExit, 'build first.*EDF6Autopilot'):
            self.package([], '--installed')
        self.assertIsNone(self.spec)


class WhichLaptop(unittest.TestCase):
    def go(self, probes, answers):
        """(exit code, laptops it was sent to) of a run: each laptop's probe answers in turn, each upload's outcome."""
        sent, states = [], {name: iter(p) for name, p in probes.items()}

        def upload(cfg, args, anyway):
            sent.append(cfg)
            if answers[len(sent) - 1] is None:
                raise ConnectionError('cut')
            return 'job'
        with patch.object(remote_live, 'OUT', 'none'), patch.object(remote_live, 'laptop', lambda n: n), \
                patch.object(remote_live, 'probe', lambda c: next(states[c])), patch.object(remote_live, 'upload', upload), \
                patch.object(remote_live.os, 'makedirs'), patch('builtins.open'), patch.object(remote_live.time, 'sleep'), \
                patch.object(remote_live, 'fetch', lambda c, j: answers[len(sent) - 1]):
            return remote_live.run(list(probes), ['s.py'], False), sent

    def test_order(self):
        no, busy = remote_live.REFUSED, remote_live.BUSY
        for probes, answers, want in (
                ({'a': [1], 'b': [0]}, [0], (0, ['b'])),                      # the free one
                ({'a': [1, 1, 0], 'b': [1, 1]}, [0], (0, ['a'])),             # both run tests: the first to be free
                ({'a': [0, 0]}, [busy, 0], (0, ['a', 'a'])),                  # another session was faster: again
                ({'a': [0], 'b': [0]}, [None, 1], (1, ['a', 'b'])),           # a failed test is the answer
                ({'a': [0], 'b': [255]}, [no], (no, ['a']))):                 # its owner is there, the other is off
            with self.subTest(probes=probes, answers=answers):
                self.assertEqual(self.go(probes, answers), want)


class Installed(unittest.TestCase):
    def test_check_finds_the_pack_mounted_or_not(self):
        import gamedir
        for mods, want in (('Mods-AllForces', 'OK'), ('Mods', 'OK'), (None, 'MISSING')):
            with self.subTest(mods=mods), tempfile.TemporaryDirectory() as game:
                os.makedirs(os.path.join(game, 'Mods', 'Plugins'))    # the owner's own Mods is there all the same
                if mods:
                    os.makedirs(os.path.join(game, mods), exist_ok=True)
                    open(os.path.join(game, mods, '.edf6vc_files.json'), 'w').close()
                out = io.StringIO()
                with patch.object(gamedir, 'find', lambda: game), patch.object(gamedir, 'edf_stamp', lambda g: None), \
                        patch.object(remote_live_agent.subprocess, 'run', Mock(return_value=Mock(stdout=''))), \
                        patch.object(remote_live_agent, 'epic_services', lambda: True), \
                        patch.object(remote_live_agent, 'on_battery', lambda: False), contextlib.redirect_stdout(out):
                    remote_live_agent.check()
                row = next(line for line in out.getvalue().splitlines() if 'EDF6VehicleCrew installed' in line)
                self.assertEqual(row.split()[0], want)


if __name__ == '__main__':
    unittest.main()
