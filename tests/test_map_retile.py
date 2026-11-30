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

if __name__ == '__main__':
    unittest.main()
