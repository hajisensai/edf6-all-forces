"""tools/make_destruct_data.py: a synthetic map made here (an FMB ground piece from pylib/fmb_build.py with two layers,
a two-slice BC1 colour array, a MAPB / MAPO with a building, a tree, a car, a flat ground tile, a far-only and an
out-of-area building) built into a DESTRUCT and read back: pieces / leaves / instances, colour hardness, overrides,
MAPINFO hardness, the no-dig rectangles and boundary ring, the file hash (every byte but its own), and install / remove through the ledger."""
from __future__ import annotations

import math
import os
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]

import numpy as np  # noqa: E402

import bigmap  # noqa: E402
import block_visibility  # noqa: E402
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
    def test_props_stand_on_only_touching_triangle(self) -> None:
        import dig_cover
        import map_underlay
        grid = (0., 0., 1., 1., 9, 9)
        heights = np.zeros((9, 9))
        pos = np.array([120., 20., -40.])
        rot = map_underlay._rotation((0, 90, 0))
        # A tree over the first triangle, a second on a bridge, a root exactly on a sample.
        roots = np.array([[1.75, .05, 2.25], [3.3, 6., 1.6], [8., .05, 8.]])
        # Both endpoints of the first rock's edge are far from ground, but the edge intersects it.
        edges = np.array([[[5.6, -1, 3.2], [5.6, 2, 3.2]], [[6.1, 4, 0.2], [6.3, 4.1, 0.5]]])
        world = roots @ rot.T + pos
        supports = dig_cover.Supports([(7, 3, world)], [(9, (1., 2., 3.), edges @ rot.T + pos)])
        props = dig_cover.prop_contacts(heights, grid, pos, rot, supports)
        cells = lambda q: {(k & 0xFFFF, k >> 16) for k in q.keys}  # noqa: E731
        # the tree on the bridge stands on nothing here; the rock's second edge floats
        self.assertEqual([(q.kind, q.record, q.ordinal) for q in props],
                         [(dig_cover.KIND_ROCK, 9, 0), (dig_cover.KIND_GROWN, 7, 3), (dig_cover.KIND_GROWN, 7, 5)])
        self.assertEqual(cells(props[0]), {(5, 3), (6, 3), (6, 4)})
        self.assertEqual(cells(props[1]), {(1, 2), (2, 2), (2, 3)})
        self.assertEqual(cells(props[2]), {(8, 8)})
        np.testing.assert_allclose(props[1].anchor, world[0])
        self.assertEqual(props[0].anchor, (1., 2., 3.))

    def test_grown_model_uses_its_jitter_and_world_height_after_cards(self) -> None:
        import fmex
        raw = bytearray(mapo(1))
        ent = bigmap.MapO(bytes(raw)).ent_off
        struct.pack_into('<i', raw, ent, len(raw) - ent)
        raw += struct.pack('<IIff', 2, 8, 11., 42.)
        ty = lambda k: fmex.PlantType(k, 'unused', '', (0.,)*4, (1.,)*3, (1.,)*3)
        group = fmex.Group('', 2., (3., 5.), [ty(0), ty(1)], np.array([[0, 255, 1]], np.uint8),
                           np.array([[0, 0, 2]], np.uint8))
        blob = bytearray(0x30 + 0x1000)
        struct.pack_into('<I', blob, 0x18, 0x30)
        struct.pack_into('<4f', blob, 0x50, 0., .25, .75, 1.)
        with mock.patch.object(fmex, 'read_table2', return_value=[group]):
            (roots,) = dd.plant_roots(blob, bigmap.MapO(bytes(raw)), 0, (10., 20., 30.), (0., 90., 0.))
        np.testing.assert_allclose(roots, [[16.5, 42., 22.5]])

    @classmethod
    def setUpClass(cls) -> None:
        cls.files = map_files()
        cls.read = staticmethod(lambda n: cls.files.get(n.upper()))
        # the fixture's models are AABB stand-ins, not MDBs: none is a model block (no mesh qualifies), in every test
        cls._no_blocks = mock.patch.object(dd, 'mdx_piece', lambda n, d: (None, {}))
        cls._no_blocks.start()
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb):
            cls.data, cls.rep = dd.build(NAME, cls.read, dd.KIND_MOD, {})
        cls.d = dd.unpack(cls.data)

    @classmethod
    def tearDownClass(cls) -> None:
        cls._no_blocks.stop()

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
        boxes = [[(1.0, 2.0, 3.0, 4.0), (-5.5, -6.5, 7.5, 8.5)],
                 [(0.0, 0.0, 1.0, 1.0), (2.0, 2.0, 3.0, 3.0), dd.EMPTY_BOX]]
        lists = [([0.05, 0.5], boxes[0]), ([0.0, 0.1, math.inf], boxes[1])]
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb), \
                mock.patch.object(dd, 'ground_gaps', lambda mad, terrain: {'tp_ground': lists}), \
                mock.patch.object(dd, 'ground_fields', lambda mad, terrain: {}), \
                mock.patch.object(dd, 'ground_covers', lambda mad, terrain, pieces, supports, props: {}):
            data, rep = dd.build(NAME, lambda n: files.get(n.upper()), dd.KIND_MOD, {})
        piece = dd.unpack(data)['pieces'][0]
        got = piece['gaps']
        self.assertEqual(rep.gap_lists, 2)
        self.assertEqual([len(g) for g in got], [2, 3])
        self.assertAlmostEqual(got[0][0], 0.05, places=6)
        self.assertTrue(math.isinf(got[1][2]))
        self.assertEqual(piece['gap_boxes'], boxes)            # v11: per instance its XZ box, after the list's gaps
        # the bytes: u32 lists; per list u32 n, n f32 gaps, 4n f32 boxes (min x, min z, max x, max z)
        secs = [struct.unpack_from('<2I', data, 0x28 + 8 * j) for j in range(dd.SECTIONS)]
        gn, go = secs[6]
        self.assertEqual(gn, 1 + (1 + 5 * 2) + (1 + 5 * 3))
        self.assertEqual(struct.unpack_from('<2I', data, go), (2, 2))
        self.assertEqual(struct.unpack_from('<2f4f', data, go + 8)[2:], (1.0, 2.0, 3.0, 4.0))
        self.assertNotEqual(data[0x10:0x18], self.data[0x10:0x18])   # the hash covers them
        bad = [([0.05, 0.5], boxes[0][:1])]
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb), \
                mock.patch.object(dd, 'ground_gaps', lambda mad, terrain: {'tp_ground': bad}), \
                mock.patch.object(dd, 'ground_fields', lambda mad, terrain: {}), \
                mock.patch.object(dd, 'ground_covers', lambda mad, terrain, pieces, supports, props: {}), \
                self.assertRaisesRegex(ValueError, '2 ground gaps, 1 boxes'):
            dd.build(NAME, lambda n: files.get(n.upper()), dd.KIND_MOD, {})

    def test_xz_box(self) -> None:
        """An instance's XZ box holds every vertex as f32 (rounded outwards); none for an empty instance; merged
        compounds of one count take the union."""
        tri = np.array([[[0.1, 9.0, -0.3], [2.0, -4.0, 0.7], [1.0, 0.0, 5.0 / 3.0]]])
        lo_x, lo_z, hi_x, hi_z = dd.xz_box(tri)
        self.assertTrue(lo_x <= 0.1 and lo_z <= -0.3 and hi_x >= 2.0 and hi_z >= 5.0 / 3.0)
        for v in (lo_x, lo_z, hi_x, hi_z):
            self.assertEqual(float(np.float32(v)), v)          # exact as f32
        self.assertLess(hi_z - 5.0 / 3.0, 1e-6)
        self.assertEqual(dd.xz_box(np.zeros((0, 3, 3))), dd.EMPTY_BOX)
        self.assertEqual(dd.box_union(dd.EMPTY_BOX, (1.0, 2.0, 3.0, 4.0)), (1.0, 2.0, 3.0, 4.0))
        self.assertEqual(dd.box_union((0.0, 3.0, 2.0, 4.0), (1.0, 2.0, 3.0, 3.5)), (0.0, 2.0, 3.0, 4.0))

    def test_covers_written(self) -> None:
        """What lies over a placement's ground (pylib/dig_cover) is written per instance, read back by unpack, and in the
        hash; ground_covers is asked about the placements dug (their model's only one)."""
        import dig_cover
        files = dict(self.files, **{f'{NAME}.MAD': b'mad'})
        rec = self.d['instances'][0]['record']
        asked = []

        def covers(mad, terrain, pieces, supports, props):  # noqa: ANN001, ANN202
            asked.append((mad, sorted(pieces), sorted(r[1] for r in terrain)))
            return {rec: dig_cover.Cover(4, 3, [(1, [5.7, 5.75]), (9, [30.0])])}
        field = {'tp_ground': (-1.5, -1.0, 1.0, 1.0, 4, 3)}
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb), \
                mock.patch.object(dd, 'ground_gaps', lambda mad, terrain: {}), \
                mock.patch.object(dd, 'ground_fields', lambda mad, terrain: field), \
                mock.patch.object(dd, 'ground_covers', covers):
            data, rep = dd.build(NAME, lambda n: files.get(n.upper()), dd.KIND_MOD, {})
        self.assertEqual(dd.unpack(data)['pieces'][0]['field'], (-1.5, -1.0, 1.0, 1.0, 4, 3))
        # a cover measured on another field than the piece's one is the installer's bug: refused, not written
        field = {'tp_ground': (-1.5, -1.0, 1.0, 1.0, 5, 3)}
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb), \
                mock.patch.object(dd, 'ground_gaps', lambda mad, terrain: {}), \
                mock.patch.object(dd, 'ground_fields', lambda mad, terrain: field), \
                mock.patch.object(dd, 'ground_covers', covers), \
                self.assertRaisesRegex(ValueError, 'cover'):
            dd.build(NAME, lambda n: files.get(n.upper()), dd.KIND_MOD, {})
        asked.clear()
        field = {'tp_ground': (-1.5, -1.0, 1.0, 1.0, 4, 3)}
        with mock.patch.object(dd, 'mdb_aabb', fake_aabb), \
                mock.patch.object(dd, 'ground_gaps', lambda mad, terrain: {}), \
                mock.patch.object(dd, 'ground_fields', lambda mad, terrain: field), \
                mock.patch.object(dd, 'ground_covers', covers):
            data, rep = dd.build(NAME, lambda n: files.get(n.upper()), dd.KIND_MOD, {})
        self.assertEqual(asked[0][0], b'mad')
        self.assertIn(rec, asked[0][1])
        self.assertIn(rec, asked[0][2])
        self.assertEqual((rep.covered, rep.covered_samples), (1, 3))
        got = dd.unpack(data)['instances']
        c = next(i['cover'] for i in got if i['record'] == rec)
        self.assertEqual((c['res_x'], c['res_z']), (4, 3))
        self.assertEqual([(a, len(v)) for a, v in c['runs']], [(1, 2), (9, 1)])
        self.assertAlmostEqual(c['runs'][0][1][0], 5.7, places=5)
        self.assertTrue(all(i['cover'] is None for i in got if i['record'] != rec))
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

    def test_destruct_memo_uses_worker_hash_and_changed_mod_bytes(self) -> None:
        import ledger
        import mapcache
        import make_map_underlay
        with tempfile.TemporaryDirectory() as tmp, mock.patch.dict(os.environ, {mapcache.ENV: tmp + '/memo'}):
            directory = Path(tmp, 'Mods/MAP')
            directory.mkdir(parents=True)
            mac = directory / 'Sample.mac'
            mac.write_bytes(b'map one')
            # An unrelated broken map does not make this single-map worker parse every MAPINFO again.
            (directory / 'OTHER.MAC').write_bytes(b'other')
            (directory / 'OTHER.MAPINFO.JSON').write_bytes(b'invalid')
            def build_one(_name, read, *_args):  # noqa: ANN001,ANN202
                return read('SAMPLE.MAC') + (read('EXTRA.FMB') or b'')
            with mock.patch.object(dd, '_build_one', side_effect=build_one) as build:
                self.assertEqual(dd.job(tmp, 'SAMPLE'), (b'map one', False))
                mods = str(directory.parent)
                ledger.disk_sha(mods, str(mac))
                known = ledger.measured(mods, [str(mac)])
                with mock.patch.object(ledger, '_DISK_SHA', {}), mock.patch.object(ledger, 'sha256_file', side_effect=AssertionError):
                    self.assertEqual(make_map_underlay._destruct_job(tmp, 'SAMPLE', known)[2:], (b'map one', True))
                mac.write_bytes(b'changed content')
                self.assertEqual(dd.job(tmp, 'SAMPLE'), (b'changed content', False))
                (directory / 'EXTRA.FMB').write_bytes(b'new')
                self.assertEqual(dd.job(tmp, 'SAMPLE'), (b'changed contentnew', False))
                self.assertEqual(build.call_count, 3)

    def test_instance_gap(self) -> None:
        import numpy as np
        import map_underlay
        self.assertEqual(dd.GAP_MOST, map_underlay.GAP_MOST)      # one limit: the runtime's kGapMost
        src = (ROOT / 'src' / 'terrain_destruct_logic.h').read_text(encoding='utf-8')
        self.assertEqual(float(re.search(r'kGapMost\s*=\s*([.\d]+)f', src)[1]), dd.GAP_MOST)
        self.assertEqual(dd.PROPS, map_underlay.PROP_TYPES)
        h = np.zeros((5, 5))          # field at 0 over x, z in [0, 4] (spacing 1, origin 0)
        h[2, 2] = -0.5                # one low sample: the quads around it dip to it (the lower fold)
        on = np.array([[[0.5, 0.05, 0.5], [1.5, 0.05, 0.5], [0.5, 0.05, 1.5]]])
        self.assertAlmostEqual(map_underlay.instance_gap(on, 0.0, 0.0, 1.0, 1.0, h), 0.05)
        near_low = np.array([[[1.5, 0.05, 1.5], [1.8, 0.05, 1.5], [1.5, 0.05, 1.8]]])
        self.assertAlmostEqual(map_underlay.instance_gap(near_low, 0.0, 0.0, 1.0, 1.0, h), 0.35)   # the centre (1.6, 1.6), lower fold
        bridge = on + np.array([0.0, 6.0, 0.0])
        self.assertGreater(map_underlay.instance_gap(bridge, 0.0, 0.0, 1.0, 1.0, h), dd.GAP_MOST)
        off = on + np.array([10.0, 0.0, 0.0])
        self.assertTrue(math.isinf(map_underlay.instance_gap(off, 0.0, 0.0, 1.0, 1.0, h)))
        self.assertEqual(map_underlay.instance_gap(np.zeros((0, 3, 3)), 0.0, 0.0, 1.0, 1.0, h), 0.0)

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
        for at in (0x08, 0x0C, 0x18, 0x24, 0x28, 0x5C, 0x5F, 0x60, 0x67, 0x68, 0x6F, 0x70, 0x77, 0x78, 0x7F):
            bad = bytearray(self.data)
            bad[at] ^= 1
            with self.assertRaises(ValueError, msg=hex(at)):
                dd.unpack(bytes(bad))
        old = bytearray(self.data)   # an older file is refused whole (no reading it the old way)
        struct.pack_into('<I', old, 4, 6)
        with self.assertRaisesRegex(ValueError, 'not a DESTRUCT v13'):
            dd.unpack(bytes(old))

    def test_v13_layout_of_an_fmb_map(self) -> None:
        """v13: header 0x80 (11 terrain sections incl. props and prop keys, +0x0C building-tail pointer), piece 0x50, mesh 0x60,
        instance 0x40 ending in its cover word; an FMB-only map has no meshes, a map without MAD no covers, props and no field."""
        self.assertEqual((dd.VERSION, dd.HEADER, dd.PIECE.size, dd.MESH.size, dd.LEAF.size, dd.INST.size),
                         (13, 0x80, 0x50, 0x60, 0x20, 0x40))
        self.assertEqual(0x28 + 8 * dd.SECTIONS, dd.HEADER)
        self.assertEqual(struct.unpack_from('<I', self.data, 4)[0], 13)
        self.assertIsNone(self.d['pieces'][0]['field'])
        secs = [struct.unpack_from('<2I', self.data, 0x28 + 8 * j) for j in range(dd.SECTIONS)]
        self.assertEqual((secs[7][0], secs[8][0], secs[9][0], secs[10][0]), (0, 0, 0, 0))
        self.assertTrue(all(o >= 0x80 for _n, o in secs))
        self.assertTrue(all(i['cover'] is None for i in self.d['instances']))
        p = self.d['pieces'][0]
        self.assertEqual((p['kind'], p['flags']), (dd.PIECE_FMB, 0))
        self.assertEqual(self.d['meshes'], [])
        import map_underlay
        self.assertEqual(dd.AREA_MIN, map_underlay.AREA_MIN)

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


