"""The in-game feedback's machine id and log pack (src/feedback_core.h) against the installer's own (tools/testhub.py)."""
import os
import subprocess
import sys
import tempfile
import unittest
import zipfile

import testhub

EXE = os.environ.get('EDF6_FEEDBACK_CORE_TEST', '')
GUIDS = ['0a1b2c3d-1111-2222-3333-444455556666', ' 0A1B2C3D-AAAA-BBBB-CCCC-DDDDEEEEFFFF\t']


class FeedbackCore(unittest.TestCase):
    def test_same_machine_and_readable_zip(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'logs.zip')
            out = subprocess.run([EXE, path, *GUIDS], capture_output=True, text=True, timeout=60)
            self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
            hashes = [line[5:] for line in out.stdout.splitlines() if line.startswith('HASH ')]
            self.assertEqual(hashes, [testhub.machine_hash(g) for g in GUIDS])
            with zipfile.ZipFile(path) as z:
                self.assertIsNone(z.testzip())
                self.assertEqual(z.namelist(), ['Plugins/EDF6VehicleCrew.log', 'Plugins/中.ini', 'empty.txt'])
                self.assertEqual(z.read('Plugins/EDF6VehicleCrew.log'), b'a' * 100000 + b'\n')
                self.assertEqual(z.read('Plugins/中.ini'), b'k=1\n')
                self.assertEqual(z.read('empty.txt'), b'')

    def test_limits_match_the_installer(self):
        with open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'src', 'feedback_core.h'),
                  encoding='utf-8') as f:
            text = f.read()
        for name, value in (('kUploadMost', testhub.FEEDBACK_UPLOAD), ('kLogsMost', testhub.FEEDBACK_LOGS),
                            ('kLogTail', testhub.LOG_TAIL)):
            self.assertIn(f'{name}={value >> 20}u<<20;', text)
        self.assertIn(f'kMachineSalt[]="{testhub.MACHINE_SALT}"', text)


if __name__ == '__main__':
    sys.exit(unittest.main())
