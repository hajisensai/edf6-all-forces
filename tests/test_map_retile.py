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


def synthetic_tagfile() -> hkfile.Tagfile:
    """A tagfile of the probe's type table (compressed mesh, compound, bodies) with hkStringObject and the u64 type of the
    mesh writer, and its three sample bodies (shapes: the cube hull)."""
    import frozen_collision_probe
    tf = hkfile.read(frozen_collision_probe._sample()[0])

    def add(name: str, kind: int, size: int, members=()) -> None:  # noqa: ANN001
        t = hkfile.Type(name)
        t.has_body = True
        t.body_flags = 0x01 | 0x08 | (0x20 if members else 0)
        t.subtype_flags, t.pointee, t.size, t.align_raw, t.parent = kind, None, size, 4, None
        t.members = [hkfile.Member(n, 0, o, m) for n, o, m in members]
        tf.types.add(t)
    add('unsigned long long', hkfile.INT, 8)
    add('hkStringObject', hkfile.RECORD, 4, [('string', 0, tf.types.get('hkStringPtr'))])
    return tf


def make_body(tf: hkfile.Tagfile, k: int, name: str, tris: np.ndarray, values: np.ndarray | None = None,
              compound: bool = False) -> None:
    """Body k of `tf` renamed `name` with the compressed mesh of `tris` (n, 3, 3) as its shape (<= one section)."""
    b = hkcms_build.Builder(tf)
    so = b.string_object(name)
    parts = hkcms_build.soup_tiles(tris, values)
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
        tri[:20, :, 0] = np.round(tri[:20, :, 0] / 16) * 16         # vertices on the x boundaries
        tri[20:30, :, 2] = tri[20:30, 0:1, 2]                        # vertical walls (zero XZ area on z)
        val = rng.integers(0, 6, 300).astype(np.uint16)
        cut, cv = mr.cut_cells(tri, val)
        self.assertGreater(len(cut), len(tri))
        for axis in (0, 2):
            lo = np.floor(cut[:, :, axis].min(1) / 16 + 1e-9)
            hi = np.ceil(cut[:, :, axis].max(1) / 16 - 1e-9)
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
        tris = field(16, 1.0, 0.5, 0.5)                                # 512 triangles, all in the cell (0, 0)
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

    def test_a_compound_ground_is_left_alone(self) -> None:
        tf = synthetic_tagfile()
        make_body(tf, 0, 'blk.fld', field(4, 20.0), compound=True)     # already a compound of one mesh
        hkt = tf.write()
        self.assertEqual(mr.targets(hkt, {'blk'}), [])
        self.assertEqual(mr.retile(hkt, {'blk'}), (None, []))


if __name__ == '__main__':
    unittest.main()
