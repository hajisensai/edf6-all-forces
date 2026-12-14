"""Real-building generator (pylib/building_footprints.py, pylib/building_gen.py; docs/streamworld-buildings.md).

Offline, no download: built-in polygons. Footprints from an Overpass answer (ways, a multipolygon with a hole, the junk
dropped) and from a closed mesh (a PLATEAU-style box); ear clipping keeps the area; every generated triangle is wound
as the stock buildings' (cross product along the normal); equal shapes share a model whatever their place / turn; the
model's mdb reads back. Where the game is (the collision donor IG_HEIGEN601.MAD, Root.cpk read only) and the native
DLL (BC7): the built-in three-building pack is built and validated (every object's model / LOD / collision resolves in
its own pack through the indexes; the MAD bodies read back), and a missing pack is caught."""
from __future__ import annotations

import math
import unittest

import numpy as np

import building_footprints as bf
import building_gen as bg
import gamedir
import map_build
import map_pack_index
import mdb

GAME = gamedir.find()


def _native() -> bool:
    try:
        import edf6native
        return edf6native.lib() is not None
    except Exception:  # noqa: BLE001 - no DLL: those cases skip
        return False


def overpass_doc() -> dict:
    lat0, lon0 = 50.0, 14.0
    m = 1 / 111320.0

    def ll(e: float, n: float) -> dict:
        return {'lat': lat0 + n * m, 'lon': lon0 + e * m / math.cos(math.radians(lat0))}
    sq = [ll(0, 0), ll(20, 0), ll(20, 10), ll(0, 10), ll(0, 0)]
    outer1 = [ll(100, 0), ll(140, 0), ll(140, 30)]
    outer2 = [ll(140, 30), ll(100, 30), ll(100, 0)]
    inner = [ll(110, 10), ll(110, 20), ll(130, 20), ll(130, 10), ll(110, 10)]
    return {'elements': [
        {'type': 'way', 'id': 1, 'tags': {'building': 'house', 'building:levels': '2', 'roof:shape': 'gabled'},
         'geometry': sq},
        {'type': 'relation', 'id': 2, 'tags': {'building': 'apartments', 'height': '21 m'},
         'members': [{'type': 'way', 'role': 'outer', 'geometry': outer1},
                     {'type': 'way', 'role': 'outer', 'geometry': outer2},
                     {'type': 'way', 'role': 'inner', 'geometry': inner}]},
        {'type': 'way', 'id': 3, 'tags': {'building': 'roof'}, 'geometry': sq},           # a roof only: not a building
        {'type': 'way', 'id': 4, 'tags': {'building': 'yes'}, 'geometry': sq[:3]},        # open
        {'type': 'way', 'id': 5, 'tags': {'building': 'yes'}, 'geometry': [ll(0, 0), ll(2, 0), ll(2, 2), ll(0, 0)]},
        {'type': 'way', 'id': 6, 'tags': {'building': 'yes'}, 'geometry': 'junk'},
        'junk',
        {'type': 'node', 'id': 7, 'tags': {'building': 'yes'}},
    ]}, lat0, lon0


