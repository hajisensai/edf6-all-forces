"""pylib/hkcms.py triangle_values and pylib/map_retile.py (the ground collision of a city block cut into XZ cells), and
the city-block underlay on top of them. Synthetic data only (a collision.hkt made of the frozen_collision_probe type
table plus the two types the mesh writer needs): runs without the game. The last class reads the player's game
(skipped without it)."""
from __future__ import annotations

import os
import sys
import unittest

import numpy as np

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
import bigmap  # noqa: E402
import gamedir  # noqa: E402
import hkcms  # noqa: E402
import hkcms_build  # noqa: E402
import hkfile  # noqa: E402
import hktag  # noqa: E402
import map_retile as mr  # noqa: E402
import map_underlay as mu  # noqa: E402


def synthetic_tagfile() -> hkfile.Tagfile:
    """A tagfile of the probe's type table (compressed mesh, compound, bodies) with hkStringObject and the u64 type of the
    mesh writer, and its three sample bodies (shapes: the cube hull)."""
    import frozen_collision_probe
    return with_writer_types(hkfile.read(frozen_collision_probe._sample()[0]))


def with_writer_types(tf: hkfile.Tagfile) -> hkfile.Tagfile:
    """`tf` with the types the mesh writer needs that the file may lack."""
    def add(name: str, kind: int, size: int, members=()) -> None:  # noqa: ANN001
        t = hkfile.Type(name)
        t.has_body = True
        t.body_flags = 0x01 | 0x08 | (0x20 if members else 0)
        t.subtype_flags, t.pointee, t.size, t.align_raw, t.parent = kind, None, size, 4, None
        t.members = [hkfile.Member(n, 0, o, m) for n, o, m in members]
        tf.types.add(t)
    if tf.types.find('unsigned long long') is None:
        add('unsigned long long', hkfile.INT, 8)
    if tf.types.find('hkStringObject') is None:
        add('hkStringObject', hkfile.RECORD, 4, [('string', 0, tf.types.get('hkStringPtr'))])
    return tf


def make_body(tf: hkfile.Tagfile, k: int, name: str, tris: np.ndarray, values: np.ndarray | None = None,
              compound: bool = False, quads: bool = False) -> None:
    """Body k of `tf` renamed `name` with the compressed mesh of `tris` (n, 3, 3) as its shape (<= one section)."""
    b = hkcms_build.Builder(tf)
    so = b.string_object(name)
    parts = hkcms_build.soup_tiles(tris, values, quads)
    meshes = [hkcms_build.make_mesh(v, p, vals) for v, p, vals in parts]
    shapes = [b.mesh(m, so) for m in meshes]
    body = hkfile.Physics(tf).bodies()[k]
    body.value['name'].set_target(tf.string(name))
    if compound or len(shapes) > 1:
        body.set_shape(b.compound(shapes, [m.domain for m in meshes],
                                  [(m.max_key + 1).bit_length() for m in meshes], so))
    else:
        body.set_shape(shapes[0])


def read_body(hkt: bytes, name: str) -> tuple[np.ndarray, np.ndarray]:
    """(triangles, material values) of the body `name`, a mesh or a compound of meshes."""
    tag = hktag.Tag(hkt)
    item = hkcms.bodies(tag)[name]
    buf = bytearray(hkt)
    cls = hkcms.Cms if tag.item(item)[0] == 'hknpCompressedMeshShape' else hkcms.Compound
    obj = cls(tag, buf, item)
    return obj.triangles(), obj.triangle_values()


