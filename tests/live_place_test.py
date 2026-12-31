"""A real-game test goes to a laptop when there is one (pylib/live_place.py), with the local files its command names
(tools/remote_live.py localize). Offline: no laptop, no game."""
import json
import os
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

import live_place
import remote_live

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
                (['--help'], {'a': {}}, None, None), (['restore'], {'a': {}}, None, lambda a: a[:1] == ['run'])):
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


if __name__ == '__main__':
    unittest.main()
