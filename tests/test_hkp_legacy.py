"""pylib/hkp_legacy.py: the ported maps' Havok 2014 / 2015 collision converted to EDF6's Havok 2020 file at install
(docs/re/legacy-map-collision-re.md). The first class needs no game files: a hull too big for Havok cut into pieces whose
union is the hull (Qhull volumes), a flat leaf as its polygon's triangles. The second needs the player's game (the donor
NW_SUIDEN.MAD; skipped without it): EDF5's NG_DLC_EDFROOM03 (its 2015 MAD is in edf5port/dlc) converted, verify finding
nothing, the bytes the registry's kind 'havok' entry names (a changed converter must update edf5port/dlc/registry.json:
make_edf5_dlc.py, or the script in that docstring), and verify catching what a wrong conversion would do (a filter, a
convex leaf grown, a cut piece lost, flat triangles lost); the 4.1 maps the install converted (Mods/MAP, if any) the
same way."""
from __future__ import annotations

import os
import sys
import unittest
from unittest import mock

import numpy as np

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
sys.path[:0] = [os.path.join(ROOT, 'pylib'), os.path.join(ROOT, 'tools')]
import bigmap  # noqa: E402
import gamedir  # noqa: E402
import hkp_legacy as hl  # noqa: E402
import hkshape  # noqa: E402

READ = hl.read                  # the real reader (the mutation test patches hl.read)

try:
    from scipy.spatial import ConvexHull
except ImportError:          # verify's dependency (a developer tool): the real-file checks need it
    ConvexHull = None


def _ball(n: int, seed: int) -> np.ndarray:
    rng = np.random.default_rng(seed)
    p = rng.normal(size=(n, 3))
    return (p / np.linalg.norm(p, axis=1)[:, None] * np.array([3.0, 1.0, 0.5])).astype(np.float32).astype(np.float64)


