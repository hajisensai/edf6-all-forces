"""pylib/map_underlay.py and tools/make_map_underlay.py (map redesign task A3). The first class needs no game files:
the quadtree cut on synthetic ground (every hull's top within TOLERANCE of the ground, the ground covered, other
collision under it kept out of the hulls), the analytic prism against QuickHull's, the merge of kept quarters, the
MAD-level contract on a synthetic collision file without ground (unchanged bytes), the ini switch and the ownership
rules. The second builds a stock map of the player's game (skipped without it): bodies read back, filter info,
idempotence, strip as the inverse."""
from __future__ import annotations

import os
import sys
import tempfile
import unittest

import numpy as np

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
sys.path[:0] = [os.path.join(ROOT, 'pylib'), os.path.join(ROOT, 'tools')]
import gamedir  # noqa: E402
import ledger  # noqa: E402
import make_map_underlay as mmu  # noqa: E402
import map_underlay as mu  # noqa: E402


def grid(n: int, step: float, h=lambda x, z: 0.0) -> np.ndarray:  # noqa: ANN001
    """n x n cells of `step` metres, two triangles each, heights h(x, z): (2 n^2, 3, 3)."""
    def p(i: int, j: int) -> tuple[float, float, float]:
        x, z = i * step, j * step
        return (x, h(x, z), z)
    out = []
    for i in range(n):
        for j in range(n):
            out.append((p(i, j), p(i, j + 1), p(i + 1, j)))
            out.append((p(i + 1, j), p(i, j + 1), p(i + 1, j + 1)))
    return np.array(out, dtype=np.float64)


def quad(x0: float, x1: float, z0: float, z1: float, y: float) -> np.ndarray:
    return np.array([((x0, y, z0), (x0, y, z1), (x1, y, z0)), ((x1, y, z0), (x0, y, z1), (x1, y, z1))])


def run_cut(gtri: np.ndarray, other: np.ndarray | None = None) -> tuple[list[mu.Hull], mu.PieceReport]:
    rep = mu.PieceReport('fixture')
    hulls = mu.cut(gtri, mu._Index(gtri), mu._Index(other if other is not None else np.zeros((0, 3, 3))), rep)
    return hulls, rep


def model_planes(h: mu.Hull) -> np.ndarray:
    p = np.array(h.data.hull.planes, dtype=np.float64)
    p[:, 3] -= p[:, :3] @ np.array(h.centre)
    return p


def inside(planes: list[np.ndarray], pts: np.ndarray, eps: float = 1e-4) -> np.ndarray:
    """Per point: inside any of the hulls."""
    hit = np.zeros(len(pts), dtype=bool)
    for p in planes:
        hit |= ((pts @ p[:, :3].T + p[:, 3]) <= eps).all(1)
    return hit


def samples(gtri: np.ndarray, per: int = 6, seed: int = 1) -> np.ndarray:
    """Random points on the ground triangles (well inside them)."""
    rng = np.random.default_rng(seed)
    w = rng.dirichlet((2.0, 2.0, 2.0), size=(len(gtri), per))
    return np.einsum('nsk,nkd->nsd', w, gtri).reshape(-1, 3)