# ------------------------------------------------------------------------------------------------ mdx model blocks

def _bone(index: int, parent: int, local: list[float]) -> mdb.Bone:
    return mdb.Bone(index, parent, -1, -1 if index == 1 else 1, index, 0, 1, 0, 0, 0, 0, local, mdb.ident(),
                    [0., 0., 0., 1.], [0., 0., 0., 1.])


def _mesh(flags: bytes, pos: np.ndarray, fmt: int, idx: list[int], extra: int = 0) -> mdb.Mesh:
    """A mesh whose vertex is [position | extra bytes of padding]."""
    if fmt == 7:
        raw = np.concatenate([pos.astype('<f2'), np.ones((len(pos), 4 - pos.shape[1]), '<f2')], axis=1)
    else:
        raw = pos.astype('<f4')
    stride = raw.itemsize * raw.shape[1] + extra
    vd = np.zeros((len(pos), stride), np.uint8)
    if len(pos):
        vd[:, :raw.itemsize * raw.shape[1]] = raw.view(np.uint8).reshape(len(pos), -1)
    return mdb.Mesh(flags, 0, 0, stride, [mdb.VElem(fmt, 0, 0, 'POSITION')], 0, vd.tobytes(),
                    np.array(idx, '<u2').tobytes())


# local -> model of bone 1: rows (0,0,1) (0,1,0) (-1,0,0), translation (10, 2, 5): (1,2,3) -> (7, 4, 6)
BONE1 = [0., 0., 1., 0., 0., 1., 0., 0., -1., 0., 0., 0., 10., 2., 5., 1.]
BIG = np.array([[0, 0, 0], [100, 0, 0], [0, 3, 100], [100, 0, 100]], float)     # 100 x 100 m ground
HALF = np.array([[0.1, 0.2, 0.3], [1.5, -2.25, 3.0], [0.0, 0.0, 0.0]])
ROOT_TRI = np.array([[0, 0, 0], [1, 0, 0], [0, 0, 1]], float)


