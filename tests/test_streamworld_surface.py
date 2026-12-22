"""What covers a real place's ground: the generator (pylib/worldsurface.py), and what the plugin makes of it for the stock
terrain shader (src/streamworld_surface.h, through tools/streamworld_surface_check.cpp).

  python tests/test_streamworld_surface.py build/streamworld_surface_check.exe

A made-up place: hills, a lake and a river from OpenStreetMap shapes, a sea and a building's shadow from the land cover, two
crossing roads, a bridge, a wood with a house in it."""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import unittest

import numpy as np

sys.dont_write_bytecode = True

import geoproj  # noqa: E402
import hires_format as hf  # noqa: E402
import streamworld as sw  # noqa: E402
import worldsurface as ws  # noqa: E402

EXE = ''
LAT0, LON0 = 35.170, 136.908
E0, N0 = 120, -40
ORIGIN_Y = 100.0
LEAF_VERTS, LEAVES = 33 * 33, 64
VERTEX = np.dtype(('<f4', 6))


def run(*args) -> subprocess.CompletedProcess:
    return subprocess.run([EXE, *map(str, args)], capture_output=True, text=True, timeout=120)


def read(path: str) -> bytes:
    with open(path, 'rb') as f:
        return f.read()


def ring(x0: float, z0: float, x1: float, z1: float) -> np.ndarray:
    return np.array([[x0, z0], [x1, z0], [x1, z1], [x0, z1]], np.float64)


def cover_raster() -> ws.Cover:
    """Grass; the sea (no tile: 0) east of x = -3000, a wood round (900, 900), crops far north, a shadow's single pixel."""
    step = 1.0 / 12000.0
    half = ws.FAR_HALF + 400.0
    e = np.array([-half, half, -half, half]) + E0
    n = np.array([-half, -half, half, half]) + N0
    lat, lon = geoproj.site_to_geo(e, n, LAT0, LON0)
    top, left = float(np.max(lat)), float(np.min(lon))
    rows, cols = int((top - float(np.min(lat))) / step) + 2, int((float(np.max(lon)) - left) / step) + 2
    a = np.full((rows, cols), 30, np.uint8)
    la, lo = np.meshgrid(top - step * np.arange(rows), left + step * np.arange(cols), indexing='ij')
    ee, nn = geoproj.geo_to_site(la.ravel(), lo.ravel(), LAT0, LON0)
    x, z = (E0 - np.asarray(ee)).reshape(a.shape), (np.asarray(nn) - N0).reshape(a.shape)
    a[z > 9000] = 40
    a[(abs(x - 900) < 500) & (abs(z - 900) < 500)] = 10
    a[x < -3000] = 0
    k = np.argmin((x - 300) ** 2 + (z + 1500) ** 2)
    a.ravel()[k] = 80
    return ws.Cover(a, top, left, step)


def inputs() -> ws.Inputs:
    px = 2 * 7680 // 10
    y, x = np.mgrid[0:px, 0:px]
    rgb = np.stack([60 + x % 90, 90 + y % 70, 50 + (x + y) % 40], axis=-1).astype(np.uint8)
    hole = ring(560, -660, 640, -580)
    return ws.Inputs(LAT0, LON0, E0, N0, cover_raster(), ws.Imagery(rgb, -7680, 7680),
                     roads=[ws.Road(np.array([[-900.0, 100.0], [0.0, 130.0], [900.0, 420.0]]), 12.0, 0, ws.FLAG_LINE),
                            ws.Road(np.array([[200.0, -900.0], [210.0, 0.0], [400.0, 900.0], [900.0, 960.0]]), 5.5),
                            ws.Road(np.array([[-250.0, -900.0], [-240.0, -100.0]]), 3.0, ws.ROAD_DIRT),
                            ws.Road(np.array([[300.0, -620.0], [900.0, -600.0]]), 9.0, 0, ws.FLAG_BRIDGE)],
                     water=[[ring(400, -800, 800, -400), hole]],
                     rivers=[(np.array([[-1500.0, -700.0], [-500.0, -650.0]]), 30.0)],
                     buildings=[ring(860, 860, 900, 890)])


