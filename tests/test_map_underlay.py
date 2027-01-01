"""pylib/map_underlay.py, pylib/hkheightfield.py and tools/make_map_underlay.py (map redesign task A3). The first class
needs no game files: the field solved under synthetic collision (never over a triangle, checked by dense random points
and by `above`; CLEAR under flat ground; under a tunnel roof, not into it; open quads at the floor), the spacing budget, the MAD-level
contract on a synthetic collision file without ground (unchanged bytes), the ini switch and the ownership rules. The
second needs the player's game (skipped without it): a stock map built and read back, nothing over its collision,
idempotence, strip taking the fields off (a retiled city block stays cut into cells); a height field written into its tagfile (the hknp types are the stock file's) and
read back (fields, tree, never over what was asked)."""
from __future__ import annotations

import os
import struct
import sys
import tempfile
import unittest

import numpy as np

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
import bc7  # noqa: E402
import bigmap  # noqa: E402
import block_visibility as bv  # noqa: E402
import gamedir  # noqa: E402
import modfiles  # noqa: E402
import hkfile  # noqa: E402
import hkheightfield as hf  # noqa: E402
import ledger  # noqa: E402
import make_map_underlay as mmu  # noqa: E402
import map_clone  # noqa: E402
import map_underlay as mu  # noqa: E402
import mdb  # noqa: E402
import texfile  # noqa: E402


def grid(n: int, step: float, h=lambda x, z: 0.0, x0: float = 0.0, z0: float = 0.0) -> np.ndarray:  # noqa: ANN001
    """n x n cells of `step` metres, two triangles each, heights h(x, z): (2 n^2, 3, 3)."""
    def p(i: int, j: int) -> tuple[float, float, float]:
        x, z = x0 + i * step, z0 + j * step
        return (x, float(h(x, z)), z)
    out = []
    for i in range(n):
        for j in range(n):
            out.append((p(i, j), p(i, j + 1), p(i + 1, j)))
            out.append((p(i + 1, j), p(i, j + 1), p(i + 1, j + 1)))
    return np.array(out, dtype=np.float64)


def quad(x0: float, x1: float, z0: float, z1: float, y: float) -> np.ndarray:
    return np.array([((x0, y, z0), (x0, y, z1), (x1, y, z0)), ((x1, y, z0), (x0, y, z1), (x1, y, z1))])


def field_at(h: np.ndarray, g: mu.Grid, x: np.ndarray, z: np.ndarray) -> np.ndarray:
    """The field (the higher fold) at points inside the grid."""
    fx, fz = (x - g.x0) / g.d, (z - g.z0) / g.d
    qi = np.clip(np.floor(fx).astype(np.int64), 0, g.nx - 1)
    qj = np.clip(np.floor(fz).astype(np.int64), 0, g.nz - 1)
    return mu._field_max(h, qi, qj, np.clip(fx - qi, 0, 1), np.clip(fz - qj, 0, 1))


def solve(tri: np.ndarray, d: float) -> tuple[mu.Grid, np.ndarray, np.ndarray, np.ndarray]:
    pts = tri.reshape(-1, 3)
    g = mu.Grid.over(pts.min(0), pts.max(0), d)
    h, touched, surf = mu.solve(tri, g)
    return g, h, touched, surf