def block_mdb(too_big: bool = False) -> bytes:
    """Object 0 on bone 1: a float3 list mesh (the ground), a half4 skinned strip, a float4 mesh (left out), an empty one,
    and with `too_big` one over 65535 vertices; object 1 on the root bone: a float3 list."""
    names = ['root', 'child', 'o0', 'o1']
    bones = [_bone(0, -1, mdb.ident()), _bone(1, 0, BONE1)]
    m = [_mesh(bytes([0, 0, 0, 0]), BIG, 4, [0, 1, 2, 1, 3, 2]),
         _mesh(bytes([1, 1, 1, 0]), HALF, 7, [0, 1, 2, 2]),
         _mesh(bytes([0, 0, 0, 0]), np.zeros((3, 4)), 1, [0, 1, 2]),
         _mesh(bytes([0, 0, 0, 0]), np.zeros((0, 3)), 4, [])]
    if too_big:
        m.append(_mesh(bytes([0, 0, 0, 0]), np.zeros((65536, 3)), 4, [0, 1, 2]))
    root = _mesh(bytes([0, 0, 0, 0]), ROOT_TRI, 4, [0, 1, 2])
    return mdb.mdb_write(mdb.Mdb(0x20, names, bones, [mdb.Object(2, 1, m), mdb.Object(3, 0, [root])], [], []))