class TriangleValues(unittest.TestCase):
    def test_values_follow_the_triangles(self) -> None:
        """make_mesh(values=...) written, Cms.triangle_values read back: one value per triangle in triangles()'s order
        (a quad's two triangles share its value), runs of equal values and all."""
        verts = np.array([[0, 0, 0], [1, 0, 0], [0, 0, 1], [1, 0, 1], [2, 0, 0], [2, 0, 1], [3, 0, 0]], dtype=float)
        prims = np.array([[0, 1, 2, 2], [1, 3, 2, 2], [1, 4, 5, 3], [4, 6, 5, 5], [0, 1, 3, 2]])
        values = np.array([0, 0, 7, 300, 4])
        tf = synthetic_tagfile()
        b = hkcms_build.Builder(tf)
        m = hkcms_build.make_mesh(verts, prims, values)
        hkfile.Physics(tf).bodies()[0].set_shape(b.mesh(m, b.string_object('x')))
        tris, vals = read_body(tf.write(), hkfile.Physics(tf).bodies()[0].name)
        self.assertEqual(len(tris), m.num_triangles)
        self.assertEqual(list(vals), [0, 0, 7, 7, 300, 4, 4])

    def test_values_survive_soup_tiles(self) -> None:
        """soup_tiles splits a soup into parts and keeps each triangle's value with it."""
        rng = np.random.default_rng(1)
        n = 700
        base = rng.uniform(0, 100, (n, 3))
        tris = np.stack([base, base + (1, 0, 0), base + (0, 0, 1)], 1)
        vals = rng.integers(0, 6, n).astype(np.uint16)
        tf = synthetic_tagfile()
        make_body(tf, 0, 'soup.node', tris, vals)
        got_t, got_v = read_body(tf.write(), 'soup.node')
        self.assertEqual(len(got_t), n)
        a, b = np.argsort(got_t[:, 0, 0]), np.argsort(tris[:, 0, 0])
        np.testing.assert_allclose(got_t[a], tris[b], atol=1e-3)
        np.testing.assert_array_equal(got_v[a], vals[b])

def field(n: int, step: float, x0: float = 0.0, z0: float = 0.0, ys=lambda x, z: 0.0) -> np.ndarray:  # noqa: ANN001
    """An n x n lattice of `step` metre cells, two triangles each, facing up."""
    def p(i: int, j: int) -> tuple[float, float, float]:
        x, z = x0 + i * step, z0 + j * step
        return (x, float(ys(x, z)), z)
    out = []
    for i in range(n):
        for j in range(n):
            out.append((p(i, j), p(i, j + 1), p(i + 1, j)))
            out.append((p(i + 1, j), p(i, j + 1), p(i + 1, j + 1)))
    return np.array(out, dtype=np.float64)


