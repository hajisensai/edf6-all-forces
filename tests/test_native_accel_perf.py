"""Exact equivalence checks between the native C++ accelerators / vectorized paths and their pure-Python references."""
from __future__ import annotations

import math
import struct
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import numpy as np

import cockpits
import edf6native
import hkcms
import import_navmesh
import nav_obstacles
import obj_model as om
from mdb import Mesh, VElem
from mdb_jet import pack_vertex


def _copy_tiles(tiles: list[dict]) -> list[dict]:
    return [
        {
            'tx': t['tx'], 'tz': t['tz'],
            'bmin': t['bmin'].copy(), 'bmax': t['bmax'].copy(),
            'verts': t['verts'].copy(),
            'polys': [list(p) for p in t['polys']],
        }
        for t in tiles
    ]


class NativeEquivalenceTests(unittest.TestCase):
    def setUp(self) -> None:
        self.assertIsNotNone(edf6native.lib(), 'edf6cmpl.dll must be built for native equivalence tests')

    def test_nav_divide_ring_matches_python(self) -> None:
        rng = np.random.default_rng(42)
        for n in (5, 12, 13, 16, 21, 32):
            for _ in range(15):
                angles = np.sort(rng.uniform(0, 2 * math.pi, size=n))
                radii = rng.uniform(5.0, 20.0, size=n)
                ring = np.column_stack([np.cos(angles) * radii, np.sin(angles) * radii])
                native_res = import_navmesh.divided(ring, most=12)
                with patch.object(edf6native, 'lib', return_value=None):
                    py_res = import_navmesh.divided(ring, most=12)
                self.assertEqual(native_res, py_res)

    def test_nav_partition_matches_python(self) -> None:
        # 4x4 grid of quads across [0, 40] x [0, 40]
        xs = np.linspace(0.0, 40.0, 5, dtype='<f4')
        zs = np.linspace(0.0, 40.0, 5, dtype='<f4')
        verts = np.array([[x, 0.0, z] for z in zs for x in xs], dtype='<f4')
        polys = []
        for r in range(4):
            for c in range(4):
                i0 = r * 5 + c
                polys.append([i0, i0 + 5, i0 + 6, i0 + 1])
        base = [{
            'tx': 0, 'tz': 0,
            'bmin': verts.min(axis=0), 'bmax': verts.max(axis=0),
            'verts': verts, 'polys': polys,
        }]
        hulls = [
            np.array([[7.5, 6.2], [18.3, 6.2], [18.3, 17.4], [7.5, 17.4]], dtype=np.float64),
            np.array([[18.0, 14.0], [29.7, 15.1], [28.2, 26.8], [17.1, 25.4]], dtype=np.float64),
            np.array([[2.0, 22.0], [11.0, 22.0], [11.0, 35.0], [2.0, 35.0]], dtype=np.float64),
        ]
        buildings = [
            SimpleNamespace(record=10 + k, base_y=0.0, height=12.0, hulls=[h])
            for k, h in enumerate(hulls)
        ]
        t_nat = _copy_tiles(base)
        t_py = _copy_tiles(base)
        nav_obstacles.partition(t_nat, buildings, radius=0.6)
        with patch.object(edf6native, 'lib', return_value=None):
            nav_obstacles.partition(t_py, buildings, radius=0.6)
        np.testing.assert_array_equal(t_nat[0]['verts'], t_py[0]['verts'])
        self.assertEqual(t_nat[0]['polys'], t_py[0]['polys'])
        np.testing.assert_array_equal(t_nat[0]['records'], t_py[0]['records'])

    def test_cockpit_exposed_matches_python(self) -> None:
        # Closed cube [-1, 1]^3 minus one open window face on +Z
        corners = np.array([
            [-1, -1, -1], [1, -1, -1], [1, 1, -1], [-1, 1, -1],
            [-1, -1,  1], [1, -1,  1], [1, 1,  1], [-1, 1,  1],
        ], dtype=np.float64)
        faces = [
            (0, 1, 2), (0, 2, 3),  # -Z
            (0, 4, 5), (0, 5, 1),  # -Y
            (2, 6, 7), (2, 7, 3),  # +Y
            (0, 3, 7), (0, 7, 4),  # -X
            (1, 5, 6), (1, 6, 2),  # +X
            (4, 5, 6),             # half of +Z
        ]
        tris = corners[np.array(faces)]
        rng = np.random.default_rng(123)
        pts = rng.uniform(-1.5, 1.5, size=(500, 3))
        nat = cockpits.exposed(tris, pts)
        with patch.object(edf6native, 'lib', return_value=None):
            py = cockpits.exposed(tris, pts)
        np.testing.assert_array_equal(nat, py)

    def test_obj_model_build_meshes_matches_reference(self) -> None:
        rng = np.random.default_rng(7)
        nv = 120
        verts = [
            om.Vertex(
                tuple(rng.uniform(-5.0, 5.0, 3).tolist()),
                om.norm(tuple(rng.uniform(-1.0, 1.0, 3).tolist())),
                tuple(rng.uniform(0.0, 1.0, 2).tolist()),
            )
            for _ in range(nv)
        ]
        tris = [(i, (i + 1) % nv, (i + 2) % nv) for i in range(nv)]
        # Add duplicate and degenerate triangles
        tris.append((0, 1, 2))
        tris.append((1, 2, 0))
        tris.append((5, 5, 6))
        part = om.Part('p', 'm', verts, tris)
        skins = [((i % 5, 0.7), ((i + 1) % 5, 0.3)) if i % 3 == 0 else ((i % 4, 1.0),) for i in range(nv)]

        for pos_fmt, vsize in ((7, 44), (1, 52)):
            off_n = 8 if pos_fmt == 7 else 16
            elems = [
                VElem(pos_fmt, 0, 0, 'POSITION'),
                VElem(7, off_n, 0, 'NORMAL'),
                VElem(7, off_n + 8, 0, 'TANGENT'),
                VElem(7, off_n + 16, 0, 'BINORMAL'),
                VElem(12, off_n + 24, 0, 'TEXCOORD'),
                VElem(21, off_n + 32, 0, 'BLENDINDICES'),
            ]
            # Add BLENDWEIGHT too
            elems.append(VElem(1, off_n + 36, 0, 'BLENDWEIGHT'))
            full_vsize = off_n + 52
            tmpl = Mesh(bytes((0, 1, 1, 0)), 0, 0, full_vsize, elems, 0, b'', b'')
            got = om.build_meshes(tmpl, [(part, skins)], 3, extent=0.0)
            self.assertEqual(len(got), 1)

            # Reference pure-Python pack_vertex + drawn_triangles
            frames = om.tangent_frames(part)
            packed = {}

            def ref_vertex(i: int) -> bytes:
                if i not in packed:
                    packed[i] = pack_vertex(elems, full_vsize, om._row(elems, part.verts[i], frames[i], skins[i]))
                return packed[i]

            seen: set = set()
            at = ({1: '<4f', 7: '<4e'}[pos_fmt], 0)
            rows, idx, infl = [], [], 1
            remap: dict[int, int] = {}
            for t in om.drawn_triangles(part.tris, ref_vertex, at, seen):
                for i in t:
                    if i not in remap:
                        remap[i] = len(rows)
                        rows.append(ref_vertex(i))
                        infl = max(infl, len(skins[i]))
                    idx.append(remap[i])
            self.assertEqual(got[0].vdata, b''.join(rows))
            self.assertEqual(got[0].indices, struct.pack(f'<{len(idx)}H', *idx))
            self.assertEqual(got[0].flags, bytes((0, 1, infl, 0)))

    def test_hkcms_fast_triangles_direct(self) -> None:
        lib = edf6native.lib()
        # Construct minimal synthetic packed+shared section arrays and compare C++ vs formula.
        lo = np.array([-10.0, -5.0, -20.0], dtype=np.float64)
        hi = np.array([10.0, 15.0, 20.0], dtype=np.float64)
        # 1 section of 48 bytes: parms at 0 (24B), fp at 24, fs at 28, fpr at 32, npk at 36, npr at 37
        sec = bytearray(48)
        parms = (1.0, 2.0, 3.0, 0.01, 0.02, 0.03)
        struct.pack_into('<6fIII', sec, 0, *parms, 0, 0, 0)
        sec[36] = 3  # numPackedVertices
        sec[37] = 3  # numPrimitives (1 tri, 1 DEAD, 1 quad mixing packed+shared)
        sec_arr = np.frombuffer(sec, dtype=np.uint8)
        pv = np.array([
            (10) | (20 << 11) | (30 << 22),
            (100) | (200 << 11) | (300 << 22),
            (500) | (600 << 11) | (700 << 22),
        ], dtype='<u4')
        sv = np.array([
            (1000) | (2000 << 21) | (3000 << 42),
        ], dtype='<u8')
        svi = np.array([0], dtype='<u2')
        prims = np.array([
            [0, 1, 2, 2],           # triangle
            [0xDE, 0xAD, 0xDE, 0xAD],  # DEAD_PRIM
            [0, 1, 2, 3],           # quad using shared vertex 3 -> svi[0] -> sv[0]
        ], dtype=np.uint8)
        out = np.empty((6, 3, 3), dtype=np.float64)
        got = lib.edf6_hkcms_triangles(
            lo.ctypes.data, hi.ctypes.data,
            sec_arr.ctypes.data, 1, 48,
            0, 24, 28, 32, 36, 37,
            prims.ctypes.data, 3, svi.ctypes.data, 1, pv.ctypes.data, 3, sv.ctypes.data, 1,
            out.ctypes.data, 6,
        )
        self.assertEqual(got, 3)
        pf = [float(np.float32(x)) for x in parms]
        p0 = np.array([pf[0] + 10 * pf[3], pf[1] + 20 * pf[4], pf[2] + 30 * pf[5]])
        p1 = np.array([pf[0] + 100 * pf[3], pf[1] + 200 * pf[4], pf[2] + 300 * pf[5]])
        p2 = np.array([pf[0] + 500 * pf[3], pf[1] + 600 * pf[4], pf[2] + 700 * pf[5]])
        s0 = lo + np.array([1000, 2000, 3000], dtype=np.float64) * (hi - lo) / np.array([hkcms.Q21, hkcms.Q21, hkcms.Q22])
        expected = np.array([[p0, p1, p2], [p0, p1, p2], [p0, p2, s0]])
        np.testing.assert_array_equal(out[:3], expected)


if __name__ == '__main__':
    unittest.main()
