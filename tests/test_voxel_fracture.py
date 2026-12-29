"""The fracture material (pylib/voxel_fracture.py): the numbers the C++ shares, tiles that repeat, no two alike, normals of
unit length with their green down, the mdb read back with the layout the compute shader is told to write; with the native
DLL, the archive's textures."""
from __future__ import annotations

import re
import struct
import unittest
from pathlib import Path

import numpy as np

import edf6native
import map_build
import mdb
import texfile
import texfile_accel
import voxel_fracture as vf

HEADER = Path(__file__).resolve().parent.parent / 'src' / 'voxel_shaders.h'


def _tile(picture: np.ndarray, i: int) -> np.ndarray:
    y, x = i // vf.ATLAS_COLUMNS * vf.TILE_PX, i % vf.ATLAS_COLUMNS * vf.TILE_PX
    return picture[y:y + vf.TILE_PX, x:x + vf.TILE_PX]


class Numbers(unittest.TestCase):
    def test_the_shaders_atlas_is_this_one(self) -> None:
        text = HEADER.read_text(encoding='utf-8')
        number = lambda name: eval(re.search(rf'\b{name}=([^,;]+)', text).group(1).replace('f', ''))  # noqa: E731, S307
        self.assertEqual((number('kAtlasColumns'), number('kAtlasRows')), (vf.ATLAS_COLUMNS, vf.ATLAS_ROWS))
        self.assertAlmostEqual(number('kTilePeriod'), vf.TILE_PERIOD)
        self.assertAlmostEqual(number('kTileGutter'), vf.TILE_GUTTER)
        tiles = re.search(r'enum class Tile : int \{([^}]*)\}', text).group(1)
        self.assertEqual([t.strip() for t in tiles.split(',')], [f'{name}={i}' for i, name in enumerate(vf.TILES)])
        self.assertAlmostEqual(vf.GUTTER_PX / vf.PX_M, vf.TILE_GUTTER)


class Pictures(unittest.TestCase):
    def test_a_tile_repeats_and_its_gutter_goes_on(self) -> None:
        for picture in vf.atlas():
            self.assertEqual(picture.shape, (1024, 2048, 3))
            for i in range(len(vf.TILES)):
                t, p = _tile(picture, i), vf.PERIOD_PX
                self.assertTrue(np.array_equal(t[:, :-p], t[:, p:]) and np.array_equal(t[:-p], t[p:]), vf.TILES[i])

    def test_the_period_closes_without_a_step(self) -> None:
        # Across the place where the pattern begins again neighbours differ as they do elsewhere.
        albedo = vf.atlas()[0].astype(float)
        for i, name in enumerate(vf.TILES):
            t, g = _tile(albedo, i), vf.GUTTER_PX
            for a in (t, t.transpose(1, 0, 2)):
                steps = np.abs(np.diff(a, axis=1)).mean((0, 2))
                self.assertLess(steps[g - 1], np.percentile(steps, 99) * 1.5 + 1, name)

    def test_tones(self) -> None:
        albedo, normal, rmo = vf.atlas()
        means = [_tile(albedo, i).mean((0, 1)) for i in range(len(vf.TILES))]
        for i, name in enumerate(vf.TILES):
            self.assertTrue(35 < means[i].mean() < 62, name)
            for j in range(i):
                self.assertGreater(np.abs(means[i] - means[j]).max() + abs(_tile(albedo, i).std() - _tile(albedo, j).std()), 3, name)
            self.assertGreater(_tile(rmo, i)[..., 0].mean(), 120, name)
        brick, steel = means[vf.TILES.index('brick')], means[vf.TILES.index('steel')]
        self.assertGreater(brick[0], brick[2] * 1.2)
        self.assertGreater(steel[0], steel[2] * 1.2)
        n = normal / 127.5 - 1.0
        self.assertLess(np.abs(np.linalg.norm(n, axis=-1) - 1).max(), 0.02)
        for name in ('concrete', 'brick', 'rubble'):
            self.assertGreater(texfile_accel.green_down_score(_tile(normal, vf.TILES.index(name))), 0.3, name)


    def test_no_paler_than_a_stock_wall(self) -> None:
        # Mean tones (linear, gamma 2.2) of the 228 albedo maps on NW_KITAGUNICITY's buildings: 84 at three quarters of them, 126 at 95
        # of a hundred. A face square to the sun comes out at nine times its albedo, whatever of it is over 1 plain white: at 131 and 146
        # all of the broken concrete and plaster, at 92 still the concrete's faces turned to the sun (photos of 2026-12-24).
        for i, name in enumerate(vf.TILES):
            tone = np.mean((_tile(vf.atlas()[0], i) / 255) ** 2.2) ** (1 / 2.2) * 255
            self.assertLess(tone, 64, name)                     # the middle one of them: at 80 a break was 1.6 to 2 times as light as its roof
            self.assertGreater(tone, 38, name)

    def test_rubble_is_lumps_of_all_sizes(self) -> None:
        # Broken lumps show whole faces turned this way and that, from a finger's width to a hand's and more. Cobbles, all of a
        # size with level tops, have next to no slope wider than their joints (they had a third of this at the widest).
        n = _tile(vf.atlas()[1], vf.TILES.index('rubble'))[vf.GUTTER_PX:-vf.GUTTER_PX, vf.GUTTER_PX:-vf.GUTTER_PX]
        across = n[..., 0] / 127.5 - 1.0
        f, g = np.fft.fftfreq(vf.PERIOD_PX)[:, None], np.fft.rfftfreq(vf.PERIOD_PX)[None, :]
        blur = lambda r: np.fft.irfft2(np.fft.rfft2(across) * np.exp(-2 * (np.pi * r) ** 2 * (f * f + g * g)), across.shape)  # noqa: E731
        slopes = [(blur(r) - blur(2 * r)).std() for r in (2, 4, 8, 16)]       # px; 5 mm each
        self.assertGreater(min(slopes), 0.035, slopes)
        self.assertLess(max(slopes) / min(slopes), 3, slopes)


