"""The map dig steps' speed-ups return the bytes of the slow definitions: hkcms_build's level-by-level section trees
against the recursive one, pylib/mdb_bounds' per-content AABB memo against computing every time, and the map underlay's
native height field kernels (native/underlay.cpp) against map_underlay's numpy ones. No game needed."""
import unittest
from unittest import mock

import numpy as np

import edf6native
import hkcms_build
import map_underlay as mu
import mdb_bounds


def random_section(rng: np.random.Generator, n: int, kind: int) -> tuple[np.ndarray, np.ndarray]:
    c = rng.normal(size=(n, 3)) * rng.choice([0.01, 1.0, 50.0])
    if kind % 4 == 1:
        c = np.round(c)                                  # many equal centres: the stable sort's tie order matters
    e = np.abs(rng.normal(size=(n, 3))) * rng.choice([0.0, 0.1, 2.0])
    b = np.stack([c - e, c + e], 1)
    if kind % 5 == 2:
        b[:, :, 1] = 0.5                                 # a flat axis
    dom = np.stack([b[:, 0].min(0) - rng.random(3) * 0.01, b[:, 1].max(0) + rng.random(3) * rng.choice([0.0, 0.01, 1.0])])
    if kind % 7 == 3:
        dom[1, 2] = dom[0, 2]                            # a zero extent: the code is 0
    return b, dom


class SectionTreesTests(unittest.TestCase):
    def test_levels_match_recursion(self) -> None:
        rng = np.random.default_rng(20261201)
        items = [random_section(rng, int(rng.integers(1, 128)) if k % 3 else int(rng.integers(1, 6)), k) for k in range(600)]
        items.append(random_section(rng, 127, 0))        # the biggest section
        want = [hkcms_build._section_tree_ref(b, d) for b, d in items]
        self.assertEqual(hkcms_build._section_trees_py(items), want)            # all in one batch
        self.assertEqual([hkcms_build._section_tree_py(b, d) for b, d in items[:50]], want[:50])   # and one by one
        self.assertEqual(hkcms_build.section_trees(items[:50]), want[:50])

    def test_odd_inputs_are_the_definitions(self) -> None:
        rng = np.random.default_rng(5)
        big, dom = random_section(rng, 200, 0)
        with self.assertRaises(ValueError):
            hkcms_build._section_tree_py(big, dom)
        nan, dom = random_section(rng, 8, 0)
        nan[3, 0, 2] = np.nan

        def outcome(f):  # noqa: ANN001, ANN202
            try:
                return f(nan, dom)
            except ValueError as e:
                return type(e).__name__
        self.assertEqual(outcome(hkcms_build._section_tree_py), outcome(hkcms_build._section_tree_ref))


class MdbBoundsTests(unittest.TestCase):
    def setUp(self) -> None:
        mdb_bounds._BOXES.clear()

    def test_one_compute_per_content(self) -> None:
        box = ((0.0, 0.0, 0.0), (1.0, 2.0, 3.0))
        with mock.patch.object(mdb_bounds, 'compute', return_value=box) as comp:
            self.assertEqual(mdb_bounds.aabb(b'model A'), box)
            self.assertEqual(mdb_bounds.aabb(b'model A'), box)
            self.assertEqual(comp.call_count, 1)
            mdb_bounds.aabb(b'model B')
            self.assertEqual(comp.call_count, 2)

    def test_none_is_remembered_too(self) -> None:
        with mock.patch.object(mdb_bounds, 'compute', return_value=None) as comp:
            self.assertIsNone(mdb_bounds.aabb(b'no vertices'))
            self.assertIsNone(mdb_bounds.aabb(b'no vertices'))
            self.assertEqual(comp.call_count, 1)

    def test_stored_model_is_not_decompressed_twice(self) -> None:
        box = ((-1.0, 0.0, 0.0), (1.0, 1.0, 1.0))
        with mock.patch.object(mdb_bounds, 'compute', return_value=box), \
                mock.patch.object(mdb_bounds.mdb, 'cmpl_decompress', return_value=b'raw') as dec:
            self.assertEqual(mdb_bounds.aabb_stored(b'CMPL stored'), box)
            self.assertEqual(mdb_bounds.aabb_stored(b'CMPL stored'), box)
            self.assertEqual(dec.call_count, 1)

    def test_error_is_not_cached(self) -> None:
        with mock.patch.object(mdb_bounds, 'compute', side_effect=ValueError('bad')):
            with self.assertRaises(ValueError):
                mdb_bounds.aabb(b'broken')
        with mock.patch.object(mdb_bounds, 'compute', return_value=None) as comp:
            self.assertIsNone(mdb_bounds.aabb(b'broken'))
            self.assertEqual(comp.call_count, 1)


