"""The streamed range's grass stands on the ground the plugin lays: the installer's samples are the native ones."""
import unittest

import numpy as np

import streamworld

# FNV-1a 64 of the u16 samples over -1252..1252 m; tools/streamworld_check.cpp kRangeGrass holds the native grid to it.
RANGE_GRASS = 0x2FBDB435FCF309D6


def fnv1a64(data):
    h = 0xCBF29CE484222325
    for byte in data:
        h = (h ^ byte) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return h


class RangeGrassTest(unittest.TestCase):
    def test_native_grid(self):
        axis = np.arange(-1252, 1253, 4, dtype='i8')
        x, z = np.meshgrid(axis, axis)
        samples = streamworld._range_samples(x, z)
        self.assertTrue(((samples >= 0) & (samples <= 65535)).all())
        self.assertEqual(f'{fnv1a64(samples.astype("<u2").tobytes()):016X}', f'{RANGE_GRASS:016X}')

    def test_spawn_apron(self):
        # The authored apron: the mission's spawn stands at y = .8 on it.
        ground = streamworld._range_ground(np.array([0, 100, -200]), np.array([0, -100, 48]))
        self.assertTrue((abs(ground - .8) < .05).all(), ground)


class BareGrassTest(unittest.TestCase):
    def test_only_the_bare_ones_are_buried(self):
        import gamedir
        from make_map_underlay import Maps
        game = gamedir.find()
        if game is None:
            self.skipTest('no game here')
        try:
            maps = Maps(game)
            mac, field = maps.read_stock(streamworld.MAP_FILE), maps.read_stock('IG_HEIGEN507_2.FMB')
            pool = streamworld.build(mac, maps.read_stock(streamworld.COLLISION_FILE), maps.read_stock(streamworld.DONOR_FMB))
        except (OSError, TypeError) as e:
            self.skipTest(f'no game: {e}')
        seen = []

        def bare(x, z):
            mask = (x > -312) & (x < -77) & (z > 165) & (z < 375)
            seen.append(mask)
            return mask
        was = streamworld.ground_range_plants(pool[streamworld.MAP_FILE], field)
        now = streamworld.ground_range_plants(pool[streamworld.MAP_FILE], field, bare)
        a, b = (np.frombuffer(streamworld.bigmap.Marc.parse(m).get('map.mapo'), 'u1') for m in (was, now))
        mask = np.concatenate(seen)
        self.assertGreater(mask.sum(), 100)
        self.assertGreater((~mask).sum(), 100)
        first = int(np.nonzero(a != b)[0][0]) & ~3
        n = int(np.nonzero(a != b)[0][-1]) // 4 - first // 4 + 1
        apart = np.frombuffer(a.tobytes(), '<f4', n, first) - np.frombuffer(b.tobytes(), '<f4', n, first)
        self.assertEqual(int((np.abs(apart - streamworld.BURIED_M) < .01).sum()), int(mask.sum()))
        self.assertEqual(int((apart != 0).sum()), int(mask.sum()))


if __name__ == '__main__':
    unittest.main()