class Retile(unittest.TestCase):
    def test_cut_conserves_area_and_values(self) -> None:
        """Random triangles across many cells (some along a boundary, some vertical): every piece in one cell, the XZ
        area of each material value unchanged, the winding kept."""
        rng = np.random.default_rng(7)
        tri = rng.uniform(-40, 90, (300, 3, 3))
        tri[:20, :, 0] = np.round(tri[:20, :, 0] / mr.TILE_CITY) * mr.TILE_CITY         # vertices on the x boundaries
        tri[20:30, :, 2] = tri[20:30, 0:1, 2]                        # vertical walls (zero XZ area on z)
        val = rng.integers(0, 6, 300).astype(np.uint16)
        cut, cv = mr.cut_cells(tri, val)
        self.assertGreater(len(cut), len(tri))
        for axis in (0, 2):
            lo = np.floor(cut[:, :, axis].min(1) / mr.TILE_CITY + 1e-9)
            hi = np.ceil(cut[:, :, axis].max(1) / mr.TILE_CITY - 1e-9)
            self.assertTrue(((hi - lo) <= 1).all(), 'a piece across a cell boundary')
        a, b = mr.area_by_value(tri, val), mr.area_by_value(cut, cv)
        self.assertEqual(set(a), set(b))
        for v in a:
            self.assertAlmostEqual(a[v], b[v], delta=1e-6 * max(a[v], 1.0))
        ny = lambda t: np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])[:, 1]   # noqa: E731
        self.assertAlmostEqual(float(ny(tri).sum()), float(ny(cut).sum()), places=6)

    def test_retile_keeps_everything_but_the_shape(self) -> None:
        tf = synthetic_tagfile()
        tris = np.concatenate([field(4, 20.0), field(4, 20.0, 80.0, 0.0, lambda x, z: 0.5 * np.sin(x))])
        vals = np.arange(len(tris)) % 3 * 2                            # values 0, 2, 4
        make_body(tf, 0, 'blk_fld.fld1', tris, vals)
        before_cinfo = [(b.name, b.material_id, b.filter_info, b.motion_type) for b in hkfile.Physics(tf).bodies()]
        hkt = tf.write()
        self.assertEqual(mr.targets(hkt, {'blk_fld'}), ['blk_fld.fld1'])
        stat0 = mr.body_stats(hkt, {'blk_fld'})
        self.assertEqual(stat0['blk_fld.fld1'].kind, 'mesh')
        new, done = mr.retile(hkt, {'blk_fld'})
        self.assertEqual([d.name for d in done], ['blk_fld.fld1'])
        out = new.write()
        self.assertEqual([(b.name, b.material_id, b.filter_info, b.motion_type) for b in hkfile.Physics(new).bodies()],
                         before_cinfo)
        stat1 = mr.body_stats(out, {'blk_fld'})
        st = stat1['blk_fld.fld1']
        self.assertEqual(st.kind, 'compound')
        self.assertTrue(st.tiled)
        self.assertEqual(st.cells, done[0].cells)
        self.assertGreater(st.cells, 8)
        self.assertEqual(mr.compare(stat0, stat1), [])
        # the other bodies are what they were
        self.assertEqual(mr.body_stats(out, {'tracking_radar'}), mr.body_stats(hkt, {'tracking_radar'}))
        # a second retile finds nothing to do
        again, done2 = mr.retile(out, {'blk_fld'})
        self.assertIsNone(again)
        self.assertEqual(done2, [])

    def test_a_crowded_cell_is_split(self) -> None:
        """More triangles in one cell than a section holds: several meshes in that cell, each a direct instance of the
        compound (flags 0x40), none outside its cell."""
        tf = synthetic_tagfile()
        tris = field(32, 1.4, 16.0, 16.0)                             # 2048 triangles over 16..60.8 m, a corner in each of 4 cells
        comp, cells, meshes, after = mr.ground_compound(hkcms_build.Builder(tf), tris, np.zeros(len(tris), np.uint16), 'g')
        self.assertEqual(cells, 4)
        self.assertGreater(after, len(tris))
        hkfile.Physics(tf).bodies()[0].set_shape(comp)
        st = mr.body_stats(tf.write(), {hkfile.Physics(tf).bodies()[0].name.split('.')[0].lower()})
        s0 = next(iter(st.values()))
        self.assertTrue(s0.tiled)
        self.assertEqual((s0.cells, s0.instances), (cells, meshes))
        self.assertGreater(meshes, cells, 'a cell over the section limit is split into several meshes')
        self.assertEqual({i['flags'].int() for i in comp.value['instances']['elements'].target}, {0x40})

    def test_a_tiled_compound_is_left_alone(self) -> None:
        tf = synthetic_tagfile()
        make_body(tf, 0, 'blk.fld', field(1, 20.0), compound=True)     # a compound of one mesh inside the cell (0, 0)
        hkt = tf.write()
        self.assertEqual(mr.targets(hkt, {'blk'}), [])
        self.assertEqual(mr.untiled(hkt, {'blk'}), {})
        self.assertEqual(mr.retile(hkt, {'blk'}), (None, []))

    def test_a_stock_compound_ground_is_cut_too(self) -> None:
        """A compound whose instance reaches over cells (a stock ground piece) is cut into cells like a single mesh; until
        then `untiled` names it."""
        tf = synthetic_tagfile()
        tris = field(6, 20.0)
        vals = np.arange(len(tris)) % 3
        make_body(tf, 0, 'blk.fld', tris, vals, compound=True)
        hkt = tf.write()
        self.assertEqual(mr.targets(hkt, {'blk'}), ['blk.fld'])
        self.assertIn('blk', mr.untiled(hkt, {'blk'}))
        new, done = mr.retile(hkt, {'blk'})
        out = new.write()
        self.assertEqual(mr.untiled(out, {'blk'}), {})
        self.assertEqual(mr.compare(mr.body_stats(hkt, {'blk'}), mr.body_stats(out, {'blk'})), [])
        self.assertEqual(mr.retile(out, {'blk'}), (None, []))

    def test_folded_and_concave_quads_stay_triangles(self) -> None:
        for last in ((0, 1, 1), (.8, 0, .3), (-1, 0, -.5)):
            a, b, c = (0, 0, 0), (1, 0, 0), (1, 0, 1)
            tris = np.array([[a, b, c], [a, c, last]], dtype=float)
            parts = hkcms_build.soup_tiles(tris, np.array([9, 9]), quads=True)
            self.assertEqual(sum(len(p) for _, p, _ in parts), 2)
            v, p, val = parts[0]
            np.testing.assert_allclose(v[p[:, :3]], tris)
            np.testing.assert_array_equal(p[:, 2], p[:, 3])
            self.assertEqual(val.tolist(), [9, 9])

    def test_split_quads_respect_section_limit(self) -> None:
        verts = np.array([[0, 0, 0], [1, 0, 0], [1, 0, 1], [0, 1, 1]], float)
        quads = np.tile(np.arange(4), (127, 1))
        values = np.arange(127, dtype=np.uint16)
        parts = hkcms_build._collision_quads([(verts, quads, values)])
        self.assertEqual([len(p) for _, p, _ in parts], [127, 127])
        np.testing.assert_array_equal(np.concatenate([v for _, _, v in parts]), np.repeat(values, 2))

    def test_quads_keep_triangles_and_values(self) -> None:
        """soup_tiles(quads=True) joins triangles of one value that share an edge: fewer primitives, the same triangles
        (winding included), each with its value."""
        tris = field(8, 5.0, 0.0, 0.0, lambda x, z: 0.3 * x)
        vals = (np.arange(len(tris)) // 16 % 3).astype(np.uint16)
        plain = hkcms_build.soup_tiles(tris, vals)
        quad = hkcms_build.soup_tiles(tris, vals, quads=True)
        self.assertLess(sum(len(p) for _, p, _ in quad), sum(len(p) for _, p, _ in plain))
        tf = synthetic_tagfile()
        make_body(tf, 0, 'q.node', tris, vals, quads=True)
        got_t, got_v = read_body(tf.write(), 'q.node')
        self.assertEqual(len(got_t), len(tris))
        key = lambda t: sorted(map(tuple, np.round(t, 3).reshape(3, 3).tolist()))   # noqa: E731
        want = {tuple(map(tuple, key(t))): int(v) for t, v in zip(tris, vals)}
        self.assertEqual(len(want), len(tris))
        for t, v in zip(got_t, got_v):
            self.assertEqual(want[tuple(map(tuple, key(t)))], int(v))
        ny = lambda t: np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])[:, 1]   # noqa: E731
        self.assertTrue((ny(got_t) > 0).all() == (ny(tris) > 0).all())


