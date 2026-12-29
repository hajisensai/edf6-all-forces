"""What covers a real place's ground: the generator (pylib/worldsurface.py), and what the plugin makes of it for the stock
terrain shader (src/streamworld_surface.h, through tools/streamworld_surface_check.cpp).

  python tests/test_streamworld_surface.py build/streamworld_surface_check.exe

A made-up place: hills, a lake and a river from OpenStreetMap shapes, a sea and a building's shadow from the land cover, two
crossing roads, a bridge, a wood with a house in it."""
from __future__ import annotations

import io
import json
import struct
import math
import mmap
import os
import subprocess
import sys
import tempfile
import unittest
import zlib
from unittest import mock

import numpy as np

sys.dont_write_bytecode = True

import geoproj  # noqa: E402
import hires_format as hf  # noqa: E402
import obj_model  # noqa: E402
import worldhires_pack  # noqa: E402
import worldcover_cache as wc  # noqa: E402
import worldmap  # noqa: E402
import streamworld as sw  # noqa: E402
import worldsurface as ws  # noqa: E402
import worldsurface_preview as wv  # noqa: E402
import worldsurface_trees as wt  # noqa: E402

EXE = ''
LAT0, LON0 = 35.170, 136.908
E0, N0 = 120, -40
ORIGIN_Y = 100.0
LEAF_VERTS, LEAVES = 33 * 33, 64
VERTEX = np.dtype(('<f4', 6))


def run(*args) -> subprocess.CompletedProcess:
    return subprocess.run([EXE, *map(str, args)], capture_output=True, text=True)   # a loop without end is ctest's own limit to stop: a busy machine is not one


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


class Built(wv.Built):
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


