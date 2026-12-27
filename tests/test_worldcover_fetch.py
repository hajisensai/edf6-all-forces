"""Entirely offline EDWC prefetch checks. Exercise real TIFF and EDWC codecs."""
from __future__ import annotations

import hashlib
import math
from pathlib import Path
import struct
import tempfile
import unittest
from unittest import mock
import zlib

import cogread
from earth_ranges import CacheMiss, MissingTile, RangeCache
import worldcover_cache as wc
import worldcover_fetch as fetch


def header(url, size):
    """A tiled little-endian TIFF covering a single 3-degree file."""
    ns, lat, ew, lon = wc.NAME.fullmatch(url[len(wc.BASE):]).groups()
    north = (1 if ns == "N" else -1) * int(lat) + 3
    west = (1 if ew == "E" else -1) * int(lon)
    count = math.ceil(wc.SHEET / wc.SIDE)**2
    tags = {
        256: (4, [wc.SHEET]), 257: (4, [wc.SHEET]), 258: (3, [8]), 259: (3, [8]),
        322: (4, [wc.SIDE]), 323: (4, [wc.SIDE]),
        324: (4, [cogread.HEADER_BYTES + k * size for k in range(count)]),
        325: (4, [size] * count), 33550: (12, [1 / wc.DENSITY, 1 / wc.DENSITY, 0]),
        33922: (12, [0, 0, 0, west, north, 0]), 34735: (3, [1, 1, 0, 1, 2048, 0, 1, 4326]),
    }
    data = bytearray(cogread.HEADER_BYTES)
    struct.pack_into("<2sHIH", data, 0, b"II", 42, 8, len(tags))
    end = 14 + 12 * len(tags)
    for i, (tag, (kind, values)) in enumerate(tags.items()):
        block = struct.pack("<" + {3: "H", 4: "I", 12: "d"}[kind] * len(values), *values)
        if len(block) > 4:
            data[end:end + len(block)] = block
            block, end = struct.pack("<I", end), end + len(block)
        struct.pack_into("<HHI4s", data, 10 + i * 12, tag, kind, len(values), block)
    return bytes(data)


class GeographicSelection(unittest.TestCase):
    def test_tiff_clipped_grid_and_seams(self):
        p = fetch.plan
        self.assertEqual(p(0, -180, 0), p(0, 180, 0))
        self.assertEqual(p(90, -15, 0), p(90, 82, 0))
        self.assertEqual(p(-90, 65, 0)[0], (fetch.HEIGHT - 1, 0))
        self.assertEqual(p(0, 180, .1)[1][0], (90 * wc.DENSITY, 0))
        self.assertEqual(set(p(0, -180, .1)[1]),
                         {(90 * wc.DENSITY - dy, x) for dy in (0, 160) for x in (0, fetch.WIDTH - 160)})
        self.assertEqual(set(p(-3, -3, .1)[1]),
                         {(93 * wc.DENSITY - dy, 177 * wc.DENSITY - dx) for dy in (0, 160) for dx in (0, 160)})
        for lat, lon, expected in [(-33.9629, 18.4098, "S36E018"), (63.983, -19.6667, "N63W021"),
                                   (0, 0, "S03E000"), (3, 0, "N00E000")]:
            self.assertIn(expected, fetch._source(*p(lat, lon, 0)[1][0])[0])

    def test_great_circle_points_are_covered(self):
        for lat, lon in [(-33.9629, 18.4098), (63.983, -19.6667), (-74, 179.999), (82, -179.999)]:
            for radius in (1.5, 8., 20.):
                _, tiles = fetch.plan(lat, lon, radius)
                self.assertEqual(len(set(tiles)), len(tiles))
                phi, arc = math.radians(lat), radius / fetch.RADIUS_KM
                for degree in range(0, 360, 2):
                    az = math.radians(degree)
                    p = math.asin(math.sin(phi) * math.cos(arc) + math.cos(phi) * math.sin(arc) * math.cos(az))
                    dl = math.atan2(math.sin(az) * math.sin(arc) * math.cos(phi),
                                    math.cos(arc) - math.sin(phi) * math.sin(p))
                    lng = math.remainder(lon + math.degrees(dl), 360.)
                    y, x = fetch._pixel(math.degrees(p), lng)
                    self.assertIn((fetch._first(y), fetch._first(x)), tiles)

    def test_errors_precede_io(self):
        for args in ((91, 0, 1), (0, 181, 1), (0, 0, -1), (0, 0, math.nan),
                     (-math.inf, 0, 0), (0, 0, 129), (90, 90, 1)):
            with self.subTest(args=args), self.assertRaises(ValueError):
                fetch.plan(*args)


