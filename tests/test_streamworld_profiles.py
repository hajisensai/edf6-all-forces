"""The mixed and fully streamed joins use installed geometry, in mission coordinates."""
from __future__ import annotations

import struct
import unittest
from unittest.mock import patch

import numpy as np

import bigmap
import map_underlay
import streamworld_manifest as manifest
import streamworld_profiles as sp

ORIGIN = (0., 0., 0.)


def mac(*rows):
    """Minimal MAPB v2 inside the real MARC. Each placement has its own def."""
    n = len(rows)
    start = 0x40
    rec = start + n * bigmap.DEF
    table = bytearray(rec + n * bigmap.REC)
    struct.pack_into('<4sI', table, 0, b'MAPB', 2)
    struct.pack_into('<4I', table, 0x18, start, n, rec, n)
    for index, row in enumerate(rows):
        kind, model, pos, rot, far = row
        a, b = start + index * bigmap.DEF, rec + index * bigmap.REC
        struct.pack_into('<i', table, a, kind)
        struct.pack_into('<i', table, a + 12, len(table) - (a + 12))
        table += (model + '\0').encode('utf-16le')
        struct.pack_into('<i6f', table, b, a - b, *pos, *rot)
        struct.pack_into('<i', table, b + map_underlay.FAR_ONLY, int(far))
    return bigmap.Marc(5, [('map.mapb', bytes(table))]).build()


def destruct(record: int, lo: tuple, hi: tuple) -> bytes:
    buf = bytearray(192)
    struct.pack_into('<4sI', buf, 0, b'DSTR', 13)
    struct.pack_into('<II', buf, 0x30, 1, 128)
    struct.pack_into('<II12fII', buf, 128, 0, record, *ORIGIN, *ORIGIN, *lo, *hi, 0, 0)
    return bytes(buf)


def ramp(x=8., z=12., h=0.):
    """A plane with a nonzero gradient on both axes: X + 2Z + h."""
    a, b = [0., h, 0.], [x, x + h, 0.]
    c, d = [0., 2*z + h, z], [x, x + 2*z + h, z]
    return np.asarray([[a, c, b], [b, c, d]])


class FakeShapes:
    def __init__(self, parts):
        self.parts = parts
        self.bodies = [(name, i) for i, (name, _, _) in enumerate(parts)]
        self.cache = {}

    def body(self, k):
        return self.parts[k][1:]


def measure(name, table, parts, data=None):
    mad = bigmap.Marc(5, [('collision.hkt', b'fixture')]).build()
    with patch.object(map_underlay, 'Shapes', return_value=FakeShapes(parts)):
        return sp.profile(name, table, mad, destruct=data)


