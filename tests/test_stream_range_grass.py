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


if __name__ == '__main__':
    unittest.main()
