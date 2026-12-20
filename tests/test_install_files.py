"""Run against the same Rust installer library the release bundles."""
import io
import os
import zipfile
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
import install_assets
import install_files
import ledger


class ResourceTests(unittest.TestCase):
    def test_random_reads_and_missing_member(self):
        raw = io.BytesIO()
        files = {'sounds/音效.wav': bytes(range(256)) * 400, 'edf41port/objects/a': b'abc'}
        with zipfile.ZipFile(raw, 'w', zipfile.ZIP_DEFLATED) as z:
            for name, data in files.items():
                z.writestr(name, data)
        with io.BufferedReader(install_assets.Resource(raw.getvalue())) as buf, zipfile.ZipFile(buf) as z:
            with patch.object(install_assets, 'archive', return_value=z):
                for name in reversed(files):
                    self.assertEqual(install_assets.read(name), files[name])
                with self.assertRaises(FileNotFoundError):
                    install_assets.read('sounds/missing.wav')


class Deploy(unittest.TestCase):
    def setUp(self):
        self.assertIsNotNone(install_files.kernel())
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.root = Path(root.name)
        self.paths = [str(self.root / '声音🎵' / f'{i}.wav') for i in range(35)]
        self.data = [b'', b'abc\x00def', bytes(600000)] + [bytes([i]) for i in range(32)]

    def test_changed_and_identical(self):
        calls = []
        def record(i, changed):
            calls.append((i, changed))

        self.assertTrue(install_files.deploy(self.paths, self.data, record))
        self.assertEqual(calls, list(enumerate([True] * 35)))
        stamps = [os.stat(p).st_mtime_ns for p in self.paths]
        Path(self.paths[2]).write_bytes(bytes(599999) + b'z')
        calls.clear()
        self.assertTrue(install_files.deploy(self.paths, self.data, record))
        self.assertEqual(calls, [(i, i == 2) for i in range(35)])
        for i, path in enumerate(self.paths):
            self.assertEqual(Path(path).read_bytes(), self.data[i])
            if i != 2:
                self.assertEqual(os.stat(path).st_mtime_ns, stamps[i])

    def test_stop_on_error(self):
        Path(self.paths[3]).mkdir(parents=True)
        with self.assertRaises(OSError):
            install_files.deploy(self.paths, self.data, None)
        self.assertTrue(Path(self.paths[3]).is_dir())
        self.assertFalse(Path(self.paths[4]).exists())
        self.assertFalse(list(self.root.rglob('*.tmp')))

    def test_interrupted_journal_retry_and_release(self):
        book = ledger.Ledger(str(self.root))
        files = {f'W/{i}.BIN': data for i, data in enumerate(self.data)}
        original = book._record_writer
        def interrupt(owner, rel, digest):
            if rel == 'W/3.BIN':
                raise OSError('simulated journal failure')
            original(owner, rel, digest)

        with patch.object(book, '_record_writer', interrupt), self.assertRaisesRegex(OSError, 'simulated'):
            book.put_files('jets', files)
        self.assertFalse(Path(book.disk('W/4.BIN')).exists())
        self.assertFalse(list(self.root.rglob('*.tmp')))
        book = ledger.Ledger(str(self.root))
        self.assertEqual(book.put_files('jets', files), [book.disk(k) for k in list(files)[4:]])
        self.assertEqual(book.put_files('sub', files), [])
        book.release('jets')
        self.assertTrue(all(book.written_by('sub', k) for k in files))
        book.release('sub')
        self.assertFalse(any(Path(book.disk(k)).exists() for k in files))

    def test_aliases_use_sequential_path(self):
        self.assertFalse(install_files.deploy(self.paths[:1] * 2, self.data[:2], None))
        self.assertFalse(Path(self.paths[0]).exists())


if __name__ == '__main__':
    unittest.main()