def box_mesh(w: float, d: float, h: float, z0: float) -> tuple[np.ndarray, np.ndarray]:
    v = np.array([[x, y, z] for z in (z0, z0 + h) for y in (0, d) for x in (0, w)], np.float64)
    q = [(0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (1, 3, 7, 5), (3, 2, 6, 7), (2, 0, 4, 6)]   # outward
    tris = [t for a, b, c, e in q for t in ((a, b, c), (a, c, e))]
    return v, np.array(tris)


class Footprints(unittest.TestCase):
    def test_overpass(self) -> None:
        doc, lat0, lon0 = overpass_doc()
        st = bf.Stats()
        fps = bf.from_overpass(doc, lat0, lon0, st)
        self.assertEqual([f.key for f in fps], ['osm:w1', 'osm:r2'])
        house, block = fps
        self.assertAlmostEqual(bf.area(house.outer), 200.0, delta=2.0)
        self.assertEqual((house.roof, house.levels), ('gabled', 2))
        self.assertAlmostEqual(house.height, 6.0)
        self.assertEqual(len(block.holes), 1)
        self.assertGreater(bf.area(block.outer), 0, 'outer counter-clockwise')
        self.assertLess(bf.area(block.holes[0]), 0, 'holes clockwise')
        self.assertAlmostEqual(block.height, 21.0)
        self.assertEqual(st.dropped['not_a_building'], 1)
        self.assertEqual(st.dropped['open_way'] + st.dropped['malformed'], 3)
        self.assertEqual(st.dropped['small'], 1)
        with self.assertRaises(ValueError):
            bf.from_overpass({'elements': 'x'}, lat0, lon0)

    def test_mesh(self) -> None:
        v, t = box_mesh(12.0, 8.0, 15.0, 40.0)
        fp = bf.from_mesh('plateau:x', v, t, 14.0, 4)
        self.assertIsNotNone(fp)
        self.assertEqual(len(fp.outer), 4)
        self.assertAlmostEqual(bf.area(fp.outer), 96.0, places=3)
        self.assertEqual((fp.height, fp.roof, fp.ground), (14.0, 'flat', 40.0))
        self.assertIsNone(bf.from_mesh('plateau:y', v, np.zeros((0, 3), int), None, None))

    def test_ring_tools(self) -> None:
        r = np.array([[0, 0], [5, 0], [5, 0.001], [10, 0], [10, 10], [0, 10], [0, 0]], np.float64)
        c = bf.clean_ring(r)
        self.assertEqual(len(c), 4)
        wiggly = np.array([[x, 0.05 * math.sin(x)] for x in np.linspace(0, 20, 41)] + [[20, 10], [0, 10]])
        self.assertEqual(len(bf.clean_ring(bf.simplify(wiggly, 0.25))), 4)
        self.assertTrue(bf.self_intersects(np.array([[0, 0], [10, 10], [10, 0], [0, 10]], np.float64)))


class Geometry(unittest.TestCase):
    def test_triangulate_area(self) -> None:
        ell = np.array([[0, 0], [24, 0], [24, 10], [10, 10], [10, 22], [0, 22]], np.float64)
        tris = bg.triangulate(ell)
        self.assertEqual(len(tris), 4)
        self.assertAlmostEqual(sum(bf.area(t) for t in tris), bf.area(ell), places=6)
        outer = np.array([[0, 0], [40, 0], [40, 30], [0, 30]], np.float64)
        hole = np.array([[12, 10], [12, 20], [28, 20], [28, 10]], np.float64)
        tris = bg.triangulate(outer, [hole])
        self.assertAlmostEqual(sum(bf.area(t) for t in tris), 1200 - 160, places=6)
        self.assertTrue(all(bf.area(t) > 0 for t in tris))

    def test_winding_and_shape(self) -> None:
        for fp in bg.sample_footprints():
            p = bg.place(fp, 'eu', None)
            for lod in (False, True):
                for part in bg.model_parts(p.shape, lod=lod):
                    P, N, T = part.pos.astype(float), part.nrm.astype(float), part.tris
                    c = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])
                    self.assertTrue((np.einsum('ij,ij->i', c, N[T[:, 0]]) > 0).all(), f'{fp.key} {part.tex} {lod}')
            parts = bg.model_parts(p.shape)
            pos = np.concatenate([q.pos for q in parts])
            self.assertAlmostEqual(float(pos[:, 1].max()), p.height, places=4)
            self.assertAlmostEqual(float(pos[:, 1].min()), -p.shape.skirt, places=4)
            roof = [q for q in parts if q.tex.startswith('roof')][0]
            if p.shape.roof == 'flat':
                d = roof.pos[roof.tris[:, 1:]] - roof.pos[roof.tris[:, :1]]
                a = float(np.sum(0.5 * np.abs(d[:, 0, 0] * d[:, 1, 2] - d[:, 0, 2] * d[:, 1, 0])))
                self.assertAlmostEqual(a, p.shape.area(), places=2)

    def test_courtyard_walls_face_the_court(self) -> None:
        court = [f for f in bg.sample_footprints() if f.key == 'sample:court'][0]
        p = bg.place(court, 'eu', None)
        facade = bg.model_parts(p.shape)[0]
        hole = p.shape.holes()[0]
        hc = hole.mean(0)
        inner = [i for i, q in enumerate(facade.pos) if min(np.hypot(*(hole - (q[0], -q[2])).T)) < 1e-3]
        for i in inner:
            n = facade.nrm[i]
            to_court = np.array([hc[0] - facade.pos[i][0], 0.0, -hc[1] - facade.pos[i][2]])
            self.assertGreater(float(np.dot(n, to_court)), 0)
        self.assertTrue(inner)

    def test_sharing_and_placement(self) -> None:
        base = np.array([[0, 0], [17.3, 0], [17.3, 9.1], [8, 9.1], [8, 15], [0, 15]], np.float64)

        def fp(ring: np.ndarray, key: str) -> bf.Footprint:
            return bf.normalise(bf.Footprint(key, ring, [], 12.0, 'flat', 0.0, 4, 'apartments', None, 'osm'), bf.Stats())
        turn = math.radians(25.0)
        rot = np.array([[math.cos(turn), math.sin(turn)], [-math.sin(turn), math.cos(turn)]])
        a = bg.place(fp(base, 'osm:w1'), 'eu', None)
        b = bg.place(fp(base @ rot + (500.0, -300.0), 'osm:w1'), 'eu', None)
        self.assertEqual(a.shape, b.shape, 'the same outline moved and turned is the same model')
        self.assertAlmostEqual(math.degrees(b.angle - a.angle) % 90.0, 25.0, places=3)
        x, y, z = b.pos()
        want_c = a.centre @ rot + (500.0, -300.0)
        self.assertAlmostEqual(x, want_c[0], delta=0.2)
        self.assertAlmostEqual(z, -want_c[1], delta=0.2, msg='z = -north')
        # the model's corners, turned by the yaw about +Y (right-handed) and moved, land on the footprint's corners
        c, s = math.cos(b.angle), math.sin(b.angle)
        world = []
        for q in b.shape.outer():
            mx, mz = q[0], -q[1]
            world.append((mx * c + mz * s + x, -(-mx * s + mz * c + z)))
        got = np.array(world)
        want = bf.normalise(bf.Footprint('k', base @ rot + (500.0, -300.0), [], 12.0), bf.Stats()).outer
        for w in want:
            self.assertLess(float(np.min(np.hypot(*(got - w).T))), 0.2)
        other = bg.place(fp(base, 'osm:w9'), 'eu', None)       # another building: its tint may differ, its rings not
        self.assertEqual(other.shape.rings, a.shape.rings)

    def test_ground_and_skirt(self) -> None:
        fp = bg.sample_footprints()[0]
        p = bg.place(fp, 'eu', lambda e, n: 100.0 + 0.1 * np.asarray(e))
        lo = 100.0 + 0.1 * float(fp.outer[:, 0].min())
        hi = 100.0 + 0.1 * float(fp.outer[:, 0].max())
        self.assertAlmostEqual(p.ground, hi)
        self.assertGreaterEqual(p.shape.skirt, hi - lo + 0.5)

    def test_ids_and_textures(self) -> None:
        self.assertEqual(bg.stable_id(0, 0, 0), bg.stable_id(0, 0, 0))
        self.assertEqual(len({bg.stable_id(cx, cz, k) for cx in (-1, 0, 1) for cz in (-1, 0, 1) for k in range(5)}), 45)
        a = bg.texture_pixels('old_eu_1')
        self.assertEqual(a.shape, (bg.TEX, bg.TEX, 3))
        self.assertTrue(np.array_equal(a, bg.texture_pixels('old_eu_1')))
        self.assertFalse(np.array_equal(a, bg.texture_pixels('old_eu_2')))

    def test_mdb_reads_back(self) -> None:
        p = bg.place(bg.sample_footprints()[2], 'eu', None)
        parts = bg.model_parts(p.shape)
        scene = type('S', (), {'textures': {q.tex: type('T', (), {'name': f'x_{q.tex}', 'mode': 'opaque'})() for q in parts}})()
        data = map_build.model_mdb(type('M', (), {'name': 'x_0000', 'parts': parts})(), scene, map_build.TextureFiles('x'))
        m = mdb.mdb_read(data)
        self.assertEqual((len(m.bones), len(m.objects), len(m.objects[0].meshes)), (1, 1, len(parts)))
        self.assertEqual(sum(len(me.indices) // 6 for me in m.objects[0].meshes), sum(len(q.tris) for q in parts))
        self.assertEqual(mdb.mdb_write(m), data)


@unittest.skipUnless(GAME and _native(), 'needs the game (the collision donor) and build/pylib/edf6cmpl.dll (BC7)')
class Packs(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        import edf41_maps
        donor = edf41_maps.Archives(GAME).read(bg.DONOR_MAD)
        gen = bg.Generator('sample', 'EDF6BLDPK_TEST', 'eu', {'site': 'sample'}, None, donor, log=lambda *_: None,
                           single_pack=True)
        for fp in bg.sample_footprints():
            gen.add(fp)
        cls.res = gen.build()
        two = bg.Generator('sample', 'EDF6BLDPK_TWO', 'eu', {'site': 'sample'}, None, donor, log=lambda *_: None)
        for fp in bg.sample_footprints():
            two.add(fp)
        cls.two = two.build()

    def test_validates(self) -> None:
        self.assertEqual(bg.validate(self.res), [])
        self.assertEqual(bg.validate(self.two), [])
        self.assertEqual(len(self.two.packs), 2, 'the sample spans two stream blocks')

    def test_index(self) -> None:
        pk = self.res.packs[0]
        idx = map_pack_index.read(pk.files['EDF6BLDPK_TEST.IDX'])
        stems = sorted(pk.models)
        self.assertEqual(len(stems), 3)
        for s in stems:
            for item in (('mb', f'{s}.mdb'), ('mb', f'{s}_lod.mdb'), ('hkt', f'{s}.hkt')):
                self.assertIn(item, idx)
            self.assertTrue(s.startswith(pk.prefix))
            self.assertLess(len(s), 40)
        self.assertTrue(all(n.startswith(pk.prefix) for k, n in idx if k == 'tex'))

    def test_missing_pack_is_caught(self) -> None:
        broken = bg.Result(self.two.site, self.two.frame, self.two.packs[:1], self.two.table, self.two.placed, {})
        got = bg.validate(broken)
        self.assertTrue(any(p.startswith('unresolved part.mdb') for p in got), got)
        self.assertTrue(any(p.startswith('unresolved part.hkt') for p in got), got)

    def test_table(self) -> None:
        t = self.res.table
        self.assertEqual((t['format'], t['version']), (bg.FORMAT, bg.VERSION))
        objs = [o for b in t['blocks'] for o in b['objects']]
        self.assertEqual(len(objs), 3)
        self.assertEqual(len({o['id'] for o in objs}), 3)
        for o in objs:
            self.assertIn(o['model'], t['models'])
            self.assertGreaterEqual(o['durability'], bg.DUR_MIN)


if __name__ == '__main__':
    unittest.main()