GAME = gamedir.find()
BASE_MAP = 'IG_2000MCITY'       # a stock map whose collision file holds every type the underlay writes (a few seconds)


def city_mad(n: int = 6, step: float = 20.0) -> bytes:
    """A MAD whose collision has one city ground block `blk.fld` (an n x n lattice, hilly, material values 0-3, one mesh section), 120 x 120 m
    by default (over AREA_MIN): the type table and the first body's cinfo are a stock map's (the height field needs the
    game's own types), the body count one."""
    import make_map_underlay as mmu
    base = bigmap.Marc.parse(mmu.Maps(GAME).read_stock(f'{BASE_MAP}.MAD')).get('collision.hkt')
    tf = with_writer_types(hkfile.read(base))
    scene = tf.root_variant('hknpPhysicsSceneData')
    system = scene.value['systemDatas'].target[0].target
    cinfos = system.value['bodyCinfos'].target
    one = tf.new(cinfos.type, 1)
    cinfos.copy_element(0, one, 0)
    system.value['bodyCinfos'].set_target(one)
    tris = field(n, step, 0.0, 0.0, lambda x, z: 0.8 * np.sin(x / 9) * np.cos(z / 11))
    vals = (tris[:, 0, 0] > 60).astype(np.uint16) + 2 * (tris[:, 0, 2] > 90).astype(np.uint16)
    make_body(tf, 0, 'blk.fld', tris, vals)
    return hkcms_build.write_mad(tf.write())


def lookup_of(places: int = 1, basements=()) -> mu.MapLookup:  # noqa: ANN001
    at = [((0.0, 0.0, 0.0), (0.0, 0.0, 0.0))] * places
    return mu.MapLookup([], {'blk': at}, ['blk'], {'blk': places}, list(basements))