class MdxBlocks(unittest.TestCase):
    def test_mixed_street_and_park(self) -> None:
        md = mdb.mdb_read(block_mdb())
        for i, name in enumerate(('FLDP_syadou', 'tuti1', 'floor')):
            md.materials.append(mdb.Material(i, 0, 0, len(md.names), 'ground', [], [], 3))
            md.names.append(name)
        md.objects[0].meshes[1].material = 1
        md.objects[1].meshes[0].material = 2
        md.textures.append(mdb.Texture(0, 'surface', 'nw_fld_SyadouAsphaltDF03_NT.dds', 0))
        md.materials[2].textures.append(mdb.MatTex(0, 'albedo', (0,) * 5))
        piece, _ = dd.mdx_piece('park', mdb.mdb_write(md))
        self.assertEqual([h for _, h, _ in piece.hard], [3, 1, 3])

    def test_meshes_matrix_and_bounds(self) -> None:
        meshes, left, box = dd.mdx_meshes(mdb.mdb_read(block_mdb(too_big=True)))
        self.assertEqual([(m.object, m.mesh, m.verts, m.indices, m.topology) for m in meshes],
                         [(0, 0, 4, 6, dd.TOPO_LIST), (0, 1, 3, 4, dd.TOPO_STRIP), (1, 0, 3, 3, dd.TOPO_LIST)])
        self.assertEqual(left, {'position format 1': 1, 'empty': 1, 'too many vertices': 1})
        a = meshes[0]
        self.assertEqual((a.stride, a.lo, a.hi), (12, (0.0, 0.0, 0.0), (100.0, 3.0, 100.0)))
        self.assertEqual(a.m, tuple(BONE1[0:3] + BONE1[4:7] + BONE1[8:11] + BONE1[12:15]))
        # model = lx*m[0..2] + ly*m[3..5] + lz*m[6..8] + m[9..11]
        m = np.array(a.m).reshape(4, 3)
        np.testing.assert_allclose(np.array([1.0, 2.0, 3.0]) @ m[:3] + m[3], [7.0, 4.0, 6.0])
        # the half4 mesh: stride 8, positions decoded exactly (float16 values), the w half dropped, same bone matrix
        h = meshes[1]
        self.assertEqual(h.stride, 8)
        self.assertEqual(h.lo, (0.0, -2.25, 0.0))
        self.assertEqual(h.hi, (1.5, float(np.float16(0.2)), 3.0))
        self.assertNotEqual(h.hi[1], 0.2)                    # float16(0.2), not 0.2
        # the root-bone object keeps the identity matrix
        self.assertEqual(meshes[2].m, (1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0))
        # the AABB of every vertex in model space: BIG and the half mesh through bone 1, the root mesh as it is
        pts = []
        for me, p in ((0, BIG), (1, HALF.astype('<f2').astype(float))):
            mm = np.array(meshes[me].m).reshape(4, 3)
            pts.append(p @ mm[:3] + mm[3])
        pts.append(ROOT_TRI)
        allp = np.concatenate(pts)
        np.testing.assert_allclose(box[0], allp.min(axis=0), atol=1e-5)
        np.testing.assert_allclose(box[1], allp.max(axis=0), atol=1e-5)

    def test_strip_decided_by_flags0(self) -> None:
        for flag0, want in ((0, dd.TOPO_LIST), (1, dd.TOPO_STRIP), (2, dd.TOPO_STRIP)):
            md = mdb.mdb_read(mdb.mdb_write(mdb.Mdb(0x20, ['root', 'o'], [_bone(0, -1, mdb.ident())],
                                                    [mdb.Object(1, 0, [_mesh(bytes([flag0, 0, 0, 0]), BIG, 4, [0, 1, 2, 3])])],
                                                    [], [])))
            self.assertEqual(dd.mdx_meshes(md)[0][0].topology, want)

    @staticmethod
    def _map(twice: bool = False) -> dict[str, bytes]:
        defs = [(3, 'blk.mdx'), (3, 'tile.mdx'), (3, 'tiny.mdx'), (3, 'far.mdx'), (1, 'house.mdx')]
        recs = [(0, (0, 0, 0), (0, 0, 0), 0), (1, (200, 0, 0), (0, 0, 0), 0), (1 if twice else 2, (400, 0, 0), (0, 90, 0), 0),
                (2, (0, 0, 300), (0, 0, 0), 0), (3, (0, 0, 600), (0, 0, 0), 0), (4, (0, 0, 100), (0, 0, 0), 0)]
        mac = bigmap.Marc(1, [('map.mapb', mapb(defs, recs)), ('map.mapo', mapo(len(recs)))]).build()
        tiny = mdb.mdb_write(mdb.Mdb(0x20, ['root', 'o'], [_bone(0, -1, mdb.ident())], [
            mdb.Object(1, 0, [_mesh(bytes(4), np.array([[0, 0, 0], [10, 0, 0], [0, 0, 10]], float), 4, [0, 1, 2])])], [], []))
        rab = mdb.rab_write(mdb.Rab(0x100, ['MODEL', 'TEXTURE'], [
            mdb.RabFile('blk.mdb', 0, 0, block_mdb(too_big=True)), mdb.RabFile('tile.mdb', 0, 0, block_mdb()),
            mdb.RabFile('tiny.mdb', 0, 0, tiny), mdb.RabFile('house.mdb', 0, 0, b'HOUSE')]))
        return {'CITY.MAC': mac, 'CITY.RAB': rab, 'CITY.MAD': b'mad'}

    def test_city_map_builds_model_blocks(self) -> None:
        files = self._map()
        read = lambda n: files.get(n.upper())  # noqa: E731
        lists = [0.02, 0.10, 0.4]
        boxes = [(0.0, 0.0, 1.0, 1.0), (1.0, 0.0, 2.0, 1.0), (0.0, 1.0, 2.0, 2.5)]
        ok = {'blk': '', 'tile': '', 'tiny': ''}
        with mock.patch.object(dd, 'mad_dig_models', lambda mad, models: {m: v for m, v in ok.items() if m in models}), \
                mock.patch.object(dd, 'mdb_aabb', fake_aabb), \
                mock.patch.object(dd, 'ground_gaps', lambda mad, terrain: {'blk': [(lists, boxes)]} if 'blk' in terrain else {}), \
                mock.patch.object(dd, 'ground_fields', lambda mad, terrain: {}), \
                mock.patch.object(dd, 'ground_covers', lambda mad, terrain, pieces, supports, props: {}):
            data, rep = dd.build('CITY', read, dd.KIND_STOCK, {})
            again = dd.build('CITY', read, dd.KIND_STOCK, {})[0]
        self.assertEqual(data, again)
        d = dd.unpack(data)
        # blk and tile (each placed once) are written; tiny is under AREA_MIN; far.mdx has no MDB in the RAB (noted)
        self.assertEqual([p['name'] for p in d['pieces']], ['blk', 'tile'])
        self.assertEqual((rep.pieces, rep.instances, rep.mdx_blocks, rep.mdx_meshes), (2, 2, 2, 6))
        self.assertTrue(any('far.mdb is missing' in n for n in rep.notes))
        self.assertEqual(rep.mdx_left, {'position format 1': 2, 'empty': 2, 'too many vertices': 1})
        blk, tile = d['pieces']
        self.assertEqual((blk['kind'], blk['flags'], blk['leaf_count'], blk['first_leaf']), (dd.PIECE_MDX, 0, 3, 0))
        self.assertEqual((tile['kind'], tile['first_leaf'], tile['leaf_count']), (dd.PIECE_MDX, 3, 3))
        self.assertEqual(d['leaves'], [])
        self.assertEqual(len(d['meshes']), 6)
        self.assertEqual([(m['object'], m['mesh'], m['topology']) for m in d['meshes'][:3]],
                         [(0, 0, dd.TOPO_LIST), (0, 1, dd.TOPO_STRIP), (1, 0, dd.TOPO_LIST)])
        self.assertEqual(d['meshes'][0]['m'][9:12], (10.0, 2.0, 5.0))
        # hardness: one unclassified record per accepted mesh, source SRC_MODEL
        self.assertEqual(blk['hard_count'], 3)
        self.assertEqual((tile['hard_first'], tile['hard_count']), (3, 3))
        self.assertEqual(d['hardness'], [{'slice': 0xFFFF, 'hardness': 2, 'source': dd.SRC_MODEL}] * 6)
        # gaps: the compound's instance gaps ride along as for an FMB piece
        self.assertEqual([[round(g, 5) for g in lst] for lst in blk['gaps']], [lists])
        self.assertEqual(blk['gap_boxes'], [boxes])
        self.assertEqual(tile['gaps'], [])
        # the dig rectangle is the model blocks' world AABBs less the ring
        w = [(i['min'], i['max']) for i in d['instances']]
        x0, x1 = min(a[0] for a, _ in w), max(b[0] for _, b in w)
        z0, z1 = min(a[2] for a, _ in w), max(b[2] for _, b in w)
        self.assertEqual(d['rect'], (x0 + dd.RING, z0 + dd.RING, x1 - dd.RING, z1 - dd.RING))
        # the model blocks are no hard footprints; the house is
        self.assertEqual([b['record'] for b in d['boxes']], [5])
        self.assertTrue(all(struct.unpack_from('<2I', data, 0x28 + 8 * j)[1] >= dd.HEADER for j in range(dd.SECTIONS)))

    def test_blocks_not_dug_say_why(self) -> None:
        """Placed twice, not retiled, no field, no ground body, older Havok: no piece, each counted under its reason (its
        blocks listed); a block without a ground body is that, however often it is placed (far scenery)."""
        files = self._map(twice=True)
        read = lambda n: files.get(n.upper())  # noqa: E731
        asked: list[set] = []

        def state(mad, models):  # noqa: ANN001, ANN202
            asked.append(set(models))
            return {'blk': 'not retiled', 'tile': ''}
        with mock.patch.object(dd, 'mad_dig_models', state), mock.patch.object(dd, 'mdb_aabb', fake_aabb):
            data, rep = dd.build('CITY', read, dd.KIND_STOCK, {})
        self.assertEqual(rep.pieces, 0)
        self.assertEqual(rep.mdx_why, {'placed several times': 1, 'not retiled': 1})
        self.assertEqual(rep.mdx_why_models, {'placed several times': ['tile'], 'not retiled': ['blk']})
        self.assertEqual(rep.mdx_dropped, 2)
        self.assertEqual(len(asked), 1)                             # asked once, about every block
        self.assertLessEqual({'tile', 'blk'}, asked[0])
        self.assertEqual(dd.unpack(data)['rect'], (0.0, 0.0, 0.0, 0.0))
        with mock.patch.object(dd, 'mad_dig_models', lambda mad, models: {'blk': 'no field', 'tile': 'not retiled'}), \
                mock.patch.object(dd, 'mdb_aabb', fake_aabb):
            rep = dd.build('CITY', read, dd.KIND_STOCK, {})[1]
        self.assertEqual(rep.mdx_why, {'placed several times': 1, 'no field': 1})
        with mock.patch.object(dd, 'mad_dig_models', lambda mad, models: {}), mock.patch.object(dd, 'mdb_aabb', fake_aabb):
            rep = dd.build('CITY', read, dd.KIND_STOCK, {})[1]
        self.assertEqual(rep.mdx_why, {'no collision body': 2})
        with mock.patch.object(dd, 'mad_dig_models', lambda mad, models: {m: 'older Havok' for m in models}), \
                mock.patch.object(dd, 'mdb_aabb', fake_aabb):
            rep = dd.build('CITY', read, dd.KIND_STOCK, {})[1]
        self.assertEqual(rep.mdx_why, {'older Havok': 2})
        # a block that draws nothing (block_visibility: an invisible wall) is that first, whatever its bodies say
        with mock.patch.object(dd, 'mad_dig_models', lambda mad, models: {'blk': '', 'tile': ''}), \
                mock.patch.object(dd, 'mdb_aabb', fake_aabb), \
                mock.patch.object(block_visibility, 'invisible', lambda rab, models: set(models) & {'blk'}):
            rep = dd.build('CITY', read, dd.KIND_STOCK, {})[1]
        self.assertEqual(rep.mdx_why_models, {block_visibility.REASON: ['blk'], 'placed several times': ['tile']})

    def test_mad_dig_models_reads_retiled_state(self) -> None:
        """mad_dig_models: a compound tiled in cells with a field body is dug; a mesh body is not retiled; no field."""
        import map_retile
        import map_underlay
        import hkcms
        import hktag
        mad = bigmap.Marc(1, [('collision.hkt', bytes(4) + b'TAG0' + bytes(8))]).build()
        f = map_underlay.TAG + '0'
        names = {'a.n': 1, 'a.n' + f: 2, 'b.n': 3, 'b.n' + f: 4, 'c.n': 5, 'd.n': 6, 'd.n' + f: 7}
        st = lambda kind, tiled: map_retile.BodyStat('x', kind, tiled=tiled)  # noqa: E731
        stats = {'a.n': st('compound', True), 'b.n': st('mesh', False), 'c.n': st('compound', True),
                 'd.n': st('compound', False)}
        with mock.patch.object(hktag, 'havok_format', lambda hkt: '2020'),                 mock.patch.object(hktag, 'Tag', lambda hkt: object()), mock.patch.object(hkcms, 'bodies', lambda t: names), \
                mock.patch.object(map_retile, 'body_stats',
                                  lambda hkt, models: {k: v for k, v in stats.items() if k.split('.')[0] in models}):
            got = dd.mad_dig_models(mad, {'a', 'b', 'c', 'd', 'e'})
        self.assertEqual(got, {'a': '', 'b': 'not retiled', 'c': 'no field', 'd': 'not retiled'})
        self.assertEqual(dd.mad_dig_models(None, {'a'}), {})
        old = bigmap.Marc(1, [('collision.hkt', bytes(4) + b'TAG1' + bytes(64))]).build()
        self.assertEqual(dd.mad_dig_models(old, {'a', 'b'}), {'a': 'older Havok', 'b': 'older Havok'})

    def test_older_havok_collision_has_no_bodies(self) -> None:
        """EDF4.1's 2014 / EDF5's 2015 hkt (no TAG0 header) have no hknp bodies: no model blocks, no parse."""
        for head in (bytes([0x57, 0xE0, 0xE0, 0x57, 0x10, 0xC0, 0xC0, 0x10]), bytes(4) + b'TAG1'):
            mad = bigmap.Marc(1, [('collision.hkt', head + bytes(64))]).build()
            self.assertEqual(dd.mad_body_models(mad), set())
        self.assertEqual(dd.mad_body_models(None), set())

    def test_dig_coverage_alignment_of_a_correct_and_a_shifted_matrix(self) -> None:
        import dig_coverage as dc
        md = mdb.mdb_read(block_mdb())
        meshes, _l, _b = dd.mdx_meshes(md)
        tris = dc.mesh_triangles(md, meshes[:1])
        self.assertEqual(tris.shape, (2, 3, 3))
        # BIG through BONE1: (lx, ly, lz) -> (10 - lz, ly + 2, lx + 5); the vertices land at y = 2 or 5
        v = tris.reshape(-1, 3)
        h = dc.height_at(tris, v[:, [0, 2]], v[:, 1])
        np.testing.assert_allclose(h, v[:, 1], atol=1e-4)
        h = dc.height_at(tris, np.array([[-40.0, 30.0]]), np.array([3.0]))
        self.assertTrue(2.0 <= h[0] <= 5.0)
        # a shifted copy of the surface (a wrong matrix) is a metre off at every point
        np.testing.assert_allclose(dc.height_at(tris + [0, 1.0, 0], v[:, [0, 2]], v[:, 1]) - v[:, 1], 1.0, atol=1e-4)
        self.assertTrue(np.isnan(dc.height_at(tris, np.array([[500.0, 500.0]]), np.array([0.0]))).all())

    def test_no_collision_body_drops_blocks(self) -> None:
        """No hknp collision body of that name = distant scenery (or no MAD): no model block."""
        files = self._map()
        with mock.patch.object(dd, 'mad_dig_models', lambda mad, models: {}), mock.patch.object(dd, 'mdb_aabb', fake_aabb):
            data, rep = dd.build('CITY', lambda n: files.get(n.upper()), dd.KIND_STOCK, {})
        self.assertEqual((rep.pieces, rep.mdx_dropped), (0, 2))
        self.assertEqual(dd.unpack(data)['rect'], (0.0, 0.0, 0.0, 0.0))


