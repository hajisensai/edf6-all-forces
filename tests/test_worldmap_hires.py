"""The streaming world's hi-res surroundings (docs/notes/streamworld-data.md): the metric local grid maths (pylib/geoproj.py), the
packed EDWH file (pylib/hires_format.py: round trip, random access, the bit-identical 32 m -> 4 m integer upsampling, the
feather curve, merging of overlapping places) and the minimal COG reader (pylib/cogread.py) on synthetic tiled TIFFs.
All offline: nothing here touches the network or the developer's model folder."""
from __future__ import annotations

import hashlib
import math
import os
import struct
import sys
import tempfile
import unittest
import zlib

import numpy as np

sys.dont_write_bytecode = True

import cogread  # noqa: E402
import dsm_filter  # noqa: E402
import geoproj  # noqa: E402
import hires_format as hf  # noqa: E402
import worldmap  # noqa: E402


class GeoprojTest(unittest.TestCase):
    def test_centre_is_origin(self):
        e, n = geoproj.geo_to_site(35.6, 139.7, 35.6, 139.7)
        self.assertAlmostEqual(float(e), 0.0, places=6)
        self.assertAlmostEqual(float(n), 0.0, places=6)

    def test_utm_known_values(self):
        # one degree of longitude off the central meridian on the equator: k0 * a * (dlon + dlon^3 / 6 * (1 + e'^2))
        e, n = geoproj.utm_forward(0.0, 4.0, 31, False)   # zone 31's central meridian is 3 E
        self.assertAlmostEqual(float(e), 611280.65, delta=0.05)
        self.assertAlmostEqual(float(n), 0.0, delta=1e-6)
        e, n = geoproj.utm_forward(35.0, 140.0, 54, False)
        self.assertAlmostEqual(float(e), 408746.75, delta=0.05)
        self.assertAlmostEqual(float(n), 3873499.85, delta=0.05)
        self.assertEqual(geoproj.utm_zone(140.0), 54)
        self.assertEqual(geoproj.utm_zone(-0.1), 30)

    def test_round_trip_within_a_site(self):
        rng = np.random.default_rng(7)
        lat0, lon0 = 50.087, 14.421
        lat = lat0 + rng.uniform(-0.2, 0.2, 200)
        lon = lon0 + rng.uniform(-0.3, 0.3, 200)
        e, n = geoproj.geo_to_site(lat, lon, lat0, lon0)
        la, lo = geoproj.site_to_geo(e, n, lat0, lon0)
        self.assertLess(float(np.abs(la - lat).max()), 1e-9)
        self.assertLess(float(np.abs(lo - lon).max()), 1e-9)

    def test_one_to_one_with_metres(self):
        # 10 km east of the centre at 35.6 N is a * cos(phi) / sqrt(1 - e^2 sin^2 phi) * dlon
        lat0, lon0 = 35.6, 139.7
        a, e2 = 6378137.0, 0.00669437999014
        phi = math.radians(lat0)
        per_deg = math.radians(1) * a * math.cos(phi) / math.sqrt(1 - e2 * math.sin(phi) ** 2)
        e, n = geoproj.geo_to_site(lat0, lon0 + 10000.0 / per_deg, lat0, lon0)
        self.assertAlmostEqual(float(e), 10000.0, delta=0.05)   # k0 = 1 and a 10 km parallel arc: well under a metre
        n_c = math.sqrt(1 - e2 * math.sin(phi) ** 2)
        # the parallel bends away from the transverse grid: north = d^2 / (2 N) * tan(phi)
        self.assertAlmostEqual(float(n), 10000.0 ** 2 / (2 * a / n_c) * math.tan(phi), delta=0.1)