def synthetic_mapb() -> bytes:
    """A MAPB v2: records 0..2 placing def 0 `blk.mdx` (with a `_gr` name and a param block), record 3 def 1 `other.mdx`;
    the records, the param blocks, the defs, then the string table last (the stock layout)."""
    rec_off, rec_n, def_n = 0x30, 4, 2
    par_off = rec_off + rec_n * bigmap.REC
    def_off = par_off + 2 * 0x10
    str_off = def_off + def_n * bigmap.DEF
    strings = bytearray()
    at: dict[str, int] = {}
    for s in ('blk.mdx', 'blk_gr', 'other.mdx'):
        at[s] = str_off + len(strings)
        strings += s.encode('utf-16le') + b'\0\0'
    b = bytearray(str_off) + strings
    b[0:4] = b'MAPB'
    struct.pack_into('<i', b, 0x04, 2)
    struct.pack_into('<ii', b, 0x08, str_off, len(strings) // 2)
    struct.pack_into('<ii', b, 0x18, def_off, def_n)
    struct.pack_into('<ii', b, 0x20, rec_off, rec_n)
    for k, (name, gr) in enumerate((('blk.mdx', 'blk_gr'), ('other.mdx', None))):
        o = def_off + k * bigmap.DEF
        struct.pack_into('<i', b, o, 3)
        struct.pack_into('<ii', b, o + 0x04, par_off + k * 0x10 - (o + 0x04), 0x10)
        b[par_off + k * 0x10:par_off + (k + 1) * 0x10] = bytes([0x40 + k]) * 0x10
        struct.pack_into('<i', b, o + 0x0C, at[name] - (o + 0x0C))
        if gr:
            struct.pack_into('<i', b, o + 0x14, at[gr] - (o + 0x14))
    for i in range(rec_n):
        o = rec_off + i * bigmap.REC
        struct.pack_into('<i', b, o, def_off + (1 if i == 3 else 0) * bigmap.DEF - o)
        struct.pack_into('<3f', b, o + 4, 50.0 * i, 0.0, -50.0 * i)
        b[o + 0x34:o + 0x44] = bytes([i + 1]) * 0x10
    return bytes(b)


def def_param(b: bytes, o: int) -> bytes:
    """The param block of the def at `o`."""
    v, n = struct.unpack_from('<ii', b, o + 0x04)
    return b[o + 0x04 + v:o + 0x04 + v + n]


def def_string(b: bytes, o: int, f: int) -> str | None:
    v = struct.unpack_from('<i', b, o + f)[0]
    return bigmap._wstr(b, o + f + v) if v else None


class Portable(unittest.TestCase):
    def assert_under(self, tri: np.ndarray, g: mu.Grid, h: np.ndarray, touched: np.ndarray, per: int = 40) -> None:
        """At random points of every triangle over a quad with collision: the field CLEAR under it at least."""
        self.assertEqual(mu.above(tri, g, h + mu.CLEAR - 1e-4), 0, 'over a triangle at a vertex or crossing')
        rng = np.random.default_rng(3)
        w = rng.dirichlet((1.0, 1.0, 1.0), size=(len(tri), per))
        p = np.einsum('nsk,nkd->nsd', w, tri).reshape(-1, 3)
        fx = np.clip(np.floor((p[:, 0] - g.x0) / g.d).astype(np.int64), 0, g.nx - 1)
        fz = np.clip(np.floor((p[:, 2] - g.z0) / g.d).astype(np.int64), 0, g.nz - 1)
        on = touched[fx, fz]
        f = field_at(h, g, p[on, 0], p[on, 2])
        self.assertLessEqual(float((f - (p[on, 1] - mu.CLEAR)).max()), 1e-6, 'over a triangle inside it')

    def test_flat_ground_at_clear(self) -> None:
        tri = grid(10, 3.0)
        g, h, touched, _ = solve(tri, 2.0)
        self.assertTrue(touched.all())
        np.testing.assert_allclose(h, -mu.CLEAR, atol=1e-9)
        self.assert_under(tri, g, h, touched)

    def test_rolling_ground(self) -> None:
        tri = grid(30, 2.5, lambda x, z: 3.0 * np.sin(x / 9.0) + 2.0 * np.cos(z / 7.0))
        g, h, touched, surf = solve(tri, 1.5)
        self.assert_under(tri, g, h, touched)
        gap = (surf - h)[np.isfinite(surf)]
        self.assertLess(float(np.percentile(gap, 95)), mu.CLEAR + 0.1, 'smooth ground: the field close under it')

    def test_rough_ground_and_soup(self) -> None:
        """Random bumps of a metre at every vertex, and a soup of random steep triangles over them."""
        rng = np.random.default_rng(5)
        tri = grid(12, 2.0, lambda x, z: float(np.sin(x * 12.9898 + z * 78.233) * 43758.5453 % 1.0))
        soup = rng.uniform((0, -3, 0), (24, 6, 24), (60, 3, 3))
        tri = np.concatenate([tri, soup])
        for d in (1.0, 2.5, 4.0):
            g, h, touched, _ = solve(tri, d)
            self.assert_under(tri, g, h, touched)

    def test_walls_and_pit(self) -> None:
        """A pit 5 m deep with vertical walls: the field in it under its floor; a vertical wall on flat ground does not
        lower the field off its foot by more than a quad."""
        ground = np.concatenate([quad(0, 40, 0, 15, 0.0), quad(0, 40, 25, 40, 0.0), quad(0, 15, 15, 25, 0.0),
                                 quad(25, 40, 15, 25, 0.0), quad(15, 25, 15, 25, -5.0)])
        walls = []
        for (ax, az), (bx, bz) in (((15, 15), (25, 15)), ((25, 15), (25, 25)), ((25, 25), (15, 25)), ((15, 25), (15, 15))):
            walls += [((ax, 0, az), (bx, 0, bz), (ax, -5, az)), ((bx, 0, bz), (bx, -5, bz), (ax, -5, az))]
        tri = np.concatenate([ground, np.array(walls, dtype=np.float64)])
        g, h, touched, _ = solve(tri, 2.0)
        self.assert_under(tri, g, h, touched)
        x = g.x0 + np.arange(g.nx + 1) * g.d
        z = g.z0 + np.arange(g.nz + 1) * g.d
        xx, zz = np.meshgrid(x, z, indexing='ij')
        pit = (xx > 15) & (xx < 25) & (zz > 15) & (zz < 25)
        self.assertLessEqual(float(h[pit].max()), -5.0 - mu.CLEAR + 1e-9)
        far = (np.abs(xx - 20) > 5 + 2 * g.d) | (np.abs(zz - 20) > 5 + 2 * g.d)
        np.testing.assert_allclose(h[far], -mu.CLEAR, atol=1e-9)

    def test_tunnel_roof_below_is_not_filled(self) -> None:
        """A tunnel roof 1.5 m under the ground's middle: the field under the roof there (nothing fills the tunnel);
        the ground elsewhere CLEAR over the field."""
        tri = np.concatenate([grid(4, 20.0), quad(30.0, 50.0, 30.0, 50.0, -1.5)])
        g, h, touched, _ = solve(tri, 2.0)
        self.assert_under(tri, g, h, touched)
        x = g.x0 + np.arange(g.nx + 1) * g.d
        xx, zz = np.meshgrid(x, g.z0 + np.arange(g.nz + 1) * g.d, indexing='ij')
        under = (xx >= 30) & (xx <= 50) & (zz >= 30) & (zz <= 50)
        self.assertLessEqual(float(h[under].max()), -1.5 - mu.CLEAR + 1e-9)
        away = (np.abs(xx - 40) > 10 + g.d) | (np.abs(zz - 40) > 10 + g.d)
        np.testing.assert_allclose(h[away], -mu.CLEAR, atol=1e-9)

    def test_open_quads_at_the_floor(self) -> None:
        """A hole without collision in the ground (a shaft down to nothing): its quads are open, their samples at the
        floor, the field around it still CLEAR under the ground."""
        tri = np.concatenate([quad(0, 40, 0, 10, 0.0), quad(0, 40, 30, 40, 0.0), quad(0, 10, 10, 30, 0.0),
                              quad(30, 40, 10, 30, 0.0)])
        g, h, touched, _ = solve(tri, 2.0)
        self.assertFalse(touched[6:14, 6:14].any())
        self.assertTrue(touched[:5].all())
        f = mu.settle(h, touched, g.d)
        self.assertEqual(f.floor, -mu.CLEAR - mu.DIG)
        self.assertTrue((f.h[7:14, 7:14] == f.floor).all(), 'nothing over the hole')
        np.testing.assert_allclose(f.h[:5], -mu.CLEAR, atol=1e-9)
        self.assertAlmostEqual(f.ceiling, -mu.CLEAR + mu.RAISE)

    @staticmethod
    def plan_memory(pieces: list, ds: list) -> int:
        return sum(hf.memory_of(int(np.ceil(sx / d - 1e-9)) + 1, int(np.ceil(sz / d - 1e-9)) + 1)
                   for (sx, sz, _), d in zip(pieces, ds))

    def test_multilevel_floor_resolution(self) -> None:
        floor = quad(0, 80, 0, 80, 0.0)
        roof = quad(0, 80, 0, 80, 8.0)
        ramp = floor.copy()
        ramp[:, :, 1] = ramp[:, :, 0] / 10
        self.assertFalse(mu._multilevel([ramp], ramp.min((0, 1)), ramp.max((0, 1))))
        self.assertTrue(mu._multilevel([floor, roof], floor.min((0, 1)), roof.max((0, 1))))
        sizes = [(727.0, 815.0, 110000), (80., 80., 100)]
        steps = mu._spacing(sizes, frozenset({0}))
        self.assertLess(steps[0], mu.SPACING_MIN)
        self.assertEqual(steps[1], mu.SPACING_MAX)
        self.assertLessEqual(self.plan_memory(sizes, steps), mu.MEMORY_LIMIT)

    def test_spacing_budget(self) -> None:
        pieces = [(4000.0, 3000.0, 2_000_000), (4000.0, 500.0, 3000), (200.0, 200.0, 50_000)]
        ds = mu._spacing(pieces)
        self.assertLessEqual(self.plan_memory(pieces, ds), mu.MEMORY_LIMIT)
        finer = [max(d - 0.125, mu.SPACING_MIN) if d == ds[0] else d for d in ds]
        self.assertGreater(self.plan_memory(pieces, finer), mu.MEMORY_LIMIT, 'the least step that fits')
        self.assertEqual(ds[0], ds[2], 'one map-wide step')
        self.assertGreater(ds[0], mu.SPACING_MAX, 'the budget alone makes the step coarser than SPACING_MAX')
        roomy = mu._spacing([(1000.0, 1000.0, 2_000_000), (4000.0, 500.0, 3000), (200.0, 200.0, 50_000)])
        self.assertEqual(roomy, [mu.SPACING_MIN, mu.SPACING_MAX, mu.SPACING_MIN],
                         'a few big triangles: coarser, but no coarser than SPACING_MAX')
        self.assertEqual(mu._spacing([(100.0, 100.0, 100_000)]), [mu.SPACING_MIN])
        for d in ds:
            self.assertEqual(d * 8, int(d * 8))

    def test_spacing_counts_every_field(self) -> None:
        """IG_2000MCITY cloned: 1869 city blocks of 50 x 50 m beside a 3 x 3 km margin. Its samples alone fit 1.9 M at
        2.875 m, yet every field's fixed cost and tree took the underlay to 6.2 MB: the step is chosen on the bytes."""
        pieces = [(3000.0, 3000.0, 600_000)] + [(50.0, 50.0, 400)] * 1869
        ds = mu._spacing(pieces)
        self.assertLessEqual(self.plan_memory(pieces, ds), mu.MEMORY_LIMIT)
        self.assertGreater(ds[0], 2.875)

    def test_memory_of_is_memory(self) -> None:
        """hkheightfield.memory_of (a plan's cost from the fields' sizes) is `memory` (its formula over the tree
        `write` stores: build_tree's) of the field of that size; the stock-map test checks `memory` of written ones."""
        rng = np.random.default_rng(5)
        for rx, rz in [(2, 2), (3, 7), (5, 5), (19, 19), (21, 400), (64, 65), (129, 33), (300, 301)]:
            h = rng.normal(size=(rx, rz))
            t = hf.build_tree(h, float(h.min()) - 1, float(h.max()) + 1)
            words = sum(len(d) for _, _, d in t.levels)
            want = 0xC0 + 0x50 + 2 * rx * rz + 0x60 + 4 * words + 0x18 * len(t.levels) + 0x200
            self.assertEqual(hf.memory_of(rx, rz), want, (rx, rz))

    # ---------------------------------------------------------------------------------------- the height field

    def sample_mad(self) -> bytes:
        import frozen_collision_probe
        import hkcms_build
        return hkcms_build.write_mad(frozen_collision_probe._sample()[0])

    # ---------------------------------------------------------------------------------------- the MAD contract

    def test_no_ground_no_change(self) -> None:
        mad = self.sample_mad()
        self.assertEqual(mu.underlay(mad, mu.MapLookup([], {})), mad)
        out, rep = mu.build(mad, mu.MapLookup(['ragdoll_doppler_radar'], {}))
        self.assertEqual(out, mad)
        self.assertIn('no ground mesh', rep.pieces[0].note)
        self.assertFalse(mu.underlaid(mad))
        self.assertEqual(mu.strip(mad), mad)
        self.assertEqual(mu.verify(mad)[0], [])
        self.assertTrue(mmu.havok2020(mad))

    def test_dispatch_composite(self) -> None:
        """The height field's dispatch type is COMPOSITE (3), never DISTANCE_FIELD (4): merged into a model's compound
        by the game (0x142C40 -> 0x181420), a non-COMPOSITE child is handed on as a convex leaf (gate 0xDC59FB) and
        asserts in convertVertexIdsToVertices (0xE30450; the crash of 01ee82bb)."""
        self.assertEqual(hf.DISPATCH, hf.DISPATCH_COMPOSITE)
        self.assertEqual(hf.DISPATCH_COMPOSITE, 3)
        self.assertEqual(hf.COMPOSITE_ONLY_TYPES, frozenset((8, 11, 13)))
        self.assertIn(hf.TYPE, hf.COMPOSITE_ONLY_TYPES)

    def test_dispatch_problems(self) -> None:
        """verify (and so make_map_underlay --check) rejects a composite-only shape type without dispatch COMPOSITE and
        any DISTANCE_FIELD shape, wherever it is in the file."""
        import bigmap
        tf = hkfile.read(bigmap.Marc.parse(self.sample_mad()).get('collision.hkt'))
        self.assertEqual(mu.dispatch_problems(tf), [])
        sh = hkfile.Physics(tf).bodies()[0].shape
        cases = [((hf.TYPE, mu.DISPATCH_DISTANCE_FIELD), 1), ((hf.TYPE, hf.DISPATCH_CONVEX), 1),
                 ((hf.TYPE, hf.DISPATCH_COMPOSITE), 0), ((8, hf.DISPATCH_CONVEX), 1), ((11, hf.DISPATCH_COMPOSITE), 0),
                 ((0, mu.DISPATCH_DISTANCE_FIELD), 1), ((0, hf.DISPATCH_CONVEX), 0)]
        for (t, d), bad in cases:
            sh.value['type'].set_int(t)
            sh.value['dispatchType'].set_int(d)
            self.assertEqual(len(mu.dispatch_problems(tf)), bad, (t, d))
        sh.value['type'].set_int(hf.TYPE)
        sh.value['dispatchType'].set_int(mu.DISPATCH_DISTANCE_FIELD)
        mad = bigmap.Marc.parse(self.sample_mad())
        mad.put('collision.hkt', tf.write())
        self.assertTrue(any('dispatch type 4' in p for p in mu.verify(mad.build())[0]))

    def test_street_grid_stays_on_a_continuous_deck(self) -> None:
        tri = grid(10, 5., lambda x, z: -0.003*x)
        pts = tri.reshape(-1, 3)
        lo, hi = pts.min(0), pts.max(0)
        g = mu.street_grid(tri, lo, hi, 2.875)
        self.assertIsNotNone(g)
        self.assertGreater(g.x0, lo[0])
        self.assertLess(g.x0 + g.d*g.nx, hi[0])
        open_deck = tri[(tri.mean(axis=1)[:, 0] < 20.) | (tri.mean(axis=1)[:, 0] > 30.)]
        self.assertIsNone(mu.street_grid(open_deck, lo, hi, 2.875), 'open passage')
        layers = np.concatenate([tri, tri + [0., 4., 0.]])
        self.assertIsNone(mu.street_grid(layers, lo, layers.max(axis=(0, 1)), 2.875), 'two-storey block')

    def test_city_clear(self) -> None:
        """A city map's field lies CITY_CLEAR under the lowest collision (the basements of buildings placed outside the
        mapb are unseen), still never over a triangle."""
        tri = grid(8, 2.0, lambda x, z: 0.3 * np.sin(x / 2))
        pts = tri.reshape(-1, 3)
        g = mu.Grid.over(pts.min(0), pts.max(0), 2.0)
        h, touched, surf = mu.solve(tri, g, mu.CITY_CLEAR)
        self.assertTrue(touched.all())
        self.assertEqual(mu.above(tri, g, h + mu.CITY_CLEAR - 1e-4), 0)
        self.assertLessEqual(float((surf - h).min()), 0.3 * 2 + mu.CITY_CLEAR)
        self.assertGreaterEqual(float((surf - h).min()), mu.CITY_CLEAR - 1e-9)

    def test_placed_around_matches_the_plain_loop(self) -> None:
        """`_placed_around` (all placements of a body at once, the far ones dropped by their box) gives the triangles a
        placement-by-placement transform gives: local = t @ (R_q^T R_p) + (pos_q - pos_p) @ R_p, those in the rectangle."""
        rng = np.random.default_rng(5)
        tri = rng.uniform(-5, 5, (40, 3, 3))
        placed = [((float(x), 0.0, float(z)), (0.0, float(a), 0.0)) for x, z, a in rng.uniform(-60, 60, (30, 3))]
        rots, poss = mu._transforms(placed)
        r_p, pos_p = mu._rotation((0.0, 33.0, 0.0)), np.array([4.0, 0.0, -7.0])
        glo, ghi = np.array([-30.0, -20.0]), np.array([25.0, 40.0])
        box = np.array([[x, y, z] for x in (tri[..., 0].min(), tri[..., 0].max()) for y in (tri[..., 1].min(), tri[..., 1].max())
                        for z in (tri[..., 2].min(), tri[..., 2].max())])
        got = mu._placed_around(tri, box, rots, poss, r_p, pos_p, glo, ghi, 3)
        want = []
        for q, (opos, orot) in enumerate(placed):
            if q == 3:
                continue
            t = tri @ (mu._rotation(orot).T @ r_p) + (np.array(opos) - pos_p) @ r_p
            lo, hi = t.min(1), t.max(1)
            keep = (hi[:, 0] >= glo[0]) & (lo[:, 0] <= ghi[0]) & (hi[:, 2] >= glo[1]) & (lo[:, 2] <= ghi[1])
            want.append(t[keep])
        a = np.concatenate(got) if got else np.zeros((0, 3, 3))
        b = np.concatenate(want)
        self.assertGreater(len(b), 0)
        self.assertEqual(a.shape, b.shape)
        key = lambda t: t[np.lexsort(t.reshape(len(t), -1).T)]  # noqa: E731
        np.testing.assert_allclose(key(a), key(b), atol=1e-9)

    def test_placed_around_cells_same_bytes(self) -> None:
        """With `Cells` (a big body: IG_CRATER601's FMB crater ground of 2.7 M triangles overlaps every city block, and
        transforming all of it per block took the underlay past 30 min) `_placed_around` keeps the very triangles, bytes
        and order, of the plain path: ties of rounded coordinates, tilted placements, a skipped one, a rectangle at the
        body's edge."""
        rng = np.random.default_rng(20261201)
        for trial in range(24):
            n = int(rng.integers(mu.CELLS_FROM, 3 * mu.CELLS_FROM))
            tri = rng.uniform(-300, 300, (n, 1, 3)) * np.array([1.0, 0.05, 1.0]) + rng.normal(0, 2, (n, 3, 3))
            if trial % 3 == 0:
                tri = np.round(tri)
            lo, hi = tri.reshape(-1, 3).min(0), tri.reshape(-1, 3).max(0)
            box = np.array([[x, y, z] for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])])
            count = int(rng.integers(1, 5))
            tilt = np.array([0.1, 1.0, 0.1]) if trial % 2 else np.ones(3)
            placed = [(tuple(map(float, rng.uniform(-200, 200, 3))), tuple(map(float, rng.uniform(-180, 180, 3) * tilt)))
                      for _ in range(count)]
            rots, poss = mu._transforms(placed)
            r_p, pos_p = mu._rotation((0.0, float(rng.uniform(-180, 180)), 0.0)), rng.uniform(-200, 200, 3)
            glo = rng.uniform(-350, 250, 2)
            ghi = glo + rng.uniform(5, 150, 2)
            skip = int(rng.integers(-1, count))
            plain = mu._placed_around(tri, box, rots, poss, r_p, pos_p, glo, ghi, skip)
            culled = mu._placed_around(tri, box, rots, poss, r_p, pos_p, glo, ghi, skip, mu.Cells.of(tri))
            a = np.concatenate(plain) if plain else np.zeros((0, 3, 3))
            b = np.concatenate(culled) if culled else np.zeros((0, 3, 3))
            self.assertEqual(a.shape, b.shape, trial)
            self.assertEqual(a.tobytes(), b.tobytes(), trial)

    def test_scene_gather_native_is_the_definition(self) -> None:
        """Scene.around natively (native/underlay.cpp edf6_underlay_gather) gives `_gather_py`'s triangles, bytes and
        order: a big body grouped by `Cells`, small ones whole, several placements, a placement skipped, a non-mesh body
        dropped."""
        if mu._native() is None:
            self.skipTest('no edf6cmpl DLL (build.cmd)')
        rng = np.random.default_rng(20261202)
        big = rng.uniform(-200, 200, (mu.CELLS_FROM * 2, 1, 3)) * np.array([1.0, 0.05, 1.0]) + rng.normal(0, 2, (mu.CELLS_FROM * 2, 3, 3))
        bodies = [(big, True), (rng.uniform(-8, 8, (60, 3, 3)), True), (rng.uniform(-3, 3, (12, 3, 3)), False)]
        model_of = ['ground', 'house', 'water']
        xforms = {m: mu._transforms([(tuple(map(float, rng.uniform(-150, 150, 3))),
                                      (0.0, float(rng.uniform(-180, 180)), 0.0)) for _ in range(n)])
                  for m, n in [('ground', 1), ('house', 9), ('water', 3)]}
        scene = mu.Scene(bodies, model_of, xforms)
        total = 0
        for trial in range(12):
            places = [(mu._rotation((0.0, float(rng.uniform(-180, 180)), 0.0)), rng.uniform(-150, 150, 3), q)
                      for q in range(int(rng.integers(1, 4)))]
            glo = rng.uniform(-120, 60, 2)
            ghi = glo + rng.uniform(10, 120, 2)
            args = places, glo, ghi, [1], 'house', bool(trial % 2)
            native = scene.around(*args)
            lib, mu._native = mu._native, lambda: None
            try:
                plain = scene.around(*args)
            finally:
                mu._native = lib
            self.assertEqual(native.shape, plain.shape, trial)
            self.assertEqual(native.tobytes(), plain.tobytes(), trial)
            total += len(native)
        self.assertGreater(total, 0)

    def test_kernel_parts_same_bytes(self) -> None:
        """The surface / quad minimum / lowering of many triangles, run in THREADS parts at once (`_kernel`, from
        SPLIT_FROM), is what one run over all of them gives, bytes: the kernels only take minima / maxima."""
        if mu._native() is None:
            self.skipTest('no edf6cmpl DLL (build.cmd)')
        rng = np.random.default_rng(7)
        tri = rng.uniform(0, 60, (5000, 1, 3)) * np.array([1.0, 0.1, 1.0]) + rng.normal(0, 1.5, (5000, 3, 3))
        g = mu.Grid.over(np.array([0.0, -10.0, 0.0]), np.array([60.0, 10.0, 60.0]), 1.25)
        h = rng.uniform(-5, 5, (g.nx + 1, g.nz + 1))
        qclear = np.full((g.nx, g.nz), mu.CLEAR)

        def run() -> tuple[bytes, ...]:
            surf = np.full((g.nx + 1, g.nz + 1), np.inf)
            mu._surface(tri, g, surf)
            return surf.tobytes(), mu._quad_min(tri, g).tobytes(), mu._lower(tri, g, h, qclear).tobytes()

        saved = mu.SPLIT_FROM, mu.THREADS
        try:
            mu.SPLIT_FROM = 1 << 30
            one = run()
            mu.SPLIT_FROM, mu.THREADS = 100, 5
            parts = run()
        finally:
            mu.SPLIT_FROM, mu.THREADS = saved
        self.assertEqual(one, parts)

    def test_ini_switch(self) -> None:
        self.assertTrue(mmu.wanted(''))
        self.assertTrue(mmu.wanted('[VehicleCrew]\nOther=0\n'))
        self.assertFalse(mmu.wanted('﻿[VehicleCrew]\nmapunderlay = 0 ; off\n'))
        self.assertTrue(mmu.wanted('[VehicleCrew]\nMapUnderlay=1\n'))
        self.assertTrue(mmu.wanted('[Other]\nMapUnderlay=0\n'), 'another section')
        self.assertFalse(mmu.wanted('[VehicleCrew]\nMapUnderlay=0\nMapUnderlay=1\n'), 'the first one')

    def test_workers(self) -> None:
        self.assertGreaterEqual(mmu.workers(1), 1)
        self.assertLessEqual(mmu.workers(100), mmu.WORKERS)
        self.assertEqual(mmu.workers(1), 1)

    def test_jobs_cap_cores(self) -> None:
        """--jobs=N: at most N processes, their threads together at most N (one map alone: up to N threads)."""
        saved = mmu.JOBS
        try:
            for n in (1, 4, 6):
                mmu.JOBS = n
                count = mmu.workers(100)
                self.assertLessEqual(count, n)
                self.assertLessEqual(count * mmu.threads(count), n)
                self.assertEqual(mmu.threads(1), min(n, mu.THREADS_MAX))
        finally:
            mmu.JOBS = saved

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

    def test_clone_owner(self) -> None:
        """The clone pass writes MAC, RAB and MAD together, under their one writer: OWNER for stock files or ours, the
        other step of ours that wrote all three (edf41maps / edf5dlc), none when they differ."""
        with tempfile.TemporaryDirectory() as root:
            led = ledger.Ledger(root)
            self.assertEqual(mmu.clone_owner(led, 'A'), mmu.OWNER, 'all stock')
            led.put(mmu.OWNER, 'MAP/A.MAD', b'ours')
            led.put(mmu.OWNER, 'MAP/A.RAB', b'ours')
            self.assertEqual(mmu.clone_owner(led, 'A'), mmu.OWNER, 'stock MAC, our RAB / MAD')
            led.put('xmmaps', 'MAP/A.MAC', b'theirs')
            self.assertIsNone(mmu.clone_owner(led, 'A'), "another step's MAC beside ours")
            self.assertFalse(mmu.clonable(led, 'A'))
            for ext in ('MAC', 'RAB', 'MAD'):
                led.put('edf41maps', f'MAP/B.{ext}', b'theirs ' + ext.encode())
            self.assertEqual(mmu.clone_owner(led, 'B'), 'edf41maps', "all three another step's")
            led.put('edf5dlc', 'MAP/C.MAC', b'x')
            led.put('edf5dlc', 'MAP/C.MAD', b'x')
            self.assertIsNone(mmu.clone_owner(led, 'C'), 'its RAB stock: two writers')

    def test_clone_mapb(self) -> None:
        """map_clone.clone_mapb on a synthetic MAPB: each cloned record gets a def of its own (the source def's fields but
        its name, re-based), the old defs keep their names / params / LOD strings, the string table stays last, the records'
        other bytes are unchanged; a name in the table already or a string field outside it is refused."""
        raw = synthetic_mapb()
        mb0 = bigmap.MapB(raw)
        out = map_clone.clone_mapb(raw, {1: 'blk_edf6dig1.mdx', 2: 'blk_edf6dig2.mdx'})
        mb = bigmap.MapB(out)
        so, sn = struct.unpack_from('<ii', out, 0x08)
        self.assertEqual(so + 2 * sn, len(out), 'the string table is the last block')
        self.assertEqual(mb.def_n, 4)
        self.assertEqual([mb.def_name(mb.def_index(i)) for i in range(mb.rec_n)],
                         ['blk.mdx', 'blk_edf6dig1.mdx', 'blk_edf6dig2.mdx', 'other.mdx'])
        for i in range(mb.rec_n):
            self.assertEqual(mb.record(i)[4:], mb0.record(i)[4:])
            k, k0 = mb.def_index(i), mb0.def_index(i)
            o, o0 = mb.def_off + k * bigmap.DEF, mb0.def_off + k0 * bigmap.DEF
            self.assertEqual(def_param(out, o), def_param(raw, o0), 'the same param block')
            self.assertEqual(def_string(out, o, 0x14), def_string(raw, o0, 0x14), 'the same _gr name')
            self.assertEqual(out[o:o + 4], raw[o0:o0 + 4], 'the same type')
        with self.assertRaises(ValueError):
            map_clone.clone_mapb(raw, {1: 'OTHER.mdx'})
        bad = bytearray(raw)
        bigmap._put(bad, mb0.def_off + 0x14, -mb0.def_off - 0x14)        # +14 points at the header
        with self.assertRaises(ValueError):
            map_clone.clone_mapb(bytes(bad), {1: 'blk_edf6dig1.mdx'})


    def test_unclone_mapb(self) -> None:
        """unclone_mapb gives back the very bytes clone_mapb was given (a clone of a clone: twice); a mapb never cloned
        has no undo block."""
        raw = synthetic_mapb()
        once = map_clone.clone_mapb(raw, {1: 'blk_edf6dig1.mdx', 2: 'blk_edf6dig2.mdx'})
        self.assertEqual(map_clone.unclone_mapb(once), raw)
        twice = map_clone.clone_mapb(once, {3: 'other_edf6dig1.mdx'})
        self.assertEqual(map_clone.unclone_mapb(twice), once)
        self.assertEqual(map_clone.unclone_mapb(map_clone.unclone_mapb(twice)), raw)
        with self.assertRaises(ValueError):
            map_clone.unclone_mapb(raw)

    def test_alpha_zero(self) -> None:
        """block_visibility.alpha_zero over each format: clear only when every texel of the top level has alpha 0."""
        def dds(fourcc: bytes, blocks: bytes, w: int = 8, h: int = 4) -> bytes:
            if fourcc == texfile.DX10:
                return texfile._dx10_header(w, h, 1, texfile.DXGI_BC7_UNORM, len(blocks)) + blocks
            return texfile._header(w, h, 1, fourcc, 0, (0, 0, 0, 0), len(blocks)) + blocks
        clear1 = struct.pack('<HHI', 0, 0xFFFF, 0xFFFFFFFF)            # three-colour mode, every index 3
        self.assertTrue(bv.alpha_zero(dds(b'DXT1', clear1 * 2)))
        self.assertFalse(bv.alpha_zero(dds(b'DXT1', clear1 + struct.pack('<HHI', 0xFFFF, 0, 0xFFFFFFFF))),
                         'four-colour mode: opaque')
        self.assertFalse(bv.alpha_zero(dds(b'DXT1', clear1 + struct.pack('<HHI', 0, 0xFFFF, 0xFFFFFFFE))))
        self.assertTrue(bv.alpha_zero(dds(b'DXT3', bytes(16) * 2)))
        self.assertFalse(bv.alpha_zero(dds(b'DXT3', bytes(16) + bytes([0x10]) + bytes(15))))
        self.assertTrue(bv.alpha_zero(dds(b'DXT5', bytes(16) * 2)), 'a0 = a1 = 0')
        self.assertTrue(bv.alpha_zero(dds(b'DXT5', (bytes([0, 5]) + (0o6666666666666666).to_bytes(6, 'little')
                                                     + bytes(8)) * 2)), 'a0 <= a1: index 6 is 0')
        self.assertFalse(bv.alpha_zero(dds(b'DXT5', bytes([5, 0]) + bytes(14) + bytes(16))), 'index 0 is a0 = 5')
        self.assertTrue(bv.alpha_zero(dds(texfile.DX10, bytes(16) * 2)), 'BC7 reserved mode: RGBA 0')
        opaque = bc7.encode_block([(200, 100, 50)] * 16)
        self.assertFalse(bv.alpha_zero(dds(texfile.DX10, bytes(16) + opaque)))
        self.assertFalse(bv.alpha_zero(dds(b'ATI2', bytes(32))), 'BC5: no alpha')
        argb = texfile._header(2, 2, 1, b'', 32, (0xFF0000, 0xFF00, 0xFF, 0xFF000000), 16)
        self.assertTrue(bv.alpha_zero(argb + struct.pack('<4I', 0xFFFFFF, 0x123456, 0, 0x00FFFFFF)))
        self.assertFalse(bv.alpha_zero(argb + struct.pack('<4I', 0xFFFFFF, 0x01000000, 0, 0)))
        self.assertFalse(bv.alpha_zero(texfile._header(2, 2, 1, b'', 32, (0xFF0000, 0xFF00, 0xFF, 0), 16) + bytes(16)),
                         'no alpha mask: opaque')
        with self.assertRaises(texfile.TextureError):
            bv.alpha_zero(dds(b'DXT1', clear1))                     # 8 x 4 needs two blocks