class DigCover(unittest.TestCase):
    """Cover from fixed streets and diggable terrain, on hand-made geometry."""

    @staticmethod
    def quad(x0: float, x1: float, z0: float, z1: float, y: float) -> np.ndarray:
        a, b, c, d = (x0, y, z0), (x1, y, z0), (x1, y, z1), (x0, y, z1)
        return np.array([[a, b, c], [a, c, d]], dtype=np.float64)

    def test_ceilings_and_runs(self) -> None:
        import dig_cover
        grid = (0.0, 0.0, 1.0, 1.0, 6, 3)                   # x 0..5, z 0..2
        own = [self.quad(0, 4, 0, 2, 0.0)]                  # the piece: x 0..4 at y 0 (x 5: none)
        street = self.quad(1, 2, 0, 2, 5.7)                 # 5.7 m over: covers x 1..2
        near_ = self.quad(3, 3.5, 0, 2, 0.6)                # within the 1 m fixed-ground tolerance
        over5 = self.quad(4.5, 5.5, 0, 2, 9.0)              # over x 5, where the piece has no surface
        bridge = self.quad(1.5, 2.5, 0, 0.5, 30.0)          # higher than the street: the lowest ground counts
        fixed = dig_cover.FIXED_COVER_GAP
        movable = dig_cover.MAX_DIG_DEPTH
        top, ceil = dig_cover.ceilings(own, [(street, fixed), (near_, fixed), (over5, fixed), (bridge, movable)], grid)
        self.assertTrue(np.isneginf(top[5, 0]) and np.isinf(ceil[5, 0]))
        self.assertAlmostEqual(ceil[1, 0], 5.7)
        self.assertAlmostEqual(ceil[2, 1], 5.7)
        self.assertTrue(np.isinf(ceil[3, 1]))               # 0.6 m over: open
        self.assertTrue(np.isinf(ceil[0, 0]))
        runs = dig_cover.runs_of(ceil)
        self.assertEqual([(a, len(c)) for a, c in runs], [(1, 2), (7, 2), (13, 2)])
        c = dig_cover.Cover(6, 3, runs)
        self.assertEqual(c.samples, 6)
        # the run time's test: a blast whose sphere top is over the street's ceiling is refused there
        self.assertTrue(dig_cover.covered(c, 1, 0, 8.0))
        self.assertFalse(dig_cover.covered(c, 1, 0, 5.0))  # a small blast under the street's ceiling: dug
        self.assertFalse(dig_cover.covered(c, 0, 0, 8.0))  # open ground
        self.assertFalse(dig_cover.covered(c, 9, 0, 8.0))  # outside the grid
        self.assertFalse(dig_cover.covered(None, 1, 0, 8.0))

    def test_diggable_cover_can_reach_the_lower_ground(self) -> None:
        import dig_cover
        limit = dig_cover.MAX_DIG_DEPTH
        grid = (0., 0., 1., 1., 4, 2)
        own = [self.quad(0, 3, 0, 1, 0.)]
        middle = self.quad(0, 1, 0, 1, 5.7)
        at_limit = self.quad(2, 2.5, 0, 1, limit)
        high = self.quad(0, 3, 0, 1, limit + 0.5)
        _, ceil = dig_cover.ceilings(own, [(middle, limit), (at_limit, limit), (high, limit)], grid)
        np.testing.assert_array_equal(ceil, np.full((4, 2), limit + 0.5))

    def test_underlay_encodes_the_full_voxel_range(self) -> None:
        import dig_cover
        import hkheightfield
        import map_underlay
        src = (ROOT / 'src' / 'terrain_destruct_logic.h').read_text(encoding='utf-8')
        layers = int(re.search(r'kVoxelLayers\s*=\s*(\d+)', src)[1])
        height = float(re.search(r'kVoxelHeight\s*=\s*([.\d]+)', src)[1])
        self.assertEqual(layers * height, dig_cover.MAX_DIG_DEPTH)
        self.assertIn(f'kVersion={dd.VERSION};', src)
        heights = np.array([[-7., 3.], [21., 5.]])
        field = map_underlay.settle(heights, np.ones((1, 1), dtype=bool), 1.0)
        field.h = field.h - layers * height
        storage, scale, _ = hkheightfield.quantise(field)
        self.assertTrue((storage > 0).all(), 'the deepest voxel must fit above the collision floor')
        np.testing.assert_allclose(hkheightfield.stored(field), heights - layers * height, atol=1.1 * scale, rtol=0)