class Files(unittest.TestCase):
    def test_the_model_reads_back(self) -> None:
        m = mdb.mdb_read(vf.model())
        self.assertEqual([t.filename for t in m.textures], [vf.ALBEDO, vf.NORMAL, vf.RMO])
        self.assertEqual(len(m.materials), 1)
        self.assertEqual(m.materials[0].shader, map_build.SHADERS['opaque'])
        self.assertEqual([t.kind for t in m.materials[0].textures], ['albedo', 'normal', 'param_r_m_xxx_hr'])
        mesh, = m.objects[0].meshes
        self.assertEqual([(e.fmt, e.offset, e.name) for e in mesh.elems],
                         [(e.fmt, e.offset, e.name) for e in map_build.ELEMS])
        v = np.frombuffer(mesh.vdata, map_build.VERTEX)
        self.assertEqual(len(v), 4 * len(vf.TILES))
        # A face of each tile, inside the atlas, wound along its normal.
        tris = np.frombuffer(mesh.indices, '<u2').reshape(-1, 3)
        p = v['position'][tris]
        self.assertTrue((np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])[:, 1] > 0).all())
        for i in range(len(vf.TILES)):
            at = v['uv'][4 * i:4 * i + 4] * (vf.ATLAS_COLUMNS, vf.ATLAS_ROWS)
            self.assertTrue((np.floor(at) == (i % vf.ATLAS_COLUMNS, i // vf.ATLAS_COLUMNS)).all())

    @unittest.skipUnless(edf6native.lib(), 'no native DLL (BC7)')
    def test_the_archive(self) -> None:
        members = {f.name: f for f in mdb.rab_read(vf.rab()).files}
        self.assertEqual(set(members), {f'{vf.NAME}.mdb', *(n for t in (vf.ALBEDO, vf.NORMAL, vf.RMO) for n in (t, t[:-4] + '.lod.dds'))})
        for name in (vf.ALBEDO, vf.NORMAL, vf.RMO):
            hd, lod = (members[n].data for n in (name, name[:-4] + '.lod.dds'))
            self.assertEqual(struct.unpack_from('<II', hd, 12), (1024, 2048))
            self.assertIsNone(texfile.pair_problem(hd, lod))


if __name__ == '__main__':
    unittest.main()