class HeightMathTest(unittest.TestCase):
    def test_quantize_round_trip_and_clamp(self):
        h = np.array([-500.0, -499.9, 0.0, 1234.567, 4000.0])
        q = hf.quantize_height(h)
        self.assertEqual(q.dtype, np.uint16)
        self.assertEqual(int(q[0]), 0)
        self.assertLessEqual(float(np.abs(hf.dequantize_height(q) - h).max()), hf.H_STEP / 2 + 1e-9)
        self.assertEqual(int(hf.quantize_height(np.array([-9999.0]))[0]), 0)
        self.assertEqual(int(hf.quantize_height(np.array([99999.0]))[0]), 65535)

    def test_weights(self):
        self.assertTrue((hf.CR_WEIGHTS.sum(axis=1) == 1024).all())
        self.assertEqual(hf.CR_WEIGHTS[0].tolist(), [0, 1024, 0, 0])
        self.assertEqual(hf.CR_WEIGHTS[4].tolist(), [-64, 576, 576, -64])

    def test_upsample_nodes_exact_and_linear(self):
        # a field linear in x and y is reproduced exactly (Catmull-Rom has linear precision), nodes come back as they were
        y, x = np.mgrid[0:12, 0:12]
        q = (1000 + 16 * x + 8 * y).astype(np.uint16)
        out = hf.upsample(q, 0, 0, 80, 80)
        py, px = np.mgrid[0:80, 0:80]
        want = 1000 + 2 * px + 1 * py
        # the replicated-edge rows / columns bend the last cells: compare the interior
        self.assertTrue((out[8:64, 8:64].astype(np.int64) == want[8:64, 8:64]).all())
        self.assertTrue((out[::8, ::8][1:7, 1:7] == q[1:7, 1:7]).all())

    def test_upsample_constant_and_offset_window(self):
        q = np.full((9, 9), 4321, np.uint16)
        self.assertTrue((hf.upsample(q, 5, 3, 20, 10) == 4321).all())
        rng = np.random.default_rng(11)
        r = rng.integers(0, 65536, (16, 16), dtype=np.int64).astype(np.uint16)
        full = hf.upsample(r, 0, 0, 100, 100)
        part = hf.upsample(r, 13, 29, 31, 17)           # any window equals the same cut of the big one
        self.assertTrue((part == full[29:46, 13:44]).all())

    def test_upsample_matches_a_scalar_reference(self):
        # the same integer recipe written point by point with Python ints (what the C++ side will do)
        rng = np.random.default_rng(9)
        q = rng.integers(0, 65536, (14, 14), dtype=np.int64).astype(np.uint16)
        w = [[int(v) for v in row] for row in hf.CR_WEIGHTS]
        h = w_ = 14

        def node(r, c):
            return int(q[min(max(r, 0), h - 1), min(max(c, 0), w_ - 1)])

        out = hf.upsample(q, 2, 3, 40, 30)
        for py in (3, 4, 10, 17, 32):
            for px in (2, 5, 9, 20, 41):
                cx, kx, cy, ky = px >> 3, px & 7, py >> 3, py & 7
                t = 0
                for my in range(-1, 3):
                    srow = sum(w[kx][mx + 1] * node(cy + my, cx + mx) for mx in range(-1, 3))
                    t += w[ky][my + 1] * srow
                want = min(max((t + (1 << 19)) >> 20, 0), 65535)
                self.assertEqual(int(out[py - 3, px - 2]), want)

    def test_upsample_is_bit_identical_forever(self):
        # a fixed input -> a fixed digest; if this changes, every machine's world changes (docs/notes/streamworld-data.md)
        rng = np.random.default_rng(2026)
        q = rng.integers(0, 65536, (20, 20), dtype=np.int64).astype(np.uint16)
        out = hf.upsample(q, 3, 5, 100, 90)
        digest = hashlib.sha256(out.astype('<u2').tobytes()).hexdigest()
        self.assertEqual(out.dtype, np.uint16)
        self.assertEqual(digest, EXPECTED_UPSAMPLE_SHA256)

    def test_feather(self):
        self.assertEqual(hf.feather_weight_q16(0), 0)
        self.assertEqual(hf.feather_weight_q16(hf.FEATHER_M), 65536)
        self.assertEqual(hf.feather_weight_q16(hf.FEATHER_M * 5), 65536)
        self.assertEqual(hf.feather_weight_q16(hf.FEATHER_M // 2), 32768)
        ws = [hf.feather_weight_q16(d) for d in range(0, hf.FEATHER_M + 1, 16)]
        self.assertEqual(ws, sorted(ws))


class DsmFilterTest(unittest.TestCase):
    """The surface model's roofs and trees go, the land stays (pylib/dsm_filter.py)."""

    def test_town_on_a_gentle_slope(self):
        rng = np.random.default_rng(4)
        y, x = np.mgrid[0:120, 0:120]
        land = 20.0 + 0.02 * 32 * x                              # 2 % up to the east
        roofs = np.zeros(land.shape)
        for _ in range(60):
            r, c, s = rng.integers(8, 108, 2).tolist() + [int(rng.integers(1, 5))]
            roofs[r:r + s, c:c + s] = rng.uniform(6, 45)
        got = dsm_filter.ground(land + roofs + rng.normal(0, 0.5, land.shape))
        err = np.abs(got - land)[8:-8, 8:-8]
        self.assertGreater(float(roofs[8:-8, 8:-8].max()), 40.0)
        self.assertLess(float(np.percentile(err, 99)), 6.0)      # what is left on a slope: STEP_M and the slope's own rise
        self.assertLess(float(np.median(err)), 1.0)

    def test_mountains_stay(self):
        y, x = np.mgrid[0:160, 0:160]
        ridge = 900.0 - 32 * 0.6 * np.abs(x - 80)                # a sharp ridge, 31 degrees both sides
        cone = np.maximum(0.0, 1200.0 - 32 * 0.5 * np.hypot(x - 80, y - 80))
        for land in (ridge, cone):
            got = dsm_filter.ground(land)
            self.assertLess(float(np.abs(got - land)[12:-12, 12:-12].max()), 24.0)   # a crest's one node, rounded


class ChunkCodecTest(unittest.TestCase):
    def test_height_chunk_round_trip_with_wraps(self):
        rng = np.random.default_rng(3)
        q = rng.integers(0, 65536, (hf.CHUNK_NODES, hf.CHUNK_NODES), dtype=np.int64).astype(np.uint16)
        q[5, :] = np.tile(np.array([0, 65535], np.uint16), hf.CHUNK_NODES)[:hf.CHUNK_NODES]
        self.assertTrue((hf.decode_heights(hf.encode_heights(q)) == q).all())
        smooth = (np.arange(hf.CHUNK_NODES)[None, :] * 3 + np.arange(hf.CHUNK_NODES)[:, None] + 2000).astype(np.uint16)
        self.assertLess(len(hf.encode_heights(smooth)), 2500)       # delta + zlib is what makes a chunk small
        with self.assertRaises(ValueError):
            hf.encode_heights(np.zeros((5, 5), np.uint16))

    def test_coarse_chunk_round_trip(self):
        rng = np.random.default_rng(4)
        m = rng.integers(-11000, 9000, (37, 41)).astype(np.int16)
        self.assertTrue((hf.decode_coarse(hf.encode_coarse(m), 37, 41) == m).all())


class PlanSitesTest(unittest.TestCase):
    def test_overlapping_places_merge(self):
        sites = hf.plan_sites({'a': (35.0, 139.0), 'b': (35.0, 139.1), 'far': (35.0, 141.0)})
        by = {m.place: s.id for s in sites for m in s.members}
        self.assertEqual(by['a'], by['b'])
        self.assertNotEqual(by['a'], by['far'])
        site = next(s for s in sites if s.id == by['a'])
        self.assertEqual(len(site.members), 2)
        # a 40.96 km square around each place lies inside the site rectangle, which is a whole number of blocks
        for s in sites:
            for m in s.members:
                self.assertLessEqual(s.e_min, m.east - hf.PLACE_SIDE_M / 2)
                self.assertGreaterEqual(s.e_min + s.nx * hf.BLOCK_M, m.east + hf.PLACE_SIDE_M / 2)
                self.assertLessEqual(s.n_min, m.north - hf.PLACE_SIDE_M / 2)
                self.assertGreaterEqual(s.n_max, m.north + hf.PLACE_SIDE_M / 2)
            self.assertEqual(s.e_min % hf.BLOCK_M, 0)
            self.assertEqual(s.n_min % hf.BLOCK_M, 0)

    def test_merging_stops_at_the_size_cap(self):
        row = {f'p{i}': (35.0, 139.0 + 0.2 * i) for i in range(12)}    # a chain 18 km apart: one site would be far too wide
        sites = hf.plan_sites(row, max_blocks=12)
        self.assertGreater(len(sites), 1)
        for s in sites:
            self.assertLessEqual(max(s.nx, s.ny), 12)
        self.assertEqual(sorted(m.place for s in sites for m in s.members), sorted(row))

    def test_real_places_every_place_once_and_deterministic(self):
        table = {pid: (p.lat, p.lon) for pid, p in worldmap.PLACES.items()}
        a, b = hf.plan_sites(table), hf.plan_sites(table)
        self.assertEqual([(s.id, s.e_min, s.n_min, s.nx, s.ny) for s in a], [(s.id, s.e_min, s.n_min, s.nx, s.ny) for s in b])
        placed = sorted(m.place for s in a for m in s.members)
        self.assertEqual(placed, sorted(table))
        self.assertLess(len(a), len(table))                  # the Tokyo places at least share one site
        tokyo = {m.place: s.id for s in a for m in s.members}
        self.assertEqual(tokyo['shinjuku'], tokyo['odaiba'])
        for s in a:
            self.assertLessEqual(max(s.nx, s.ny), hf.MAX_SITE_BLOCKS)


class PackTest(unittest.TestCase):
    def _site(self, sid: str, nx: int, ny: int, fill: set[tuple[int, int]]) -> hf.SiteData:
        plan = hf.SitePlan(sid, 35.0, 139.0, -nx * hf.BLOCK_M // 2, -ny * hf.BLOCK_M // 2, nx, ny,
                           [hf.Member(sid, 35.0, 139.0, 0.0, 0.0)])
        imgs = {k: b'\xff\xd8JPEG' + bytes([k[0], k[1]]) for k in fill}
        rng = np.random.default_rng(nx * 10 + ny)
        hg = {k: hf.encode_heights(rng.integers(0, 65536, (hf.CHUNK_NODES, hf.CHUNK_NODES), dtype=np.int64).astype(np.uint16))
              for k in fill}
        return hf.SiteData(plan, imgs, hg, rim_bias_q=-7)

    def test_round_trip_and_random_access(self):
        s1 = self._site('alpha', 2, 3, {(0, 0), (1, 0), (1, 2)})
        s2 = self._site('beta', 1, 1, {(0, 0)})
        rng = np.random.default_rng(5)
        cm = rng.integers(-500, 3000, (100, 300)).astype(np.int16)
        coarse = hf.Coarse(300, 100, 60, {(0, 0): hf.encode_coarse(cm[:, :256]), (1, 0): hf.encode_coarse(cm[:, 256:])})
        data = hf.pack([s1, s2], coarse, 'Credit ü text')
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'x.edwh')
            with open(path, 'wb') as f:
                f.write(data)
            p = hf.Pack(path)
            try:
                self.assertEqual([s['id'] for s in p.sites], ['alpha', 'beta'])
                self.assertEqual((p.sites[0]['nx'], p.sites[0]['ny'], p.sites[0]['rim_bias_q']), (2, 3, -7))
                self.assertEqual(p.sites[0]['block_m'], hf.BLOCK_M)
                self.assertEqual(p.sites[0]['feather_m'], hf.FEATHER_M)
                self.assertEqual(p.sites[0]['e_min'], -hf.BLOCK_M)
                self.assertEqual(sorted(p.places), ['alpha', 'beta'])
                self.assertEqual(p.places['beta']['site'], 1)
                self.assertEqual(p.credit, 'Credit ü text')
                self.assertEqual(p.image(0, 1, 2), s1.images[(1, 2)])
                self.assertIsNone(p.image(0, 0, 1))               # absent block: size 0
                self.assertIsNone(p.heights(0, 0, 1))
                for k in s1.heights:
                    self.assertTrue((p.heights(0, *k) == hf.decode_heights(s1.heights[k])).all())
                self.assertEqual(p.image(1, 0, 0), s2.images[(0, 0)])
                with self.assertRaises(IndexError):
                    p.image(0, 2, 0)
                self.assertTrue((p.coarse_chunk(0, 0) == cm[:, :256]).all())
                self.assertTrue((p.coarse_chunk(1, 0) == cm[:, 256:]).all())
                self.assertEqual((p.coarse['cols'], p.coarse['rows'], p.coarse['chunk']), (300, 100, 256))
            finally:
                p.close()

    def test_header_is_64_bytes_and_magic(self):
        self.assertEqual(hf.HEADER.size, 64)
        data = hf.pack([self._site('s', 1, 1, set())], None, 'c')
        self.assertEqual(data[:4], b'EDWH')
        self.assertEqual(struct.unpack_from('<I', data, 4)[0], 1)
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'x.edwh')
            with open(path, 'wb') as f:
                f.write(data)
            p = hf.Pack(path)
            try:
                self.assertIsNone(p.coarse)
            finally:
                p.close()
            with open(path, 'r+b') as f:
                f.write(b'NOPE')
            with self.assertRaises(ValueError):
                hf.Pack(path)