def building_models(graph: bytes) -> tuple[list[tuple], list[tuple[list[tuple], list[tuple]]]]:
    """A DSTR building tail read back: its (record, template) pairs and each template's parts and contacts."""
    nr, nm = struct.unpack_from('<II', graph)
    offset = 8 + nr * 32
    records = [r[:2] for r in struct.iter_unpack('<II6f', graph[8:offset])]
    models = []
    for _ in range(nm):
        nparts, nlinks, npoints, nanchors = struct.unpack_from('<IIII', graph, offset)
        offset += 16
        parts = [struct.unpack_from('<10fI', graph, offset + 44 * k) for k in range(nparts)]
        offset += 44 * nparts
        links = [struct.unpack_from('<II3fIIIf', graph, offset + 36 * k) for k in range(nlinks)]
        offset += 36 * nlinks + 8 * npoints + 16 * nanchors
        models.append((parts, links))
    if offset != len(graph):
        raise ValueError('a building tail with bytes left over')
    return records, models


class BuildingContacts(unittest.TestCase):
    """pylib/building_geometry.py's DSTR v10 contact kinds, on voxels and surface samples made here."""

    @staticmethod
    def keys(cells: list[tuple[int, int, int]]) -> np.ndarray:
        import building_geometry
        return np.sort(building_geometry._keys(np.asarray(cells)))

    def test_column_bottoms_bear_on_the_part_below(self) -> None:
        import building_geometry as bg
        wall = self.keys([(0, y, z) for y in range(4) for z in range(3)])
        slab = [(x, 4, z) for x in range(-2, 3) for z in range(3)]          # one layer: every voxel a column bottom
        self.assertEqual(bg.bears(wall, self.keys(slab)), 3)               # the three columns over the wall
        self.assertEqual(bg.bears(wall, self.keys([(x, 3, z) for x in range(-2, 3) for z in range(3)])), 3)
        self.assertEqual(bg.bears(self.keys(slab), self.keys([(0, 0, z) for z in range(3)])), 0)
        # A door sunk 13 cm into a balcony deck whose top lies just above a voxel boundary begins one voxel under it.
        door = self.keys([(0, 3, 1)])                                       # its column bottom
        self.assertEqual(bg.bears(self.keys([(x, 4, z) for x in range(-2, 3) for z in range(3)]), door), 1)
        self.assertEqual(bg.bears(self.keys([(x, 5, z) for x in range(-2, 3) for z in range(3)]), door), 0)
        self.assertEqual(bg.bearing_kind(3, 0, 0., 4., 1.), bg.A_CARRIES_B)
        self.assertEqual(bg.bearing_kind(0, 3, 4., 0., 1.), bg.B_CARRIES_A)
        # A part beginning higher never carries one beginning lower: touching it from below (a column bottom of the
        # lower part resting on it), it hangs under the lower part, as an insulator under a pole's arm.
        self.assertEqual(bg.bearing_kind(3, 0, 4., 0., 1.), bg.B_CARRIES_A)
        self.assertEqual(bg.bearing_kind(0, 3, 0., 4., 1.), bg.A_CARRIES_B)
        self.assertEqual(bg.bearing_kind(0, 0, 0., 4., 1.), bg.SIDE)

    def test_parts_beginning_at_one_level_compare_their_surfaces(self) -> None:
        """A tank sunk 6 cm into a roof deck begins lower than the roof, yet the roof carries it."""
        import building_geometry as bg
        grid = np.arange(0, 4, .25)
        roof = np.array([(x, .06, z) for x in grid for z in grid])
        tank = np.array([(x, y, z) for x in grid[4:8] for z in grid[4:8] for y in (0., .5, 1.)])
        self.assertEqual((bg.stacked(roof, tank, 1., 2.), bg.stacked(tank, roof, 1., 2.)), (1, 0))
        self.assertEqual(bg.bearing_kind(1, 0, .06, 0., 1.), bg.A_CARRIES_B)
        # Two walls side by side in one column: neither surface lies on the other.
        wall = np.array([(.9, y, z) for y in np.arange(0, 3, .25) for z in (0., .5)])
        other = wall + (.05, 0., 0.)
        self.assertEqual((bg.stacked(wall, other, 1., 2.), bg.stacked(other, wall, 1., 2.)), (0, 0))
        self.assertEqual(bg.bearing_kind(0, 0, 0., 0., 1.), bg.SIDE)
        # A deck whose girders begin 15 cm under a panel laid between them on their bottom flanges, its slab 60 cm
        # over the panel: the panel rests on the flanges, and the slab far over it does not rest on the panel.
        girders = [(x, y, z) for x in (0., 3.) for z in grid for y in np.arange(0, 1.01, .125)]
        slab = [(x, 1.6, z) for x in np.arange(0, 3.01, .25) for z in grid]
        deck = np.array(girders + slab)
        panel = np.array([(x, y, z) for x in np.arange(.1, 2.91, .2) for z in grid for y in (.15, .4)])
        self.assertEqual((bg.stacked(deck, panel, 1., 2.), bg.stacked(panel, deck, 1., 2.)), (4, 0))  # x = 0 girder

    def test_a_part_enclosed_in_another_rides_on_it(self) -> None:
        """A dummy floating in a house's attic touches nothing; the house around it carries it."""
        import building_geometry as bg
        grid = np.arange(0, 6.01, .25)
        shell = np.array([(x, y, z) for x in grid for z in grid for y in (0., 6.)]
                         + [(x, y, z) for y in grid for t in grid for x, z in ((0., t), (6., t), (t, 0.), (t, 6.))])
        dummy = np.array([(x, y, z) for x in (2.8, 3.2) for y in (3.1, 3.5) for z in (2.8, 3.2)])
        porch = shell + (7., 0., 0.)
        clouds = [shell, porch, dummy]
        low = np.array([c.min(axis=0) for c in clouds])
        high = np.array([c.max(axis=0) for c in clouds])
        self.assertEqual(bg.enclosures(low, high, [True, True, True], {0, 1}, clouds, 1.), [(2, 0)])
        self.assertEqual(bg.enclosures(low, high, [True, True, True], {0, 1, 2}, clouds, 1.), [])
        self.assertEqual(bg.enclosures(low, high, [False, True, True], {1}, clouds, 1.), [])

    def test_every_solid_part_needs_a_bearing_path(self) -> None:
        import building_geometry as bg
        solid, grounded = [True, True, True, False], [True, False, False, False]
        def links(middle: int) -> list[tuple]:
            return [(0, 1, 0., 0., 0., 0, 4, bg.A_CARRIES_B, 4.), (1, 2, 0., 0., 0., 4, 4, middle, 4.),
                    (2, 3, 0., 0., 0., 8, 4, bg.A_CARRIES_B, 1.)]
        self.assertEqual(bg.unsupported(4, solid, grounded, links(bg.SIDE)), [2])
        self.assertEqual(bg.unsupported(4, solid, grounded, links(bg.B_CARRIES_A)), [2])   # 2 carries 1, not 1 2
        self.assertEqual(bg.unsupported(4, solid, grounded, links(bg.A_CARRIES_B)), [])
        self.assertEqual(bg.unsupported(4, solid, [False] * 4, links(bg.A_CARRIES_B)), [0, 1, 2])

    def test_visual_parts_hang_on_the_nearest_solid_part_not_above(self) -> None:
        import building_geometry as bg
        # Three solid floors, a sign 1 m out from floor 1, a lamp only touching the sign, a railing on floor 2 and
        # a step lower than every floor.
        low = np.array([[0, 0, 0], [0, 4, 0], [0, 8, 0], [5, 4.5, 0], [5, 9, 0], [0, 12, 0], [0, -2, 0]], float)
        high = low + 4
        high[6] = (4, -1, 4)
        solid = [True, True, True, False, False, False, False]
        links = [(0, 1, 0., 0., 0., 0, 4, bg.A_CARRIES_B, 16.), (1, 2, 0., 0., 0., 4, 4, bg.A_CARRIES_B, 16.),
                 (3, 4, 0., 0., 0., 8, 4, bg.SIDE, 1.), (2, 5, 0., 0., 0., 12, 4, bg.A_CARRIES_B, 2.)]
        self.assertEqual(bg.attachments(low, high, solid, links, 1.), [(3, 1), (4, 2), (6, None)])


