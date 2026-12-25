"""Real-building generator (pylib/building_footprints.py, pylib/building_gen.py; docs/notes/streamworld-buildings.md).

Offline, no download: built-in polygons. Footprints from an Overpass answer (ways, a multipolygon with a hole, the junk
dropped) and from a closed mesh (a PLATEAU-style box); ear clipping keeps the area; every generated triangle is wound
as the stock buildings' (cross product along the normal); equal shapes share a model whatever their place / turn; the
model's mdb reads back. Where the game is (the collision donor IG_HEIGEN601.MAD, Root.cpk read only) and the native
DLL (BC7): the built-in three-building pack is built and validated (every object's model / LOD / collision resolves in
its own pack through the indexes; the MAD bodies read back), and a missing pack is caught."""
from __future__ import annotations

import math
import os
import sys
import tempfile
import unittest
from unittest import mock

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

    def test_mesh_of_stacked_blocks_has_no_false_court(self) -> None:
        """PLATEAU solids stack several blocks: a second block's underside is not a courtyard (a hole of 90 % of the
        building, or two overlapping holes no triangulation can join). A real court runs against the outer ring."""
        v, t = box_mesh(12.0, 8.0, 15.0, 40.0)
        w, u = box_mesh(11.0, 7.0, 5.0, 60.0)
        w = w + (0.5, 0.5, 0.0)
        fp = bf.from_mesh('plateau:x', np.concatenate([v, w, w + (0.1, 0.0, 9.0)]),
                          np.concatenate([t, u + 8, u + 16]), 14.0, 4)
        self.assertEqual((len(fp.outer), len(fp.holes)), (4, 0))
        o, i = [(0, 0), (12, 0), (12, 10), (0, 10)], [(4, 3), (8, 3), (8, 7), (4, 7)]
        ring = np.array([(x, y, 0.0) for x, y in o + i])
        under = [q for k in range(4) for n in [(k + 1) % 4] for q in ((k, k + 4, n), (n, k + 4, n + 4))]
        roof = ring + (0.0, 0.0, 9.0)
        court = bf.from_mesh('plateau:c', np.concatenate([ring, roof]),
                             np.concatenate([under, np.array(under)[:, ::-1] + 8]), 9.0, 2)
        self.assertEqual(len(court.holes), 1)
        self.assertAlmostEqual(bf.area(court.holes[0]), -16.0, places=3)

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
        self.assertAlmostEqual(x, -want_c[0], delta=0.2, msg='x = -east')
        self.assertAlmostEqual(z, want_c[1], delta=0.2, msg='z = north')
        # the model's corners, turned by the yaw about +Y (right-handed) and moved, land on the footprint's corners
        yaw = math.radians(b.yaw_deg())
        c, s = math.cos(yaw), math.sin(yaw)
        world = []
        for q in b.shape.outer():
            mx, mz = q[0], -q[1]
            world.append((-(mx * c + mz * s + x), -mx * s + mz * c + z))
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

    def test_on_a_slope(self) -> None:
        """A long building across a ridge between its corners, half over a river: nowhere under the ground, its skirt down
        to the lowest, and `dy` what puts the runtime's `bed + dy` at the height it was made for."""
        def ground(e, n):  # noqa: ANN001, ANN202
            return 50.0 - 0.4 * np.abs(np.asarray(e) - 20.0)

        def bed(e, n):  # noqa: ANN001, ANN202
            return ground(e, n) - np.where(np.asarray(e) > 30.0, 1.2, 0.0)
        ground.bed = bed
        fp = _row_fp(1, 0.0, 0.0, w=60.0)
        p = bg.place(fp, 'jp', ground)
        self.assertAlmostEqual(p.ground, 50.0, places=2, msg='the ridge is under the middle, not under a corner')
        self.assertGreaterEqual(p.ground - p.shape.skirt, 40.0 - 40.0 * 0.4 + 0.5 - 16.0)
        self.assertGreaterEqual(p.shape.skirt, 50.0 - (50.0 - 16.0 - 1.2))
        self.assertAlmostEqual(float(bed(p.centre[:1], p.centre[1:])[0]) + p.dy, p.ground, places=3)
        import building_far
        g = building_far.groups([p], bg.block_of, bed)[0]
        low = building_far.merged_parts(g, lambda s: bg.model_parts(s, lod=True))
        self.assertAlmostEqual(min(float(q.pos[:, 1].min()) for q in low), -p.shape.skirt, places=4,
                               msg='the far model reaches as deep as the near one')

    def test_hipped_roof_on_any_outline(self) -> None:
        import building_roof
        rings = {'L': [(0, 0), (12, 0), (12, 6), (6, 6), (6, 11), (0, 11)],
                 'T': [(0, 0), (16, 0), (16, 6), (11, 6), (11, 14), (5, 14), (5, 6), (0, 6)],
                 'skew': [(0, 0), (11, 1), (13, 8), (5, 11), (-1, 6)]}
        for name, r in rings.items():
            fp = bf.normalise(bf.Footprint(f'osm:{name}', np.array(r, np.float64), [], 6.0, 'flat', 0.0, 2, 'house', None, 'osm'),
                              bf.Stats())
            s = bg.place(fp, 'jp', None).shape
            self.assertEqual(s.roof, 'hipped', name)
            roof = [q for q in bg.model_parts(s) if q.tex == 'roof_grey'][0]
            P, T = roof.pos.astype(float), roof.tris
            c = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])
            self.assertTrue((np.einsum('ij,ij->i', c, roof.nrm[T[:, 0]].astype(float)) > 0).all(), name)
            self.assertAlmostEqual(float(c[:, 1].sum()) / 2, s.area(), places=1, msg=f'{name}: the roof covers the outline once')
            self.assertAlmostEqual(float(P[:, 1].min()), s.height, places=4)
            self.assertAlmostEqual(float(P[:, 1].max()), s.height + s.roof_height, places=4)
        self.assertEqual(bg.place(bg.sample_footprints()[2], 'jp', None).shape.roof, 'flat', 'a courtyard stays flat')
        rng = np.random.default_rng(5)
        done = 0
        for _ in range(300):                                    # star-shaped outlines, inner corners and all
            n = int(rng.integers(4, 12))
            a = np.sort(rng.random(n)) * 2 * math.pi
            r = np.round(np.stack([np.cos(a), np.sin(a)], 1) * (5 + 9 * rng.random((n, 1))) * 4) / 4
            if max(np.diff(np.append(a, a[0] + 2 * math.pi))) > 2.8 or np.hypot(*(r - np.roll(r, 1, 0)).T).min() < 0.3:
                continue
            got = building_roof.faces(r)
            done += got is not None
            if got:
                self.assertAlmostEqual(sum(bf.area(np.array([q[:2] for q in f])) for _, f in got[0]), bf.area(r), delta=1e-3 * bf.area(r))
        self.assertGreater(done, 150)

    def test_ids_and_textures(self) -> None:
        self.assertEqual(bg.stable_id(0, 0, 0), bg.stable_id(0, 0, 0))
        self.assertEqual(len({bg.stable_id(cx, cz, k) for cx in (-1, 0, 1) for cz in (-1, 0, 1) for k in range(5)}), 45)
        # the top bit of an object id marks a streamed building online (pylib/streamworld_props.py ID_TOP): never set
        ids = [bg.stable_id(cx, cz, k) for cx in range(-20, 20) for cz in range(-20, 20) for k in (0, 1, bg.FAR_ID_BASE)]
        self.assertTrue(all(i < 1 << 63 for i in ids))
        self.assertEqual(bg.DATA_VERSION, 4)
        cut = bg.texture_pixels(bg.cut_tex('old_eu_1')).astype(np.float64)
        self.assertAlmostEqual(cut.mean() / bg.texture_pixels('old_eu_1').mean(), bg.CUT_SHADE, delta=0.02)
        a = bg.texture_pixels('old_eu_1')
        self.assertEqual(a.shape, (bg.TEX, bg.TEX, 3))
        self.assertTrue(np.array_equal(a, bg.texture_pixels('old_eu_1')))
        self.assertFalse(np.array_equal(a, bg.texture_pixels('old_eu_2')))

    def test_albedo_in_the_stock_range(self) -> None:
        # 2026-12-14: the flat roof (127) shot as a solid 255 under the test field's sun; the stock buildings' roofs are
        # 70..87, their walls 53..147 (NW_DANTI01)
        for name in bg.ROOFS:
            self.assertLessEqual(bg.texture_pixels(name).mean(), 90.0, name)
        # 2026-12-15: lit, the roof showed (254, 254, 246) with 20.9 % clipped: an upward face lifts 3.35 times, not the
        # 2.2 the wall gain was set on (ROOF_GAIN). Lit, no roof pixel clips and the flat roof's mean stays mid-range
        for name in bg.ROOFS:
            a = bg.texture_pixels(name)
            self.assertLess(a.max() * bg.ROOF_LIT, 240.0, name)
            self.assertLess(a.mean(axis=(0, 1)).max() * bg.ROOF_LIT, 200.0, name)
        self.assertLess(bg.ROOF_GAIN, bg.ALBEDO_GAIN)
        for style, tints in bg.TINTS.items():
            for k in range(len(tints)):
                self.assertLessEqual(bg.texture_pixels(f'{style}_{k}').mean(axis=(0, 1)).max(), 150.0, (style, k))

    def test_mdb_reads_back(self) -> None:
        p = bg.place(bg.sample_footprints()[2], 'eu', None)
        parts = bg.model_parts(p.shape)
        scene = type('S', (), {'textures': {q.tex: type('T', (), {'name': f'x_{q.tex}', 'mode': 'opaque'})() for q in parts}})()
        data = map_build.model_mdb(type('M', (), {'name': 'x_0000', 'parts': parts})(), scene, map_build.TextureFiles('x'))
        m = mdb.mdb_read(data)
        self.assertEqual((len(m.bones), len(m.objects), len(m.objects[0].meshes)), (1, 1, len(parts)))
        self.assertEqual(sum(len(me.indices) // 6 for me in m.objects[0].meshes), sum(len(q.tris) for q in parts))
        self.assertEqual(mdb.mdb_write(m), data)


def _row_fp(k: int, e: float, n: float, turn: float = 0.0, w: float = 12.0) -> bf.Footprint:
    c, s = math.cos(math.radians(turn)), math.sin(math.radians(turn))
    ring = np.array([[0, 0], [w, 0], [w, 9], [0, 9]], np.float64) @ np.array([[c, s], [-s, c]]) + (e, n)
    return bf.normalise(bf.Footprint(f'osm:w{k}', ring, [], 10.0, 'flat', 0.0, 3, 'apartments', None, 'osm'), bf.Stats())


class Far(unittest.TestCase):
    """SWPR v3 far groups (pylib/building_far.py, docs/notes/streamworld-props.md §8.2)."""

    def test_merged_model_lands_on_the_members(self) -> None:
        import building_far
        ps = [bg.place(_row_fp(k, 70.0 + 30.0 * k, 20.0 + 3 * k, 17.0 * k), 'eu', lambda e, n: 5.0 + 0.0 * np.asarray(e))
              for k in range(4)]
        gs = building_far.groups(ps, bg.block_of, lambda e, n: np.full(len(np.atleast_1d(e)), 4.0))
        self.assertEqual(len(gs), 1)
        g = gs[0]
        xs = np.array([p.pos() for p in ps])
        self.assertAlmostEqual(g.pos[0], xs[:, 0].mean(), places=3)
        self.assertAlmostEqual(g.pos[2], xs[:, 2].mean(), places=3)
        self.assertEqual((g.pos[1], g.dy), (5.0, 1.0), "y is the lowest member's, dy it over the ground at the centroid")
        parts = building_far.merged_parts(g, lambda s: bg.model_parts(s, lod=True))
        pos = np.concatenate([q.pos for q in parts]).astype(np.float64)
        self.assertAlmostEqual(float(pos[:, 1].min()), -building_far.FAR_SKIRT, places=4)
        for p in ps:                     # every member's footprint corner is a vertex of the low model (world - group)
            x, _, z = p.pos()
            yaw = math.radians(p.yaw_deg())
            c, s = math.cos(yaw), math.sin(yaw)
            for a, b in p.shape.outer():
                wx, wz = x + a * c - b * s, z - (a * s + b * c)
                d = np.hypot(pos[:, 0] - (wx - g.pos[0]), pos[:, 2] - (wz - g.pos[2]))
                self.assertLess(float(d.min()), 1e-3)
        n = sum(len(q.tris) for q in parts)
        self.assertEqual(n, sum(len(q.tris) for p in ps for q in bg.model_parts(p.shape, lod=True)))
        self.assertLess(building_far.diagonal(g), building_far.FAR_DIAG_MAX)

    def test_cut_by_block_and_size(self) -> None:
        import building_far
        ps = [bg.place(_row_fp(k, 1000.0 + 14.0 * (k % 10), 5.0 + 11.0 * (k // 10)), 'eu', None) for k in range(100)]
        gs = building_far.groups(ps, bg.block_of)
        self.assertEqual(sum(len(g.members) for g in gs), 100)
        self.assertTrue(all(len(g.members) <= building_far.FAR_MOST for g in gs))
        for g in gs:
            self.assertEqual(len({bg.block_of(m) for m in g.members}), 1, 'a group never crosses a stream block')
        self.assertGreater(len({g.block for g in gs}), 1, 'the row straddles x = -1024')
        wide = [bg.place(_row_fp(k, 20.0 + 6.0 * k, 20.0, w=150.0), 'eu', None) for k in range(3)]   # long sheds
        for g in building_far.groups(wide, bg.block_of):
            self.assertTrue(len(g.members) == 1 or building_far.diagonal(g) <= building_far.FAR_DIAG_MAX)

    def test_same_layout_shares(self) -> None:
        import building_far
        a = building_far.groups([bg.place(_row_fp(k, 20.0 * k, 0.0), 'eu', None) for k in range(3)], bg.block_of)
        b = building_far.groups([bg.place(_row_fp(k, 20.0 * k + 480.0, 0.0), 'eu', None) for k in range(3)],
                                bg.block_of)
        c = building_far.groups([bg.place(_row_fp(k, 21.0 * k, 0.0), 'eu', None) for k in range(3)], bg.block_of)
        self.assertEqual(building_far.layout_key(a[0]), building_far.layout_key(b[0]))
        self.assertNotEqual(building_far.layout_key(a[0]), building_far.layout_key(c[0]))


class Merge(unittest.TestCase):
    def test_merge_shares_more_and_stays_close(self) -> None:
        rng = np.random.default_rng(7)
        fps = [_row_fp(k, 40.0 * k, 0.0, float(rng.uniform(0, 90)), float(rng.uniform(10.0, 13.0))) for k in range(60)]
        fine = {bg.place(f, 'eu', None).shape for f in fps}
        coarse = [bg.place(f, 'eu', None, merge=1.0) for f in fps]
        self.assertLess(len({p.shape for p in coarse}), len(fine) / 3)
        for f, p in zip(fps, coarse):
            self.assertLess(abs(p.area - bf.area(f.outer)), 0.6 * math.sqrt(bf.area(f.outer)) * 2)
            self.assertAlmostEqual(p.shape.height / bg.STOREY_M, round(p.shape.height / bg.STOREY_M), places=6)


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
        far = bg.Generator('sample', 'EDF6BLDPK_FAR', 'eu', {'site': 'sample'}, None, donor, log=lambda *_: None,
                           far=True)
        for fp in bg.sample_footprints():
            far.add(fp)
        cls.far = far.build()

    def test_validates(self) -> None:
        self.assertEqual(bg.validate(self.res), [])
        self.assertEqual(bg.validate(self.two), [])
        self.assertEqual(len(self.two.packs), 2, 'the sample spans two stream blocks')

    def test_far(self) -> None:
        self.assertEqual(bg.validate(self.far), [])
        t = self.far.table
        ids = {o['id'] for b in t['blocks'] for o in b['objects']}
        members = [i for g in t['far'] for i in g['members']]
        self.assertEqual(sorted(members), sorted(ids), 'every building in exactly one group')
        for g in t['far']:
            m = t['models'][g['model']]
            self.assertEqual((m['lod'], m['hkt'], g['yaw_deg']), ('', '', 0.0))
            self.assertTrue(m['pack'].startswith('EDF6BLDPK_FAR_far'))
        bad = dict(t, far=t['far'] + [dict(t['far'][0], id='x')])
        got = bg.validate(bg.Result(self.far.site, self.far.frame, self.far.packs, bad, self.far.placed, {}))
        self.assertTrue(any(' in ' in p and p.startswith('far: object') for p in got), got)

    def test_same_bytes_without_the_machines_own_arithmetic(self) -> None:
        """What the installer runs may use nothing whose last bit is the machine's (pylib/detmath.py): neither the C runtime's
        nor BLAS's functions are called, and another CPU's code paths give the same files."""
        import subprocess
        from unittest import mock
        fps = [*bg.sample_footprints(), *(_row_fp(k, 15.0 * k, 40.0, 13.7 * k) for k in range(4))]

        def ground(e, n):  # noqa: ANN001, ANN202
            return 9.0 + 0.13 * np.asarray(e) - 0.07 * np.asarray(n)
        import edf41_maps
        donor = edf41_maps.Archives(GAME).read(bg.DONOR_MAD)
        gen = bg.Generator('sample', 'EDF6BLD_DET', 'jp', {}, ground, donor, log=lambda *_: None, far=True)
        for fp in fps:
            gen.add(fp)
        want = {n: d for p in gen.build().packs for n, d in p.files.items()}

        def no(*_a, **_k):  # noqa: ANN002, ANN003, ANN202
            raise AssertionError('not the same on every machine')
        norm = np.linalg.norm
        with mock.patch.multiple(math, sin=no, cos=no, atan2=no, hypot=no, pow=no), \
             mock.patch.multiple(np, dot=no, matmul=no, sin=no, cos=no, hypot=no, einsum=no, power=no), \
             mock.patch.object(np.linalg, 'norm', lambda x, *a, **k: norm(x, *a, **k) if 'axis' in k else no()):
            again = {n: d for p in gen.build().packs for n, d in p.files.items()}
        self.assertEqual(again, want)
        code = ('import sys, pickle, hashlib; sys.path[:0] = sys.argv[3:]; import test_worldmap_buildings as t\n'
                'placed, groups, donor = pickle.load(open(sys.argv[1], "rb"))\n'
                'g = t.bg.Generator("sample", "EDF6BLD_DET", "jp", {}, None, donor, log=lambda *_: None, far=True)\n'
                'g.placed = placed; g.groups = groups\n'
                'pickle.dump({n: d for p in g.build().packs for n, d in p.files.items()}, open(sys.argv[2], "wb"))\n')
        import pickle


        import building_far
        with tempfile.TemporaryDirectory() as d:
            a, b = os.path.join(d, 'a'), os.path.join(d, 'b')
            with open(a, 'wb') as f:
                pickle.dump((gen.placed, building_far.groups(gen.placed, bg.block_of, ground), donor), f)
            env = {**os.environ, 'OPENBLAS_CORETYPE': 'Nehalem', 'NPY_DISABLE_CPU_FEATURES': 'AVX2 FMA3 AVX512F AVX512_SKX'}
            subprocess.run([sys.executable, '-B', '-W', 'ignore', '-c', code, a, b, *sys.path], env=env, check=True, cwd=d)
            with open(b, 'rb') as f:
                self.assertEqual(pickle.load(f), want)

    def test_index(self) -> None:
        pk = self.res.packs[0]
        idx = map_pack_index.read(pk.files['EDF6BLDPK_TEST.IDX'])
        stems = sorted(pk.models)
        pk_rows = self.res.table['models']
        self.assertEqual(len(stems), 3)
        for s in stems:
            row = pk_rows[s]
            self.assertGreaterEqual(len(row['parts']), 1)
            for k, pt in enumerate(row['parts']):                      # a part a slab, each its own four files
                self.assertEqual(pt['mdb'], f'{s}_s{k}.mdb')
                for item in (('mb', pt['mdb']), ('hkt', pt['hkt']), ('mb', pt['hk_mdb']), ('hkt', pt['hk_hkt'])):
                    self.assertIn(item, idx)
            for item in (('mb', f'{s}.mdb'), ('mb', f'{s}_lod.mdb'), ('hkt', f'{s}.hkt')):
                self.assertNotIn(item, idx, 'no whole-building model, LOD or collision any more')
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
        import streamworld_props_buildings as bld
        self.assertEqual((bld.FORMAT, bld.VERSION), (bg.FORMAT, bg.VERSION), 'the props converter reads this table')
        for m in t['models'].values():
            self.assertEqual(m['lod'], '')
            for pt in m['parts']:
                self.assertEqual(pt['hk_mdb'], pt['mdb'][:-4] + '_hk.mdb')
                self.assertEqual(pt['hk_hkt'], pt['hkt'][:-4] + '_hk.hkt')
            self.assertEqual((len(m['parts']) > 1), m['structure'] is not None)
            self.assertEqual(m['parts'][0]['y0'], 0.0)
        # the converter turns every row into a template whose structure the runtime's rules accept
        import streamworld_props as swp
        tpls, props, _ = bld.convert(t, bld.donor(GAME))
        self.assertEqual(sorted(len(x.parts) for x in tpls), sorted(len(m['parts']) for m in t['models'].values()))
        for x in tpls:
            self.assertTrue(all(pt.v3 == (0.0, 0.0, 0.0) and not pt.names[swp.P_LOD1] for pt in x.parts))
            self.assertEqual(bool(x.structure), len(x.parts) > 1)
            if x.structure:
                self.assertEqual(swp.structure_problems(x.structure, x.parts), [])
        self.assertTrue(all(p.id < swp.ID_TOP for p in props))
        objs = [o for b in t['blocks'] for o in b['objects']]
        self.assertEqual(len(objs), 3)
        self.assertEqual(len({o['id'] for o in objs}), 3)
        for o in objs:
            self.assertIn(o['model'], t['models'])
            self.assertGreaterEqual(o['durability'], bg.DUR_MIN)


def _view_proj(eye: np.ndarray, look: np.ndarray, focal: float = 1.2, aspect: float = 16 / 9) -> np.ndarray:
    """A row-vector view-projection (clip = [p, 1] @ vp, w = depth, z a D3D depth with the near plane at 0.5) looking from
    `eye` at `look`, y up."""
    f = (look - eye) / np.linalg.norm(look - eye)
    r = np.cross(f, (0.0, 1.0, 0.0))
    r /= np.linalg.norm(r)
    u = np.cross(r, f)
    v = np.eye(4)
    v[:3, 0], v[:3, 1], v[:3, 2] = r, u, f
    v[3, :3] = -eye @ np.stack([r, u, f], 1)
    p = np.zeros((4, 4))
    p[0, 0], p[1, 1], p[2, 2], p[2, 3], p[3, 2] = focal / aspect, focal, 1.0, 1.0, -0.5
    return v @ p


class Shots(unittest.TestCase):
    """pylib/building_shots.py: the orientation shots' judge on surveys and photos a known layout would give."""

    @classmethod
    def setUpClass(cls) -> None:
        import building_shots as bs
        cls.bs = bs
        fps = {fp.key: fp for fp in bg.sample_footprints()}
        cls.tris = {k: bg.collision_triangles(bg.model_parts(bg.place(fp, 'eu', None).shape)) for k, fp in fps.items()}

    def survey(self, tris: np.ndarray, m2: np.ndarray, pos=(500.0, 3.0, -200.0)):  # noqa: ANN001, ANN201
        bs = self.bs
        half, step = 27, 1.0
        xs = pos[0] + (np.arange(2 * half + 1) - half) * step
        zs = pos[2] + (np.arange(2 * half + 1) - half) * step
        gx, gz = np.meshgrid(xs - pos[0], zs - pos[2])
        local = np.stack([gx.ravel(), gz.ravel()], 1) @ np.linalg.inv(m2).T
        top = np.nan_to_num(bs.top_heights(tris, local), nan=0.0).reshape(gx.shape)
        rows = {j: ''.join(bs.DIGITS[min(61, max(0, round(v)))] for v in top[j]) for j in range(len(zs))}
        return bs.Survey(float(xs[0]), float(zs[0]), step, rows), pos

    def test_survey_expected_layout_passes(self) -> None:
        bs = self.bs
        for key, yaw in (('sample:l', 0.0), ('sample:house', 30.0), ('sample:court', 0.0), ('sample:l', 90.0)):
            sv, pos = self.survey(self.tris[key], bs.yaw_matrix(yaw))
            v = bs.verdict(bs.survey_scores(self.tris[key], sv, pos, yaw))
            self.assertEqual(v[0], 'ok', (key, yaw, v))

    def test_survey_catches_a_mirror_and_a_yaw_sign(self) -> None:
        bs = self.bs
        tris = self.tris['sample:l']
        sv, pos = self.survey(tris, np.array([[1.0, 0.0], [0.0, -1.0]]))          # local z mirrored
        v = bs.verdict(bs.survey_scores(tris, sv, pos, 0.0))
        self.assertEqual((v[0], v[1]), ('wrong', 'flip_z/+yaw'))
        sv, pos = self.survey(tris, bs.yaw_matrix(-90.0))                          # the yaw the other way
        v = bs.verdict(bs.survey_scores(tris, sv, pos, 90.0))
        self.assertEqual(v[0], 'wrong')
        # yaw 90 the other way is the expected turn and a half (the first name of equal maps is kept)
        self.assertTrue(np.allclose(bs.hypotheses(90.0)[v[1]], bs.yaw_matrix(-90.0)), v)

    def test_survey_counts_over_the_ground(self) -> None:
        # 2026-12-14: slot 0 stood on a slope rising 3 m to the west; its cells over 1.5 m of the slot's ground point
        # were counted as the building's (IoU 0.679) and as what the hit left (122 cells, 3 m)
        bs = self.bs
        tris = self.tris['sample:l']
        sv, pos = self.survey(tris, bs.yaw_matrix(0.0))
        cols = max(len(r) for r in sv.rows.values())
        slope = [min(61, max(0, round(3.0 * (cols - 1 - i) / (cols - 1)))) for i in range(cols)]
        ground = bs.Survey(sv.x0, sv.z0, sv.step, {j: ''.join(bs.DIGITS[v] for v in slope) for j in sv.rows})
        built = bs.Survey(sv.x0, sv.z0, sv.step, {j: ''.join(bs.DIGITS[max(bs.DIGITS.index(c), g)] for c, g in zip(r, slope))
                                                    for j, r in sv.rows.items()})
        self.assertLess(bs.survey_scores(tris, built, pos, 0.0)[bs.EXPECTED], 0.9)
        sc = bs.survey_scores(tris, built, pos, 0.0, ground)
        self.assertEqual(sc[bs.EXPECTED], 1.0)
        self.assertEqual(bs.verdict(sc)[0], 'ok')
        self.assertFalse((bs.raised(ground, ground) > bs.OCCUPIED_M).any())   # the slope alone: nothing left standing

    def test_a_storey_thrown_up_is_no_collapse(self) -> None:
        bs = self.bs
        sv, _ = self.survey(self.tris['sample:l'], bs.yaw_matrix(0.0))
        built = bs.raised(sv, None)
        after = np.zeros_like(built)
        self.assertFalse(bs.thrown(built, after))
        self.assertFalse(bs.thrown(built, built))
        after.flat[3] = 50.0                                            # 2026-12-22's run: a storey 50 m up, 18 m built
        self.assertTrue(bs.thrown(built, after))

    def test_survey_leaves_out_the_walls_planes(self) -> None:
        # the rays on a wall's plane hit or miss by the convex radius: either way the expected layout scores 1
        bs = self.bs
        tris = self.tris['sample:l']
        sv, pos = self.survey(tris, bs.yaw_matrix(0.0))
        shrunk = bs.Survey(sv.x0, sv.z0, sv.step, {})
        h = sv.heights()
        for j in sv.rows:
            row = ''
            for i in range(h.shape[1]):
                edge = any(0 <= j + dj < h.shape[0] and 0 <= i + di < h.shape[1] and h[j + dj, i + di] == 0
                           for dj, di in ((1, 0), (-1, 0), (0, 1), (0, -1)))
                row += '0' if edge else sv.rows[j][i]
            shrunk.rows[j] = row
        self.assertEqual(bs.survey_scores(tris, shrunk, pos, 0.0)[bs.EXPECTED], 1.0)

    def test_view_error(self) -> None:
        # 2026-12-14: the logged view was the game's own camera's (stale while the camcorder held the view): every
        # silhouette landed off the building and the photos judged nothing
        bs = self.bs
        eye, look = np.array([100.0, 70.0, 100.0]), np.array([100.0, 6.0, 50.0])
        shot = bs.Shot('built', 0, 'x', 0.0, (100.0, 0.0, 50.0), _view_proj(eye, look), eye=tuple(eye), look=tuple(look))
        self.assertIsNone(bs.view_error(shot))
        shot.vp = _view_proj(np.array([-250.0, 2.7, 227.8]), np.array([-300.0, 2.3, 140.0]))
        self.assertIn('not the shot', bs.view_error(shot))
        shot.eye = None
        self.assertEqual(bs.view_error(shot), 'no eye / look logged')

    def test_photo(self) -> None:
        bs = self.bs
        tris = self.tris['sample:l']
        pos = (100.0, 0.0, 50.0)
        eye, look = np.array([100.0, 70.0, 100.0]), np.array([100.0, 6.0, 50.0])
        shot = bs.Shot('built', 0, 'x', 90.0, pos, _view_proj(eye, look))
        size = (640, 360)
        empty = np.full((size[1], size[0], 3), 90, np.uint8)
        for truth, want in ((bs.yaw_matrix(90.0), 'ok'), (bs.yaw_matrix(-90.0), 'wrong')):
            built = empty.copy()
            built[bs.silhouette(tris, truth, pos, shot.vp, size)] = (200, 180, 160)
            v = bs.photo_verdict(bs.photo_scores(tris, empty, built, shot))
            self.assertEqual(v[0], want, v)

    def test_photo_of_a_building_the_ground_s_colour(self) -> None:
        # 2026-12-22: a grey building on sand, half of its pixels under the old fixed level of 40: IoU 0.46, a lead of 0.03, unclear,
        # and the building stood right. The ground 0..6 off from one photo to the next; the exposure turned by the building.
        bs = self.bs
        tris = self.tris['sample:l']
        pos = (100.0, 0.0, 50.0)
        shot = bs.Shot('built', 0, 'x', 90.0, pos, _view_proj(np.array([100.0, 70.0, 100.0]), np.array([100.0, 6.0, 50.0])))
        size = (640, 360)
        rng = np.random.default_rng(1)
        empty = np.full((size[1], size[0], 3), 90, np.uint8)
        for exposure in (0, 15):
            for truth, want in ((bs.yaw_matrix(90.0), 'ok'), (bs.yaw_matrix(-90.0), 'wrong'), (None, 'unclear')):
                built = empty + exposure + rng.integers(0, 7, empty.shape, np.uint8)
                if truth is not None:
                    m = bs.silhouette(tris, truth, pos, shot.vp, size)
                    built[m] = (90 + exposure + rng.integers(16, 60, int(m.sum())))[:, None]
                v = bs.photo_verdict(bs.photo_scores(tris, empty, built, shot))
                self.assertEqual(v[0], want, (exposure, v))

    def test_photo_in_the_sun(self) -> None:
        # 2026-12-24, run 20: the first row on the real ground (the ones before stood on a parked block 600 m down) cast shadows. The
        # shadow lay in the other turns' silhouettes: slot 3's right building got a lead of 0.034, unclear, and the stage failed.
        bs = self.bs
        tris = self.tris['sample:l']
        pos = (100.0, 0.0, 50.0)
        shot = bs.Shot('built', 0, 'x', 90.0, pos, _view_proj(np.array([100.0, 70.0, 100.0]), np.array([100.0, 6.0, 50.0])))
        size = (640, 360)
        rng = np.random.default_rng(1)
        empty = np.clip(np.array([110, 125, 70]) + rng.integers(-15, 16, (size[1], size[0], 1)), 0, 255).astype(np.uint8)
        sils = [bs.silhouette(tris, m, pos, shot.vp, size) for m in bs.hypotheses(90.0).values()]
        every = np.logical_or.reduce(sils)
        for truth, want in ((bs.yaw_matrix(90.0), 'ok'), (bs.yaw_matrix(-90.0), 'wrong'), (None, 'unclear')):
            m = bs.silhouette(tris, truth, pos, shot.vp, size) if truth is not None else np.zeros(size[::-1], bool)
            built = empty.copy()
            shade = every & (np.arange(size[0]) > size[0] // 2)      # the sun from the left
            built[shade] = (empty[shade] * 0.65).astype(np.uint8)
            built[m] = (190, 185, 175)
            v = bs.photo_verdict(bs.photo_scores(tris, empty, built, shot))
            self.assertEqual(v[0], want, v)

    def judged_photo(self, scores: dict[str, float], survey_ok: bool = True) -> dict:
        """judge() of one built slot whose photo scored `scores`."""
        bs = self.bs
        with tempfile.TemporaryDirectory() as d:
            photo = os.path.join(d, 'p.png')
            with open(photo, 'wb') as f:
                f.write(b'x')
            shots = [bs.Shot(label, 1, 'a', 0.0, (0.0, 0.0, 0.0), None, photo=photo) for label in ('empty', 'built')]
            surveys = {('built', 1): bs.Survey(0.0, 0.0, 1.0, {})}
            flat = np.zeros((4, 4, 3), np.uint8)
            survey = {bs.EXPECTED: 1.0, 'rot90/+yaw': 0.5} if survey_ok else {bs.EXPECTED: 0.5, 'rot90/+yaw': 1.0}
            with mock.patch.multiple(bs, parse=lambda _rows: (surveys, shots), survey_scores=lambda *_a: survey, survey_summary=lambda *_a: {},
                                     view_error=lambda _s: None, load_rgb=lambda _p: flat, photo_scores=lambda *_a: scores,
                                     roof_clipped=lambda *_a: 0.0, collapse=lambda _rows: None):
                return bs.judge([], {'a': np.zeros((1, 3, 3))})

    def test_a_photo_that_settles_nothing_is_void_not_wrong(self) -> None:
        bs = self.bs
        self.assertTrue(self.judged_photo({bs.EXPECTED: 0.95, 'rot90/+yaw': 0.6})['ok'])
        void = self.judged_photo({bs.EXPECTED: 0.95, 'rot90/+yaw': 0.92})
        self.assertTrue(void['void'] and not void['ok'] and 'lead 0.030' in void['invalid'][0], void)
        # a failure all the same: hardly a building in the picture, another turn fits better, or the collision stands wrong
        for scores, survey in (({bs.EXPECTED: 0.5, 'rot90/+yaw': 0.48}, True), ({bs.EXPECTED: 0.92, 'rot90/+yaw': 0.95}, True),
                               ({bs.EXPECTED: 0.5, 'rot90/+yaw': 0.95}, True), ({bs.EXPECTED: 0.95, 'rot90/+yaw': 0.92}, False)):
            got = self.judged_photo(scores, survey)
            self.assertFalse(got['ok'] or got.get('void'), (scores, survey, got))

    def test_roof_overexposure_and_rubble(self) -> None:
        bs = self.bs
        tris = self.tris['sample:l']
        pos = (100.0, 0.0, 50.0)
        eye, look = np.array([100.0, 70.0, 100.0]), np.array([100.0, 6.0, 50.0])
        shot = bs.Shot('built', 0, 'x', 0.0, pos, _view_proj(eye, look))
        size = (640, 360)
        empty = np.full((size[1], size[0], 3), 90, np.uint8)
        roof = bs.silhouette(bs.roof_triangles(tris), bs.yaw_matrix(0.0), pos, shot.vp, size)
        self.assertTrue(roof.sum() > 200)
        lit = empty.copy()
        lit[roof] = (150, 140, 120)                                    # the roof as intended: mid-range
        self.assertEqual(bs.roof_clipped(tris, lit, shot), 0.0)
        lit[roof] = (254, 254, 246)                                    # 2026-12-15's live roof
        self.assertGreater(bs.roof_clipped(tris, lit, shot), 0.9)
        # after the hit: the footprint left as empty ground + a scorch mark is no rubble; debris is
        hit = empty.copy()
        mask = bs.footprint_mask(tris, shot, size)
        hit[mask] = (230, 40, 20)                                      # all scorch red
        self.assertEqual(bs.rubble_share(tris, empty, hit, shot), 0.0)
        hit[mask] = (20, 20, 20)                                       # dark debris over the whole footprint
        self.assertGreater(bs.rubble_share(tris, empty, hit, shot), 0.9)
        self.assertEqual(bs.rubble_share(tris, empty, empty, shot), 0.0)

    def test_slab_parts_join_their_building(self) -> None:
        bs = self.bs
        for got, want in (('edf6bldpk_a_0003_s11', 'edf6bldpk_a_0003'), ('edf6bldpk_a_0003_s0_hk', 'edf6bldpk_a_0003_hk'),
                          ('edf6bldpk_a_0003_hk', 'edf6bldpk_a_0003_hk'), ('tower_0007', 'tower_0007')):
            self.assertEqual(bs.SLAB_PART.sub(r'\1\2', got), want)

    def test_parse_pairs_photos(self) -> None:
        bs = self.bs
        rows = ['t SWOBJ tag=survey label=built slot=1 row=0 x0=-27.000 z=-27.000 step=1.00 h=00LL0',
                't SWOBJ tag=survey label=built slot=1 row=1 x0=-27.000 z=-26.000 step=1.00 top=70.5 h=0L.L0',
                't SWOBJ tag=shot label=empty slot=1 stem=a_0 yaw=30.000 pos=(1.000,2.000,3.000) eye=(1,72,53) look=(1,8,3) vp=none',
                't CAMERA photo C:\\g\\Captures\\EDF6_1.png (1920x1080)',
                't SWOBJ tag=shot label=built slot=1 stem=a_0 yaw=30.000 pos=(1.000,2.000,3.000) eye=(1,72,53) look=(1,8,3) vp='
                + ','.join(['1'] * 16),
                't CAMERA photo C:\\g\\Captures\\EDF6_2.png (1920x1080)']
        surveys, shots = bs.parse(rows)
        h = surveys[('built', 1)].heights()
        self.assertEqual(h.shape, (2, 5))
        self.assertEqual(h[0, 2], 21.0)
        self.assertEqual(surveys[('built', 1)].top, 70.5)
        self.assertTrue(math.isnan(h[1, 2]))
        self.assertEqual([(s.label, s.photo, s.size) for s in shots],
                         [('empty', 'C:\\g\\Captures\\EDF6_1.png', (1920, 1080)), ('built', 'C:\\g\\Captures\\EDF6_2.png', (1920, 1080))])
        self.assertIsNone(shots[0].vp)
        self.assertEqual(shots[1].vp.shape, (4, 4))
        self.assertEqual((shots[1].yaw, shots[1].pos), (30.0, (1.0, 2.0, 3.0)))
        self.assertEqual((shots[1].eye, shots[1].look), ((1.0, 72.0, 53.0), (1.0, 8.0, 3.0)))

    def test_nothing_logged_is_not_a_pass(self) -> None:
        # 2026-12-14: the request never reached the plugin, no row logged, and the report said ok with no slot
        bs = self.bs
        row = [('a_0', 0.0), ('b_1', 30.0)]
        report = bs.judge([], {}, None, row)
        self.assertFalse(report['ok'])
        # per slot: empty and built (survey, shot, photo); slot 0 also damaged
        self.assertEqual(sum('no survey' in m for m in report['missing']), 5)
        self.assertEqual(sum('no shot line' in m for m in report['missing']), 5)
        self.assertFalse(bs.judge([], {})['ok'])

    def test_missing_lists_what_is_short(self) -> None:
        bs = self.bs
        with tempfile.TemporaryDirectory() as d:
            photo = os.path.join(d, 'p.png')
            with open(photo, 'wb') as f:
                f.write(b'x')
            rows = []
            # the run's order: every slot empty, every slot built, slot 0 damaged (each photo saved before the next)
            for label, slot, stem, yaw in (('empty', 0, 'a_0', 0), ('empty', 1, 'b_1', 30), ('built', 0, 'a_0', 0),
                                           ('built', 1, 'b_1', -30), ('damaged', 0, 'a_0', 0)):
                rows.append(f't SWOBJ tag=survey label={label} slot={slot} row=0 x0=-1.000 z=-1.000 step=1.00 h=000')
                rows.append(f't SWOBJ tag=shot label={label} slot={slot} stem={stem} yaw={yaw}.000 pos=(0,0,0) '
                            'eye=(0,70,50) look=(0,6,0) vp=none')
                if (label, slot) != ('damaged', 0):
                    rows.append(f't CAMERA photo {photo} (640x360)')
            surveys, shots = bs.parse(rows)
            got = bs.missing(surveys, shots, [('a_0', 0.0), ('b_1', 30.0)])
        self.assertEqual(got, ['damaged slot 0 (a_0@0): no photo logged',
                               'built slot 1 (b_1@30): the shot line is b_1@-30'])

    @staticmethod
    def collapse_rows(parts: int = 4) -> list[str]:
        """A storey collapse as the plugin logs it: building 0 registered, hit, two storeys lost in two bands (the
        lower first), each released, dust, native debris."""
        return [f'[10:00:00.000] SWOBJ tag=row slot=0 stem=a_0 yaw=0.0 parts={parts}',
                '[10:00:01.000] SWOBJ tag=storeys slot=0 record=1234 id=1073741840 parts=4',
                '[10:00:05.000] SWOBJ tag=burst_hit slot=0 stem=a_0',
                '[10:00:05.010] BUILDING CRACK record=1234 parts=1 band=1/2 tips=0 due=+150ms y=3.10',
                '[10:00:05.010] BUILDING FX record=1234 kind=0 at=(1.0,3.1,2.0) mass=900 speed=0.0',
                '[10:00:05.010] BUILDING CRACK record=1234 parts=1 band=2/2 tips=0 due=+300ms y=6.20',
                '[10:00:05.010] BUILDING CRACK record=99 parts=1 band=1/1 tips=0 due=+150ms y=0.00',
                '[10:00:05.200] BUILDING DEBRIS request record=1234 final=0 moved=0 drawn_ms=16',
                '[10:00:05.200] BUILDING RELEASE record=1234 parts=1 tips=0 shatter',
                '[10:00:05.300] BUILDING DEBRIS spawn at=(1.0,3.1,2.0) crash=0000 pieces=12',
                '[10:00:05.350] BUILDING RELEASE record=1234 parts=1 tips=0 shatter']

    def test_storey_collapse_judged_from_the_log(self) -> None:
        bs = self.bs
        got = bs.collapse(self.collapse_rows())
        self.assertTrue(got['ok'], got['why'])
        self.assertEqual((got['cracks'], got['groups'], got['releases'], got['fx_kinds'], got['debris_pieces']), (2, 1, 2, [0], 12))
        # not a storey building, or nothing hit while shooting: nothing to judge
        self.assertIsNone(bs.collapse(self.collapse_rows(parts=1)))
        self.assertIsNone(bs.collapse([r for r in self.collapse_rows() if 'burst_hit' not in r]))

    def test_storey_collapse_failures(self) -> None:
        bs = self.bs
        rows = self.collapse_rows()

        def why(drop=(), swap=None) -> list[str]:
            rs = [r for r in rows if not any(d in r for d in drop)]
            if swap:
                rs = [r.replace(*swap) for r in rs]
            return bs.collapse(rs)['why']
        self.assertIn('not registered', why(drop=('tag=storeys',))[0])
        self.assertTrue(any('no storey lost' in w for w in why(drop=('CRACK record=1234',))))
        self.assertTrue(any('one batch' in w for w in why(drop=('band=2/2',))))
        self.assertTrue(any('lowest first' in w for w in why(swap=('y=6.20', 'y=1.00'))))
        self.assertTrue(any('nothing came loose' in w for w in why(drop=('RELEASE',))))
        self.assertTrue(any('no dust' in w for w in why(drop=('BUILDING FX',))))
        self.assertTrue(any('no native debris' in w for w in why(drop=('DEBRIS spawn',))))
        self.assertTrue(any('no native debris' in w for w in why(swap=('pieces=12', 'pieces=0'))))
        # out of view the stock drops the request: named, and still a failure
        self.assertFalse(any('not in view' in w for w in why(drop=('DEBRIS spawn',))))
        unseen = why(drop=('DEBRIS spawn',), swap=('drawn_ms=16', 'drawn_ms=2400'))
        self.assertTrue(any('no native debris' in w and 'not in view' in w and '2400' in w for w in unseen))
        # lines after the window are not the hit's
        late = rows[:3] + [r.replace('[10:00:05', '[10:00:15') for r in rows[3:]]
        self.assertFalse(bs.collapse(late)['ok'])

    def test_debris_over_the_stock_budget(self) -> None:
        bs = self.bs
        rows = self.collapse_rows()
        self.assertIsNone(bs.over_budget(rows))                        # an old log says no load: nothing is excused
        spawn = '[10:00:05.400] BUILDING DEBRIS spawn at=(1.0,3.1,2.0) crash=0000 pieces={} group=3 load={} live=12'
        self.assertIsNone(bs.over_budget([*rows, spawn.format(3, 5000)]))      # made all the same
        self.assertIsNone(bs.over_budget([*rows, spawn.format(-1, 120)]))      # refused, not for the load: a fault of ours
        self.assertIn('1 次', bs.over_budget([*rows, spawn.format(-1, 5000)]))
        self.assertIsNone(bs.over_budget([spawn.format(-1, 5000), *rows]))     # before the hit
        piece = '[10:00:06.000] BUILDING PIECE crash=1 piece={} body=2 t={} y=1.00 at=(1.00,2.00) v=(0.00,0.00,0.00) kg=5 filter=00000018 load={}'
        self.assertIsNone(bs.over_budget([*rows, *(piece.format(k, 16, 400) for k in range(40))]))   # one frame
        self.assertIsNone(bs.over_budget([*rows, *(piece.format(0, 16 * k, 160) for k in range(40))]))
        self.assertIn('40 帧', bs.over_budget([*rows, *(piece.format(0, 16 * k, 400) for k in range(40))]))

    def test_storey_collapse_needs_its_photos(self) -> None:
        bs = self.bs
        report = bs.judge(self.collapse_rows(), {})
        self.assertFalse(report['ok'])
        self.assertEqual(sorted(w for w in report['collapse']['why']), ['no hit05 photo', 'no hit10 photo', 'no hit20 photo'])


class PackCollision(unittest.TestCase):
    """building_shots.triangles_from_pack / hkcms.shape_triangles on a synthetic collision.hkt (no game): a compound
    whose instances are rotated, scaled and moved, and convex debris bodies at their cinfo positions sharing one hull
    (2026-12-15: the judge picked the reader by trying Cms then Compound, and both read a debris hull as garbage)."""

    @staticmethod
    def collision() -> tuple[bytes, np.ndarray, list]:  # noqa: ANN205
        import hkcms_build
        import hkfile
        from test_map_retile import synthetic_tagfile
        tf = synthetic_tagfile()
        b = hkcms_build.Builder(tf)
        so = b.string_object('tower_0007.tower_0007')
        tri = np.array([[[0, 0, 0], [2, 0, 0], [0, 1, 0]], [[2, 0, 0], [2, 1, 0], [0, 1, 0]]], np.float64)
        meshes = [hkcms_build.make_mesh(*p) for p in hkcms_build.soup_tiles(tri)]
        shapes = [b.mesh(m, so) for m in meshes] * 2                 # the same mesh twice, placed two ways
        comp = b.compound(shapes, [m.domain for m in meshes] * 2, [(m.max_key + 1).bit_length() for m in meshes] * 2,
                          so, [(0.0, 0.0, 0.0), (5.0, 1.0, -3.0)])
        h = math.sqrt(0.5)
        inst = comp.value['instances']['elements'].target
        inst[1]['rotation'].set_vec((0.0, h, 0.0, h))                # 90 degrees about +y
        inst[1]['scale'].set_vec((2.0, 3.0, 1.0))
        inst[1]['flags'].set_int(0x46)
        bodies = hkfile.Physics(tf).bodies()
        bodies[0].value['name'].set_target(tf.string('tower_0007.tower_0007'))
        bodies[0].set_shape(comp)
        for k, pos in ((1, (10.0, 2.0, 0.0)), (2, (-4.0, 6.0, 1.0))):    # the probe's cube hull, shared
            bodies[k].value['name'].set_target(tf.string(f'tower_0007_hk.tower_0007_hk_col|tower_0007_hk00{k}'))
            bodies[k].value['position'].set_vec((*pos, 0.0))
        rot = np.array([[0, 0, 1], [0, 1, 0], [-1, 0, 0]], np.float64)      # the quaternion's matrix
        want = np.concatenate([tri, (tri * (2.0, 3.0, 1.0)) @ rot.T + (5.0, 1.0, -3.0)])
        return tf.write(), want, [(10.0, 2.0, 0.0), (-4.0, 6.0, 1.0)]

    @staticmethod
    def canon(t: np.ndarray) -> list:
        return sorted(tuple(sorted(map(tuple, np.round(x, 3)))) for x in t)

    def test_compound_instances_placed_by_their_transform(self) -> None:
        import hkcms
        import hktag
        hkt, want, _ = self.collision()
        tag, buf = hktag.Tag(hkt), bytearray(hkt)
        item = hkcms.bodies(tag)['tower_0007.tower_0007']
        comp = hkcms.Compound(tag, buf, item)
        self.assertTrue(comp.transformed)
        self.assertEqual(self.canon(comp.triangles()), self.canon(want))
        self.assertEqual(self.canon(hkcms.shape_triangles(tag, buf, item)), self.canon(want))
        self.assertEqual(comp.transforms[1].flags, 0x46)
        # the in-place editors still refuse it: its meshes' space is not the compound's
        self.assertEqual(hkcms.compound_unsupported(tag, buf, item), 'compound instance 1 has a transform')
        with self.assertRaises(NotImplementedError):
            comp.set_heights(lambda p: p[:, 1])

    def test_triangles_from_pack_reads_every_body(self) -> None:
        import bigmap
        import building_shots as bs
        hkt, want, at = self.collision()
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, 'EDF6BLDPK_T.MAD'), 'wb') as f:
                f.write(bigmap.Marc(5, [('collision.hkt', hkt)]).build())
            got = bs.triangles_from_pack(d)
        self.assertEqual(sorted(got), ['tower_0007', 'tower_0007_hk'])
        self.assertEqual(self.canon(got['tower_0007']), self.canon(want))
        hk = got['tower_0007_hk']
        self.assertEqual(hk.shape, (24, 3, 3))                  # two cubes of 6 quad faces, two triangles each
        for k, pos in enumerate(at):                             # each cube (+-1) around its body's position
            cube = hk[12 * k:12 * k + 12].reshape(-1, 3)
            np.testing.assert_allclose(cube.min(0), np.array(pos) - 1, atol=1e-6)
            np.testing.assert_allclose(cube.max(0), np.array(pos) + 1, atol=1e-6)

    def test_no_probe_data_is_a_fail_not_a_judge(self) -> None:
        import building_shots as bs
        rows = ['t SWOBJ refused: not in a mission', 't CMD probe swobj n=4']
        why = bs.no_data(rows)
        self.assertIsNotNone(why)
        self.assertIn('nothing to judge', why)
        self.assertIn('1 SWOBJ', why)
        self.assertIsNone(bs.no_data(['t SWOBJ tag=survey label=empty slot=0 row=0 x0=-1.000 z=-1.000 step=1.00 h=000']))
        # what the run script judges with: FAIL before it reads the pack (a folder without one would raise there)
        with tempfile.TemporaryDirectory() as d:
            report = bs.judge_pack(rows, os.path.join(d, 'no-pack'), d, [('a', 0.0)])
        self.assertEqual(report, {'slots': {}, 'ok': False, 'missing': [why]})


class Slabs(unittest.TestCase):
    """A model is its storey slabs (pylib/building_gen.py slab_parts, structure_data; docs/notes/streamworld-buildings.md)."""

    @staticmethod
    def shapes() -> list:
        out = [bg.place(fp, 'eu', None).shape for fp in bg.sample_footprints()]
        ring = np.array([[0, 0], [60, 0], [60, 40], [0, 40]], np.float64)
        tall = bf.normalise(bf.Footprint('osm:w9', ring, [], 120.0, 'flat', 0.0, 38, 'office', None, 'osm'), bf.Stats())
        return out + [bg.place(tall, 'eu', None).shape]

    def test_a_part_a_slab(self) -> None:
        import building_hk as bh
        for s in self.shapes():
            d = bh.pieces(s, 'x_0000')
            ys = d.ys
            self.assertEqual(len(ys), d.slabs + 1)
            self.assertAlmostEqual(ys[0], 0.0)
            self.assertAlmostEqual(ys[-1], s.height, places=4)
            self.assertLessEqual(d.slabs, bh.MOST_PIECES)
            subs = bh.slab_debris(d, 'x_0000')
            self.assertEqual(len(subs), d.slabs)
            storeys = max(1, round(s.height / bg.STOREY_M))
            if storeys > bh.MOST_PIECES:
                self.assertLess(d.slabs, storeys, 'storeys merge above the piece budget')
            for k, sd in enumerate(subs):
                self.assertEqual(sd.name, f'x_0000_s{k}_hk')
                self.assertEqual((len(sd.bones), len(sd.bodies), len(sd.mapo[1])), (1, 1, 1))
                self.assertEqual(sd.mapo[0], f'x_0000_s{k}_hk.hkt')
                self.assertEqual(sd.bodies[0].name, f'{sd.name}.{sd.name}_col|{sd.bones[0]}')
                pos = np.concatenate([pt.pos for pt in sd.parts])
                for pt in sd.parts:
                    self.assertEqual(set(pt.bone.tolist()), {1})
                    self.assertTrue(pt.tris.max() < len(pt.pos))
                # the piece alone: its vertices in this slab's heights
                self.assertGreaterEqual(pos[:, 1].min(), ys[k] - 1e-4)
                self.assertLessEqual(pos[:, 1].max(), ys[k + 1] + 1e-4)
                # the slab's model and collision: its own walls and caps; only the top one has the roof
                mine = bg.slab_parts(s, ys, k)
                mp = np.concatenate([pt.pos for pt in mine])
                lo = ys[k] - (s.skirt if k == 0 else 0.0)
                hi = ys[k + 1] + (s.roof_height if k == d.slabs - 1 else 0.0)
                self.assertGreaterEqual(mp[:, 1].min(), lo - 1e-4)
                self.assertLessEqual(mp[:, 1].max(), hi + 1e-4)
                texs = {pt.tex for pt in mine}
                self.assertEqual(s.roof_tex in texs, k == d.slabs - 1, (k, texs))
                self.assertEqual(bg.cut_tex(s.roof_tex) in texs, d.slabs > 1)
                col = bg.collision_triangles(mine)
                self.assertGreaterEqual(col[..., 1].min(), lo - 1e-4)
                self.assertLessEqual(col[..., 1].max(), hi + 1e-4)

    def test_tall_building_merges_storeys(self) -> None:
        import building_hk as bh
        s = self.shapes()[-1]
        d = bh.pieces(s, 'x_0001')
        self.assertGreater(round(s.height / bg.STOREY_M), bh.MOST_PIECES)
        self.assertLessEqual(d.slabs, bh.MOST_PIECES)
        self.assertGreater(d.slabs, 1)

    def test_structure_is_valid(self) -> None:
        import building_hk as bh
        import streamworld_props as swp
        for s in self.shapes():
            d = bh.pieces(s, 'x_0000')
            n = d.slabs
            st = bg.structure_data(s, d.ys)
            self.assertEqual((len(st['storeys']), len(st['contacts'])), (n, n - 1))
            if n < 2:
                continue
            part = swp.Part(0, 0.0, -1.0, 0.0, (0.0, 0.0, 0.0), None, tuple(''  for _ in range(6)))
            blob = swp.storey_structure([(tuple(x['lo']), tuple(x['hi']), tuple(x['centre']), x['mass']) for x in st['storeys']],
                                        [(tuple(c['spot']), [tuple(q) for q in c['poly']], c['area']) for c in st['contacts']],
                                        [0] * n)
            self.assertEqual(swp.structure_problems(blob, (part,) * n), [])
            ms = [x['mass'] for x in st['storeys']]
            for k, x in enumerate(st['storeys']):
                self.assertAlmostEqual(x['mass'], s.area() * (d.ys[k + 1] - d.ys[k]), places=2)
            self.assertAlmostEqual(st['storeys'][0]['lo'][1], 0.0)
            self.assertTrue(all(c['area'] > 0 and len(c['poly']) >= 3 for c in st['contacts']))
            self.assertTrue(ms[0] > 0)

    def test_probe_storeys_file(self) -> None:
        # tools/swobj_pack.py storeys_file: what src/streamworld_objects_logic.h FindStoreys reads, each structure the
        # props table's (kind 0 parts: the probe's)
        import struct
        import building_hk as bh
        import streamworld_props as swp
        import swobj_pack
        models, want = {}, {}
        for i, s in enumerate(self.shapes()):
            d = bh.pieces(s, f'x_{i:04d}')
            st = bg.structure_data(s, d.ys)
            models[f'x_{i:04d}'] = {'parts': [{'mdb': f'x_{i:04d}_s{k}.mdb'} for k in range(d.slabs)], 'structure': st if d.slabs > 1 else None}
            if d.slabs > 1:
                want[f'x_{i:04d}'] = d.slabs
        blob = swobj_pack.storeys_file(models)
        self.assertEqual(blob[:4], b'SWST')
        version, count = struct.unpack_from('<II', blob, 4)
        self.assertEqual((version, count), (1, len(want)))
        at, got = 12, {}
        part = swp.Part(0, 0.0, -1.0, 0.0, (0.0, 0.0, 0.0), None, tuple('' for _ in range(6)))
        while at < len(blob):
            stem = blob[at:at + 48].rstrip(b'\0').decode()
            n, = struct.unpack_from('<I', blob, at + 48)
            st = blob[at + 52:at + 52 + n]
            self.assertEqual(swp.structure_problems(st, (part,) * want[stem]), [])
            got[stem] = want[stem]
            at += 52 + n
        self.assertEqual((at, got), (len(blob), want))
        with self.assertRaises(ValueError):
            swobj_pack.storeys_file({'y': {'parts': [{}, {}], 'structure': None}})


class Debris(unittest.TestCase):
    """The prefractured `_hk` pieces (pylib/building_hk.py)."""

    def test_clip_shares_the_crossing(self) -> None:
        import building_hk as bh
        # two triangles sharing the diagonal, cut at x = 0.5: each half one region bounded by 5 edges (the cut side
        # split where the diagonal meets it), nothing along the diagonal
        tris = np.array([[[0, 0], [1, 0], [1, 1]], [[0, 0], [1, 1], [0, 1]]], np.float64)
        cells = bh.cell_polys(tris, np.array([0.0, 0.5, 1.0]), np.array([0.0, 1.0]))
        self.assertEqual(sorted(cells), [(0, 0), (1, 0)])
        for polys in cells.values():
            self.assertAlmostEqual(sum(bh._area(q) for q in polys), 0.5)
            self.assertEqual(len(bh.boundary(polys)), 5)
            rings = bh.loops(bh.boundary(polys))                   # chained again: the half square, 4 corners
            self.assertEqual([len(r) for r in rings], [4])
            self.assertAlmostEqual(sum(bh._area(np.array(t)) for t in bh.caps(rings)), 0.5)
        # a courtyard: the hole stays a hole under its outline
        sq = np.array([[0, 0], [4, 0], [4, 4], [0, 4]], np.float64)
        hole = np.array([[1, 1], [1, 3], [3, 3], [3, 1]], np.float64)
        self.assertAlmostEqual(sum(bh._area(np.array(t)) for t in bh.caps([sq, hole])), 12.0)

    def test_pieces_fill_the_building(self) -> None:
        import building_hk as bh
        import mapo_hk
        for fp in bg.sample_footprints():
            s = bg.place(fp, 'eu', None).shape
            d = bh.pieces(s, 'x_0000')
            n = len(d.bones)
            self.assertTrue(1 <= n <= bh.MOST_PIECES, n)
            self.assertLessEqual(n, d.cells[0] * d.cells[1] * d.slabs)      # an L leaves cells empty
            self.assertEqual(n % d.slabs, 0)
            self.assertEqual((len(d.bodies), len(d.mapo[1])), (n, n))
            # the building's own textures; its broken faces the same darkened (no shared placeholder material)
            own = {bg.facade_tex(s), s.roof_tex}
            self.assertTrue({pt.tex for pt in d.parts} <= own | {bg.cut_tex(t) for t in own}, {pt.tex for pt in d.parts})
            if d.slabs > 1:
                self.assertIn(bg.cut_tex(s.roof_tex), {pt.tex for pt in d.parts})
            up = [pt for pt in d.parts if pt.tex == s.roof_tex][0]
            area = 0.0
            for t in up.tris:
                a, b, c = up.pos[t].astype(np.float64)
                area += 0.5 * float(np.cross(b - a, c - a)[1])
            o, hs = bh.debris_rings(s)                                           # the top slab's tops: the footprint
            want = abs(bf.area(o)) - sum(abs(bf.area(h)) for h in hs)           # (simplified by DEBRIS_TOL)
            self.assertAlmostEqual(area, want, delta=1e-3 * want)
            self.assertAlmostEqual(want, s.area(), delta=0.05 * s.area())
            self.assertEqual(d.cells, (1, 1))                                    # a piece is a whole storey
            pos = np.concatenate([pt.pos for pt in d.parts])
            lo, hi = s.outer().min(0), s.outer().max(0)
            self.assertGreaterEqual(pos[:, 1].min(), -1e-4)
            self.assertLessEqual(pos[:, 1].max(), s.height + 1e-4)
            self.assertTrue(np.all(pos[:, 0] >= lo[0] - 1e-4) and np.all(pos[:, 0] <= hi[0] + 1e-4))
            bone = np.concatenate([pt.bone for pt in d.parts])
            self.assertEqual(set(bone.tolist()), set(range(1, n + 1)))
            for k, body in enumerate(d.bodies):
                p = pos[bone == k + 1]
                box = (p.min(0) + p.max(0)) / 2
                self.assertTrue(np.allclose(body.position, box, atol=1e-4), (k, body.position, box))
                self.assertEqual(body.name, f'x_0000_hk.x_0000_hk_col|{d.bones[k]}')
                pts = np.frombuffer(d.mapo[1][k][2], np.float16).reshape(-1, 4)[:, :3].astype(np.float64)
                self.assertTrue(np.allclose(pts.max(0), (p.max(0) - p.min(0)) / 2, atol=0.02))
            self.assertEqual(d.mapo[0], 'x_0000_hk.hkt')
            self.assertEqual(mapo_hk.read(mapo_hk.write([d.mapo]))[0][0], 'x_0000_hk.hkt')

    @staticmethod
    def _model(d):  # noqa: ANN001, ANN205
        """debris_mdb of `d`, read back."""
        from types import SimpleNamespace
        import building_hk as bh
        scene = SimpleNamespace(textures={pt.tex: SimpleNamespace(name=f'x_{pt.tex}', mode='opaque') for pt in d.parts})
        files = SimpleNamespace(normal='x_n.dds', rmo='x_rmo.dds', albedo=lambda n: f'{n}.dds')
        return mdb.mdb_read(bh.debris_mdb(d, scene, files))

    def _on_bodies(self, d) -> None:  # noqa: ANN001
        """The CrashModel puts piece k's rigid body at its bone's local transform (0x12F330; the cinfo's position is not
        read) with the shape round it: that box must be where the piece is drawn, and the bind pose undo it."""
        import graft_pure
        m = self._model(d)
        drawn = graft_pure.skinned_points(m)
        for k, body in enumerate(d.bodies):
            b = m.bones[k + 1]
            local, inv = np.array(b.local).reshape(4, 4), np.array(b.inv_bind).reshape(4, 4)
            self.assertTrue(np.allclose(local[3, :3], body.position, atol=1e-4), (d.name, k, local[3], body.position))
            self.assertTrue(np.allclose(local[:3, :3], np.eye(3)))
            self.assertTrue(np.allclose(local @ inv, np.eye(4), atol=1e-4), (d.name, k))
            p = np.array(drawn[k + 1])
            hull = np.asarray(body.points, np.float64) + local[3, :3]
            self.assertTrue(np.all(hull.min(0) >= p.min(0) - 0.05) and np.all(hull.max(0) <= p.max(0) + 0.05),
                            (d.name, k, hull.min(0), hull.max(0), p.min(0), p.max(0)))
            if k:                                    # (bone 1's bounds are the whole mesh's, as the stock's)
                self.assertTrue(np.allclose(b.centre[:3], (p.min(0) + p.max(0)) / 2, atol=1e-3), 'the box: model space')

    def test_a_piece_s_body_is_where_it_is_drawn(self) -> None:
        import building_hk as bh
        import worldsurface_trees as wt
        for fp in bg.sample_footprints():
            d = bh.pieces(bg.place(fp, 'eu', None).shape, 'x_0000')
            self._on_bodies(d)
            for one in bh.slab_debris(d, 'x_0000'):
                self._on_bodies(one)
        for kind, slope in wt.variants():
            self._on_bodies(wt._debris(kind, slope))

    def test_a_bone_off_its_body_is_a_problem(self) -> None:
        import dataclasses
        from types import SimpleNamespace
        import building_hk as bh
        d = bh.pieces(bg.place(bg.sample_footprints()[0], 'eu', None).shape, 'x_0000')
        m = self._model(d)
        bodies = [SimpleNamespace(name=b.name, position=b.position) for b in d.bodies]
        kids = [n.lower() for n in d.bones]
        self.assertEqual(bh.problems('x', m, bodies, kids), [])
        m.bones[1] = dataclasses.replace(m.bones[1], local=mdb.ident(), inv_bind=mdb.ident())
        self.assertEqual(len(bh.problems('x', m, bodies, kids)), 1)

    @unittest.skipUnless(GAME, 'needs the game (a stock map with _hk debris)')
    def test_stock_bones_sit_on_their_bodies(self) -> None:
        import bigmap
        import edf41_maps
        import hkfile
        read = edf41_maps.Archives(GAME).read
        at = {}
        for b in hkfile.Physics(hkfile.read(bigmap.Marc.parse(read('NW_DANTI01.MAD')).get('collision.hkt'))).bodies():
            if b.name and '|' in b.name:
                at[(b.name.lower().split('.', 1)[0], b.name.lower().rsplit('|', 1)[1])] = b.position
        same = other = 0
        for f in mdb.rab_read(read('NW_DANTI01.RAB')).files:
            if not f.name.lower().endswith('_hk.mdb'):
                continue
            m = mdb.mdb_read(f.data)
            for b in m.bones:
                p = at.get((f.name.lower()[:-4], (m.names[b.name] or '').lower()))
                if p is None or max(map(abs, p)) < 0.3:
                    continue
                if np.allclose(b.local[12:15], p, atol=0.05):
                    same += 1
                else:
                    other += 1
        self.assertGreater(same, 1000)
        self.assertLess(other, 0.02 * same)

    def test_tall_building_stays_in_budget(self) -> None:
        import building_hk as bh
        ring = np.array([[0, 0], [60, 0], [60, 40], [0, 40]], np.float64)
        fp = bf.normalise(bf.Footprint('osm:w9', ring, [], 120.0, 'flat', 0.0, 38, 'office', None, 'osm'), bf.Stats())
        d = bh.pieces(bg.place(fp, 'eu', None).shape, 'x_0001')
        self.assertLessEqual(len(d.bones), bh.MOST_PIECES)
        self.assertGreater(d.slabs, 1)


class MapoHk(unittest.TestCase):
    """map.mapo's +0x58 table (pylib/mapo_hk.py): the debris pieces' support points."""

    def test_support_points_of_a_box(self) -> None:
        import mapo_hk
        lo, hi = np.array([-1.0, -2.0, -0.5]), np.array([3.0, 2.0, 0.5])
        hull = np.array([[x, y, z] for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])])
        pts, v = mapo_hk.support_points(hull, 0.01)
        self.assertEqual(pts.shape, (6, 3))
        self.assertAlmostEqual(pts[0, 0], -1.01)        # least x, pushed out along -x
        self.assertAlmostEqual(pts[5, 2], 0.51)         # greatest z, pushed out along +z
        self.assertAlmostEqual(v, 0.5 * float(np.linalg.norm(hi - lo + 0.02)), places=6)

    def test_write_read(self) -> None:
        import mapo_hk
        pts, v = mapo_hk.support_points(np.array([[0, 0, 0], [1, 2, 3]]), 0.0)
        data, tail = mapo_hk.child_bytes(pts, v)
        mo = mapo_hk.write([('a_hk.hkt', [('a_hk1', 6, data, tail), ('a_hk2', 6, data, tail)]), ('b_hk.hkt', [])])
        got = mapo_hk.read(mo)
        self.assertEqual([(n, [k[0] for k in kids]) for n, kids in got], [('a_hk.hkt', ['a_hk1', 'a_hk2']), ('b_hk.hkt', [])])
        self.assertTrue(np.allclose(got[0][1][1][1], pts))
        self.assertEqual(got[0][1][0][2], (np.float32(v), np.float32(v)))
        self.assertEqual(mapo_hk.read(mapo_hk.write([])), [])

    @unittest.skipUnless(GAME, 'needs the game (a stock map with _hk debris)')
    def test_stock_floats_are_the_runtime_ones(self) -> None:
        # the stock exporter's floats are what 0x1317E0 computes from the box shape: half the support points' box
        import struct
        import bigmap
        import edf41_maps
        import hkfile
        import map_underlay
        import mapo_hk
        read = edf41_maps.Archives(GAME).read
        recs = {}
        for name, kids in mapo_hk.read(bigmap.Marc.parse(read('NW_DANTI01.MAC')).get('map.mapo')):
            for cname, _, fl in kids:
                recs[(name.lower().rsplit('.', 1)[0], cname.lower())] = fl[0]
        _, ci = map_underlay._cinfos(hkfile.read(bigmap.Marc.parse(read('NW_DANTI01.MAD')).get('collision.hkt')))
        compared = 0
        for j in range(ci.count):
            nm = ci[j]['name'].string().lower()
            shp = ci[j]['shape'].target
            if '|' not in nm or shp.type.full_name != 'hknpBoxShape':
                continue
            want = recs.get((nm.split('.', 1)[0], nm.rsplit('|', 1)[1]))
            if want is None:
                continue
            hull = shp.value['hull'].target
            hv = np.frombuffer(b''.join(bytes(hull[k].raw) for k in range(hull.count)), np.float32).reshape(-1, 3)
            _, v = mapo_hk.support_points(hv, struct.unpack('<f', bytes(shp.value['convexRadius'].raw))[0])
            self.assertAlmostEqual(v, want, delta=1e-5 * max(1.0, want), msg=nm)
            compared += 1
        self.assertGreater(compared, 1000)


if __name__ == '__main__':
    unittest.main()