def _tiff(arr: np.ndarray, tile: int, predictor: int, big_endian: bool = False, geo: bool = True) -> bytes:
    """A tiny tiled, Deflate TIFF of one band (what the three sources look like), for the reader's tests."""
    e = '>' if big_endian else '<'
    h, w = arr.shape
    dt = arr.dtype
    tiles = []
    for ty in range(-(-h // tile)):
        for tx in range(-(-w // tile)):
            t = np.zeros((tile, tile), dt)
            part = arr[ty * tile:(ty + 1) * tile, tx * tile:(tx + 1) * tile]
            t[:part.shape[0], :part.shape[1]] = part
            if predictor == 2:
                d = t.astype(np.int64)
                d[:, 1:] = d[:, 1:] - d[:, :-1]
                raw = (d & ((1 << (8 * dt.itemsize)) - 1)).astype(f'{e}u{dt.itemsize}').tobytes()
            elif predictor == 3:
                be = np.ascontiguousarray(t.astype('>f4')).view(np.uint8).reshape(tile, tile, 4)
                planes = np.ascontiguousarray(be.transpose(0, 2, 1)).reshape(tile, tile * 4)
                d = planes.copy()
                d[:, 1:] = planes[:, 1:] - planes[:, :-1]
                raw = d.tobytes()
            else:
                raw = t.astype(dt.newbyteorder(e)).tobytes()
            tiles.append(zlib.compress(raw))
    sf = {'u': 1, 'i': 2, 'f': 3}[dt.kind]
    n = len(tiles)
    entries = []                                     # (tag, type, count, values)

    def add(tag, typ, vals):
        entries.append((tag, typ, vals))

    add(256, 4, [w])
    add(257, 4, [h])
    add(258, 3, [dt.itemsize * 8])
    add(259, 3, [8])
    add(277, 3, [1])
    add(284, 3, [1])
    add(317, 3, [predictor])
    add(322, 4, [tile])
    add(323, 4, [tile])
    add(339, 3, [sf])
    add(324, 4, [0] * n)                             # patched below
    add(325, 4, [len(t) for t in tiles])
    if geo:
        add(33550, 12, [30.0, 30.0, 0.0])
        add(33922, 12, [0.0, 0.0, 0.0, 1000.0, 5000.0, 0.0])
        add(34735, 3, [1, 1, 0, 2, 1025, 0, 1, 2, 1024, 0, 1, 2])      # PixelIsPoint, geographic
    entries.sort()
    fmt = {3: 'H', 4: 'I', 12: 'd'}
    ifd_off = 8
    extra_off = ifd_off + 2 + 12 * len(entries) + 4
    # the out-of-line values (more than 4 bytes) come first, then the tile data: two passes, the second with the offsets
    def values_blob(offs):
        out = b''
        for tag, typ, vals in entries:
            raw = struct.pack(e + fmt[typ] * len(vals), *(offs if tag == 324 else vals))
            if len(raw) > 4:
                out += raw
        return out

    tile_base = extra_off + len(values_blob([0] * n))
    offs, pos = [], tile_base
    for t in tiles:
        offs.append(pos)
        pos += len(t)
    blobs2, ifd = b'', b''
    for tag, typ, vals in entries:
        if tag == 324:
            vals = offs
        raw = struct.pack(e + fmt[typ] * len(vals), *vals)
        if len(raw) > 4:
            value = struct.pack(e + 'I', extra_off + len(blobs2))
            blobs2 += raw
        else:
            value = raw.ljust(4, b'\0')
        ifd += struct.pack(e + 'HHI', tag, typ, len(vals)) + value
    head = (b'MM\0*' if big_endian else b'II*\0') + struct.pack(e + 'I', ifd_off)
    return head + struct.pack(e + 'H', len(entries)) + ifd + struct.pack(e + 'I', 0) + blobs2 + b''.join(tiles)


class CogReadTest(unittest.TestCase):
    def _open(self, data: bytes) -> cogread.Tiff:
        return cogread.Tiff.open(lambda a, b: data[a:b + 1])

    def test_u8_predictor2_window_across_tiles(self):
        rng = np.random.default_rng(1)
        arr = rng.integers(0, 256, (70, 90), dtype=np.int64).astype(np.uint8)
        t = self._open(_tiff(arr, 32, 2))
        self.assertEqual((t.width, t.height, t.tile_w), (90, 70, 32))
        self.assertTrue((t.read(0, 0, 90, 70) == arr).all())
        self.assertTrue((t.read(20, 25, 75, 66) == arr[25:66, 20:75]).all())
        self.assertTrue((t.read(-5, -5, 200, 200) == arr).all())          # clipped to the image
        with self.assertRaises(ValueError):
            t.read(100, 0, 120, 10)

    def test_float32_predictor3_and_geo(self):
        rng = np.random.default_rng(2)
        arr = (rng.standard_normal((40, 40)) * 300 + 100).astype(np.float32)
        t = self._open(_tiff(arr, 16, 3))
        got = t.read(0, 0, 40, 40)
        self.assertEqual(got.dtype, np.float32)
        self.assertTrue((got == arr).all())
        self.assertTrue(t.pixel_is_point)
        self.assertEqual(t.origin(), (1000.0, 5000.0))                   # PixelIsPoint: the tie point is the pixel centre
        self.assertEqual(t.scale, (30.0, 30.0))

    def test_int16_big_endian_no_predictor(self):
        arr = (np.arange(48 * 48).reshape(48, 48) - 1000).astype(np.int16)
        t = self._open(_tiff(arr, 16, 1, big_endian=True, geo=False))
        self.assertTrue((t.read(3, 4, 47, 40) == arr[4:40, 3:47]).all())
        self.assertFalse(t.pixel_is_point)

    def test_refuses_what_it_cannot_read(self):
        with self.assertRaises(ValueError):
            cogread.Tiff.open(lambda a, b: b'PK\x03\x04' + bytes(100))


EXPECTED_UPSAMPLE_SHA256 = '1fcbb3eb2eea2a2ca525c6b6630ea48a9c11ea017443ac44671864f73a1739fa'


if __name__ == '__main__':
    unittest.main()