class CityQuads(unittest.TestCase):
    """The per-quad clearance of the field of a city block (no game files)."""

    def test_per_quad_clearance(self) -> None:
        """Ground over a lower floor plate: the quads over the plate (the ground is not the lowest collision there) and
        outside the ground keep `clear`, the others lie CLEAR under it; never over a triangle."""
        ground = field(10, 4.0)                                       # 40 x 40 m at y = 0
        plate = field(3, 4.0, 0.0, 0.0, lambda x, z: -5.0)             # a floor 12 x 12 m under the ground
        tri = np.concatenate([ground, plate])
        g = mu.Grid.over(tri.reshape(-1, 3).min(0), tri.reshape(-1, 3).max(0), 2.0)
        info: dict = {}
        h, touched, _ = mu.solve(tri, g, mu.CITY_CLEAR, ground, None, info)
        self.assertEqual(mu.above(tri, g, h + mu.CLEAR - 1e-4), 0)
        self.assertAlmostEqual(float(h[15, 15]), -mu.CLEAR, places=6)      # (30, 30): CLEAR under the ground
        self.assertLess(float(h[2, 2]), -5.0 - mu.CITY_CLEAR + 1e-6)       # (4, 4): over the plate
        self.assertGreater(info['clear_quads'], 0)
        self.assertGreater(info['city_quads'], 0)
        self.assertEqual(info['clear_quads'] + info['city_quads'], int(touched.sum()))

    def test_forced_quads_keep_city_clear(self) -> None:
        ground = field(10, 4.0)
        g = mu.Grid.over(ground.reshape(-1, 3).min(0), ground.reshape(-1, 3).max(0), 2.0)
        mask = mu.footprint_mask(g, [(20.0, 20.0, 5.0, 3.0, 1.0, 0.0)], (0.0, 0.0, 0.0), (0.0, 0.0, 0.0))
        self.assertTrue(mask[10, 10] and mask[12, 10] and not mask[10, 4] and not mask[3, 3])
        h, _, _ = mu.solve(ground, g, mu.CITY_CLEAR, ground, mask)
        self.assertAlmostEqual(float(h[10, 10]), -mu.CITY_CLEAR, places=6)
        self.assertAlmostEqual(float(h[3, 3]), -mu.CLEAR, places=6)
        # a footprint turned 90 degrees about the vertical covers the other way round
        turned = mu.footprint_mask(g, [(20.0, 20.0, 5.0, 3.0, 0.0, 1.0)], (0.0, 0.0, 0.0), (0.0, 0.0, 0.0))
        self.assertTrue(turned[10, 12] and not turned[12, 10] and turned[10, 10])