@unittest.skipUnless(ConvexHull, 'needs scipy')
class Portable(unittest.TestCase):
    def test_small_hull_is_one_piece(self) -> None:
        p = _ball(40, 1)
        pieces = hl.split_hull(p)
        self.assertEqual(len(pieces), 1)
        self.assertIs(pieces[0], p)

    def test_split_hull_is_exact(self) -> None:
        p = _ball(700, 2)              # some 600 hull vertices: beyond Havok's 252
        with self.assertRaises(hkshape.HullError):
            hkshape.build_hull(p.tolist())
        pieces = hl.split_hull(p)
        self.assertGreater(len(pieces), 2)
        whole = ConvexHull(p).volume
        total = 0.0
        for q in pieces:
            hkshape.build_hull(q.tolist())                     # each one Havok can store
            self.assertLessEqual(ConvexHull(np.concatenate([p, q])).volume, whole * (1 + 1e-6))   # inside
            total += ConvexHull(q).volume
        self.assertAlmostEqual(total, whole, delta=whole * 1e-5)    # and covering it

    def test_flat_triangles(self) -> None:
        a = np.radians(np.arange(0, 360, 30))
        ring = np.stack([np.cos(a), np.zeros_like(a), np.sin(a)], 1) * 2.0
        rot = np.array(hkshape.quat_matrix((0.2, 0.3, 0.1, 0.927)))
        rot = np.linalg.qr(rot)[0]
        pts = ring @ rot.T + np.array([10.0, 5.0, -3.0])
        with self.assertRaises(hkshape.HullError):
            hkshape.build_hull(pts.tolist())
        t = hl.flat_triangles(np.concatenate([pts, pts[:3] * 0.5 + pts[3:6] * 0.5]))   # interior points dropped
        self.assertEqual(len(t), 10)
        self.assertAlmostEqual(hl._area(t), 0.5 * 12 * 4 * np.sin(np.radians(30)), places=4)
        with self.assertRaises(ValueError):
            hl.flat_triangles(np.array([[0.0, 0, 0], [1, 0, 0], [2, 0, 0]]))

    def test_no_convex_piece_sentinel_primitives(self) -> None:
        import hkcms_build
        # Back-to-back triangles (a, b, 4) and (a, 4, b) must never pair into (a, b, 4, b)
        # (Havok 0x15B29D0 treats prim[1]==prim[3] && prim[2]==4 as a convex piece -> NULL m_shape -> 0xED5C5C).
        t = np.array([[0, 1, 2], [0, 2, 3], [0, 3, 4], [0, 4, 1], [0, 1, 4]], dtype=np.int64)
        prims, _ = hkcms_build.pair_triangles(t, np.zeros(len(t), dtype=np.uint16))
        self.assertFalse((prims[:, 1] == prims[:, 3]).any())
        # Sliver triangles collapsing two vertices on rounding must be dropped rather than emitting (a, 4, 4, 4).
        tris = np.array([
            [[0.0, 0.0, 0.0], [1.0, 0.0, 0.0], [0.0, 0.0, 1.0]],
            [[0.0, 0.0, 0.0], [1.0, 0.0, 1.0], [1.0, 0.0, 1.0 + 1e-9]],
        ])
        tiles = hkcms_build.soup_tiles(tris, quads=True)
        self.assertEqual(len(tiles), 1)
        verts, p, v = tiles[0]
        self.assertEqual(len(p), 1)
        m = hkcms_build.make_mesh(verts, p, v)
        self.assertEqual(m.num_triangles, 1)
        with self.assertRaises(ValueError):
            hkcms_build.make_mesh(np.zeros((5, 3)), np.array([[0, 1, 4, 1]], dtype=np.int64))

    def test_bake_pose_transforms_leaves_and_resets_body(self) -> None:
        rot = np.array([[0.0, 0.0, 1.0], [0.0, 1.0, 0.0], [-1.0, 0.0, 0.0]])
        pos = np.array([1.0, 2.0, 0.3])
        c = hl.Convex(np.array([[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0], [0.0, 0.0, 0.0]]), 0.05)
        t = np.array([[[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]]])
        body = hl.Body('sk_valleybridge1.col', 0, 5, 0.0, rot, pos, hl.Leaves([c], [t]))
        baked = hl._bake_pose(body)
        np.testing.assert_allclose(baked.position, np.zeros(3))
        np.testing.assert_allclose(baked.rotation, np.eye(3))
        assert baked.leaves is not None
        np.testing.assert_allclose(baked.leaves.convex[0].points, c.points @ rot.T + pos)
        np.testing.assert_allclose(baked.leaves.triangles[0], t @ rot.T + pos)


GAME = gamedir.find()
ROOM = 'MAP/NG_DLC_EDFROOM03.MAD'


def _donor() -> bytes:
    import make_map_underlay
    return bigmap.Marc.parse(make_map_underlay.Maps(GAME).read_stock(hl.DONOR_MAD)).get('collision.hkt')


