"""Exercise the installed-byte contract on both sides of the loader."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
import streamworld
import streamworld_manifest as manifest

PROBE = None


def region(kind=1, *, full=False, urban=False):
    rim = [] if kind == 5 else [12, 13, 14]
    dim = 0 if kind == 5 else 3
    return SimpleNamespace(kind=kind, streamed_core=full, seed=1922, x0=-4, x1=4, z0=-4, z1=4, sea=3,
                           west=rim, east=rim, north=rim, south=rim, cols=dim, rows=dim, core=[13] * dim**2,
                           mask=bytes([1, 1, 1, 1, 1, 1, 1, 0, 1]) if kind == 1 else None, urban=urban)


class Manifest(unittest.TestCase):
    def test_bytes(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            props = b'test object plan'
            (folder / 'AF_FRINGE.PROPS').write_bytes(props)
            for name, terrain in (('CITY', region()), ('PORT', region(4, urban=True)),
                                  ('PLAIN', region(2, full=True)), ('CAVE', region(5))):
                underground = terrain.kind == 5
                data = manifest.pack(name, terrain, props_hash=0 if underground else manifest.fnv(props))
                meta = manifest.inspect(name.lower(), data)
                self.assertEqual(meta['kind'], terrain.kind)
                self.assertEqual(meta['urban'], terrain.urban)
                self.assertEqual(meta['streamed_core'], terrain.streamed_core)
                (folder / f'{name}.FRINGE').write_bytes(data)
                if not underground:
                    pair = manifest.bind_pool(streamworld.pack_stream(), data)
                    (folder / f'{name}.STREAM').write_bytes(pair)
                    self.assertEqual(pair[-8:], data[-8:])
                with self.assertRaises(ValueError):
                    manifest.inspect('wrong', data)
                with self.assertRaises(ValueError):
                    manifest.inspect(name, data[:-1])
                tampered = bytearray(data)
                tampered[12] ^= 1
                with self.assertRaises(ValueError):
                    manifest.inspect(name, tampered)
            if PROBE:
                subprocess.run([PROBE, tmp], check=True)
                (folder / 'PLAIN.STREAM').write_bytes((folder / 'CITY.STREAM').read_bytes())
                self.assertNotEqual(subprocess.run([PROBE, tmp]).returncode, 0)

    def test_bad_input(self):
        bad = region()
        bad.west = [float('nan'), 1]
        with self.assertRaises(ValueError):
            manifest.pack('BAD', bad)
        bad = region()
        bad.mask = bytes([2] * 9)
        with self.assertRaises(ValueError):
            manifest.pack('BAD', bad)
        with self.assertRaises(ValueError):
            manifest.bind_pool(streamworld.pack_stream(), manifest.pack('CAVE', region(5)))


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1].lower().endswith('.exe'):
        PROBE = sys.argv.pop(1)
    unittest.main()