@unittest.skipUnless(GAME, 'needs the game (a stock collision file for the height field types)')
class CityBlock(unittest.TestCase):
    """A city ground block through map_underlay.build: retiled, CLEAR under the ground, CITY_CLEAR under a basement."""

    def test_fmb_mixed_ground_and_ledge(self) -> None:
        """A distant raised part of one FMB collision mesh must not keep its flat, diggable part solid."""
        import make_destruct_data as dd
        tf = hkfile.read(bigmap.Marc.parse(city_mad()).get('collision.hkt'))
        flat = field(4, 4.)
        ledge = field(1, 4., 8., 8., lambda x, z: 3.)        # over GAP_MOST: stays when the flat part is dug
        tris = np.concatenate([flat, ledge])
        materials = np.repeat([2, 5], [len(flat), len(ledge)])
        make_body(tf, 0, 'tile.ground', tris, materials, compound=True)
        original = hkfile.Physics(tf).bodies()[0].shape.value['instances']['elements'].target
        self.assertEqual(original.count, 1)
        original[0]['destructionTag'].set_int(81)
        mad = hkcms_build.write_mad(tf.write())
        lookup = mu.MapLookup(['tile'], {'tile': [((0., 0., 0.), (0., 0., 0.))]})
        result, rep = mu.build(mad, lookup)
        self.assertEqual(rep.pieces[0].split, 1)
        (gaps, boxes), = dd.ground_gaps(result, {'tile'})['tile']
        self.assertEqual(len(gaps), 2)
        self.assertLessEqual(gaps[0], mu.GAP_MOST)
        self.assertGreater(gaps[1], mu.GAP_MOST)
        # each part's XZ box (model space) holds its triangles: the flat 16 m square, the ledge's 4 m one
        np.testing.assert_allclose(boxes[0], (0., 0., 16., 16.), atol=1e-4)
        np.testing.assert_allclose(boxes[1], (8., 8., 12., 12.), atol=1e-4)
        hkt = bigmap.Marc.parse(result).get('collision.hkt')
        shape = hkfile.Physics(hkfile.read(hkt)).body('tile.ground').shape
        self.assertEqual([e['destructionTag'].int() for e in shape.value['instances']['elements'].target], [81, 81])
        new_tris, new_materials = read_body(hkt, 'tile.ground')
        np.testing.assert_allclose(new_tris[new_materials == 2, :, 1], 0., atol=1e-5)
        np.testing.assert_allclose(new_tris[new_materials == 5, :, 1], 3., atol=1e-5)
        self.assertEqual(len(new_tris), len(tris))
        self.assertEqual(mu.build(result, lookup)[0], result)

    def test_build_retiles_and_underlays(self) -> None:
        mad = city_mad()
        lookup = lookup_of(1, [(30.0, 30.0, 6.0, 6.0, 1.0, 0.0)])
        out, rep = mu.build(mad, lookup, stats=True)
        p = rep.pieces[0]
        self.assertEqual((p.model, p.retiled), ('blk', 1))
        self.assertGreaterEqual(p.cells, 9)                            # 120 m / 32 m: 4 x 4 cells
        self.assertGreater(p.clear_quads, 0)
        self.assertGreater(p.basement_quads, 0)
        self.assertGreater(p.city_quads, 0)
        self.assertEqual(p.above, 0)
        self.assertEqual(mu.verify(out)[0], [])
        hkt0, hkt1 = (bigmap.Marc.parse(m).get('collision.hkt') for m in (mad, out))
        self.assertEqual(mr.compare(mr.body_stats(hkt0, {'blk'}), mr.body_stats(hkt1, {'blk'})), [])
        self.assertTrue(mr.body_stats(hkt1, {'blk'})['blk.fld'].tiled)
        # the field lies CLEAR under the ground away from the basement, CITY_CLEAR under it
        gaps = p.gaps
        self.assertAlmostEqual(float(np.percentile(gaps, 50)), mu.CLEAR, delta=0.02)
        self.assertGreaterEqual(float(gaps.max()), mu.CITY_CLEAR - 1e-3)

    def test_stable_under_repeated_build_and_strip(self) -> None:
        mad = city_mad()
        lookup = lookup_of(1, [(30.0, 30.0, 6.0, 6.0, 1.0, 0.0)])
        out, _ = mu.build(mad, lookup)
        again, rep = mu.build(out, lookup)
        self.assertEqual(again, out)
        self.assertTrue(rep.already)
        bare = mu.strip(out)                                           # without the field, the ground stays retiled
        self.assertFalse(mu.underlaid(bare))
        self.assertEqual(mu.strip(bare), bare)
        self.assertEqual(mu.build(bare, lookup)[0], out)
        self.assertEqual(mu.build(bare, lookup)[1].retiled, [])        # nothing left to cut

    def test_a_block_placed_twice_is_not_dug(self) -> None:
        mad = city_mad()
        out, rep = mu.build(mad, lookup_of(2))
        self.assertEqual(rep.pieces[0].retiled, 0)
        self.assertTrue(any('placed 2 times' in n for n in rep.notes))
        self.assertTrue(mr.body_stats(bigmap.Marc.parse(out).get('collision.hkt'), {'blk'})['blk.fld'].kind == 'mesh')
        self.assertTrue(mu.underlaid(out))


class Made(unittest.TestCase):
    """map_retile.made: within it a soup of the same content is meshed once (the meshes shared, read-only), the same
    meshes as without it; another soup is meshed anew; outside it nothing is kept."""

    def test_same_soup_meshed_once(self) -> None:
        rng = np.random.default_rng(3)
        tri = rng.uniform(0, 20, (200, 3, 3))
        val = rng.integers(0, 4, 200).astype(np.uint16)
        plain = mr._meshes(tri, val)
        with mr.made():
            first = mr._meshes(tri, val)
            again = mr._meshes(tri.copy(), val.copy())
            other = mr._meshes(tri[:100], val[:100])
        self.assertIsNone(mr._MADE)
        self.assertEqual(len(first), len(plain))
        for a, b in zip(first, plain):
            for f in ('domain', 'sv', 'pos', 'prims', 'values', 'boxes', 'num_triangles', 'max_key'):
                self.assertTrue(np.array_equal(getattr(a, f), getattr(b, f)), f)
            self.assertFalse(a.pos.flags.writeable)
        self.assertTrue(all(a is b for a, b in zip(first, again)))
        self.assertFalse(any(a is b for a in first for b in other))


if __name__ == '__main__':
    unittest.main()
