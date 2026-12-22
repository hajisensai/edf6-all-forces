"""Synthetic RAB spans and packing limits. No game files required."""
import io
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import compact_cpk as pack


class SharedTests(unittest.TestCase):
    def test_groups(self):
        unit = 1 << 20
        items = {1: (600*unit, {b'x': 500*unit}), 2: (700*unit, {b'x': 500*unit}),
                 3: (200*unit, {b'x': 500*unit}), 4: (100, {})}
        batches = pack.groups(items)
        self.assertEqual(sorted(sum(batches, [])), sorted(items))
        self.assertEqual(len(batches), 3)
        for batch in batches:
            hd = {h: n for i in batch for h, n in items[i][1].items()}
            self.assertLess(sum(items[i][0] for i in batch) + sum(hd.values()), pack.LIMIT)

    def test_failed_verification_never_replaces_original(self):
        import tempfile
        from unittest.mock import patch
        from contextlib import nullcontext
        import gamelease
        with tempfile.TemporaryDirectory() as game:
            source = Path(game) / 'Root.cpk'
            source.write_bytes(b'original')
            with patch.object(pack, 'ARCHIVES', (source.name,)), \
                    patch.object(gamelease, 'lease', return_value=nullcontext()), \
                    patch.object(pack, 'layout', return_value=(False, 0)), \
                    patch.object(pack, 'lzx'), \
                    patch.object(pack, 'build', return_value=b'record'), \
                    patch.object(pack, 'restore', side_effect=ValueError('mismatch')):
                with self.assertRaisesRegex(ValueError, 'mismatch'):
                    pack.optimize(game, True, lambda: None, lambda *args: None)
            self.assertEqual(list(Path(game).iterdir()), [source])
            self.assertEqual(source.read_bytes(), b'original')

    def test_spans(self):
        header = bytearray(104)
        struct.pack_into('<4s9I', header, 0, b'SSA\0', 1, 104, 4, 4, 2, 40, 0, 0, 0)
        struct.pack_into('<I4xI8xQ', header, 44, 3, 0, 104)
        struct.pack_into('<I4xI8xQ', header, 76, 4, 1, 2048)
        data = bytes(2048) + (header + b'mdb').ljust(2048, b'!') + b'tex1'
        e = dict(FileName='map.RAB', FileOffset=0, FileSize=2052, ExtractSize=2052)
        result = pack.cpk.read_shared(io.BytesIO(data), e)
        struct.pack_into('<Q', header, 96, 107)
        self.assertEqual(result, header + b'mdbtex1')
        self.assertEqual(pack.scan(result)[0], 107)
        with self.assertRaises(ValueError):
            pack.cpk.read_shared(io.BytesIO(data[:-1]), e)
        with self.assertRaises(ValueError):
            pack.cpk.read_shared(io.BytesIO(data), dict(e, FileSize=2051, ExtractSize=2051))
        with self.assertRaises(ValueError):
            pack.cpk.read_shared(io.BytesIO(data), dict(e, FileOffset=1))


if __name__ == '__main__':
    unittest.main()