@unittest.skipUnless(GAME and ConvexHull, 'needs the game (Chunk02.cpk) and scipy')
class RealFiles(unittest.TestCase):
    donor: bytes
    room: bytes

    @classmethod
    def setUpClass(cls) -> None:
        import edf5_dlc
        cls.donor = _donor()
        e = edf5_dlc.registry()['files'][ROOM]
        cls.entry = e
        cls.room_mad = edf5_dlc.unpack_blob(e['source'], edf5_dlc.registry()['blobs'][e['source']], edf5_dlc._read_data)
        cls.room = bigmap.Marc.parse(cls.room_mad).get('collision.hkt')

    def test_edf5_map_converts_to_registry_bytes(self) -> None:
        import edf5_dlc
        from modfiles import sha256
        self.assertEqual(self.entry['kind'], 'havok')
        self.assertTrue(hl.is_legacy(self.room_mad))
        e6 = edf5_dlc.Edf6(GAME)
        d = self.entry['donor']
        self.assertEqual(edf5_dlc.source_problems(e6, ROOM, self.entry), [])
        mad = hl.convert_mad(self.room_mad, e6.read(d['archive'], d['path']))
        self.assertFalse(hl.is_legacy(mad))
        self.assertEqual((sha256(mad), len(mad)), (self.entry['sha'], self.entry['size']),
                         'the converter changed: update edf5port/dlc/registry.json (make_edf5_dlc.py)')
        out = bigmap.Marc.parse(mad).get('collision.hkt')
        self.assertEqual(hl.verify(self.room, out), [])

    def _subset(self, keep) -> hl.Read:  # noqa: ANN001
        r = READ(self.room)
        r.bodies = [b for b in r.bodies if keep(b)]
        return r

    def test_verify_catches_mutations(self) -> None:
        full = READ(self.room)
        split = [b.name for b in full.bodies if b.leaves and any(len(c.points) > 252 for c in b.leaves.convex)]
        flat = [b.name for b in full.bodies if b.leaves and b.motion_type == 0 and any(
            c.radius == 0 and len(c.points) >= 3 and np.linalg.matrix_rank(c.points - c.points[0], 1e-6) < 3
            for c in b.leaves.convex)]
        convex = [b.name for b in full.bodies if b.leaves and b.leaves.convex and b.name not in split][:5]
        self.assertTrue(split and flat and convex, (split, flat, convex))
        names = set(split[:1] + flat[:1] + convex)
        sub = self._subset(lambda b: b.name in names)

        def run(mutate_read=None, **patches) -> list[str]:  # noqa: ANN001, ANN003
            def conv_read(_hkt: bytes) -> hl.Read:
                r = self._subset(lambda b: b.name in names)
                if mutate_read:
                    mutate_read(r)
                return r
            with mock.patch.multiple(hl, read=conv_read, **patches):
                out, _ = hl.convert(self.room, self.donor)
            with mock.patch.object(hl, 'read', lambda _h: sub):
                return hl.verify(self.room, out)

        self.assertEqual(run(), [])

        def filt(r: hl.Read) -> None:
            r.bodies[0].filter_info ^= 1
        self.assertTrue(any('collisionFilterInfo' in p for p in run(filt)))

        def grow(r: hl.Read) -> None:
            b = next(b for b in r.bodies if b.name == convex[0])
            c = b.leaves.convex[0]
            c.points = (c.points - c.points.mean(0)) * 1.01 + c.points.mean(0)
        self.assertTrue(any('outside every leaf' in p for p in run(grow)))

        real_split = hl.split_hull
        self.assertTrue(any('convex volume' in p for p in run(split_hull=lambda p: real_split(p)[:-1] if len(p) > 252
                                                              else real_split(p))))
        real_flat = hl.flat_triangles
        self.assertTrue(any('triangle' in p for p in run(flat_triangles=lambda p: real_flat(p)[:-1] if len(p) > 3
                                                         else real_flat(p))))

    def test_installed_41_maps(self) -> None:
        import edf41_maps
        mods = os.path.join(GAME, 'Mods', 'MAP')
        done = 0
        for name in ('IG_HORNETCAVE01', 'NW_UNDERGROUND01'):
            path = os.path.join(mods, f'{name}.MAD')
            if name not in edf41_maps.MAPS or not os.path.isfile(path):
                continue
            with open(path, 'rb') as f:
                mad = f.read()
            if not hl.is_legacy(mad):
                continue                    # installed by this version: already converted
            hkt = bigmap.Marc.parse(mad).get('collision.hkt')
            out, rep = hl.convert(hkt, self.donor)
            self.assertEqual(hl.verify(hkt, out), [], name)
            self.assertEqual(rep.skipped, 0)
            done += 1
        if not done:
            self.skipTest('no 4.1 map with its legacy MAD in Mods/MAP')


if __name__ == '__main__':
    unittest.main()
