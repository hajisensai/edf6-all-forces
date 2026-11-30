"""The map dig steps' speed-ups return the bytes of the slow definitions: hkcms_build's level-by-level section trees
against the recursive one, and pylib/mdb_bounds' per-content AABB memo against computing every time. No game needed."""
import unittest
from unittest import mock

import numpy as np

import hkcms_build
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


if __name__ == '__main__':
    unittest.main()