class Portable(unittest.TestCase):
    def check_against_ground(self, gtri: np.ndarray, hulls: list[mu.Hull], covered: np.ndarray | None = None) -> None:
        """Just under the ground: inside a hull (where `covered`); TOLERANCE above it: in none (the top never stands
        further above the ground than that); DEPTH under it: still inside (the hull of the points and them DEPTH lower
        reaches deeper where the ground bulges)."""
        planes = [model_planes(h) for h in hulls]
        pts = samples(gtri)
        want = np.ones(len(pts), dtype=bool) if covered is None else covered(pts)
        down = np.array((0.0, 1.0, 0.0))
        self.assertTrue(inside(planes, pts - 0.02 * down)[want].all(), 'ground not covered')
        self.assertFalse(inside(planes, pts + (mu.TOLERANCE + 0.02) * down).any(), 'a top more than TOLERANCE up')
        self.assertTrue(inside(planes, pts - (mu.DEPTH - 0.02) * down)[want].all(), 'not DEPTH deep')
        for h in hulls:
            self.assertLessEqual(h.deviation, mu.TOLERANCE + 1e-9)

    def test_flat_ground_one_hull(self) -> None:
        g = grid(8, 10.0)
        hulls, rep = run_cut(g)
        self.assertEqual(len(hulls), 1)
        self.assertEqual(rep.skipped, 0)
        self.check_against_ground(g, hulls)

    def test_rolling_ground_within_tolerance(self) -> None:
        g = grid(16, 5.0, lambda x, z: 3.0 * np.sin(x / 9.0) + 2.0 * np.cos(z / 7.0))
        hulls, rep = run_cut(g)
        self.assertGreater(len(hulls), 1)
        self.assertLess(len(hulls), len(g), 'blocks of several triangles where the ground allows')
        self.assertEqual(rep.skipped, 0)
        self.assertLessEqual(max(rep.deviations), mu.TOLERANCE + 1e-9)
        self.check_against_ground(g, hulls)

    def test_rough_ground_needs_single_prisms(self) -> None:
        """Bumps of a metre from vertex to vertex: no hull of two triangles keeps its top within TOLERANCE, the cut
        goes down to single prisms."""
        g = grid(6, 10.0, lambda x, z: float(np.sin(x * 12.9898 + z * 78.233) * 43758.5453 % 1.0))
        hulls, rep = run_cut(g)
        self.assertGreater(rep.prisms, 0)
        self.check_against_ground(g, hulls)

    def test_other_collision_below_is_left_out(self) -> None:
        """A tunnel roof 1.5 m under the ground's middle: no hull reaches into it, the ground elsewhere is covered
        (within MIN_EDGE-sized parts of the roof's edge); one deeper than DEPTH changes nothing."""
        g = grid(4, 20.0)
        roof = quad(30.0, 50.0, 30.0, 50.0, -1.5)
        hulls, rep = run_cut(g, roof)
        self.assertGreater(rep.skipped, 0)
        for h in hulls:
            self.assertFalse(mu._clip_hits(mu._region(model_planes(h), mu.CLEAR), roof), 'a hull reaches the roof')
        margin = 2 * mu.MIN_EDGE

        def away(pts: np.ndarray) -> np.ndarray:
            return ~((pts[:, 0] > 30 - margin) & (pts[:, 0] < 50 + margin) & (pts[:, 2] > 30 - margin)
                     & (pts[:, 2] < 50 + margin))
        self.check_against_ground(g, hulls, away)
        self.assertLess(rep.skipped_area, (20 + 2 * margin) ** 2)

        deep, rep2 = run_cut(g, quad(30.0, 50.0, 30.0, 50.0, -mu.DEPTH - 0.5))
        self.assertEqual((len(deep), rep2.skipped), (1, 0))

    def test_another_ground_layer_below_is_left_out(self) -> None:
        """A second ground sheet 2 m under part of the first (a cave floor in the FMB): neither hull holds the other."""
        top = grid(4, 20.0)
        low = quad(20.0, 60.0, 20.0, 60.0, -2.0)
        g = np.concatenate([top, low])
        hulls, rep = run_cut(g)
        for h in hulls:
            planes = mu._region(model_planes(h), mu.TOLERANCE)
            self.assertFalse(mu._clip_hits(planes, top) and mu._clip_hits(planes, low))
        self.assertGreater(rep.skipped, 0)

    def test_prism_planes_are_quickhulls(self) -> None:
        rng = np.random.default_rng(7)
        for _ in range(20):
            t = rng.uniform(-30, 30, (3, 3))
            t[:, 1] *= 0.2
            mine = mu._prism_planes(t)
            data = mu._try_hull(t[None])
            self.assertIsNotNone(mine)
            self.assertIsNotNone(data)
            theirs = model_planes(mu.Hull(data, tuple(mu._centre(t)), 0.0))
            pts = rng.uniform(t.min(0) - (2, 4, 2), t.max(0) + (2, 1, 2), (400, 3))
            a = pts @ mine[:, :3].T + mine[:, 3]
            b = pts @ theirs[:, :3].T + theirs[:, 3]
            clear = (np.abs(a).min(1) > 1e-3) & (np.abs(b).min(1) > 1e-3)
            np.testing.assert_array_equal((a <= 0).all(1)[clear], (b <= 0).all(1)[clear])
        self.assertIsNone(mu._prism_planes(np.array([(0, 0, 0), (0, 1, 0), (0, 0, 1)], dtype=np.float64)))

    def test_clip_many_is_clip(self) -> None:
        """The batched clip keeps the same parts, corner for corner, as the one-polygon clip."""
        rng = np.random.default_rng(7)
        planes = np.array(mu._prism_planes(np.array([(0, 0, 0), (10, 1, 0), (0, -1, 10)], dtype=np.float64)))
        tri = rng.uniform(-5, 15, (400, 3, 3))
        want = [p for p in (mu._clip([tuple(v) for v in t], planes) for t in tri) if p]
        got = mu._clip_many(tri, planes)
        self.assertEqual(len(got), len(want))
        self.assertGreater(len(want), 50)
        for g, w in zip(got, want):
            np.testing.assert_allclose(g[:len(w)], np.array(w), atol=1e-9)
            np.testing.assert_allclose(g[len(w):], np.repeat(np.array(w)[-1:], len(g) - len(w), 0), atol=1e-9)

    def test_merge(self) -> None:
        a, b = quad(0, 4, 0, 4, 1.0)
        merged = mu._merge([a, b])
        self.assertEqual(len(merged), 1)
        self.assertEqual(len(merged[0]), 4)
        self.assertAlmostEqual(mu._area_xz(merged[0]), 16.0)
        far = quad(10, 12, 0, 2, 1.0)[0]
        self.assertEqual(len(mu._merge([a, far])), 2, 'apart: not merged')
        ell = np.array([(4, 1, 0), (8, 1, 0), (4, 1, 1)], dtype=np.float64)     # beside a, union not convex
        self.assertEqual(len(mu._merge([a, ell])), 2)
        quarters = mu._quarters(np.array([(0, 0, 0), (0, 0, 8), (8, 0, 0)], dtype=np.float64))
        self.assertEqual(len(mu._merge(quarters)), 1, 'the four quarters of a triangle are the triangle')

    # ---------------------------------------------------------------------------------------- the MAD contract

    def sample_mad(self) -> bytes:
        import frozen_collision_probe
        import hkcms_build
        return hkcms_build.write_mad(frozen_collision_probe._sample()[0])

    def test_no_ground_no_change(self) -> None:
        mad = self.sample_mad()
        self.assertEqual(mu.underlay(mad, mu.MapLookup({}, {})), mad)
        out, rep = mu.build(mad, mu.MapLookup({'ragdoll_doppler_radar': None}, {}))
        self.assertEqual(out, mad)
        self.assertIn('FMB missing', rep.pieces[0].note)
        self.assertFalse(mu.underlaid(mad))
        self.assertEqual(mu.strip(mad), mad)
        self.assertEqual(mu.verify(mad)[0], [])
        self.assertTrue(mmu.havok2020(mad))

    def test_ini_switch(self) -> None:
        self.assertTrue(mmu.wanted(''))
        self.assertTrue(mmu.wanted('[VehicleCrew]\nOther=0\n'))
        self.assertFalse(mmu.wanted('﻿[VehicleCrew]\nmapunderlay = 0 ; off\n'))
        self.assertTrue(mmu.wanted('[VehicleCrew]\nMapUnderlay=1\n'))
        self.assertTrue(mmu.wanted('[Other]\nMapUnderlay=0\n'), 'another section')
        self.assertFalse(mmu.wanted('[VehicleCrew]\nMapUnderlay=0\nMapUnderlay=1\n'), 'the first one')

    def test_ownership(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            led = ledger.Ledger(root)
            self.assertEqual(mmu._basis(led, 'MAP/A.MAD'), (mmu.OWNER, ''), 'a stock map')
            os.makedirs(os.path.join(root, 'Mods', 'MAP'))
            with open(led.disk('MAP/B.MAD'), 'wb') as f:
                f.write(b'other mod')
            self.assertIsNone(mmu._basis(led, 'MAP/B.MAD')[0], 'unknown to the ledger')
            led.put('bigmap', 'MAP/C.MAD', b'ours')
            self.assertEqual(mmu._basis(led, 'MAP/C.MAD'), ('bigmap', ''), 'another step\'s: written back as its')
            led.put(mmu.OWNER, 'MAP/C.MAD', b'ours')
            self.assertEqual(mmu._basis(led, 'MAP/C.MAD')[0], 'bigmap', 'our claim beside it does not count')
            led.put(mmu.OWNER, 'MAP/D.MAD', b'mine')
            self.assertEqual(mmu._basis(led, 'MAP/D.MAD')[0], mmu.OWNER)
            led.put('xmmaps', 'MAP/E.MAD', b'x')
            led.put('edf41maps', 'MAP/E.MAD', b'x')
            self.assertIsNone(mmu._basis(led, 'MAP/E.MAD')[0], 'several writers')
            with open(led.disk('MAP/D.MAD'), 'wb') as f:
                f.write(b'edited')
            self.assertIsNone(mmu._basis(led, 'MAP/D.MAD')[0], 'changed since')


GAME = gamedir.find()
STOCK_MAP = 'IG_2000MCITY'          # a stock map with a small FMB ground (a few seconds)


@unittest.skipUnless(GAME, 'needs the game (Chunk02.cpk)')
class Stock(unittest.TestCase):
    def test_stock_map(self) -> None:
        maps = mmu.Maps(GAME)
        mad = maps.read_stock(f'{STOCK_MAP}.MAD')
        mac = maps.read_stock(f'{STOCK_MAP}.MAC')
        lookup = mu.MapLookup.from_mac(mac, maps.read_stock)
        self.assertTrue(lookup.terrain)
        out, rep = mu.build(mad, lookup)
        self.assertGreater(rep.hulls, 0)
        self.assertLessEqual(max(d for p in rep.pieces for d in p.deviations), mu.TOLERANCE + 1e-9)
        problems, stats = mu.verify(out)
        self.assertEqual(problems, [])
        self.assertEqual(stats['hulls'], rep.hulls)
        self.assertEqual(stats['bodies'], rep.bodies_after)
        self.assertEqual(stats['bodies'] - stats['underlay_bodies'], rep.bodies_before)
        self.assertTrue(mu.underlaid(out))
        again, rep2 = mu.build(out, lookup)
        self.assertTrue(rep2.already)
        self.assertEqual(again, out, 'idempotent')
        self.assertEqual(mu.strip(out), mad, 'strip is the inverse')


if __name__ == '__main__':
    unittest.main()