class LocalRoundtrip(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.raw = self.root / "raw"
        self.dst = self.root / "out"
        self.pack = self.dst / wc.PACK
        self.sheet = zlib.compress(bytes([30]) * wc.SIDE**2)
        self.missing = set()
        self.fetches = []
        self.patcher = mock.patch.object(RangeCache, "_download", autospec=True, side_effect=self.download)
        self.request = self.patcher.start()
        self.addCleanup(self.patcher.stop)

    def download(self, net, url, off, size):
        self.assertTrue(net.online)
        self.fetches.append((url, off, size))
        if url in self.missing:
            raise MissingTile(url)
        self.assertTrue(url.startswith(wc.BASE) and wc.NAME.fullmatch(url[len(wc.BASE):]))
        net.bytes_down += size
        net.requests += 1
        expected = header(url, len(self.sheet)) if not off else self.sheet
        self.assertEqual(len(expected), size)
        return expected, '"12ab"'

    def test_offline_default_validated_cache_and_identical_files(self):
        args = self.raw, self.dst, -33.9629, 18.4098
        with self.assertRaises(CacheMiss):
            fetch.build(*args)
        self.request.assert_not_called()
        result = fetch.build(*args, online=True)
        self.assertEqual((result["requested"], result["matched"], result["requests"]), (4, 4, 5))
        self.assertEqual((result["center_esa"], result["center_class"]), (30, 2))
        self.assertEqual(result["downloaded_bytes"], cogread.HEADER_BYTES + 4 * len(self.sheet))
        data = self.pack.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(), result["sha256"])
        original = wc.build(self.raw, self.root / "all")
        self.assertEqual(Path(original["file"]).read_bytes(), data)
        offline = fetch.build(*args, max_bytes=0)
        self.assertEqual((offline["requests"], offline["downloaded_bytes"]), (0, 0))
        self.assertEqual(offline["sha256"], result["sha256"])
        self.assertEqual(self.request.call_count, 5)
        # The cache is separate from the good published file.
        block = next(p for p in (self.raw / "raw").glob("*/*.bin") if not p.name.startswith("0_"))
        payload = block.read_bytes()
        block.write_bytes(bytes([payload[0] ^ 1]) + payload[1:])
        with self.assertRaises(ValueError):
            fetch.build(*args)
        self.assertEqual(self.pack.read_bytes(), data)

    def test_partial_sheet_and_missing_center(self):
        keys = fetch.plan(0, 180, .1)[1]
        urls = [fetch._source(*pair)[0] for pair in keys]
        self.missing.add(urls[0])
        with self.assertRaises(MissingTile):
            fetch.build(self.raw, self.dst, 0, 180, .1, online=True)
        self.assertFalse(self.pack.exists())
        self.missing = {urls[1]}
        r = fetch.build(self.raw, self.dst, 0, -180, .1, online=True)
        self.assertEqual((r["requested"], r["matched"], r["missing_sheets"]), (4, 3, [urls[1]]))

    def test_merge_in_place_and_reject_base_corruption(self):
        args = self.raw, self.dst, -33.9629, 18.4098
        first = fetch.build(*args, online=True)
        other = fetch.build(self.raw, self.dst, 63.983, -19.6667, online=True, base=self.pack)
        self.assertEqual(other["tiles"], first["tiles"] + other["added"])
        data = self.pack.read_bytes()
        self.request.reset_mock()
        replay = fetch.build(self.root / "empty", self.dst, *args[2:], base=self.pack)
        self.assertEqual(replay["added"], 0)
        self.assertEqual(data, self.pack.read_bytes())
        for i in (0, wc.HEADER.size, wc.HEADER.size + wc.ENTRY.size * other["tiles"], len(data) - 1):
            bad = bytearray(data)
            bad[i] ^= 1
            source = self.root / "damaged"
            source.write_bytes(bad)
            with self.subTest(i=i), self.assertRaises(ValueError):
                fetch.build(*args, base=source)
            self.assertEqual(self.pack.read_bytes(), data)
            self.assertFalse(list(self.dst.glob("*.part")))
        self.request.assert_not_called()

    def test_multi_region_deduplication_and_mandatory_centres(self):
        here, there = (-33.9629, 18.4098), (63.983, -19.6667)
        key = fetch.plan(*there, 6)[1][0]
        self.missing = {fetch._source(*key)[0]}
        with self.assertRaises(MissingTile):
            fetch.build(self.raw, self.dst, *here, extra=(there,), online=True)
        self.assertFalse(self.pack.exists())
        self.missing.clear()
        merged = fetch.build(self.raw, self.dst, *here, extra=(there, here), online=True)
        self.assertEqual((merged["requested"], merged["matched"]), (11, 11))
        self.assertEqual(merged["classes"], [2, 2, 2])
        reverse = fetch.build(self.raw, self.dst, *there, extra=(here,))
        self.assertEqual(merged["sha256"], reverse["sha256"])
        self.request.reset_mock()
        for invalid in ((here,) * 128, ((-91., 0.),)):
            with self.assertRaises(ValueError):
                fetch.build(self.raw, self.dst, *here, extra=invalid, online=True)
        self.request.assert_not_called()

    def test_never_send_without_opt_in_or_over_budget(self):
        self.patcher.stop()
        with mock.patch("urllib.request.build_opener") as opener:
            with self.assertRaises(CacheMiss):
                fetch.build(self.raw, self.dst, 63, -19)
            with self.assertRaises(ValueError):
                fetch.build(self.raw, self.dst, 63, -19, online="no")
            opener.assert_not_called()
            with self.assertRaises(ValueError):
                fetch.build(self.raw, self.dst, 63, -19, online=True, max_bytes=cogread.HEADER_BYTES - 1)
            opener.return_value.open.assert_not_called()
        self.assertFalse(self.pack.exists())

    def test_neighbouring_tiles_cannot_mix_sheet_versions(self):
        fetch.build(self.raw, self.dst, -33.9629, 18.4098, 0, online=True)
        before = self.pack.read_bytes()

        def revised(*args):
            data, tag = self.download(*args)
            return data[:-1] + b"x", tag

        self.request.side_effect = revised
        with self.assertRaisesRegex(ValueError, "sheet changed"):
            fetch.build(self.root / "new", self.dst, -33.9629, 18.4098, online=True, base=self.pack)
        self.assertEqual(self.pack.read_bytes(), before)

    def test_invalid_data_and_interrupted_read_preserve_old_output(self):
        self.dst.mkdir()
        self.pack.write_bytes(b"old")
        for k, bad in enumerate([zlib.compress(bytes(wc.SIDE**2)), zlib.compress(bytes([1]) * wc.SIDE**2),
                                 self.sheet[:-1], self.sheet + b"unused", zlib.compress(bytes(wc.SIDE**2+1))]):
            self.sheet = bad
            with self.subTest(k=k), self.assertRaises(ValueError):
                fetch.build(self.root / str(k), self.dst, 35, 139, 0, online=True)
            self.assertEqual(self.pack.read_bytes(), b"old")
        self.sheet = zlib.compress(bytes([95]) * wc.SIDE**2)
        count = len(self.fetches)

        def interrupt(*args):
            if len(self.fetches) - count == 2:
                raise OSError("offline")
            return self.download(*args)

        self.request.side_effect = interrupt
        with self.assertRaises(OSError):
            fetch.build(self.raw, self.dst, -33.9629, 18.4098, online=True)
        self.assertEqual(self.pack.read_bytes(), b"old")
        self.assertFalse(list(self.dst.glob("*.part")))

    def test_bad_georeferencing_and_tile_lengths(self):
        url = fetch._source(0, 0)[0]
        grid = header(url, 190)
        self.assertEqual(wc.raster(grid, url, 90, -180).tiles_across, 36)
        for bad, north, west in ((b"junk", 90, -180), (grid, 87, -180), (grid, 90, -177),
                                 (grid[:500], 90, -180)):
            with self.assertRaises(ValueError):
                wc.raster(bad, url, north, west)
        with self.assertRaises(ValueError):
            fetch._decode(zlib.compress(bytes(16)))


if __name__ == "__main__":
    unittest.main()