import gamedir  # noqa: E402

GAME = gamedir.find()


@unittest.skipUnless(GAME, "needs the game's Root.cpk / Chunk02.cpk (only read)")
class StockMaps(unittest.TestCase):
    def test_single_warehouse_becomes_native_parts(self) -> None:
        import building_geometry
        import building_split
        import map_underlay
        archives = dd.MapInputs(GAME).archives
        original = [archives.read('NW_RINKAI01.' + ext) for ext in ('MAC', 'RAB', 'MAD')]
        new = building_split.convert(*original)
        def views(mac):
            marc = bigmap.Marc.parse(mac)
            return bigmap.MapB(marc.get('map.mapb')), bigmap.MapO(marc.get('map.mapo'))
        mb, mo = views(new[0])
        old, old_mo = views(original[0])
        self.assertEqual(mb.rec_n, old.rec_n)
        records = building_split.candidates(old)['nw_sou_soukos1']
        self.assertEqual(len(records), 19)
        self.assertIn(1775, records)
        files = {f.name.lower():f for f in mdb.rab_read(new[1]).files}
        parts = building_geometry.descriptors(mo, records[0])
        self.assertEqual(len(parts), 106)
        for i in records:
            self.assertEqual(mb.pos(i), old.pos(i))
            self.assertEqual(mb.def_name(mb.def_index(i)), 'nw_sou_soukos1_edfparts.mosb')
            self.assertEqual(building_geometry.descriptors(mo,i), parts)
        for i in range(mb.rec_n):
            if i not in records:
                self.assertEqual(mb.def_name(mb.def_index(i)), old.def_name(old.def_index(i)))
                self.assertEqual(dd.mapo_models(mo,i), dd.mapo_models(old_mo,i))
                self.assertEqual(building_geometry.descriptors(mo,i), building_geometry.descriptors(old_mo,i))
        fragments = [mdb.mdb_read(files[name].data) for name,_,_ in parts]
        intact = mdb.mdb_read(files['nw_sou_soukos1.mdb'].data)
        broken = mdb.mdb_read(files['nw_sou_soukos1_hk.mdb'].data)
        triangles = lambda mesh: len(building_split._indices(mesh))
        broken_parts = [mdb.mdb_read(files[name[:-4]+'_hk.mdb'].data) for name,_,_ in parts]
        self.assertEqual(sum(triangles(mesh) for md in broken_parts for o in md.objects for mesh in o.meshes),
                         sum(triangles(mesh) for o in broken.objects for mesh in o.meshes))
        scene = map_underlay.Shapes(bigmap.Marc.parse(new[2]).get('collision.hkt'))
        body = {n.lower():i for i,(n,*_) in enumerate(scene.bodies)}
        def surface_area(tri):
            return np.linalg.norm(np.cross(tri[:,1]-tri[:,0],tri[:,2]-tri[:,0]),axis=1).sum()*.5
        def areas(md, pos, rot):
            result=np.zeros(len(md.materials))
            for o in md.objects:
                for mesh in o.meshes:
                    elem=next(e for e in mesh.elems if e.name.lower()=='position')
                    xyz=building_geometry.placed(np.asarray(mdb.read_elem(mesh,elem.name))[:,:3],pos,rot)
                    result[mesh.material]+=surface_area(xyz[building_split._indices(mesh)])
            return result
        original_area=areas(intact,(0,0,0),(0,0,0,1))
        actual_area=sum(areas(md,pos,rot) for md,(_,pos,rot) in zip(fragments,parts))
        np.testing.assert_allclose(actual_area,original_area,rtol=.001,atol=.03)
        static_area=0.
        for (file,pos,q),md in zip(parts,fragments):
            self.assertEqual(len(md.bones),1)
            node=md.name_of(md.bones[0].name).lower()
            stem=file[:-4]
            expect=scene.body(body['nw_sou_soukos1_hk.'+node])[0]
            actual=scene.body(body[stem+'_hk.'+node])[0]
            xyz=building_geometry.placed(actual.reshape(-1,3),pos,q)
            np.testing.assert_allclose(xyz,expect.reshape(-1,3),atol=1e-4,rtol=0)
            if stem+'.'+node in body:
                actual=scene.body(body[stem+'.'+node])[0]
                xyz=building_geometry.placed(actual.reshape(-1,3),pos,q)
                static_area+=surface_area(xyz.reshape(-1,3,3))
        self.assertAlmostEqual(static_area/surface_area(scene.body(body['nw_sou_soukos1.polymsh'])[0]),1.,places=3)

    def test_stock_apartment_bindings(self) -> None:
        """Keep the two copies of the same floor mesh separate and leave the separate rubble root out of the graph."""
        import building_geometry
        archives = dd.MapInputs(GAME).archives
        original = archives.read('NW_DANTI01.MAC')
        mad = archives.read('NW_DANTI01.MAD')
        mac = bigmap.Marc.parse(original)
        mb, mo = bigmap.MapB(mac.get('map.mapb')), bigmap.MapO(mac.get('map.mapo'))
        # The vanilla store block at record 13 has six native parts and two identical floor MDBs.
        key = building_geometry.descriptors(mo, 13)
        self.assertEqual([k[0] for k in key[3:5]], ['sk_bd1010_c01.mdb'] * 2)
        self.assertAlmostEqual(key[4][1][1] - key[3][1][1], 3.998, places=3)
        available = dd.mad_body_models(mad)
        modes = building_geometry.native_modes(mb, mo, available)
        self.assertEqual(modes[13], (1, 0, 2, 0, 0, 0))
        self.assertEqual(modes[66], (1, 0, 2, 0, 0))
        absent = building_geometry.native_modes(mb, mo, available - {'sk_bd1010_c01'})
        self.assertEqual([i for i, mode in enumerate(absent[13]) if mode >= 0x10000], [3, 4])
        self.assertTrue(any(mode >= 0x10000 for mode in modes[2947]))  # high-rise with bodyless balcony fittings
        mb.rec_n = mo.ent_n = 14
        graph = building_geometry.encode(mb, mo, mdb.rab_read(archives.read('NW_DANTI01.RAB')), available)
        nr, nm = struct.unpack_from('<II', graph)
        offset = 8 + nr * 32
        records = {r[0]:r[1:] for r in struct.iter_unpack('<II6f',graph[8:offset])}
        index = records[13][0]
        np.testing.assert_allclose(records[13][1:4],mb.pos(13))
        for j in range(nm):
            nparts, nlinks, npoints, nanchors = struct.unpack_from('<IIII', graph, offset)
            part_at = offset + 16
            offset += 16 + nparts * 44
            if j == records[7][0]:
                mass, flags = struct.unpack_from('<fI', graph, part_at + 14*44 + 36)
                self.assertEqual((mass, flags & 3), (0., 2))  # ornament 14 is visual-only, unanchored
                edges = [struct.unpack_from('<II', graph, offset + 36*i) for i in range(nlinks)]
                contacts = {b if a == 14 else a for a, b in edges if 14 in (a, b)}
                self.assertEqual(contacts, {0, 34})
            if j == index:
                self.assertEqual(nparts, len(key))
                kinds = {(a, b): kind for a, b, *_, kind, _area in
                         (struct.unpack_from('<II3fIIIf', graph, offset + 36*i) for i in range(nlinks))}
                # Each floor bears on the one below it.
                self.assertEqual([kinds.get(e) for e in ((1, 3), (3, 4), (4, 5))],
                                 [building_geometry.A_CARRIES_B] * 3)
                self.assertNotIn((0, 5), kinds)
                anchor_at=offset+nlinks*36+npoints*8
                anchors=list(struct.iter_unpack('<I3f',graph[anchor_at:anchor_at+nanchors*16]))
                self.assertEqual({p[0] for p in anchors},{0,1,2})
            offset += nlinks * 36 + npoints * 8 + nanchors * 16
        self.assertEqual(offset, len(graph))

    def test_danti_bears_every_part(self) -> None:
        self.check_city('NW_DANTI01', {'nw_hct_kensetu4030_01.mosb'}, 1000)

    def test_kousoubld_bears_every_part(self) -> None:
        self.check_city('NW_KOUSOUBLD601', set(), 450)

    def check_city(self, name: str, left: set[str], written: int) -> None:
        """DSTR v10 on two whole stock cities: every solid part of each building written bears, contact by contact,
        on a grounded part; every visual part touches or hangs on a solid part. Only the known buildings with a part
        held from the side alone are left native: the building site whose facade panels (nw_hct_koujibldchip1) hang
        beside the slab edges. Houses with a balcony door sunk into the 1F deck or a hidden dummy in the attic
        (nw_sat_dummyroof1), shopping arcades whose insulators hang under the catenary poles' arms and highways whose
        underside panels lie on the girders' bottom flanges bear on the ground."""
        import building_geometry as bg
        archives = dd.MapInputs(GAME).archives
        mac = bigmap.Marc.parse(archives.read(name + '.MAC'))
        mb, mo = bigmap.MapB(mac.get('map.mapb')), bigmap.MapO(mac.get('map.mapo'))
        rejected: list[str] = []
        graph = bg.encode(mb, mo, mdb.rab_read(archives.read(name + '.RAB')),
                          dd.mad_body_models(archives.read(name + '.MAD')), rejected)
        self.assertEqual({re.search(r'\(([^)]+)\) left native', line).group(1) for line in rejected}, left)
        records, models = building_models(graph)
        self.assertGreater(len(records), written)
        for parts, links in models:
            solid = [not part[10] & 2 for part in parts]
            grounded = [bool(part[10] & 1) for part in parts]
            ground = max(min(part[1] for part, s in zip(parts, solid) if s), 0.)
            self.assertTrue(all(part[1] <= ground + bg.GROUND for part, g in zip(parts, grounded) if g))
            carries = [[] for _ in parts]
            owned = list(solid)
            for a, b, _x, _y, _z, first, count, kind, area in links:
                self.assertIn(kind, (bg.SIDE, bg.A_CARRIES_B, bg.B_CARRIES_A, bg.ATTACHED))
                if kind == bg.ATTACHED:
                    self.assertEqual((first, count, area, solid[a] != solid[b]), (0, 0, 0., True))
                else:
                    self.assertTrue(count >= 3 and area > 0)
                if solid[a] != solid[b]:
                    owned[b if solid[a] else a] = True
                if solid[a] and solid[b] and kind in (bg.A_CARRIES_B, bg.B_CARRIES_A):
                    lower, upper = (a, b) if kind == bg.A_CARRIES_B else (b, a)
                    carries[lower].append(upper)
            reached = list(grounded)
            stack = [i for i, g in enumerate(grounded) if g]
            while stack:
                for j in carries[stack.pop()]:
                    if not reached[j]:
                        reached[j] = True
                        stack.append(j)
            self.assertEqual([i for i, s in enumerate(solid) if s and not reached[i]], [])
            self.assertTrue(all(owned))

    def test_2015_hkp_maps_build(self) -> None:
        """IG_DESERT508 and NG_DLC_EDFROOM03 (EDF5 Mission Pack 1's maps, Havok 2015.1 collision converted by
        tools/edf5_dlc.py) build a DESTRUCT file. Their MAP files are put together here as the installer does
        (edf5_dlc.assemble: the repository's edf5port/dlc/ over the game's Root.cpk / Chunk02.cpk), not read from the
        game's Mods (an install's state: another machine has none, or another version of them)."""
        import edf41_maps
        import edf5_dlc
        groups = ('IG_DESERT508', 'NG_DLC_EDFROOM03')
        reg = edf5_dlc.registry()
        ours = {rel.upper(): rel for g in groups for rel in reg['groups'][g]['files']}
        e6 = edf5_dlc.Edf6(GAME)
        ar = edf41_maps.Archives(GAME)
        made: dict[str, bytes] = {}

        def read(name: str) -> bytes | None:   # maps_of's reader over these files in Mods/MAP
            rel = ours.get(f'MAP/{name.upper()}')
            if rel is not None:
                if rel not in made:
                    made[rel] = edf5_dlc.assemble(rel, reg['files'][rel], e6, reg['blobs'])
                return made[rel]
            try:
                return ar.read(name)
            except KeyError:
                return None
        maps = [(g, dd.KIND_MOD, read, None) for g in groups]
        with mock.patch.object(dd, 'maps_of', lambda game: (maps, [])):
            files, reps, skipped = dd.build_all(GAME, list(groups), say=lambda s: None)
        self.assertEqual(skipped, [])
        self.assertEqual(sorted(files), [f'MAP/{g}.DESTRUCT' for g in groups])
        self.assertEqual({r.name for r in reps}, set(groups))


def sharded_suite(index: int, count: int) -> unittest.TestSuite:
    # One expensive stock-map case per shard. Discover all tests before packing so a new case cannot get lost.
    import testshard
    if not 0 <= index < count:
        raise ValueError('shard index must be in [0, count)')
    suite = unittest.defaultTestLoader.loadTestsFromModule(sys.modules[__name__])
    cases = [case for group in suite for case in group]
    stock = {case.id(): 1.0 for case in cases if isinstance(case, StockMaps)}
    return unittest.TestSuite(testshard.pack(cases, count, stock, lambda case: case.id())[index])


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--shard':
        shard, total = map(int, sys.argv[2].split('/'))
        result = unittest.TextTestRunner(verbosity=2).run(sharded_suite(shard, total))
        sys.exit(0 if result.wasSuccessful() else 1)
    unittest.main()
