"""Byte parity of installer collision tiles. Run with the built Rust DLL."""
from pathlib import Path
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
import hkcms_build
import install_tiles


class Tiles(unittest.TestCase):
    def test_parity(self):
        self.assertIsNotNone(install_tiles.kernel())
        rng = np.random.default_rng(496)
        for n in (1, 63, 64, 127, 128, 254, 255, 1001, 8192):
            for pool in (12, 256, n * 3):
                points = rng.integers(-4, 5, size=(pool, 3)).astype(float)
                tris = points[rng.integers(pool, size=(n, 3))]
                if n > 1:
                    tris[1] = tris[0, ::-1]
                    tris[-1, 1] = tris[-1, 0] + 1e-9
                vals = rng.integers(3, size=n, dtype=np.uint16)
                for quads in (False, True):
                    expected = hkcms_build._soup_tiles_py(tris, vals, quads)
                    actual = install_tiles.tiles(tris, vals, quads)
                    self.assertEqual(len(actual), len(expected))
                    for a, e in zip(actual, expected):
                        for x, y in zip(a, e):
                            self.assertEqual((x.shape, x.dtype), (y.shape, y.dtype))
                            self.assertEqual(x.tobytes(), y.tobytes())

    def test_unsupported(self):
        vals = np.zeros(64, np.uint16)
        for tris in (np.zeros((64, 3, 3), np.float32), np.full((64, 3, 3), np.nan)):
            self.assertIsNone(install_tiles.tiles(tris, vals, True))


if __name__ == '__main__':
    unittest.main()