SPLAT, ASPHALT, DIRT, PAINT = wv.SPLAT, wv.ASPHALT, wv.DIRT, wv.PAINT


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
        cls.ground = ws.GroundGrid(cls.g, 2560.0)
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

    def trees(self) -> list[ws.Tree]:
        return ws.woods(self.s, self.inp.buildings, self.ground)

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
        self.assertEqual(ws.woods(again, self.inp.buildings, self.ground), self.trees())
        a, b = os.path.join(self.dir, 'one.bin'), os.path.join(self.dir, 'two.bin')
        for out in (a, b):
            run('block', self.site, self.stream, self.cover, 0, -1, out, 500, -300, 40, 6)
        self.assertEqual(read(a), read(b))

    def test_lazy_cover_classes_share_nodes_without_loading_the_place(self) -> None:
        points = [(-6144,-6144),(-6144,-6144),(-3200,0),(-1024.25,-700),
                  (-1024,-700),(-1023.75,-700),(480,-620),(880,880),(1024,1024),(6144,6144)]
        row = run("classat",self.cover,"gamma",E0,N0,*(v for pt in points for v in pt))
        self.assertEqual(row.returncode,0,row.stdout)
        result = [[int(v) for v in line.split()] for line in row.stdout.splitlines()]
        self.assertEqual([pair[1] for pair in result[:2]], [0,1])
        for (x,z),(kind,_) in zip(points,result):
            i,j = (math.floor((v+6144)/8+.5) for v in (x,z))
            self.assertEqual(kind,self.s.cls[j,i])
        self.assertEqual(run("classat",self.cover,"gamma",E0+4,N0,0,0).returncode,1)
        self.assertEqual(run("classat",self.cover,"gamma",E0,N0,6144.25,0).returncode,1)

    def test_lazy_cover_rejects_bad_data_without_poisoning_other_blocks(self) -> None:
        table = ws.Pack(self.data).places["gamma"][6]
        offset,size,*_ = ws.ENTRY.unpack_from(self.data,table)
        damaged = bytearray(self.data)
        damaged[offset+size//2] ^= 0x40
        file = self.write("cover-damaged.bin",bytes(damaged))
        self.assertEqual(run("classat",file,"gamma",E0,N0,-6144,-6144).returncode,1)
        self.assertEqual(run("classat",file,"gamma",E0,N0,0,0).returncode,0)
        malformed = bytearray(self.data)
        struct.pack_into("<Q",malformed,table,table)
        bad = run("classat",self.write("cover-overlap.bin",bytes(malformed)),"gamma",E0,N0,0,0)
        self.assertEqual(bad.returncode,1)
        self.assertIn("invalid EDWS index",bad.stdout)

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
        trees = self.trees()
        self.assertGreater(len(trees), 200)
        lat = ws.near_lattice()
        trunks = [(t, x, z, up) for t in trees for (x, z, _), up in zip(ws.trees_of(t), ws.feet(t))]
        self.assertGreater(len(trunks), 2 * len(trees))
        for t, x, z, up in trunks:
            self.assertLessEqual(abs(self.g.height(x, z) - self.g.height(t.x, t.z) - up), ws.FOOT_MISS + 1e-6)
            i, j = math.floor((x - lat.lo) / 8 + 0.5), math.floor((z - lat.lo) / 8 + 0.5)
            self.assertEqual(int(self.s.cls[j, i]), ws.TREE)
            self.assertFalse((self.s.cls[j - 1:j + 2, i - 1:i + 2] == ws.WATER).any())
            for r in self.s.roads:
                a, d = r.pts[:-1], r.pts[1:] - r.pts[:-1]
                q = np.array([x, z]) - a
                s = np.clip((q * d).sum(1) / (d * d).sum(1), 0, 1)
                self.assertGreaterEqual(np.hypot(*(q - s[:, None] * d).T).min(), r.width / 2 + ws.TREE_CLEAR - 0.05)
            dist, inside = ws.dist_to_rings(x, z, self.inp.buildings)
            self.assertFalse(inside)
            self.assertGreaterEqual(dist, ws.TREE_CLEAR)
        self.assertEqual(len({t.key for t in trees}), len(trees))
        self.assertEqual({t.kind for t in trees if t.kind >= ws.TREE_KINDS}, {ws.TREE_KINDS + k for k in range(len(ws.CLUMPS))})
        self.assertEqual({t.kind // 3 for t in trees if t.kind < ws.TREE_KINDS}, {0, 1})

    def test_no_tree_where_outlines_overlap(self) -> None:
        """A mapped building and the generated one on its spot (woods_of gives both): inside both is inside."""
        t = next(t for t in self.trees() if t.kind < ws.TREE_KINDS)
        ring = np.array([[-15.0, -15.0], [15.0, -15.0], [15.0, 15.0], [-15.0, 15.0]]) + (t.x, t.z)
        for twice in ([ring], [ring, ring * 1.0], [ring, ring + 1.0, ring - 1.0, ring + 0.5]):
            self.assertTrue(ws.dist_to_rings(t.x, t.z, twice)[1], len(twice))
            trees = ws.woods(self.s, [*self.inp.buildings, *twice], self.ground)
            self.assertFalse([k for k in trees for x, z, _ in ws.trees_of(k) if abs(x - t.x) < 14 and abs(z - t.z) < 14])

    def test_a_clump_faces_the_slope(self) -> None:
        for gx, gz in ((0.35, 0.0), (0.0, 0.35), (-0.5, 0.5), (0.0, -0.7)):
            t = next(t for t in ws.woods(self.s, self.inp.buildings, lambda x, z, a=gx, b=gz: a * x + b * z) if t.kind >= ws.TREE_KINDS)
            self.assertGreater(t.slope, 0)
            for (x, z, _), up in zip(ws.trees_of(t), ws.feet(t)):
                self.assertLess(abs(gx * (x - t.x) + gz * (z - t.z) - up), 2.0)
        self.assertTrue(all(t.kind < ws.TREE_KINDS for t in ws.woods(self.s, self.inp.buildings, lambda x, z: 1.2 * x)))

    def test_the_woods_as_props(self) -> None:
        """Every name answered by one pack, the props' ids their own, each in a far group whose mesh stands on its members' ground."""
        import streamworld_props_buildings as spb
        rows = []
        with mock.patch.object(wt.bg, 'pack_files', side_effect=lambda name, meshes, bodies, debris, donor, tex: (
                rows.append((name, meshes, bodies, debris)) or {}, [], 0)):
            wt.trees_pack(b'')
            packs, table = wt.place_woods('gamma', self.trees(), self.ground, b'')
        near = {n for n, _ in rows[0][1]}
        self.assertEqual(near, {p['mdb'][:-4] for m in wt.model_rows().values() for p in m['parts']})
        self.assertEqual({b.name for b in rows[0][2]}, {f'{n}.{n}' for n in near})
        self.assertEqual({d.name for d in rows[0][3]}, {f'{n}_hk' for n in near})
        for d in rows[0][3]:
            self.assertEqual({int(b) for p in d.parts for b in p.bone}, set(range(1, len(d.bones) + 1)))
        far = {n: parts for _, meshes, _, _ in rows[1:] for n, parts in meshes}
        self.assertEqual(set(far), {g['model'] for g in table['far']})
        ids = [o['id'] for blk in table['blocks'] for o in blk['objects']]
        self.assertEqual(len(set(ids)), len(self.trees()))
        # every trunk read back of the table (what a mission's points keep clear of), a clump's not one at its middle
        self.assertEqual(sorted(wt.trunks(table)), sorted((x, z) for t in self.trees() for x, z, _ in ws.trees_of(t)))
        self.assertGreater(len(wt.trunks(table)), len(ids))
        # the model pack's table has no trunks of its own: the installer adds them, the ones the trees stand on
        kept = json.loads(json.dumps(table))
        small = [m for m in kept['models'].values() if m.get('small')]
        self.assertTrue(small and not any('trunks' in m for m in small))
        full = wt.with_trunks(kept)
        for blk in kept['blocks']:
            for o in blk['objects']:
                self.assertTrue(spb._stems(o['model'], full['models'][o['model']]))
        next(iter(small))['size'] = [1.0, 1.0, 1.0]
        self.assertRaises(ValueError, wt.with_trunks, kept)
        self.assertEqual(sorted(m for g in table['far'] for m in g['members']), sorted(ids))
        self.assertTrue(all(len(g['members']) <= 64 for g in table['far']))
        for g in table['far']:
            v = np.concatenate([p.pos for p in far[g['model']]]).astype(np.float64) + g['pos']
            up = v[:, 1] - np.array([self.ground(float(x), float(z)) for x, _, z in v])
            self.assertGreater(float(up.min()), -4.0)
            self.assertLess(float(up.max()), 25.0)
        other = {**table, 'models': {'house': {}}, 'packs': ['EDF6BLD_X'], 'far': [],
                 'blocks': [{'cx': 0, 'cz': 0, 'objects': [{'id': '1'}]}]}
        both = wt.merged(other, table)
        self.assertEqual(sum(len(b['objects']) for b in both['blocks']), len(ids) + 1)
        self.assertEqual(spb.VERSION, table['version'])

    def test_the_trees_are_closed_and_face_out(self) -> None:
        for kind in range(ws.TREE_KINDS):
            for near in (True, False):
                for p in wt.tree_parts(kind, near):
                    t = p.pos[p.tris].astype(np.float64)
                    n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
                    self.assertTrue((np.einsum('ij,ij->i', n, p.nrm[p.tris].mean(1)) > 0).all(), (kind, near, p.tex))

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


class CachedWorldCover(unittest.TestCase):
    """No developer data required. Exercise sparse native TIFF blocks."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = os.path.join(tmp.name,wc.PACK)
        self.north = 90*wc.DENSITY
        self.width = 360*wc.DENSITY
        self.codes = [10,20,30,40,50,60,70,80,90,95,100,0,201]
        rows = [(0,10),(wc.SIDE,20),(wc.SHEET-160,30),(wc.SHEET,40),(self.width-160,50)]
        credit = wc.CREDIT.encode("utf8")
        start = wc.HEADER.size + len(rows)*wc.ENTRY.size + len(credit)
        table,blocks = bytearray(),bytearray()
        for x,code in rows:
            data = bytearray([code])*wc.SIDE**2
            if not x:
                data[:len(self.codes)] = bytes(self.codes)
            tile = zlib.compress(data)
            table += wc.ENTRY.pack(x,self.north,start+len(blocks),len(tile),zlib.crc32(tile))
            blocks += tile
        head = wc.HEADER.pack(b"EDWC",1,wc.SIDE,wc.DENSITY,wc.SHEET,len(rows),wc.ENTRY.size,len(credit),
                              wc.HEADER.size,start+len(blocks),zlib.crc32(table),zlib.crc32(credit),2021,200)
        self.data = bytearray(head+table+credit+blocks)

    def query(self,*xs):
        with open(self.path,"wb") as dst:
            dst.write(self.data)
        coords = [(-.5/wc.DENSITY,(x+.5)/wc.DENSITY-180) for x in xs]
        return run("worldclass",self.path,*(v for coord in coords for v in coord))

    def test_all_codes_partial_tiff_edges_date_line_and_cold_cache(self):
        row = self.query(*range(len(self.codes)),0,1023,1024,2048,35999,36000,self.width-1)
        self.assertEqual(row.returncode,0,row.stdout)
        pairs = [list(map(int,line.split())) for line in row.stdout.splitlines()]
        expected = [ws.COVER_CLASS.get(code,-1) if code else -1 for code in self.codes]
        expected += [ws.TREE,ws.TREE,ws.SHRUB,-1,ws.GRASS,ws.CROP,ws.BUILT]
        self.assertEqual([a for a,_ in pairs],expected)
        self.assertEqual(pairs[0][1],-1)
        self.assertEqual(pairs[len(self.codes)][1],ws.TREE)
        seam = run("worldclass",self.path,0,-180,0,180,"nan",0,91,0)
        self.assertEqual([int(line.split()[0]) for line in seam.stdout.splitlines()],[ws.TREE,ws.TREE,-1,-1])

    def test_directory_credit_and_payload_damage(self):
        for i in (0,28,48,wc.HEADER.size,wc.HEADER.size+5*wc.ENTRY.size):
            self.data[i] ^= 1
            self.assertEqual(self.query(0).returncode,1)
            self.data[i] ^= 1
        self.data[-2] ^= 1
        damaged = self.query(self.width-1,0,self.width-1)
        self.assertEqual(damaged.returncode,0,damaged.stdout)
        self.assertEqual([int(line.split()[0]) for line in damaged.stdout.splitlines()],[-1,ws.TREE,-1])

    def test_local_cache_discovery_obeys_the_model_roots(self):
        root = os.path.dirname(self.path)
        folder = os.path.join(root,"worldmap","surface")
        source = os.path.join(folder,"raw","0000000000_ESA_WorldCover_10m_2021_v200_N33E138_Map.tif")
        os.makedirs(source)
        for file in (os.path.join(folder,"manifest.jsonl"),os.path.join(source,"0_65536.bin")):
            with open(file,"wb") as dst:
                dst.write(b"fixture")
        with mock.patch.object(obj_model,"model_roots",return_value=[root]), mock.patch.dict(
                os.environ,{"EDF6_WORLDCOVER_CACHE":"","EDF6_WORLDHIRES":""}):
            self.assertEqual(wc.discover(),wc.Path(folder))
            os.environ["EDF6_WORLDCOVER_CACHE"] = os.path.join(root,"missing")
            with self.assertRaises(FileNotFoundError):
                wc.discover()

    def test_optional_v3_archive_obeys_the_same_integrity_checks(self):
        wp = worldhires_pack
        root = os.path.dirname(self.path)
        base = {wp.PACK_FILE,wp.SURFACE_FILE,"AF_PLACE_TEST.STREAM","AF_PLACE_TEST.WOODS"}
        for name in base:
            with open(os.path.join(root,name),"wb") as dst:
                dst.write(name.encode())
        wp.write_index(root)
        self.assertEqual(set(wp.checked(root)[0]),base)
        self.assertEqual(wc.PACK,wp.WORLDCOVER_FILE)
        self.assertEqual(wp._rel(wc.PACK),"Plugins/"+wc.PACK)
        with open(self.path,"wb") as dst:
            dst.write(self.data)
        wp.write_index(root)
        self.assertEqual(set(wp.checked(root)[0]),base | {wc.PACK})
        self.assertFalse(wp._whole(base | {"unknown.bin"}))
        self.assertFalse(wp._whole((base-{wp.SURFACE_FILE}) | {wc.PACK}))
        with open(self.path,"r+b") as dst:
            dst.write(b"BAD!")
        self.assertIsNotNone(wp.checked(root)[1])

    def test_footprint_excludes_tiff_padding(self):
        full = wc.footprint(0,self.north)
        clipped = wc.footprint(wc.SHEET-160,self.north)
        self.assertAlmostEqual(clipped/full,160/wc.SIDE)
        self.assertAlmostEqual(wc.footprint(0,self.north-wc.SHEET+35*wc.SIDE)/full,160/wc.SIDE,delta=.000001)


class LocalElevationSurface(unittest.TestCase):
    """Missing EDWM must not remove the independent EDWG or EDWC layers."""
    @classmethod
    def setUpClass(cls):
        from test_streamworld_site import IncrementalDelta, synthetic
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        root = wc.Path(tmp.name)
        cls.pack = root / "terrain.bin"
        cls.pack.write_bytes(synthetic(global_grid=True))
        cls.dem = root / "EDF6VehicleCrew.worlddem.bin"
        cls.dem.write_bytes(IncrementalDelta.archive([(2880,1440,IncrementalDelta.block(-82.5))]))
        cls.lat,cls.lon = IncrementalDelta.geo(2880,1440)
        cls.water = root / wc.PACK
        # A real-class water node must outrank optical inference even in
        # a below-sea-level inland depression and without a base photo.
        tile = zlib.compress(bytes([80])*wc.SIDE**2)
        credit = wc.CREDIT.encode("utf8")
        start = wc.HEADER.size+wc.ENTRY.size+len(credit)
        entry = wc.ENTRY.pack(180*wc.DENSITY,90*wc.DENSITY,start,len(tile),zlib.crc32(tile))
        header = wc.HEADER.pack(b"EDWC",1,wc.SIDE,wc.DENSITY,wc.SHEET,1,wc.ENTRY.size,len(credit),
                                wc.HEADER.size,start+len(tile),zlib.crc32(entry),zlib.crc32(credit),2021,200)
        cls.water.write_bytes(header+entry+credit+tile)

    def block(self,lat,lon,cover="-"):
        row = run("earthblock",self.pack,"-",lat,lon,0,0,"-",cover,self.dem)
        self.assertEqual(row.returncode,0,row.stdout)
        geometry,material = row.stdout.splitlines()
        keys = geometry.split()
        block = dict(zip(keys[::2],map(float,keys[1::2])))
        data = {k:int(v) for k,v in (item.split("=") for item in material.split())}
        self.assertEqual((block["photos"],block["clipped"],data["dem_ready"]),(0.,0.,1))
        self.assertLess(block["error"],.032)
        return block,data

    def test_dry_valley_and_explicit_water_keep_the_same_physical_altitude(self):
        valley,dry = self.block(self.lat,self.lon)
        lake,water = self.block(self.lat,self.lon,self.water)
        self.assertEqual((valley["origin"],lake["origin"]),(-82.5,-82.5))
        self.assertNotEqual(dry["class"],ws.WATER)
        self.assertEqual(water["class"],ws.WATER)

    def test_a_distant_survey_cannot_lift_or_dry_the_ocean(self):
        for lon in (-180,180):
            sea,material = self.block(0,lon,self.water)
            self.assertEqual(sea["origin"],0.)
            self.assertEqual(material["class"],ws.WATER)


class GeographicSurface(unittest.TestCase):
    """Optional native checks against the same EDWH / EDWM installed by the existing tools."""
    @classmethod
    def setUpClass(cls) -> None:
        folder = os.environ.get('EDF6_WORLDHIRES') or obj_model.model_dir(worldhires_pack.MODEL_DIR)
        atlas = os.environ.get('EDF6_WORLDMAP_TEX') or obj_model.model_dir(worldmap.TEXTURE_DIR)
        if not folder or not atlas:
            raise unittest.SkipTest("no developer geography archives")
        cls.height = os.path.join(folder, worldhires_pack.PACK_FILE)
        cls.picture = os.path.join(atlas, os.path.basename(worldmap.TILES_FILE))
        cls.cover = os.path.join(folder, "EDF6VehicleCrew.worldsurface.bin")
        cls.raster = os.environ.get("EDF6_WORLDCOVER") or os.path.join(folder,wc.PACK)
        if not (os.path.isfile(cls.height) and os.path.isfile(cls.picture)):
            raise unittest.SkipTest("the paired global terrain and image archives are not installed")

    def paint(self, *points):
        row = run("earthpaint", self.height, self.picture, *(v for p in points for v in p))
        self.assertEqual(row.returncode, 0, row.stdout)
        rows = [[float(value) for value in line.split()] for line in row.stdout.splitlines()]
        self.assertEqual(len(rows),len(points))
        return rows

    def track(self, origin, *points, cover=None, raster=None):
        args = ("placetrack",origin) if isinstance(origin,str) else ("earthtrack",*origin)
        extra = [raster] if raster else []
        row = run(args[0],self.height,self.picture,cover or self.cover,*extra,*args[1:],
                  *(v for pt in points for v in pt))
        self.assertEqual(row.returncode,0,row.stdout)
        rows = [[float(v) for v in line.split()] for line in row.stdout.splitlines()]
        self.assertEqual(len(rows),len(points))
        for rec in rows:
            self.assertLess(abs(rec[4]-rec[5]),.032,rec)
        return rows

    def test_missing_blue_marble_preserves_regional_colour_roads_and_classes(self):
        if not os.path.isfile(self.cover):
            self.skipTest("no EDWS road archive")
        fields = []
        for photo in (self.picture,"-"):
            row = run("earthblock",self.height,photo,35.69073,139.69252,0,0,self.cover,
                      self.raster,os.path.join(os.path.dirname(self.height),"EDF6VehicleCrew.worlddem.bin"))
            self.assertEqual(row.returncode,0,row.stdout)
            geometry,material = row.stdout.splitlines()
            parts = geometry.split()
            block = dict(zip(parts[::2],map(float,parts[1::2])))
            self.assertEqual(block["photos"]>0,photo!="-")
            self.assertGreater(block["roads"],0)
            fields.append((block["origin"],block["roads"],block["paint"],material))
        self.assertEqual(fields[0],fields[1])

    def test_free_coordinate_roads_use_measured_source_blocks(self):
        if not os.path.isfile(self.cover):
            self.skipTest("no EDWS vector road archive")
        def block(lat,lon,bx,*args):
            row = run("earthblock",self.height,self.picture,lat,lon,bx,0,*args)
            self.assertEqual(row.returncode,0,row.stdout)
            fields = row.stdout.split()
            return dict(zip(fields[::2],map(float,fields[1::2])))
        for x in (0,-1):
            measured = block(35.69073,139.69252,x,self.cover)
            plain = block(35.69073,139.69252,x)
            self.assertGreater(measured["roads"],0)
            self.assertGreater(measured["paint"],0)
            self.assertEqual((plain["roads"],plain["paint"]),(0,0))
            for k in ("origin","error","clipped","splat"):
                self.assertEqual(measured[k],plain[k])
            self.assertEqual(measured["dropped"],0)
        for lon in (-180,180):
            self.assertEqual(block(0,lon,0,self.cover)["roads"],0)

    def test_free_geographic_models_keep_every_member_after_reprojection(self):
        folder = os.environ.get("EDF6_WORLD_PROPS")
        if not folder:
            self.skipTest("set EDF6_WORLD_PROPS to the installed MAP directory")
        def models(lat,lon,x=0,z=0):
            result = run("earthprops",self.height,folder,lat,lon,x,z)
            self.assertEqual(result.returncode,0,result.stdout)
            return result.stdout.split()
        for lat,lon,name in [(35.69073,139.69252,"shinjuku"),(50.087,14.421,"prague")]:
            row = models(lat,lon)
            self.assertEqual(row[0],name)
            self.assertGreater(int(row[1]),0)
            self.assertLess(float(row[6]),.002)
            with open(os.path.join(folder,sw.place_map(name)+".PROPS"),"rb") as f:
                head = struct.unpack("<4s7I",f.read(32))
                self.assertEqual((int(row[2]),int(row[3])),(head[4],head[6]))
            self.assertEqual(models(lat,lon,0,140000),["outside"])
            self.assertEqual(models(lat,lon),row)
        self.assertEqual(models(0,180),["outside"])
        self.assertEqual(models(0,-180),["outside"])

    def test_shinjuku_player_spawn_avoids_the_building_and_parked_pool(self):
        folder = os.environ.get("EDF6_WORLD_PROPS")
        if not folder:
            self.skipTest("set EDF6_WORLD_PROPS to the installed MAP directory")
        # The actual game's ini stores both numbers as float32. The
        # range spawn intersects this installed building before its first
        # collision body has appeared. The parked slab is 1200 m below.
        lat,lon = map(lambda v:float(np.float32(v)),(35.69073,139.69252))
        actual = run("earthspawn",self.height,folder,lat,lon,-251.74,224.76)
        self.assertEqual(actual.returncode,0,actual.stdout)
        fields = actual.stdout.splitlines()[0].split()
        self.assertIn("obstacle 606864405872730996 bd_shinjuku_m1_0_0023",actual.stdout)
        self.assertEqual(fields[5],"1")
        x,z,feet = map(float,fields[7:10])
        surface,datum = float(fields[11]),float(fields[13])
        self.assertAlmostEqual(surface,42.5116,delta=.003)
        self.assertAlmostEqual(feet-surface,.01,delta=.0001)
        self.assertGreater(feet-(datum-1200.),1200.)
        self.assertLess(math.hypot(x+251.74,z-224.76),2.)
        repeat = run("earthspawn",self.height,folder,lat,lon,x,z)
        self.assertEqual(repeat.returncode,0,repeat.stdout)
        self.assertEqual(repeat.stdout.split()[5],"0")
        row, = self.track((lat,lon),(x,z,0,0))
        self.assertAlmostEqual(row[5],surface,delta=.001)

    def test_optional_native_land_cover_matches_separate_zlib_reader(self):
        if not os.path.isfile(self.raster):
            self.skipTest("no optional native WorldCover tiles")
        coords,expected = [],[]
        with open(self.raster,"rb") as src:
            head = wc.HEADER.unpack(src.read(wc.HEADER.size))
            entries = list(wc.ENTRY.iter_unpack(src.read(head[5]*wc.ENTRY.size)))
            note = json.loads(src.read(head[7]))
            self.assertEqual(len(entries),note["tiles"])
            self.assertIn("CC BY 4.0",note["attribution"])
            self.assertAlmostEqual(sum(wc.footprint(x,y) for x,y,*_ in entries),note["footprint_km2"],delta=.00051)
            # Sample selected tiles. Never materialise a complete TIFF.
            for x,y,pos,size,crc in entries[::max(1,len(entries)//28)]:
                src.seek(pos)
                packed = src.read(size)
                self.assertEqual(zlib.crc32(packed),crc)
                data = zlib.decompress(packed)
                w,h = (min(wc.SIDE,wc.SHEET-a%wc.SHEET) for a in (x,y))
                for i,j in ((0,0),(w//2,h//2),(w-1,h-1)):
                    code = data[j*wc.SIDE+i]
                    expected.append(ws.COVER_CLASS.get(code,-1) if code else -1)
                    coords.extend((90-(y+j+.5)/wc.DENSITY,(x+i+.5)/wc.DENSITY-180))
        result = run("worldclass",self.raster,*coords)
        self.assertEqual(result.returncode,0,result.stdout)
        self.assertEqual([int(line.split()[0]) for line in result.stdout.splitlines()],expected)

    def test_optional_worldcover_does_not_move_terrain_or_replace_local_roads(self):
        if not (os.path.isfile(self.raster) and os.path.isfile(self.cover)):
            self.skipTest("no native WorldCover and EDWS pair")
        points = [(x,0,x,0) for x in range(-16384,16385,1024)]
        extended = self.track((35.3606,138.7274),*points,raster=self.raster)
        old = self.track((35.3606,138.7274),*points)
        self.assertTrue(any(a[11]>=0 and b[11]<0 for a,b in zip(extended,old)))
        for a,b in zip(extended,old):
            self.assertEqual(a[:6],b[:6])
            self.assertEqual(a[7:11],b[7:11])
            if b[11]>=0:
                self.assertEqual(a[11],b[11])
        # OSM's authored asphalt outranks WorldCover's urban pixel.
        road, = self.track((35.17,136.908),(0,0,0,0),raster=self.raster)
        self.assertEqual(road[6],ws.ASPHALT)

    def test_prague_transition_uses_one_weight_for_two_native_grids_and_photos(self) -> None:
        from functools import lru_cache
        from PIL import Image

        pack = hf.Pack(self.height)
        self.addCleanup(pack.close)
        src = open(self.picture,"rb")
        self.addCleanup(src.close)
        idx = next(i for i,s in enumerate(pack.sites) if s["id"]=="prague")
        s = pack.sites[idx]
        ground = hf.SiteGround(pack,idx,0,0)
        start = sum(max(1,2**(level-1)) * 2**level for level in range(worldmap.TILE_LEVELS-1))

        @lru_cache(maxsize=8)
        def tile(regional,x,y):
            if regional:
                data = pack.image(idx,x,y)
            else:
                src.seek(16+12*(start+y*64+x))
                offset,size = struct.unpack("<QI",src.read(12))
                src.seek(offset)
                data = src.read(size)
            return Image.open(io.BytesIO(data))

        def colour(regional,x,y):
            side = 512 if regional else worldmap.TILE
            i,j = math.floor(x),math.floor(y)
            return sum(np.array(tile(regional,a//side,b//side).getpixel((a%side,b%side))) *
                       (1-abs(x-a)) * (1-abs(y-b)) for a in (i,i+1) for b in (j,j+1))

        @lru_cache(maxsize=4)
        def dem(x,y):
            return pack.coarse_chunk(x,y)

        # Survey interior, 5.12 km image tile boundary, each side of
        # the 2.56 km feather and the unmodified ETOPO/Blue Marble grid.
        samples = [4992,5120,5248,*range(17408,20992,128)]
        points = [(x,0,1024*(x//1024),0) for x in samples]
        rows = self.track((s["lat0"],s["lon0"]),*points)
        mixed = 0
        for row in rows:
            lat,lon = row[2:4]
            a,b = (lon+180)*60-.5,(90-lat)*60-.5
            ix,iy = int(a),int(b)
            coarse = sum(max(0,int(dem(x//256,y//256)[y%256,x%256])) *
                         (1-abs(a-x)) * (1-abs(b-y)) for x in (ix,ix+1) for y in (iy,iy+1))
            rgb = colour(False,4*a+1.5,4*b+1.5)
            u,v = geoproj.tm_forward(lat,lon,s["lat0"],s["lon0"])
            east = round((float(u)-s["e_min"])*256)/256
            south = round((s["n_min"]+s["ny"]*hf.BLOCK_M-float(v))*256)/256
            t = min(65536,max(0,int(east*65536/s["feather_m"])))
            weight = ((t*t*(3*65536-2*t))>>32)/65536
            self.assertEqual(row[10],int(weight>0))
            if weight:
                i,j = math.floor(east/4),math.floor(south/4)
                fx,fz = east/4-i,south/4-j
                q,r,m,n = hf.upsample16(ground.q,i+8,j+8,2,2).ravel()/65536
                fine = q+fx*(r-q)+fz*(m-q) if fx+fz<=1 else n+(1-fx)*(m-n)+(1-fz)*(r-n)
                coarse += (fine-coarse)*weight
                rgb += (colour(True,east/10-.5,south/10-.5)-rgb)*weight
                mixed += int(weight<1)
            self.assertAlmostEqual(row[4],coarse,delta=.005,msg=row)
            self.assertLessEqual(max(abs(rgb-row[7:10])),5,msg=row)
        self.assertGreaterEqual(mixed,18)
        self.assertEqual((rows[0][10],rows[-1][10]),(1,0))

    def test_named_origin_enters_another_survey_through_the_projection_change(self) -> None:
        path = os.path.join(os.path.dirname(self.height),sw.place_map("aso")+".STREAM")
        if not os.path.isfile(path):
            self.skipTest("no authored Aso mission file")
        pack = hf.Pack(self.height)
        self.addCleanup(pack.close)
        idx = next(i for i,s in enumerate(pack.sites) if s["id"]=="fukuoka")
        s = pack.sites[idx]
        ground = hf.SiteGround(pack,idx,0,0)
        zlist = [81916,*range(81920,90113,512),90116]
        rows = self.track(path,*[(61440,z,61440,z//1024*1024) for z in zlist])
        for row in rows:
            e,n = geoproj.tm_forward(*row[2:4],s["lat0"],s["lon0"])
            self.assertEqual(row[10],1)
            self.assertAlmostEqual(row[4],ground.height(-float(e),float(n)),delta=.01,msg=row)
        for a,b in ((rows[0],rows[1]),(rows[-2],rows[-1])):
            self.assertLess(abs(a[4]-b[4]),2.)
            self.assertLess(max(abs(np.array(a[7:10])-b[7:10])),50)

    def test_poles_share_a_single_colour_and_elevation(self) -> None:
        for sign in (-1,1):
            rows = self.paint(*[(sign*90,lon) for lon in (-180,-168.5,-30,0,56.6,112.2357,180)])
            self.assertEqual(len({tuple(row[2:7]) for row in rows}),1)
            # Cross the singularity from a non-polar origin. The two
            # geographical longitudes differ by 180 at the same pole.
            d = sign * math.radians(.001) * 6371008.8
            before,after = self.track((sign*89.999,37),(0,d-.02,0,0),(0,d+.02,0,0))
            self.assertAlmostEqual(abs(before[3]-after[3]),180,delta=.00001)
            self.assertLess(abs(before[4]-after[4]),.001)
            self.assertEqual(before[6:12],after[6:12])

    def test_tracks_revisit_the_same_ground_after_multiple_origin_shifts(self) -> None:
        for origin in [(35.3606,138.7274),(0,180),(89.999,33),(-89.999,-160)]:
            # Positions remain exactly representable as camera-relative
            # float coordinates. Re-enter after a long round trip and
            # exercise the same cache with positive and negative origins.
            points = [(0,0),(-1024,512),(5120,0),(-86528,256),(96512,-1024),
                      (40_030_228,0),(-40_030_228,0),(0,0)]
            def legs(offset):
                return [(x,z,(x//1024+offset)*1024,(z//1024-offset)*1024) for x,z in points]
            rows = self.track(origin,*legs(0),*legs(28),*legs(-32))
            width = len(points)
            for i in range(width):
                self.assertEqual(rows[i][:12],rows[i+width][:12])
                self.assertEqual(rows[i][:12],rows[i+2*width][:12])
            self.assertEqual(rows[0][:12],rows[width-1][:12])
            if origin[1]==180:
                self.assertLess(rows[1][3],-179)
                self.assertGreater(rows[2][3],179)
            if origin[0]==35.3606:
                for row in rows[5:7]:
                    self.assertEqual(row[10],1)
                    self.assertLess(abs(row[4]-rows[0][4]),.4)

    def test_free_origins_read_the_measured_land_cover_and_keep_photo_colour(self) -> None:
        if not os.path.isfile(self.cover):
            self.skipTest("no EDWS cover archive")
        pack = hf.Pack(self.height)
        self.addCleanup(pack.close)
        places = list(pack.places.items())
        points = [(p['lat'],p['lon']) for _,p in places]
        raw = self.paint(*points)
        survey = run("earthsurvey",self.height,self.picture,self.cover,*(v for pt in points for v in pt))
        self.assertEqual(survey.returncode,0,survey.stdout)
        measured = [[float(v) for v in line.split()] for line in survey.stdout.splitlines()]
        self.assertEqual(len(measured),len(places))
        different = 0
        with open(self.cover,"rb") as f, mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ) as data:
            surface = ws.Pack(data)
            for (name,_),original,row in zip(places,raw,measured):
                expected = int(surface.block(name,0,0).cls[0,0])
                self.assertEqual(row[9],expected,name)
                self.assertEqual(row[3],expected,name)
                self.assertEqual(row[2],original[2],name)
                self.assertEqual(row[4:7],original[4:7],name)
                different += int(original[3]!=expected)
        self.assertGreater(different,len(places)//2)

    def test_global_tints_wrap_and_use_actual_photographs(self) -> None:
        # Choose an exact EDWM pixel centre in the Sahara. Use an independent
        # JPEG reader for comparison; no resampling or input modification.
        from PIL import Image
        x, y = 44400, 14400
        point = 90-(y+.5)/240, (x+.5)/240-180
        frame, repeat, west, east = self.paint(point, point, (0,-180), (0,180))
        self.assertEqual(frame[7], 1)
        self.assertEqual(frame,repeat)
        self.assertEqual(west[2:],east[2:])
        self.assertEqual(west[3],ws.CLASSES.index('water'))
        self.assertEqual(frame[-1],0)
        size = worldmap.TILE
        start = sum(max(1,2**(level-1)) * (2**level) for level in range(worldmap.TILE_LEVELS-1))
        index = start+(y//size)*64+x//size
        with open(self.picture,'rb') as src:
            src.seek(16+12*index)
            offset, count = struct.unpack('<QI',src.read(12))
            src.seek(offset)
            with Image.open(io.BytesIO(src.read(count))) as tile:
                expected = tile.getpixel((x%size, y%size))
        self.assertTrue(np.all(np.abs(np.asarray(expected) - frame[4:7]) <= 4), (frame,expected))

    def test_detail_height_follows_survey_across_tile_edges(self) -> None:
        pack = hf.Pack(self.height)
        self.addCleanup(pack.close)
        for name in ("chiyoda","akiyoshi","prague"):
            index = next(i for i,s in enumerate(pack.sites) if s["id"]==name)
            s = pack.sites[index]
            # Project an interior point and points spanning a shared edge.
            points = [(0,0),(5116,24),(5120,24),(5124,24),(-870.25,13.5)]
            origins = [geoproj.tm_inverse(x,y,s["lat0"],s["lon0"]) for x,y in points]
            ground = hf.SiteGround(pack,index,0,0)
            for row,(x,y) in zip(self.paint(*origins),points):
                self.assertEqual(row[-1],1)
                self.assertAlmostEqual(row[2],ground.height(-x,y),delta=.001)

    def test_all_free_origins_use_their_own_survey_in_overlaps(self) -> None:
        pack = hf.Pack(self.height)
        self.addCleanup(pack.close)
        ground = None
        current = -1
        places = list(pack.places.items())
        rows = self.paint(*[(loc['lat'],loc['lon']) for _,loc in places])
        for (name,loc),row in zip(places,rows):
            self.assertEqual(row[-1],1,name)
            index = loc['site']
            if current != index:
                current = index
                ground = hf.SiteGround(pack,index,0,0)
            site = pack.sites[index]
            e,n = geoproj.tm_forward(loc['lat'],loc['lon'],site['lat0'],site['lon0'])
            x,z = round(-float(e)*256)/256,round(float(n)*256)/256
            self.assertAlmostEqual(row[2],ground.height(x,z),delta=.001,msg=name)

    def test_low_land_ice_and_sea(self) -> None:
        land, sea, ice, fuji = self.paint((52.09,5.1),(-27,-20),(-89.9,120),(35.3606,138.7274))
        self.assertEqual(land[2],0.)
        self.assertNotEqual(land[3],ws.CLASSES.index('water'))
        self.assertEqual(sea[3],ws.CLASSES.index('water'))
        self.assertEqual(ice[3],ws.CLASSES.index('snow'))
        self.assertEqual(fuji[-1],1)
        self.assertGreater(fuji[2],3700.)
        for lat,lon in ((35.3606,138.7274),(0,180),(52.09,5.1),(-90,180),(90,-180)):
            r = run("earthblock",self.height,self.picture,lat,lon,0,0)
            self.assertEqual(r.returncode,0,r.stdout)
            fields = r.stdout.split()
            self.assertEqual(fields[5],'0')
            self.assertLess(float(fields[7]),.032)
            self.assertGreater(int(fields[9]),0)
            self.assertLessEqual(int(fields[9]),64)
            self.assertEqual(int(fields[11]),128*128*80)

    def test_broken_image_index_does_not_alias_real_tiles(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            file = os.path.join(tmp,'overlap.bin')
            with open(self.picture,'rb') as src:
                head = bytearray(src.read(16+2731*12))
            # The first entry points back into the directory.
            struct.pack_into('<QI',head,16,32,128)
            with open(file,'wb') as dst:
                dst.write(head)
            row=run("earthpaint",self.height,file,0,0)
            self.assertEqual(row.returncode,1)
            self.assertIn('invalid EDWM imagery index',row.stdout)


if __name__ == '__main__':
    EXE = os.path.abspath(sys.argv.pop(1))
    unittest.main()
