"""tools/make_destruct_data.py: a synthetic map made here (an FMB ground piece from pylib/fmb_build.py with two layers,
a two-slice BC1 colour array, a MAPB / MAPO with a building, a tree, a car, a flat ground tile, a far-only and an
out-of-area building) built into a DESTRUCT and read back: pieces / leaves / instances, colour hardness, overrides,
MAPINFO hardness, the no-dig rectangles and boundary ring, the file hash (every byte but its own), and install / remove through the ledger."""
from __future__ import annotations

import math
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]

import numpy as np  # noqa: E402

import bigmap  # noqa: E402
import fmb_build  # noqa: E402
import make_destruct_data as dd  # noqa: E402
import mdb  # noqa: E402

NAME = 'TESTMAP'


def _wstr(s: str) -> bytes:
    return s.encode('utf-16le') + b'\0\0'


def fake_fmb() -> bytes:
    donor = bytearray(0x2C)
    for o in (0x14, 0x18, 0x20):
        struct.pack_into('<I', donor, o, 0x2C)
    n = 41
    h = np.zeros((n, n))
    h[:, :] = np.linspace(0, 4, n)[None, :]
    w = np.zeros((n, n, 2))
    w[:, :20, 0] = 1
    w[:, 20:, 1] = 1
    layers = [fmb_build.Layer(0, 0, 10.0, 10.0), fmb_build.Layer(1, 1, 10.0, 10.0)]
    return fmb_build.build(bytes(donor), h, w, 0.0, 0.0, 5.0, layers)   # 200 x 200 m, 4 leaves


def rgb565(r: int, g: int, b: int) -> int:
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def colour_array(colours: list[tuple[int, int, int]]) -> bytes:
    head = bytearray(148)
    head[:4] = b'DDS '
    struct.pack_into('<I', head, 4, 124)
    struct.pack_into('<2I', head, 12, 4, 4)
    struct.pack_into('<I', head, 28, 1)
    struct.pack_into('<I', head, 76, 32)
    struct.pack_into('<I', head, 80, 4)
    head[84:88] = b'DX10'
    struct.pack_into('<5I', head, 128, 71, 3, 0, len(colours), 0)
    body = b''.join(struct.pack('<HHI', rgb565(*c), rgb565(*c), 0) for c in colours)
    return bytes(head) + body


def mapb(defs: list[tuple[int, str]], recs: list[tuple[int, tuple, tuple, int]]) -> bytes:
    def_off = 0x30
    rec_off = def_off + len(defs) * bigmap.DEF
    pool = rec_off + len(recs) * bigmap.REC
    out = bytearray(pool)
    out[:4] = b'MAPB'
    struct.pack_into('<i', out, 4, 2)
    struct.pack_into('<4i', out, 0x18, def_off, len(defs), rec_off, len(recs))
    for k, (ty, name) in enumerate(defs):
        o = def_off + k * bigmap.DEF
        struct.pack_into('<i', out, o, ty)
        struct.pack_into('<i', out, o + 0xC, len(out) - (o + 0xC))
        out += _wstr(name)
    for i, (k, pos, rot, far) in enumerate(recs):
        o = rec_off + i * bigmap.REC
        struct.pack_into('<i', out, o, def_off + k * bigmap.DEF - o)
        struct.pack_into('<3f', out, o + 4, *pos)
        struct.pack_into('<3f', out, o + 0x10, *rot)
        struct.pack_into('<i', out, o + 0x44, far)
    return bytes(out)


def mapo(n: int) -> bytes:
    ent_off = 0x60
    out = bytearray(ent_off + n * bigmap.ENT)
    out[:4] = b'MAPO'
    struct.pack_into('<2i', out, 0x08, ent_off, n)
    struct.pack_into('<2i', out, 0x48, len(out), 0)
    struct.pack_into('<2i', out, 0x50, len(out), 0)
    return bytes(out)


MODELS = {b'HOUSE': ((-10.0, 0.0, -5.0), (10.0, 12.0, 5.0)),     # 20 x 10 m, 12 m tall
          b'CAR__': ((-2.0, 0.0, -1.0), (2.0, 1.5, 1.0)),        # small: no footprint
          b'FLAT_': ((-50.0, 0.0, -50.0), (50.0, 0.2, 50.0)),    # flat: no footprint
          b'TREE_': ((-2.0, 0.0, -2.0), (2.0, 10.0, 2.0))}       # category 2: never


def fake_aabb(data: bytes):  # noqa: ANN201
    return MODELS.get(data)


