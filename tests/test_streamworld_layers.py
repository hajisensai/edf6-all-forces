"""pylib/streamworld_layers.py: the streamed ground's own materials, and the pool FMB that carries their layers and lists."""
from __future__ import annotations

import struct
import unittest

import numpy as np

import fmb
import fmb_build
import streamworld as sw
import streamworld_layers as sl
import texfile
import worldsurface as ws


def donor() -> bytes:
    """What fmb_build takes from its donor: the two constant tables between header +0x14, +0x18 and +0x20."""
    head = bytearray(fmb_build.HEADER)
    struct.pack_into('<I', head, 0x14, len(head))
    struct.pack_into('<I', head, 0x18, len(head) + 16)
    struct.pack_into('<I', head, 0x20, len(head) + 32)
    return bytes(head) + bytes(32)


class Slices(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.color = sl.color_slices(256)
        cls.normal = sl.normal_slices(128)

    def test_every_class_has_a_detail_of_the_one_mean(self) -> None:
        self.assertEqual(len(self.color), len(ws.CLASSES) + 5)
        for c in range(sl.CLASSES):
            self.assertAlmostEqual(float(self.color[c].mean()), sl.DETAIL_MEAN, delta=0.6, msg=ws.CLASSES[c])
            self.assertGreater(float(self.color[c].std()), 1.5, ws.CLASSES[c])
            self.assertTrue(((1024.0 / sl.TILE[c]) % 1.0) == 0.0)
        self.assertEqual(len({x.tobytes() for x in self.color}), len(self.color))
        self.assertEqual([tuple(x[0, 0]) for x in self.color[sl.CLASSES:]], list(sl.TINTS))

    def test_tiles_meet_themselves(self) -> None:
        for c in range(sl.CLASSES):
            a = self.color[c, ..., 0].astype(int)
            if c == ws.BUILT:
                continue                              # its slabs' joint is the edge
            inside = np.abs(np.diff(a, axis=1)).mean()
            self.assertLess(np.abs(a[:, 0] - a[:, -1]).mean(), 2.5 * inside + 2.0, ws.CLASSES[c])
            self.assertLess(np.abs(a[0] - a[-1]).mean(), 2.5 * np.abs(np.diff(a, axis=0)).mean() + 2.0, ws.CLASSES[c])

    def test_normals_point_up_on_the_whole(self) -> None:
        for c in range(sl.CLASSES):
            self.assertLess(np.abs(self.normal[c, ..., :2].mean((0, 1)) - 127.5).max(), 2.0, ws.CLASSES[c])

    def test_same_bytes_again(self) -> None:
        self.assertEqual(sl.color_slices(256).tobytes(), self.color.tobytes())
        self.assertEqual(sl.normal_slices(128).tobytes(), self.normal.tobytes())

    def test_the_array_file(self) -> None:
        d = sl.array_dds(self.color, 64)
        self.assertEqual(struct.unpack_from('<2I', d, 12), (64, 64))
        self.assertEqual(struct.unpack_from('<I', d, 28)[0], 7)
        self.assertEqual(struct.unpack_from('<5I', d, 128), (71, 3, 0, sl.COLOR_SLICES, 0))
        self.assertEqual(d[84:88], texfile.DX10)
        self.assertEqual(len(d), 148 + sl.COLOR_SLICES * (2048 + 512 + 128 + 32 + 8 + 8 + 8))


class Lists(unittest.TestCase):
    def test_every_pair_has_its_list(self) -> None:
        raw = sl.lists()
        self.assertEqual(len(raw), 16 * sl.LISTS)
        layers = sl.layers()
        for a in range(sl.CLASSES):
            for b in range(a, sl.CLASSES):
                ids = raw[16 * sl.list_index(a, b):][:16]
                self.assertEqual([layers[i].color for i in ids[:8]], [a] * 4 + [b] * 4)
                self.assertEqual(ids[8:], b'\xff' * 8)
                self.assertEqual([sl.TINTS[layers[i].multip - sl.CLASSES] for i in ids[:4]],
                                 [(0, 0, 0), (255, 255, 255), sl.BLUE if a == ws.WATER else sl.ORANGE, sl.GREEN])

    def test_the_pool_piece_carries_them(self) -> None:
        data = sw.flat_fmb(donor())
        self.assertEqual(sw.fmb_problems(data), [])
        leaf = next(iter(fmb.parse(data).leaves.values()))
        m = leaf.meshes[0]
        self.assertEqual(leaf.blob[m.layermap_off:m.layermap_off + 16 * sl.LISTS], sl.lists())
        self.assertEqual(leaf.blob[m.weight_off:m.weight_off + 3 * 0x50], sl.road_splat())
        table = struct.unpack_from('<I', data, 0x20)[0]
        counts = [struct.unpack_from('<4I', data, table + 28 * k) for k in range(struct.unpack_from('<I', data, 0x24)[0])]
        self.assertEqual((counts[3], counts[4]), ((4, 1, 0, 0), (8, 1, 0, 0)))   # src/streamworld.cpp's two draws

    def test_road_colours(self) -> None:
        raw = sl.road_splat()
        for k, (cls, color) in enumerate(sl.ROAD_LOOK):
            rec = raw[0x50 * k:0x50 * (k + 1)]
            self.assertEqual(struct.unpack_from('<I', rec)[0], sl.list_index(cls, cls))
            w = np.frombuffer(rec, np.uint8, 4, 16).astype(float)
            self.assertEqual(int(w.sum()), 255)
            shown = (w[1] * 1.0 + w[2] * np.array(sl.ORANGE) / 255 + w[3] * np.array(sl.GREEN) / 255) * 0.42 * sl.GROUND_LIT
            self.assertLess(float(np.abs(shown - color).max()), 2.5, (cls, shown))


if __name__ == '__main__':
    unittest.main()