GAME = gamedir.find()
# An unmounted All Forces install keeps its entire profile outside the stock Mods folder.
PROFILE = modfiles.AF_DIR if GAME and os.path.isdir(os.path.join(GAME, modfiles.AF_DIR)) else 'Mods'


class StockOnly(mmu.Maps):
    """The archives' MAP files only: an install in the game's Mods/MAP (already cloned and underlaid) does not count."""

    def read(self, name: str) -> bytes | None:
        return self.read_stock(name)
STOCK_MAP = 'IG_MOUNTAINVILLAGE'    # a stock map with an FMB ground and a city block on it (about 40 s)


@unittest.skipUnless(GAME, 'needs the game (Chunk02.cpk)')
class Stock(unittest.TestCase):
    def test_underlay_instance_moves_contact_triangles(self) -> None:
        import bigmap
        tf = hkfile.read(bigmap.Marc.parse(mmu.Maps(GAME).read_stock(f'{STOCK_MAP}.MAD')).get('collision.hkt'))
        field = hf.write(tf, hf.Field(np.zeros((3, 3)), 2.5, 2.5, -20, 2))
        for x, z in ((0, 0), (-1000, -1000), (0, -12.5)):
            wrapper = mu.wrap(tf, field, x, z, 'ground')
            self.assertLessEqual(wrapper.value['aabb']['min'].vec(3)[1], -20.0)
            instance = wrapper.value['instances']['elements'].target[0]
            # The unrotated narrowphase contact collector skips translation without bit 1.
            origin = instance['translation'].vec(3) if instance['flags'].int() & 2 else (0, 0, 0)
            self.assertEqual(tuple(origin), (x, 0, z))
            self.assertIsNotNone(mu.field_of(wrapper))
            if x or z:
                instance['flags'].set_int(0x40)
                self.assertIsNone(mu.field_of(wrapper))

    def test_stock_map(self) -> None:
        maps = mmu.Maps(GAME)
        mad = maps.read_stock(f'{STOCK_MAP}.MAD')
        lookup = mu.MapLookup.from_mac(maps.read_stock(f'{STOCK_MAP}.MAC'))
        self.assertTrue(lookup.terrain)
        out, rep = mu.build(mad, lookup, stats=True)
        self.assertGreater(rep.samples, 0)
        self.assertLessEqual(sum(p.memory for p in rep.pieces), mu.MEMORY_LIMIT)
        self.assertEqual(sum(p.above for p in rep.pieces), 0, 'the field over a collision triangle')
        problems, stats = mu.verify(out)
        self.assertEqual(problems, [])
        self.assertEqual(stats['samples'], rep.samples)
        self.assertLessEqual(stats['memory'], mu.MEMORY_LIMIT)
        self.assertEqual(stats['bodies'], rep.bodies_after)
        self.assertEqual(stats['bodies'] - stats['underlay_bodies'], rep.bodies_before)
        self.assertTrue(mu.underlaid(out))
        again, rep2 = mu.build(out, lookup)
        self.assertTrue(rep2.already)
        self.assertEqual(again, out, 'idempotent')
        # its city blocks placed once are dug too (cut into cells), so strip takes the fields off, the cells stay
        self.assertTrue(rep.retiled, 'the city blocks of an FMB map are retiled')
        bare = mu.strip(out)
        self.assertFalse(mu.underlaid(bare))
        self.assertEqual(mu.strip(bare), bare)
        self.assertEqual(len(mu.Shapes(bigmap.Marc.parse(bare).get('collision.hkt')).bodies), rep.bodies_before)

    def test_city_map(self) -> None:
        """A map whose ground is an mdx block (type 3, not the FMB's fmep): NW_EUROPE01's one field gets a body."""
        maps = mmu.Maps(GAME)
        name = 'NW_EUROPE01'
        mad = maps.read_stock(f'{name}.MAD')
        lookup = mu.MapLookup.from_mac(maps.read_stock(f'{name}.MAC'))
        self.assertEqual(lookup.terrain, [])
        self.assertIn('eu1_nw_field01', lookup.blocks)
        out, rep = mu.build(mad, lookup, stats=True)
        self.assertEqual([p.model for p in rep.pieces if p.samples], ['eu1_nw_field01'])
        self.assertEqual(sum(p.above for p in rep.pieces), 0)
        self.assertGreaterEqual(float(rep.pieces[0].gaps.min()), mu.CLEAR - 1e-3)    # CLEAR where the ground is the lowest
        self.assertGreater(rep.pieces[0].clear_quads, 0)
        problems, stats = mu.verify(out)
        self.assertEqual(problems, [])
        self.assertEqual(stats['underlay_bodies'], 1)
        bare = mu.strip(out)                                   # the field is gone, the ground stays cut into cells
        self.assertFalse(mu.underlaid(bare))
        self.assertEqual(mu.strip(bare), bare)
        self.assertEqual(mu.build(bare, lookup)[0], out, 'build(strip(out)) is out')
        self.assertEqual(mu.build(out, lookup)[0], out, 'idempotent')

    def test_clone_blocks_placed_several_times(self) -> None:
        """IG_EDFROOM02's room ya_edfroom_roomb is placed 3 times: map_clone makes it one model per placement (two clones,
        `_edf6dig1` / `_edf6dig2`): their RAB members right after the block's, byte for byte; their MAD bodies as many as
        the block's; the MAC verifies; the three agree (problems); again changes nothing; the build digs each placement."""
        maps = StockOnly(GAME)
        name, block = 'IG_EDFROOM02', 'ya_edfroom_roomb'
        mac0, rab0, mad0 = (maps.read_stock(f'{name}.{ext}') for ext in ('MAC', 'RAB', 'MAD'))
        self.assertEqual(map_clone.problems(mac0, rab0, mad0), [], 'stock: no clone to check')
        self.assertEqual(list(map_clone.candidates(mac0, mad0)), [block])
        mac, rab, mad, rep = map_clone.clone(mac0, rab0, mad0)
        self.assertEqual(rep.clones, {block: 2})
        self.assertEqual(rep.notes, [])
        self.assertEqual(bigmap.verify(mac), [])
        self.assertEqual(map_clone.problems(mac, rab, mad), [])
        files = mdb.rab_read(rab).files
        names = [f.name.lower() for f in files]
        at = names.index(f'{block}.mdb')
        self.assertEqual(names[at + 1:at + 3], [f'{block}_edf6dig1.mdb', f'{block}_edf6dig2.mdb'])
        self.assertTrue(files[at].stored == files[at + 1].stored == files[at + 2].stored)
        self.assertEqual([n for n in names if '_edf6dig' not in n], [f.name.lower() for f in mdb.rab_read(rab0).files])
        lookup = mu.MapLookup.from_mac(mac)
        self.assertEqual({b: lookup.block_places[b] for b in lookup.blocks if b.startswith(block)},
                         {block: 1, f'{block}_edf6dig1': 1, f'{block}_edf6dig2': 1})
        mb0, mb = (bigmap.MapB(bigmap.Marc.parse(m).get('map.mapb')) for m in (mac0, mac))
        self.assertTrue(all(mb.record(i)[4:] == mb0.record(i)[4:] for i in range(mb.rec_n)), 'records untouched but +00')
        self.assertEqual(map_clone.clone(mac, rab, mad)[:3], (mac, rab, mad), 'idempotent')
        self.assertEqual(map_clone.clone_mad(mad0, {}), mad0)
        _, _, urep = mmu.build_map(maps, name, clone=True)
        dug = {p.model for p in urep.pieces if p.dug}
        self.assertLessEqual({block, f'{block}_edf6dig1', f'{block}_edf6dig2'}, dug)
        self.assertEqual(urep.clones, {block: 2})
        self.assertEqual(set(urep.files), {'MAC', 'RAB'})

    def test_unclone_and_remove_of_another_step(self) -> None:
        """A map another installer of ours wrote (here IG_EDFROOM02's files in a temporary Mods/MAP as edf41maps'): the
        clone pass and the underlay write its MAC / RAB / MAD under that owner; `unclone` gives the MAC and RAB back byte
        for byte; remove (MapUnderlay=0) writes them back so and the MAD without the fields and the clones' bodies, all
        three still edf41maps', nothing of ours left. Cloning is deterministic, so a writer that puts its originals back
        each install (edf5dlc) gets the same clones again."""
        maps = StockOnly(GAME)
        name = 'IG_EDFROOM02'
        mac0, rab0, mad0 = (maps.read_stock(f'{name}.{ext}') for ext in ('MAC', 'RAB', 'MAD'))
        mac, rab, mad, _ = map_clone.clone(mac0, rab0, mad0)
        self.assertTrue(map_clone.cloned(mac))
        self.assertFalse(map_clone.cloned(mac0))
        self.assertEqual(map_clone.unclone(mac0, rab0, mad0), (mac0, rab0, mad0), 'not cloned: the same bytes')
        mac1, rab1, mad1 = map_clone.unclone(mac, rab, mad)
        self.assertEqual(mac1, mac0)
        self.assertEqual(rab1, rab0)

        def bodies(m: bytes) -> list[str]:
            return sorted(b[0] for b in mu.Shapes(bigmap.Marc.parse(m).get('collision.hkt')).bodies)
        self.assertEqual(bodies(mad1), bodies(mad0))
        self.assertEqual(map_clone.clone(mac0, rab0, mad0)[:3], (mac, rab, mad), 'deterministic')
        _, out, rep = mmu.build_map(maps, name, clone=True)
        self.assertEqual(set(rep.files), {'MAC', 'RAB'})
        with tempfile.TemporaryDirectory() as root:
            led = ledger.Ledger(root)
            os.makedirs(os.path.join(root, 'Mods', 'MAP'))
            for ext, data in (('MAC', mac0), ('RAB', rab0), ('MAD', mad0)):
                led.put('edf41maps', f'MAP/{name}.{ext}', data)
            self.assertEqual(mmu.clone_owner(led, name), 'edf41maps')
            for ext, data in {**rep.files, 'MAD': out}.items():      # what install writes: under its owner's name
                led.put('edf41maps', f'MAP/{name}.{ext}', data)
            self.assertEqual(mmu.remove(root), ([], []))
            got = {}
            for ext in ('MAC', 'RAB', 'MAD'):
                with open(led.disk(f'MAP/{name}.{ext}'), 'rb') as f:
                    got[ext] = f.read()
            led = ledger.Ledger(root)
            for ext in ('MAC', 'RAB', 'MAD'):
                self.assertEqual(led.owners(f'MAP/{name}.{ext}'), ['edf41maps'])
                self.assertFalse(led.changed(f'MAP/{name}.{ext}'))
            self.assertEqual(led.owned_by(mmu.OWNER), [])
        self.assertEqual(got['MAC'], mac0)
        self.assertEqual(got['RAB'], rab0)
        self.assertFalse(mu.underlaid(got['MAD']))
        self.assertEqual(bodies(got['MAD']), bodies(mad0), 'no clone bodies, no fields')
        self.assertEqual(map_clone.problems(got['MAC'], got['RAB'], got['MAD']), [])

    def test_invisible_walls(self) -> None:
        """IG_CAVE603's transparent wall (Simple_Clip over an all-clear BC7 albedo) draws nothing, its sky and cave do;
        on NW_TIKAKYOJU01, where it was a ground block dug before, it is neither cloned nor dug, and says why."""
        maps = mmu.Maps(GAME)
        rab = mdb.rab_read(maps.read_stock('IG_CAVE603.RAB'))
        models = ['ig_cave603_transparentwall', 'ig_caveskyfine01']
        self.assertTrue(all(any(f.name.lower() == m + '.mdb' for f in rab.files) for m in models))
        self.assertEqual(bv.invisible(rab, models), {'ig_cave603_transparentwall'})
        _, _, rep = mmu.build_map(maps, 'NW_TIKAKYOJU01', clone=True)
        wall = 'ig_cave603_transparentwall'
        self.assertIn(wall, {p.model for p in rep.pieces})
        self.assertNotIn(wall, {p.model for p in rep.pieces if p.dug})
        self.assertNotIn(wall, rep.clones)
        self.assertTrue(any(n.startswith(f'{wall}: not dug ({bv.REASON})') for n in rep.notes), rep.notes)

    @unittest.skipUnless(GAME and os.path.isfile(os.path.join(GAME, PROFILE, 'MAP', 'NW_SOUKOGAI01.MAD')),
                         'needs the EDF4.1 maps installed')
    def test_block_with_no_clear_quad_is_left_whole(self) -> None:
        """NW_SOUKOGAI01's crane rail nw_sou_cranerail100m01 (placed 4 times, 0.1 m high: no quad of it can lie CLEAR)
        is not ground to dig: not cloned (the clones would cost for nothing), not cut into cells (the state
        make_destruct_data reads as 'not retiled'), and the check finds nothing."""
        import dig_coverage
        maps = dig_coverage.installed_maps(GAME)
        maps.mods = os.path.join(GAME, PROFILE, 'MAP')
        rail = 'nw_sou_cranerail100m01'
        mac = maps.read('NW_SOUKOGAI01.MAC')
        mad0 = maps.read('NW_SOUKOGAI01.MAD')
        self.assertEqual(len(map_clone.candidates(mac, mad0).get(rail, [])), 4)
        mad, out, rep = mmu.build_map(maps, 'NW_SOUKOGAI01', stats=True, clone=True)
        self.assertNotIn(rail, rep.clones)
        self.assertFalse(any(rail in r.name for r in rep.retiled))
        self.assertFalse(any(p.model == rail and p.dug for p in rep.pieces))
        self.assertEqual(mmu.retile_problems(mad, out, rep), [])
        self.assertEqual(mu.verify(out)[0], [])
        state = __import__('make_destruct_data').mad_dig_models(out, {rail})
        self.assertEqual(state, {rail: 'not retiled'})

    def test_stream_slots_are_accounted_separately(self) -> None:
        import bigmap
        import streamworld as sw
        mounted = sw.add_bodies(StockOnly(GAME).read_stock(sw.COLLISION_FILE))
        problems, stats = mu.verify(mounted)
        self.assertEqual(problems, [])
        self.assertEqual(stats['pool_memory'], sw.POOL * hf.memory_of(sw.SAMPLES, sw.SAMPLES))
        self.assertEqual(stats['memory'], stats['pool_memory'])
        self.assertGreater(stats['memory'], mu.MEMORY_LIMIT)
        # The prefix alone is insufficient: a duplicate cannot claim a
        # second reserved slot and a missing slot invalidates the roster.
        marc = bigmap.Marc.parse(mounted)
        tf = hkfile.read(marc.get('collision.hkt'))
        _, infos = mu._cinfos(tf)
        infos[infos.count - 1]['name'].set_target(tf.string(sw.body_name(0)))
        marc.put('collision.hkt', tf.write())
        errors, bad = mu.verify(marc.build())
        self.assertTrue(any('duplicate' in message for message in errors))
        self.assertIn('invalid stream field roster', errors)
        self.assertLess(bad['pool_memory'], stats['pool_memory'])

    def test_stale_underlay_rebuilt(self) -> None:
        """A MAD installed by the old writer (height field dispatch DISTANCE_FIELD, the crash of 01ee82bb) fails
        verify, and building it again replaces its underlay with the current one (not left as 'already underlaid')."""
        import bigmap
        maps = mmu.Maps(GAME)
        name = 'NW_EUROPE01'
        lookup = mu.MapLookup.from_mac(maps.read_stock(f'{name}.MAC'))
        out, _ = mu.build(maps.read_stock(f'{name}.MAD'), lookup)
        marc = bigmap.Marc.parse(out)
        tf = hkfile.read(marc.get('collision.hkt'))
        fields = [b for b in hkfile.Physics(tf).bodies() if mu.TAG in b.name]
        self.assertEqual(len(fields), 1)
        fields[0].shape.value['dispatchType'].set_int(mu.DISPATCH_DISTANCE_FIELD)
        marc.put('collision.hkt', tf.write())
        stale = marc.build()
        self.assertTrue(any('dispatch type 4' in p for p in mu.verify(stale)[0]))
        again, rep = mu.build(stale, lookup)
        self.assertFalse(rep.already)
        self.assertEqual(again, out)
        self.assertEqual(mu.verify(again)[0], [])

    def test_height_field_round_trip(self) -> None:
        import bigmap
        tf = hkfile.read(bigmap.Marc.parse(mmu.Maps(GAME).read_stock(f'{STOCK_MAP}.MAD')).get('collision.hkt'))
        x = np.linspace(0, 20, 37)[:, None]
        z = np.linspace(0, 30, 53)[None, :]
        h = 5 * np.sin(x / 3) + 2 * np.cos(z / 4)
        f = hf.Field(h, 1.5, 2.0, float(h.min()) - mu.DIG, float(h.max()) + mu.RAISE)
        body = hkfile.Physics(tf).bodies()[0]
        body.set_shape(hf.write(tf, f))
        back = hkfile.Physics(hkfile.read(tf.write())).bodies()[0].shape
        self.assertEqual(back.type.full_name, hf.SHAPE)
        self.assertEqual(hf.problems(back), [])
        self.assertEqual(back.value['dispatchType'].int(), hf.DISPATCH_COMPOSITE)
        back.value['dispatchType'].set_int(mu.DISPATCH_DISTANCE_FIELD)
        self.assertTrue(any('dispatch' in p for p in hf.problems(back)), 'the old DISTANCE_FIELD dispatch is rejected')
        back.value['dispatchType'].set_int(hf.DISPATCH_COMPOSITE)
        r = hf.read(back)
        self.assertEqual((r.res_x, r.res_z, r.sx, r.sz), (37, 53, 1.5, 2.0))
        self.assertLessEqual(float((r.h - h).max()), 0.0, 'never over what was asked')
        self.assertLess(float((h - r.h).max()), (f.ceiling - f.floor) / 65535 * 2 + 1e-5)
        self.assertLess(hf.memory(back), 37 * 53 * 2 + 4096)


if __name__ == '__main__':
    unittest.main()