def map_files() -> dict[str, bytes]:
    defs = [(3, 'tp_ground.fmep'), (1, 'house.mdx'), (2, 'tree.trb'), (1, 'car.mdx'), (3, 'flat.mdx')]
    recs = [(0, (0, 0, 0), (0, 0, 0), 0),
            (1, (50, 0, 50), (0, 30, 0), 0),
            (2, (60, 0, 60), (0, 0, 0), 0),
            (3, (-50, 0, -50), (0, 0, 0), 0),
            (4, (100, 0, 100), (0, 0, 0), 0),
            (1, (150, 0, 150), (0, 0, 0), 1),          # far-only
            (1, (5000, 0, 0), (0, 0, 0), 0),           # outside the dig area
            (1, (120, 0, 60), (90, 0, 0), 0)]          # tilted: conservative square
    mac = bigmap.Marc(1, [('map.mapb', mapb(defs, recs)), ('map.mapo', mapo(len(recs)))]).build()
    rab = mdb.rab_write(mdb.Rab(0x100, ['MODEL', 'TEXTURE'], [
        mdb.RabFile('house.mdb', 0, 0, b'HOUSE'), mdb.RabFile('car.mdb', 0, 0, b'CAR__'),
        mdb.RabFile('flat.mdb', 0, 0, b'FLAT_'), mdb.RabFile('tree.mdb', 0, 0, b'TREE_'),
        mdb.RabFile(f'{NAME.lower()}_color.dds', 1, 0, colour_array([(200, 200, 200), (150, 100, 50)]))]))
    return {f'{NAME}.MAC': mac, f'{NAME}.RAB': rab, 'TP_GROUND.FMB': fake_fmb()}


