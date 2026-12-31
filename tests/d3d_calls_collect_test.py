"""D3D11 launch options and local collection in a scratch plugin directory."""
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import d3d_calls_collect as records


class Modes(unittest.TestCase):
    def test_priority(self):
        with patch.dict(os.environ):
            os.environ.pop('EDF6_D3D_CALLS', None)
            self.assertEqual(records.mode_of(None, ()), 1)
            os.environ['EDF6_D3D_CALLS'] = '2'
            self.assertEqual(records.mode_of(None, ('Other=0',)), 2)
            self.assertEqual(records.mode_of(0, ()), 0)
            os.environ['EDF6_D3D_CALLS'] = 'bad'
            self.assertEqual(records.mode_of(1, ()), 1)
            self.assertEqual(records.mode_of(2, ('D3DCalls=bad', ' d3dCALLS = 0 ', 'Other=1')), 0)
            self.assertEqual(records.mode_of(None, ('D3DCalls=2',)), 2)

    def test_off_is_written(self):
        self.assertEqual(records.with_mode(('Debug=1',), 0), ('Debug=1', 'D3DCalls=0'))
        self.assertEqual(records.with_mode((), 2), ('D3DCalls=2',))
        self.assertEqual(records.with_mode(('d3dcalls=1',), 0), ('d3dcalls=1',))

    def test_bad_values(self):
        with patch.dict(os.environ, EDF6_D3D_CALLS=''):
            with self.assertRaisesRegex(SystemExit, 'EDF6_D3D_CALLS.*0, 1 or 2'):
                records.mode_of(None, ())
            with self.assertRaisesRegex(SystemExit, '--calls.*0, 1 or 2'):
                records.mode_of(-1, ())
            for value in ('', '3', '1.5', 'on'):
                with self.assertRaisesRegex(SystemExit, 'D3DCalls.*0, 1 or 2'):
                    records.mode_of(1, ('D3DCalls=0', 'd3dcalls=' + value))


class Collection(unittest.TestCase):
    session = '0123456789abcdef'
    name = f'calls-{session}-01.json'

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix=f'd3d-calls-{os.getpid()}-')
        self.addCleanup(temp.cleanup)
        self.plugins = str(Path(temp.name) / 'Plugins')
        self.folder = Path(self.plugins) / records.FOLDER
        self.out = str(Path(temp.name) / 'out')
        self.src = self.folder / self.name
        self.dest = Path(self.out) / self.session / self.name

    def test_new_only(self):
        self.folder.mkdir(parents=True)
        old = [f'calls-{self.session}-00.json', self.name + '.tmp']
        for name in old:
            (self.folder / name).write_bytes(b'old')
        before = records.existing(self.plugins)
        self.assertEqual(before, set(old))
        other = ['other.tmp', 'calls-bad-01.json', f'calls-{self.session}-1.json', 'unrelated.json']
        for name in other:
            (self.folder / name).write_bytes(b'other')
        self.src.write_bytes(b'new')
        (self.folder / f'calls-{self.session}-100.json.tmp').write_bytes(b'partial')
        self.assertEqual(records.collect(self.plugins, before, self.out), [str(self.dest)])
        self.assertEqual(self.dest.read_bytes(), b'new')
        self.assertEqual(records.existing(self.plugins), set(old + other))
        self.assertEqual([(self.folder / n).read_bytes() for n in old], [b'old', b'old'])

    def test_empty_and_summary(self):
        self.assertEqual(records.collect(self.plugins, set(), self.out), [])
        self.folder.mkdir(parents=True)
        for session, segment, lost in [(self.session, 1, 3), (self.session, 100, 5), ('a' * 16, 1, 7)]:
            health = dict(vptrLost=1, lost=[['context', 'Draw', lost]], droppedCalls=2)
            (self.folder / f'calls-{session}-{segment:02}.json').write_text(
                json.dumps(dict(session=session, segment=segment, health=health)), encoding='utf-8')
        files = records.collect(self.plugins, set(), self.out)
        self.assertFalse(self.folder.exists())
        self.assertEqual(records.summary(files, self.out),
                         f'D3D11 calls: 3 files, 3 segments, {self.out}, vptrLost=3, overflow=21')

    def test_failed_or_short_copy(self):
        self.folder.mkdir(parents=True)
        self.src.write_bytes(b'complete')
        for failure in (OSError('full'), lambda src, dst: dst.write_bytes(b'short')):
            with patch.object(records.shutil, 'copyfile', side_effect=failure), self.assertRaises(OSError):
                records.collect(self.plugins, set(), self.out)
            self.assertEqual(self.src.read_bytes(), b'complete')
            self.assertFalse(self.dest.exists())


if __name__ == '__main__':
    unittest.main()