def site_pack() -> bytes:
    """3 x 3 blocks of smooth hills round the origin, the coarse world level at 40 m."""
    nx = ny = 3
    gy, gx = np.mgrid[0:ny * 160 + 3, 0:nx * 160 + 3]
    q = (4500 + 300 * np.sin(gx / 21.0) + 220 * np.cos(gy / 17.0)).astype(np.uint16)
    plan = hf.SitePlan('gamma', LAT0, LON0, -7680, -7680, nx, ny, [hf.Member('gamma', LAT0, LON0, 120.0, -40.0)])
    hgt = {(bx, by): hf.encode_heights(q[by * 160:by * 160 + 163, bx * 160:bx * 160 + 163]) for bx in range(nx) for by in range(ny)}
    img = {(bx, by): b'jpeg' for bx in range(nx) for by in range(ny)}
    c = hf.Coarse(21600, 10800, 60, {})
    flat = hf.encode_coarse(np.full((256, 256), 40, np.int16))
    c.chunks = {(cx, cy): flat if 72 <= cx <= 76 and 11 <= cy <= 14 else b'' for cx, cy in hf.coarse_grid(c)}
    return hf.pack([hf.SiteData(plan, img, hgt, rim_bias_q=0)], c, 'credit')


class Built:
    """streamworld_surface_check's Dump."""

    def __init__(self, path: str):
        b = read(path)
        self.cells = int(np.frombuffer(b, '<i4', 1)[0])
        self.cell, *self.corner = np.frombuffer(b, '<f8', 4, 4).tolist()
        at = 36
        self.ground = np.frombuffer(b, '<f4', LEAVES * LEAF_VERTS * 6, at).reshape(LEAVES, LEAF_VERTS, 6)
        at += self.ground.nbytes
        n = self.cells * self.cells
        self.splat = np.frombuffer(b, np.uint8, n * 0x50, at).reshape(self.cells, self.cells, 0x50)
        at += n * 0x50
        self.mixed = np.frombuffer(b, np.uint8, LEAVES, at).astype(bool)
        at += LEAVES
        self.box = np.frombuffer(b, '<f4', 2 * LEAVES, at).reshape(LEAVES, 2)
        at += 8 * LEAVES
        self.own, self.index = [], []
        for _ in range(LEAVES):
            head = np.frombuffer(b, '<u4', 5, at)
            at += 20
            self.own.append(np.frombuffer(b, '<f4', int(head[0]) * 6, at).reshape(-1, 6))
            at += int(head[0]) * 24
            idx = []
            for k in head[1:]:
                idx.append(np.frombuffer(b, '<u2', int(k), at).reshape(-1, 3).astype(np.int64))
                at += 2 * int(k)
            self.index.append(idx)
        assert at == len(b), (at, len(b))

    def list(self) -> np.ndarray:
        return self.splat[..., :4].copy().view('<u4')[..., 0]

    def weights(self) -> np.ndarray:
        return self.splat[..., 16:].reshape(self.cells, self.cells, 4, 16).astype(np.int64)

    def triangles(self, leaf: int, kind: int) -> np.ndarray:
        """(n, 3, 3) world corners of a leaf's own mesh."""
        v = np.concatenate([self.ground[leaf], self.own[leaf]])[:, :3].astype(np.float64) + self.corner
        return v[self.index[leaf][kind]]

    def height(self, x: np.ndarray, z: np.ndarray) -> np.ndarray:
        """The drawn ground under world points (its own fold)."""
        step = 4.0
        gx, gz = (x - self.corner[0]) / step, (z - self.corner[2]) / step
        i, j = np.clip(np.floor(gx), 0, 255).astype(int), np.clip(np.floor(gz), 0, 255).astype(int)
        fx, fz = gx - i, gz - j
        def at(a, b):
            leaf = np.minimum(b // 32, 7) * 8 + np.minimum(a // 32, 7)
            return self.ground[leaf, (b - 32 * np.minimum(b // 32, 7)) * 33 + a - 32 * np.minimum(a // 32, 7), 1].astype(np.float64)
        a, b, c, d = at(i, j), at(i + 1, j), at(i, j + 1), at(i + 1, j + 1)
        low = a + (b - a) * fx + (c - a) * fz
        top = d + (c - d) * (1 - fx) + (b - d) * (1 - fz)
        return np.where(fx + fz <= 1, low, top) + self.corner[1]


SPLAT, ASPHALT, DIRT, PAINT = range(4)


class Place(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.dir = cls.tmp.name
        cls.inp = inputs()
        cls.s = ws.build(cls.inp)
        cls.data = ws.pack({'gamma': cls.s}, 'credit')
        cls.cover = cls.write('cover.bin', cls.data)
        cls.site = cls.write('site.bin', site_pack())
        pack = hf.Pack(cls.site)
        cls.addClassCleanup(pack.close)
        _, e0, n0 = hf.place_origin(pack, 'gamma')
        assert (e0, n0) == (E0, N0)
        cls.g = hf.SiteGround(pack, 0, e0, n0)
        cls.stream = cls.write('gamma.STREAM', sw.pack_place(
            sw.Place(sw.RANGE_MAP, 'gamma', 'gamma', e0, n0, ORIGIN_Y, cls.g.hash, tuple(cls.g.col), tuple(cls.g.row))))

    @classmethod
    def write(cls, name: str, data: bytes) -> str:
        path = os.path.join(cls.dir, name)
        with open(path, 'wb') as f:
            f.write(data)
        return path

    def block(self, bx: int, bz: int, *digs, name: str = 'b.bin') -> Built:
        out = os.path.join(self.dir, name)
        r = run('block', self.site, self.stream, self.cover, bx, bz, out, *digs)
        self.assertEqual((r.returncode, r.stdout.split()), (0, ['dropped', '0']), r.stdout)
        return Built(out)

    def tile(self, n: int, *digs, name: str = 'f.bin') -> Built:
        out = os.path.join(self.dir, name)
        r = run('far', self.site, self.stream, self.cover, n, 0, 0, out, *digs)
        self.assertEqual(r.returncode, 0, r.stdout)
        return Built(out)

    def base(self, x, z) -> np.ndarray:
        """The site's own ground at 4 m grid points, m."""
        gx, gz = np.asarray(x).astype(int) // 4, np.asarray(z).astype(int) // 4
        return np.array([self.g.grid16(int(a), int(b), 1, 1)[0, 0] for a, b in zip(gx.ravel(), gz.ravel())]).reshape(gx.shape) / 65536.0

    # --- the land cover's classes
    def test_every_cover_code_has_its_material(self) -> None:
        want = {0: 'water', 10: 'tree', 20: 'shrub', 30: 'grass', 40: 'crop', 50: 'built', 60: 'bare', 70: 'snow', 80: 'water',
                90: 'wetland', 95: 'wetland', 100: 'moss'}
        got = ws.classify(np.array(list(want), np.uint8))
        self.assertEqual([ws.CLASSES[c] for c in got], list(want.values()))
        with self.assertRaises(ValueError):
            ws.classify(np.array([30, 55], np.uint8))

    def test_classes_reach_the_splat_records(self) -> None:
        """A cell's list is its corners' classes; each corner's weights sum 255 and lie in its own class's four."""
        b = self.block(0, 0)
        i0 = (0 - ws.NEAR_FIRST) * 128
        cls = self.s.cls[i0:i0 + 129, i0:i0 + 129]
        corners = np.stack([cls[:-1, :-1], cls[:-1, 1:], cls[1:, :-1], cls[1:, 1:]], axis=-1).astype(int)
        lists, w = b.list(), b.weights()
        self.assertTrue((w.sum(-1) == 255).all())
        self.assertTrue((w[..., 8:] == 0).all())
        lo, hi = corners.min(-1), corners.max(-1)
        n = len(ws.CLASSES)
        # three classes in a cell: the two commonest (a handful of cells)
        few = np.array([len(set(c)) <= 2 for c in corners.reshape(-1, 4).tolist()]).reshape(lists.shape)
        self.assertGreater(few.mean(), 0.97)
        steep = lists == n * ws.BARE - ws.BARE * (ws.BARE - 1) // 2   # hills steep enough lose their plants
        ok = few & ~steep
        self.assertTrue((lists == lo * n - lo * (lo - 1) // 2 + hi - lo)[ok].mean() > 0.995)
        self.assertGreater(len(set(corners.ravel().tolist())), 2)
        per = 128 // 8
        for leaf in range(64):
            r, c = leaf // 8 * per, leaf % 8 * per
            two = (w[r:r + per, c:c + per, :, 4:8].sum() > 0)
            self.assertEqual(bool(b.mixed[leaf]), bool(two), leaf)

    def test_the_weights_show_the_imagery(self) -> None:
        """Tints times a detail's mean on the game's light: the picture's colour, for every ground colour there is."""
        rng = np.random.default_rng(1)
        base = rng.integers(40, 150, (200, 1))
        c = np.clip(base + rng.integers(-18, 19, (200, 3)) + [4, 6, -14], 5, 200)
        for cls in (ws.GRASS, ws.BUILT):
            r = run('mix', cls, *c.ravel())
            got = np.array([[float(v) for v in l.split()] for l in r.stdout.splitlines()])
            self.assertTrue((got[:, :4].sum(1) == 255).all())
            err = np.abs(got[:, 4:] - c)
            self.assertLess(np.median(err.max(1)), 3.0)
            self.assertLess(np.percentile(err.max(1), 95), 12.0)

    # --- the same bytes
    def test_the_same_input_gives_the_same_bytes(self) -> None:
        again = ws.build(inputs())
        self.assertEqual(ws.pack({'gamma': again}, 'credit'), self.data)
        self.assertEqual(ws.woods(again, self.inp.buildings), ws.woods(self.s, self.inp.buildings))
        a, b = os.path.join(self.dir, 'one.bin'), os.path.join(self.dir, 'two.bin')
        for out in (a, b):
            run('block', self.site, self.stream, self.cover, 0, -1, out, 500, -300, 40, 6)
        self.assertEqual(read(a), read(b))

    def test_the_plugin_reads_the_file(self) -> None:
        r = run('load', self.cover, 'gamma', E0, N0)
        self.assertEqual(r.stdout.split()[2], '%016X' % ws.Pack(self.data).hash('gamma'), r.stdout)
        self.assertEqual(run('load', self.cover, 'gamma', E0 + 1, N0).returncode, 1)
        self.assertEqual(run('load', self.cover, 'delta', E0, N0).returncode, 1)
        hurt = bytearray(self.data)
        hurt[len(hurt) // 2] ^= 0x40
        self.assertEqual(run('load', self.write('hurt.bin', bytes(hurt)), 'gamma', E0, N0).returncode, 1)
        self.assertEqual(run('load', self.write('cut.bin', self.data[:-9]), 'gamma', E0, N0).returncode, 1)
        self.assertNotEqual(run('fingerprint', self.cover).stdout, run('fingerprint', self.write('none.bin', ws.pack({}, ''))).stdout)

    # --- water
    def test_water_is_where_the_maps_have_it(self) -> None:
        lat = ws.near_lattice()
        def at(x, z):
            return self.s.cls[int((z - lat.lo) // 8), int((x - lat.lo) // 8)]
        self.assertEqual(at(480, -480), ws.WATER)
        self.assertNotEqual(at(600, -632), ws.WATER)               # the lake's island
        self.assertEqual(at(-1000, -672), ws.WATER)                # the river
        self.assertEqual(at(-4000, 0), ws.WATER)                   # a sea the product has no tile of
        near = [at(x, z) for x in range(284, 317, 8) for z in range(-1516, -1483, 8)]
        self.assertIn(ws.BUILT, near)                              # one pixel: a shadow
        self.assertNotIn(ws.WATER, near)
        self.assertNotEqual(at(480, -616), ws.WATER)               # the bridge's dam
        self.assertTrue(((self.s.depth > 0) == (self.s.cls == ws.WATER)).all())
        self.assertLessEqual(int(self.s.depth.max()), ws.MAX_DEPTH_CM)

    def test_the_bed_is_the_same_integers_in_the_plugin(self) -> None:
        out = os.path.join(self.dir, 'd.bin')
        run('depth', self.cover, 'gamma', E0, N0, -1600, -1600, 3201, 3201, out)
        got = np.fromfile(out, '<i8').reshape(3201, 3201)
        gz, gx = np.mgrid[-1600:1601, -1600:1601]
        self.assertTrue((got == ws.depth_at(self.s, gx, gz)).all())
        self.assertGreater(int(got.max()), 65536)

    def test_water_surface_and_shore(self) -> None:
        """Over the water the sheet stands kWaterDrop under the site's own height and over its bed; at the shore it runs into
        the bank, never over it by more than the bank's own slope across one node."""
        for bx, bz in ((0, -1), (-3, 0)):                          # the lake; the sea's coast
            b = self.block(bx, bz)
            ox, oz = bx * 1024, bz * 1024
            seen = shore = 0
            for leaf in range(64):
                v = b.own[leaf][np.unique(b.index[leaf][SPLAT]) - LEAF_VERTS].astype(np.float64) if len(b.index[leaf][SPLAT]) else np.zeros((0, 6))
                if not len(v):
                    continue
                x, z, y = v[:, 0] + ox, v[:, 2] + oz, v[:, 1] + b.corner[1]
                d = ws.depth_at(self.s, (x // 4).astype(int), (z // 4).astype(int)) / 65536.0
                wet = d > 0
                np.testing.assert_allclose(y[wet], self.base(x[wet], z[wet]) - 0.15, atol=0.01)
                edge = np.minimum(np.minimum(x - ox, ox + 1024 - x), np.minimum(z - oz, oz + 1024 - z)) > 0
                bed = b.height(x, z)
                self.assertTrue((y[wet & edge] > bed[wet & edge] + 0.1).all())
                around = np.stack([self.base(x[~wet] + i, z[~wet] + j) for i in (-8, 0, 8) for j in (-8, 0, 8)])
                self.assertTrue((y[~wet] <= around.max(0) - 0.1).all())
                seen += int(wet.sum())
                shore += int((~wet).sum())
            self.assertGreater(seen, 500)
            self.assertGreater(shore, 20)

    def test_coast_seam_does_not_lift_the_sea(self) -> None:
        """The far heights take the site's offset only where there is ground to lift: the sea stays the sea (sendai +16.5 m)."""
        m = np.array([0, 1, 8, 16, 40], np.int64) << 16
        got = hf.biased16(m, 66) / 65536.0                         # 16.5 m in the pack's quarter metres
        np.testing.assert_allclose(got, [0, 1 + 16.5 / 16, 8 + 16.5 / 2, 32.5, 56.5], atol=0.01)
        self.assertEqual(int(hf.biased16(m, -200).min()), 0)       # and never under the sea

    # --- roads
    def test_roads_lie_on_the_ground(self) -> None:
        for (bx, bz), want in {(0, 0): {ASPHALT: True, DIRT: False, PAINT: True}, (-1, -1): {ASPHALT: False, DIRT: True, PAINT: False},
                               (0, -1): {ASPHALT: True, DIRT: False, PAINT: False}}.items():
            b = self.block(bx, bz)
            count = {ASPHALT: 0, DIRT: 0, PAINT: 0}
            for leaf in range(64):
                for kind in count:
                    t = b.triangles(leaf, kind)
                    if not len(t):
                        continue
                    count[kind] += len(t)
                    n = np.cross(t[:, 2] - t[:, 0], t[:, 1] - t[:, 0])
                    self.assertTrue((n[:, 1] > 0).all(), 'a road triangle faces down')
                    lift = 0.09 if kind == PAINT else 0.06
                    for w in ((1 / 3, 1 / 3, 1 / 3), (1, 0, 0), (0, .5, .5), (.1, .8, .1)):   # inside and on the edges
                        p = np.einsum('k,nkc->nc', np.array(w), t)
                        np.testing.assert_allclose(p[:, 1] - b.height(p[:, 0], p[:, 2]), lift, atol=0.012)
            self.assertEqual({k: n > 20 for k, n in count.items()}, want, (bx, bz))

    def test_a_road_covers_its_width_and_no_more(self) -> None:
        b = self.block(0, 0)
        t = np.concatenate([b.triangles(k, ASPHALT) for k in range(64)])
        area = np.abs(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])[:, 1]).sum() / 2
        want = 0.0
        for r in self.s.roads:
            if r.flags & ws.FLAG_BRIDGE or r.kind:
                continue
            for p, q in zip(r.pts[:-1], r.pts[1:]):
                s = np.linspace(0, 1, 4001)[:, None]
                m = p + (q - p) * s
                want += ((m >= 0) & (m <= 1024)).all(1).mean() * np.hypot(*(q - p)) * r.width
        self.assertAlmostEqual(area / want, 1.0, delta=0.02)

    def test_a_crater_takes_the_road_down_with_it(self) -> None:
        dig = (450, 280, 30, 5)
        x = np.array([450.0])
        a, b = self.block(0, 0, name='a.bin'), self.block(0, 0, *dig)
        self.assertGreater(float((a.height(x, np.array([280.0])) - b.height(x, np.array([280.0])))[0]), 4.0)
        t = np.concatenate([b.triangles(k, ASPHALT) for k in range(64)])
        c = t.mean(1)
        np.testing.assert_allclose(c[:, 1] - b.height(c[:, 0], c[:, 2]), 0.06, atol=0.012)
        bare = b.list()[280 // 8, 450 // 8]
        n = len(ws.CLASSES)
        self.assertEqual(int(bare), n * ws.BARE - ws.BARE * (ws.BARE - 1) // 2)

    # --- the woods
    def test_trees_stand_clear(self) -> None:
        trees = ws.woods(self.s, self.inp.buildings)
        self.assertGreater(len(trees), 200)
        lat = ws.near_lattice()
        for t in trees:
            i, j = round((t.x - lat.lo) / 8), round((t.z - lat.lo) / 8)
            self.assertEqual(int(self.s.cls[j, i]), ws.TREE)
            self.assertFalse((self.s.cls[j - 1:j + 2, i - 1:i + 2] == ws.WATER).any())
            for r in self.s.roads:
                a, d = r.pts[:-1], r.pts[1:] - r.pts[:-1]
                q = np.array([t.x, t.z]) - a
                s = np.clip((q * d).sum(1) / (d * d).sum(1), 0, 1)
                self.assertGreaterEqual(np.hypot(*(q - s[:, None] * d).T).min(), r.width / 2 + ws.TREE_CLEAR - 0.05)
            dist, inside = ws.dist_to_rings(t.x, t.z, self.inp.buildings)
            self.assertFalse(inside)
            self.assertGreaterEqual(dist, ws.TREE_CLEAR)
        self.assertEqual(len({t.key for t in trees}), len(trees))
        self.assertEqual({t.kind for t in trees}, set(range(ws.TREE_KINDS)))

    # --- the far ground
    def test_the_far_ground_shows_the_edit_table(self) -> None:
        plain = self.tile(3, name='p.bin')                         # its corner the player's own
        self.assertEqual((plain.cell, plain.corner[0], plain.corner[2]), (32.0, 0.0, 0.0))
        dug = self.tile(3, 2016, 2016, 200, 40, name='q.bin')
        dy = plain.ground[..., 1] - dug.ground[..., 1]
        at = np.hypot(plain.ground[..., 0] - 2016, plain.ground[..., 2] - 2016)
        self.assertGreater(float(dy[at < 20].min()), 35.0)
        self.assertEqual(float(np.abs(dy[at > 220]).max()), 0.0)
        self.assertTrue((dug.splat[63, 63] != plain.splat[63, 63]).any())   # bare earth in it
        # a crater smaller than half a cell is no pixel there
        small = self.tile(3, 2016, 2016, 10, 4, name='r.bin')
        self.assertEqual(float(np.abs(plain.ground - small.ground).max()), 0.0)

    def test_the_far_ground_stands_on_the_near_one(self) -> None:
        """At the shared points the far tile's height is the block's own (the water's surface where there is water)."""
        f, b = self.tile(3), self.block(0, 0)
        p = f.ground[0][:, :3].astype(np.float64)
        x, z = p[:, 0], p[:, 2]
        inside = (x < 1024) & (z < 1024)
        d = ws.depth_at(self.s, (x[inside] // 4).astype(int), (z[inside] // 4).astype(int)) / 65536.0
        np.testing.assert_allclose(p[inside, 1] + f.corner[1], b.height(x[inside], z[inside]) + d, atol=0.04)

    def test_every_leaf_has_its_skirt(self) -> None:
        for n in (0, 4):
            f = self.tile(n)
            for leaf in range(64):
                self.assertEqual(len(f.index[leaf][SPLAT]), 4 * 32 * 4)
                self.assertLessEqual(f.box[leaf][0], f.own[leaf][:, 1].min() + 0.01)

    def test_the_test_range_needs_no_place(self) -> None:
        out = os.path.join(self.dir, 'range.bin')
        self.assertEqual(run('range', 0, 0, out).returncode, 0)
        b = Built(out)
        self.assertGreater(len(np.unique(b.list())), 2)
        self.assertTrue((b.weights().sum(-1) == 255).all())
        self.assertTrue(all(len(v) == 0 for v in b.own))


if __name__ == '__main__':
    EXE = os.path.abspath(sys.argv.pop(1))
    unittest.main()