class Profiles(unittest.TestCase):
    def test_original_geometry(self):
        table = mac((3, 'main.MDX', (-8, 10, -4), ORIGIN, False),
                    (3, 'main.MDX', (100, 0, 0), ORIGIN, True),
                    (1, 'main.MDX', (180, 0, 0), ORIGIN, False),
                    (3, 'main.MDX', (300, -40014.5, 0), ORIGIN, False))
        mesh = ramp()
        p = measure('nw_danti01', table, [('main.floor', mesh, True),
                                         ('main.floor_edf6underlay0', ramp(h=1000.), True),
                                         ('main.box', ramp(h=500.), False)])
        self.assertEqual((p.kind, p.x0, p.z0, p.x1, p.z1), (sp.CITY, -8, -4, 0, 8))
        self.assertFalse(p.streamed_core)
        self.assertEqual(p.remove_ground, ())
        self.assertEqual((p.cols, p.rows), (3, 4))
        self.assertEqual(p.core.dtype, np.dtype('<f4'))
        np.testing.assert_array_equal(p.west, [10, 18, 26, 34])
        np.testing.assert_array_equal(p.east, [18, 26, 34, 42])
        np.testing.assert_array_equal(p.south, [10, 14, 18])
        np.testing.assert_array_equal(p.north, [34, 38, 42])
        self.assertEqual(p.core[p.cols+1], 22.)
        self.assertEqual(p.mask.size, 0)
        np.testing.assert_array_equal(mesh, ramp())

    def test_yaw_and_overlapping_collision(self):
        table = mac((3, 'shell.fmep', (0, 7, 0), (0, 90, 0), False))
        p = measure('ig_plateau', table, [('shell.main', ramp(), True), ('shell.low', ramp(h=-12), True)])
        self.assertEqual(p.kind, sp.MOUNTAIN)
        self.assertEqual((p.x0, p.z0, p.x1, p.z1), (0, -8, 12, 0))
        self.assertAlmostEqual(p.west[0], 15)
        self.assertAlmostEqual(p.east[-1], 31)

    def test_airfield_is_separate_from_ground(self):
        table = mac((3, 'ig_heigen507_2.fmep', ORIGIN, ORIGIN, False),
                    (3, 'st36_strip.mdx', (0, 16, 0), ORIGIN, False),
                    (3, 'st36_outer.mdx', (8, 8, 0), ORIGIN, False))
        p = measure('AF_STEELTIDE', table, [('ig_heigen507_2.earth', ramp(), True),
                                            ('st36_strip.runway', ramp(), True),
                                            ('st36_outer.ring', ramp(), True)])
        self.assertTrue(p.streamed_core)
        self.assertEqual(p.remove_ground, (0, 2))
        self.assertEqual((p.x0, p.x1), (0, 16))
        np.testing.assert_array_equal(p.south, [0, 4, 8, 12, 16])
        self.assertFalse(p.mask.size)
        with self.assertRaisesRegex(ValueError, 'missing records'):
            measure('AF_STEELTIDE', table, [('ig_heigen507_2.earth', ramp(), True)])

    def test_partial_core_is_refused(self):
        table = mac((3, 'ig_heigen507_2.fmep', ORIGIN, ORIGIN, False),
                    (3, 'ig_heigen507_2.fmep', (40, 0, 0), ORIGIN, False))
        with self.assertRaisesRegex(ValueError, 'incomplete streamed core'):
            measure('AF_STEELTIDE', table, [('ig_heigen507_2.main', ramp(), True)])

    def test_original_test_range_is_not_treated_as_a_tiled_copy(self):
        table = mac((3, 'ig_heigen507_2.fmep', ORIGIN, ORIGIN, False))
        original = measure('ig_heigen601', table, [('ig_heigen507_2.main', ramp(), True)])
        self.assertFalse(original.streamed_core)
        self.assertEqual(original.kind, sp.PLAIN)
        tiled = mac(*[(3, 'ig_heigen507_2.fmep', (i*8, 0, 0), ORIGIN, False) for i in range(-3, 4)])
        p = measure('IG_HEIGEN601', tiled, [('ig_heigen507_2.main', ramp(), True)])
        self.assertTrue(p.streamed_core)
        self.assertEqual(p.remove_ground, tuple(range(7)))
        self.assertEqual(p.seed, original.seed)

    def test_no_surface_for_subterranean_rooms(self):
        table = mac((3, 'ig_cave501.fmep', ORIGIN, ORIGIN, False))
        for key in ['IG_CAVE501', 'IG_CAVE605', 'IG_HORNETCAVE01', 'IG_EDFBASEMENT01', 'IG_EDFROOM02',
                    'NW_UNDERGROUND01', 'NW_TIKAKYOJU01', 'NG_DLC_EDFROOM03', 'EDFROOM601', 'custom_cave']:
            p = sp.profile(key, table, b'not opened', destruct=destruct(0, (-1, -555, -3), (5, 443, 7)))
            self.assertEqual(p.kind, sp.UNDERGROUND)
            self.assertEqual((p.x0, p.z0, p.x1, p.z1), (-1, -3, 5, 7))
            self.assertFalse(p.streamed_core or p.remove_ground or p.core.size)

    def test_sea_level_uses_physical_water_face_at_placed_height(self):
        table = mac((3, 'shore.fmep', ORIGIN, ORIGIN, False),
                    (10, 'ocean.mdx', (0, 28, 0), ORIGIN, False),
                    (10, 'river.mdx', (0, 120, 0), ORIGIN, False))
        sea = ramp()
        sea[:, :, 1] = -.03
        p = measure('IG_KAIGAN502', table, [('shore.floor', ramp(h=-1), True),
                                           ('ocean.ocean', sea, False), ('river.water', ramp(), True)])
        self.assertEqual(p.kind, sp.COAST)
        self.assertFalse(p.urban)
        self.assertAlmostEqual(p.sea, 27.97)
        self.assertEqual(p.west[0], -1.)
        for key in ('NW_RINKAI01', 'NW_RINKAI02', 'NW_SOUKOGAI01'):
            seaside = measure(key, table, [('shore.floor', ramp(h=-1), True), ('ocean.ocean', sea, False)])
            self.assertEqual(seaside.kind, sp.COAST)
            self.assertTrue(seaside.urban)
            self.assertAlmostEqual(seaside.sea, p.sea)

    def test_underground_without_destruction_data(self):
        table = mac((3, 'cavern.fmep', (-12., -100., 4.), ORIGIN, False))
        p = measure('IG_CAVE01', table, [('cavern.floor', ramp(), True), ('cavern.roof', ramp(h=40), True)])
        self.assertEqual(p.kind, sp.UNDERGROUND)
        self.assertEqual((p.x0, p.z0, p.x1, p.z1), (-12., 4., -4., 16.))
        self.assertEqual(p.core.size, 0)
        with self.assertRaisesRegex(ValueError, 'no measured'):
            measure('IG_CAVE01', table, [])

    def test_irregular_edge_preserves_a_native_pit(self):
        ok = np.ones((7, 8), dtype=bool)
        ok[1:4, 0] = False
        ok[1, 1:4] = False
        ok[2:4, 3] = False
        ok[5, 4:6] = False
        mask = sp._footprint(ok).reshape(ok.shape)
        self.assertTrue(mask[5, 4] and mask[5, 5])
        self.assertFalse(mask[3, 3])
        tile = np.full(ok.shape, np.nan, dtype='f4')
        tile[ok] = np.arange(ok.sum())
        expected = tile[ok].copy()
        sp._extend(tile)
        self.assertTrue(np.isfinite(tile).all())
        np.testing.assert_array_equal(tile[ok], expected)
        self.assertAlmostEqual(tile[5, 4], (tile[4, 4] + tile[6, 4] + tile[5, 3])/3, places=4)

    def test_index_excludes_high_backdrop(self):
        table = mac((3, 'backdrop.mdx', ORIGIN, ORIGIN, False),
                    (3, 'floor.mdx', ORIGIN, ORIGIN, False))
        data = destruct(1, (0, 0, 0), (8, 32, 12))
        p = measure('NW_TEST', table, [('floor.main', ramp(), True), ('backdrop.bg', ramp(h=700), True)], data)
        self.assertEqual(p.north[-1], 32)
        self.assertEqual(sp._native_bounds(data[:100]), (set(), None))

    def test_converging_apron_fronts_do_not_create_a_false_cliff(self):
        # Two long parallel valley walls with 450 m of relief. A nearest
        # neighbour fill would introduce the entire height change at once.
        tile = np.full((103, 157), np.nan, dtype='<f4')
        tile[:, 0], tile[:, -1] = 535., 85.
        known = np.isfinite(tile)
        mask = sp._footprint(known)
        sp._extend(tile)
        original = tile.copy()
        self.assertGreater(np.abs(np.diff(original, axis=1)).max(), 200.)
        sp._apron(tile, mask)
        np.testing.assert_array_equal(tile[known], original[known])
        self.assertTrue(np.isfinite(tile).all())
        self.assertLess(np.abs(np.diff(tile, axis=1)).max(), 7.)
        sp._apron(original, mask)
        np.testing.assert_array_equal(tile, original)
        with self.assertRaisesRegex(ValueError, 'original surface'):
            sp._apron(tile, np.zeros(tile.size, dtype=np.uint8))

    def test_native_streaming_files_not_reprocessed(self):
        for key in ('AF_STREAM_RANGE', 'AF_PLACE_HAKONE'):
            with self.assertRaisesRegex(ValueError, 'streaming descriptor'):
                sp.profile(key, b'', b'')
        with self.assertRaisesRegex(ValueError, 'before adding'):
            sp.profile('MAP', mac((3, 'edf6sw_blk_03.fmep', ORIGIN, ORIGIN, False)), b'')
        with self.assertRaisesRegex(ValueError, 'no supported'):
            measure('TEST', mac((3, 'floor.mdx', ORIGIN, ORIGIN, False)), [])

    def test_kernel_equivalence(self):
        table = mac((3, 'floor.mdx', (-4., 1., -4.), ORIGIN, False))
        pieces = [('floor.top', ramp(31.7, 48., -13.2), True)]
        actual = measure('TEST', table, pieces)
        with patch.object(map_underlay, '_native', return_value=None):
            reference = measure('TEST', table, pieces)
        np.testing.assert_array_equal(actual.core, reference.core)

    def test_manifest_carries_native_coverage_and_shoreline(self):
        table = mac((3, 'field.mdx', (-8., 0., -4.), ORIGIN, False),
                    (3, 'field.mdx', (0., 0., 4.), ORIGIN, False),
                    (10, 'ocean.mdx', (0., -7., 0.), ORIGIN, False))
        key = 'NW_RINKAI02'
        profile = measure(key, table, [('field.deck', ramp(), True)])
        info = manifest.inspect(key, manifest.pack(key, profile, props_hash=23))
        self.assertEqual(info['mask_size'], profile.rows * profile.cols)
        self.assertEqual(info['bounds'], (-8., -4., 8., 16., -7.))
        self.assertEqual(info['props_hash'], 23)
        self.assertTrue(info['urban'])
        self.assertFalse(info['streamed_core'])
        key = 'IG_CAVE01'
        cavern = measure(key, table, [('field.deck', ramp(), True)])
        info = manifest.inspect(key, manifest.pack(key, cavern))
        self.assertEqual(info['kind'], sp.UNDERGROUND)
        self.assertEqual((info['mask_size'], info['cols'], info['rows']), (0, 0, 0))


if __name__ == '__main__':
    unittest.main()