class DestructData(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.files = map_files()
        cls.read = staticmethod(lambda n: cls.files.get(n.upper()))
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb):
            cls.data, cls.rep = dd.build(NAME, cls.read, dd.KIND_MOD, {})
        cls.d = dd.unpack(cls.data)

    def test_pieces_and_leaves(self) -> None:
        d = self.d
        self.assertEqual([p['name'] for p in d['pieces']], ['tp_ground'])
        self.assertEqual(d['pieces'][0]['leaf_count'], 4)
        self.assertEqual(len(d['leaves']), 4)
        self.assertEqual(sum(lf['verts'] for lf in d['leaves']), 4 * 21 * 21)
        lo, hi = d['pieces'][0]['min'], d['pieces'][0]['max']
        self.assertAlmostEqual(lo[0], 0.0)
        self.assertAlmostEqual(hi[0], 200.0)
        self.assertAlmostEqual(hi[1], 4.0, places=4)
        self.assertEqual(len(d['instances']), 1)
        self.assertEqual(d['instances'][0]['record'], 0)
        self.assertEqual(d['kind'], dd.KIND_MOD)

    def test_colour_hardness(self) -> None:
        self.assertEqual([(h['slice'], h['hardness'], h['source']) for h in self.d['hardness']],
                         [(0, 3, dd.SRC_AUTO), (1, 1, dd.SRC_AUTO)])

    def test_override_and_mapinfo(self) -> None:
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb):
            ov = dd.unpack(dd.build(NAME, self.read, dd.KIND_MOD, {f'{NAME}.1': 3})[0])
            mi = dd.unpack(dd.build(NAME, self.read, dd.KIND_IMPORTED, {f'{NAME}.1': 3},
                                    {'layers': [{'slice': 0, 'hardness': 0}], 'default_hardness': 2})[0])
        self.assertEqual([(h['hardness'], h['source']) for h in ov['hardness']], [(3, dd.SRC_AUTO), (3, dd.SRC_OVERRIDE)])
        self.assertEqual([(h['hardness'], h['source']) for h in mi['hardness']], [(0, dd.SRC_MAPINFO), (2, dd.SRC_MAPINFO)])

    def test_no_dig_and_hard_footprints(self) -> None:
        d = self.d
        self.assertEqual(d['rect'], (10.0, 10.0, 190.0, 190.0))
        self.assertEqual(sorted(b['record'] for b in d['boxes']), [1, 7])
        house = next(b for b in d['boxes'] if b['record'] == 1)
        self.assertEqual((house['h'], house['category'], house['kind']), ((11.0, 6.0), 1, dd.BOX_YAW))
        self.assertAlmostEqual(house['cs'][0], math.cos(math.radians(30)), places=6)
        # a building's base digs (as hardness 3): only the boundary ring is no-dig
        self.assertFalse(dd.no_dig(d, 50, 50))
        self.assertTrue(dd.hard_footprint(d, 50, 50))
        # 10.5 m along the house's local +x: world (c*u, -s*u)
        c, s = math.cos(math.radians(30)), math.sin(math.radians(30))
        self.assertTrue(dd.hard_footprint(d, 50 + c * 10.5, 50 - s * 10.5))
        self.assertFalse(dd.hard_footprint(d, 50 + c * 11.5, 50 - s * 11.5))
        self.assertFalse(dd.hard_footprint(d, 60, 60 + 8))     # the tree is no footprint
        self.assertFalse(dd.hard_footprint(d, 100, 100))       # flat tile
        self.assertFalse(dd.no_dig(d, 100, 100))
        self.assertTrue(dd.no_dig(d, 5, 100))                  # boundary ring
        tilted = next(b for b in d['boxes'] if b['record'] == 7)
        self.assertEqual(tilted['kind'], dd.BOX_TILTED)
        self.assertGreaterEqual(tilted['h'][0], math.dist(*MODELS[b'HOUSE']) / 2 + 1.0 - 1e-4)

    def test_ground_gaps_written(self) -> None:
        # no MAD in the fixture: no gap lists, said in the notes
        self.assertEqual(self.d['pieces'][0]['gaps'], [])
        self.assertTrue(any('MAD is missing' in n for n in self.rep.notes))
        files = dict(self.files, **{f'{NAME}.MAD': b'mad'})
        lists = [[0.05, 0.5], [0.0, 0.1, math.inf]]
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb), \
                mock.patch.object(dd, 'ground_gaps', lambda mad, terrain: {'tp_ground': lists}):
            data, rep = dd.build(NAME, lambda n: files.get(n.upper()), dd.KIND_MOD, {})
        got = dd.unpack(data)['pieces'][0]['gaps']
        self.assertEqual(rep.gap_lists, 2)
        self.assertEqual([len(g) for g in got], [2, 3])
        self.assertAlmostEqual(got[0][0], 0.05, places=6)
        self.assertTrue(math.isinf(got[1][2]))
        self.assertNotEqual(data[0x10:0x18], self.data[0x10:0x18])   # the hash covers them

    def test_ground_gaps_of_a_2015_hkp_collision(self) -> None:
        """IG_DESERT508 / NG_DLC_EDFROOM03 ship a Havok 2015.1 classic hkp collision.hkt (section names TSTR / TNAM /
        FSTR / TBOD, root hkpPhysicsData): no underlay is possible, so no gap lists (it was KeyError 'TST1', which
        build_all turned into 'skipped', leaving the map without a DESTRUCT file)."""
        import frozen_collision_probe
        raw = frozen_collision_probe._sample()[0]
        for new, old in ((b'TST1', b'TSTR'), (b'TNA1', b'TNAM'), (b'FST1', b'FSTR'), (b'TBDY', b'TBOD')):
            raw = raw.replace(new, old)
        name = b'hknpPhysicsSceneData\0'
        raw = raw.replace(name, b'hkpPhysicsData'.ljust(len(name), b'\0'))

        class Marc:
            @staticmethod
            def get(_name: str) -> bytes:
                return raw
        parse = bigmap.Marc.parse

        def fake_parse(data: bytes):  # noqa: ANN202
            return Marc if data == b'mad' else parse(data)
        with mock.patch.object(bigmap.Marc, 'parse', fake_parse):
            self.assertEqual(dd.ground_gaps(b'mad', {'tp_ground'}), {})
        files = dict(self.files, **{f'{NAME}.MAD': b'mad'})
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb), mock.patch.object(bigmap.Marc, 'parse', fake_parse):
            data, rep = dd.build(NAME, lambda n: files.get(n.upper()), dd.KIND_MOD, {})
        self.assertEqual(rep.gap_lists, 0)
        self.assertEqual(dd.unpack(data)['pieces'][0]['gaps'], [])

    def test_build_all_does_not_swallow_a_broken_map(self) -> None:
        """A map the tool cannot read is an error naming the map, not a 'skipped' line."""
        maps = [(NAME, dd.KIND_MOD, lambda n: None, None)]
        with mock.patch.object(dd, 'maps_of', lambda game: (maps, [])):
            with self.assertRaisesRegex(RuntimeError, NAME + r'.*MAC is missing'):
                dd.build_all('game')

    def test_instance_gap(self) -> None:
        import numpy as np
        h = np.zeros((5, 5))          # field at 0 over x, z in [0, 4] (spacing 1, origin 0)
        h[2, 2] = -0.5                # one low sample: the quads around it dip to it (the lower fold)
        on = np.array([[[0.5, 0.05, 0.5], [1.5, 0.05, 0.5], [0.5, 0.05, 1.5]]])
        self.assertAlmostEqual(dd.instance_gap(on, 0.0, 0.0, 1.0, 1.0, h), 0.05)
        near_low = np.array([[[1.5, 0.05, 1.5], [1.8, 0.05, 1.5], [1.5, 0.05, 1.8]]])
        self.assertAlmostEqual(dd.instance_gap(near_low, 0.0, 0.0, 1.0, 1.0, h), 0.35)   # the centre (1.6, 1.6), lower fold
        bridge = on + np.array([0.0, 6.0, 0.0])
        self.assertGreater(dd.instance_gap(bridge, 0.0, 0.0, 1.0, 1.0, h), dd.GAP_MOST)
        off = on + np.array([10.0, 0.0, 0.0])
        self.assertTrue(math.isinf(dd.instance_gap(off, 0.0, 0.0, 1.0, 1.0, h)))
        self.assertEqual(dd.instance_gap(np.zeros((0, 3, 3)), 0.0, 0.0, 1.0, 1.0, h), 0.0)

    def test_hash_and_determinism(self) -> None:
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb):
            again = dd.build(NAME, self.read, dd.KIND_MOD, {})[0]
        self.assertEqual(again, self.data)
        bad = bytearray(self.data)
        bad[-1] ^= 1
        with self.assertRaises(ValueError):
            dd.unpack(bytes(bad))
        # the header is covered too: kind, flags, the dig rectangle, the section table (all but the hash)
        self.assertEqual(dd.file_hash(self.data), struct.unpack_from('<Q', self.data, dd.HASH_AT)[0])
        for at in (0x08, 0x0C, 0x18, 0x24, 0x28, 0x5C, 0x5F):
            bad = bytearray(self.data)
            bad[at] ^= 1
            with self.assertRaises(ValueError, msg=hex(at)):
                dd.unpack(bytes(bad))
        old = bytearray(self.data)   # a v2 file is refused whole (no reading it the old way)
        struct.pack_into('<I', old, 4, 2)
        with self.assertRaisesRegex(ValueError, 'not a DESTRUCT v3'):
            dd.unpack(bytes(old))

    def test_classify(self) -> None:
        self.assertEqual(dd.classify((220, 220, 220)), 3)
        self.assertEqual(dd.classify((90, 90, 90)), 2)
        self.assertEqual(dd.classify((150, 110, 60)), 1)
        self.assertEqual(dd.classify((80, 140, 60)), 1)
        self.assertEqual(dd.classify((60, 80, 160)), 2)

    def test_missing_fmb_refused(self) -> None:
        files = {k: v for k, v in self.files.items() if not k.endswith('.FMB')}
        with self.assertRaises(ValueError):
            dd.build(NAME, lambda n: files.get(n.upper()), dd.KIND_MOD, {})

    def test_install_remove(self) -> None:
        with tempfile.TemporaryDirectory() as game:
            os.makedirs(os.path.join(game, 'Mods', 'MAP'))
            for n, data in self.files.items():
                with open(os.path.join(game, 'Mods', 'MAP', n), 'wb') as f:
                    f.write(data)
            out = os.path.join(game, 'Mods', 'MAP', f'{NAME}.DESTRUCT')
            with mock.patch.object(dd, 'mdb_aabb', fake_aabb):
                written, skipped = dd.install(game, say=lambda s: None)
                self.assertEqual((len(written), skipped), (1, []))
                with open(out, 'rb') as f:
                    self.assertEqual(f.read(), self.data)
                self.assertEqual(dd.install(game, say=lambda s: None)[0], [])
            deleted, kept = dd.remove(game)
            self.assertEqual((len(deleted), kept), (1, []))
            self.assertFalse(os.path.exists(out))


import gamedir  # noqa: E402

GAME = gamedir.find()


@unittest.skipUnless(GAME, 'needs the game (Root.cpk / Chunk02.cpk, only read)')
class StockMaps(unittest.TestCase):
    def test_2015_hkp_maps_build(self) -> None:
        """IG_DESERT508 and NG_DLC_EDFROOM03 (Havok 2015.1 collision) build a DESTRUCT file; none is skipped."""
        files, reps, skipped = dd.build_all(GAME, ['IG_DESERT508', 'NG_DLC_EDFROOM03'], say=lambda s: None)
        self.assertEqual(skipped, [])
        self.assertIn('MAP/IG_DESERT508.DESTRUCT', files)
        self.assertEqual({r.name for r in reps}, {'IG_DESERT508', 'NG_DLC_EDFROOM03'})


if __name__ == '__main__':
    unittest.main()