def random_soup(rng: np.random.Generator, g: mu.Grid, n: int, kind: int) -> np.ndarray:
    """n triangles over and around grid `g`: some on its lines and diagonals (rounded to the spacing), some flat or
    degenerate, some far bigger than a quad. -0.0 made 0.0: which of two equal zeros a min keeps is the only thing the
    order of the points could change, and a field's samples are only ever subtracted from (the same either way)."""
    span = np.array([g.nx * g.d, g.nz * g.d])
    c = np.array([g.x0, g.z0]) + rng.random((n, 1, 2)) * span * 1.2 - span * 0.1
    xz = c + rng.normal(size=(n, 3, 2)) * g.d * rng.choice([0.3, 2.0, 15.0])
    if kind % 3 == 1:
        xz = np.round((xz - [g.x0, g.z0]) / g.d * 2) / 2 * g.d + [g.x0, g.z0]     # on lines and half way
    y = rng.normal(size=(n, 3, 1)) * rng.choice([0.0, 0.5, 20.0]) + rng.normal() * 5
    if kind % 4 == 2:
        y = np.round(y)
    tri = np.concatenate([xz[:, :, :1], y, xz[:, :, 1:]], 2) + 0.0
    if kind % 5 == 3:
        tri[::7, 2] = tri[::7, 1]                                                 # degenerate: two equal corners
    return tri


class UnderlayKernelsTests(unittest.TestCase):
    def test_native_is_the_numpy(self) -> None:
        self.assertIsNotNone(edf6native.lib(), 'build/pylib/edf6cmpl.dll missing: run build.cmd first')
        rng = np.random.default_rng(20261201)
        for kind in range(40):
            g = mu.Grid(float(rng.normal() * 100), float(rng.normal() * 100), float(rng.choice([0.5, 2.875, 3.0])),
                        int(rng.integers(1, 40)), int(rng.integers(1, 40)))
            tri = random_soup(rng, g, int(rng.integers(1, 400)), kind)
            want = np.full((g.nx + 1, g.nz + 1), np.inf)
            got = want.copy()
            mu._surface_py(tri, g, want)
            mu._surface(tri, g, got)
            self.assertEqual(got.tobytes(), want.tobytes(), kind)
            qmin = mu._quad_min_py(tri, g)
            self.assertEqual(mu._quad_min(tri, g).tobytes(), qmin.tobytes(), kind)
            h = np.where(np.isfinite(want), want, rng.normal(size=want.shape)) - rng.random(want.shape) * 3
            h[rng.random(h.shape) < 0.1] = np.inf                                 # samples of quads without collision
            qclear = rng.choice([mu.CLEAR, mu.CITY_CLEAR], size=(g.nx, g.nz))
            want_low = mu._lower_py(tri, g, h, qclear)
            self.assertTrue((want_low > 0).any() or kind % 4 == 0, kind)
            self.assertEqual(mu._lower(tri, g, h, qclear).tobytes(), want_low.tobytes(), kind)

    def test_nan_is_handed_back(self) -> None:
        g = mu.Grid(0.0, 0.0, 1.0, 4, 4)
        tri = np.array([[[0.5, 0.0, 0.5], [3.0, 1.0, 0.5], [np.nan, 0.0, 3.0]]])
        lib = edf6native.lib()
        self.assertIsNotNone(lib, 'build/pylib/edf6cmpl.dll missing: run build.cmd first')
        out = np.full((5, 5), np.inf)
        self.assertEqual(lib.edf6_underlay_surface(*mu._grid_args(tri, g), out.ctypes.data), 0)
        self.assertEqual(lib.edf6_underlay_quad_min(*mu._grid_args(tri, g), out.ctypes.data), 0)


if __name__ == '__main__':
    unittest.main()
