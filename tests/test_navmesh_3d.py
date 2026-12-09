"""Tests for 3D tiled Recast NavMesh baking and multi-section Havok HKT/NVMD serialization."""
from __future__ import annotations

from collections import deque
import os
import sys
import tempfile
import unittest
from unittest.mock import patch

import numpy as np

import edf6native
import import_navmesh
import nvmd


def _quad(p0, p1, p2, p3) -> np.ndarray:
    return np.array([[p0, p1, p2], [p0, p2, p3]], dtype=np.float32)


def _tris_to_indexed(tri_list: list[np.ndarray]) -> tuple[np.ndarray, np.ndarray]:
    t = np.concatenate(tri_list, axis=0)
    verts = t.reshape(-1, 3)
    idx = np.arange(len(verts), dtype=np.int32).reshape(-1, 3)
    return verts, idx


def _build_global_face_graph(nav: import_navmesh.TiledNavMesh) -> tuple[dict[tuple[int, int], list[tuple[int, int]]], dict[tuple[int, int], np.ndarray]]:
    """Build adjacency graph across ALL sections (interior opposite edges + cross-section streamingSets)."""
    adj: dict[tuple[int, int], list[tuple[int, int]]] = {}
    centres: dict[tuple[int, int], np.ndarray] = {}
    for si, sec in enumerate(nav.sections):
        for fi in range(sec.nfaces):
            key = (si, fi)
            adj[key] = []
            st = int(sec.poly_starts[fi])
            k = int(sec.poly_nverts[fi])
            centres[key] = sec.vertices[sec.edge_a[st:st + k]].mean(axis=0)
        for ei in range(len(sec.opposite)):
            opp = int(sec.opposite[ei])
            if opp >= 0:
                fa = int(sec.edge_face[ei])
                fb = int(sec.edge_face[opp])
                adj[(si, fa)].append((si, fb))
    for (a_sec, b_sec), conns in nav.mesh_connections.items():
        for af, _ae, bf, _be in conns:
            adj[(a_sec, af)].append((b_sec, bf))
            adj[(b_sec, bf)].append((a_sec, af))
    return adj, centres


def _nearest_face(
    centres: dict[tuple[int, int], np.ndarray],
    target: tuple[float, float, float],
    y_range: tuple[float, float] | None = None,
) -> tuple[int, int]:
    t = np.array(target, dtype=np.float32)
    keys = [k for k, c in centres.items() if y_range is None or (y_range[0] <= c[1] <= y_range[1])]
    return min(keys, key=lambda k: float(np.linalg.norm(centres[k] - t)))


def _reachable(adj: dict[tuple[int, int], list[tuple[int, int]]], start: tuple[int, int], goal: tuple[int, int]) -> bool:
    seen = {start}
    q = deque([start])
    while q:
        cur = q.popleft()
        if cur == goal:
            return True
        for nxt in adj[cur]:
            if nxt not in seen:
                seen.add(nxt)
                q.append(nxt)
    return False


class NvmdMultiSectionTest(unittest.TestCase):
    def test_sections_roundtrip(self) -> None:
        for count in (1, 4, 16):
            blob = nvmd.sections(count)
            self.assertEqual(nvmd.validate(blob, expected_sections=count), count)
        with self.assertRaises(ValueError):
            nvmd.sections(0)


# The installer bakes the big map's navmesh (make_bigmap.build_navmesh) and bundles no scipy (build_release.py
# GENERATOR_EXCLUDES): the bake must not import it (2026-12-10: the 9836fbd installer failed "No module named 'scipy'").
NO_SCIPY = {'scipy': None, 'scipy.sparse': None, 'scipy.sparse.csgraph': None, 'scipy.ndimage': None}


class ComponentsTest(unittest.TestCase):
    def test_labels_by_lowest_node(self) -> None:
        n, label = import_navmesh.components(7, np.array([5, 1, 3, 6]), np.array([1, 2, 4, 6]))
        self.assertEqual(n, 4)
        self.assertEqual(label.tolist(), [0, 1, 1, 2, 2, 1, 3])
        n, label = import_navmesh.components(3, np.zeros(0, np.int64), np.zeros(0, np.int64))
        self.assertEqual((n, label.tolist()), (3, [0, 1, 2]))

    def test_matches_scipy(self) -> None:
        try:
            from scipy.sparse import coo_matrix
            from scipy.sparse.csgraph import connected_components
        except ImportError:
            self.skipTest('needs scipy to compare with')
        rng = np.random.default_rng(1210)
        for n, m in ((1, 0), (50, 20), (400, 300), (3000, 2900), (3000, 6000)):
            a, b = rng.integers(0, n, m), rng.integers(0, n, m)
            want = connected_components(coo_matrix((np.ones(m, np.uint8), (a, b)), shape=(n, n)), directed=False)
            got = import_navmesh.components(n, a, b)
            self.assertEqual(got[0], want[0])
            self.assertEqual(got[1].tolist(), want[1].tolist())


def _tile(tx: int, tz: int, quads: list[list[tuple[float, float]]]) -> dict:
    """A baker tile (import_navmesh._parse_nvbk's dict) of flat quads at y = 0, each a loop of (x, z) corners."""
    verts: list[tuple[float, float, float]] = []
    polys = []
    for quad in quads:
        loop = []
        for x, z in quad:
            if (x, 0.0, z) not in verts:
                verts.append((x, 0.0, z))
            loop.append(verts.index((x, 0.0, z)))
        polys.append(loop)
    return {'tx': tx, 'tz': tz, 'verts': np.asarray(verts, '<f4'), 'polys': polys,
            'bmin': np.asarray([tx * 10.0, 0.0, tz * 10.0], '<f4'), 'bmax': np.asarray([tx * 10.0 + 10, 0.0, tz * 10.0 + 10], '<f4')}


def _connection_mismatches(nav) -> list[tuple[int, int, int]]:
    """The streamingSet connections whose two edges are not the same segment reversed (import_navmesh.verify's check)."""
    bad = []
    for (a, b), conns in nav.mesh_connections.items():
        sa, sb = nav.sections[a], nav.sections[b]
        for k, (_, ae, _, be) in enumerate(conns):
            pa0, pa1 = sa.vertices[sa.edge_a[ae]], sa.vertices[sa.edge_b[ae]]
            pb0, pb1 = sb.vertices[sb.edge_a[be]], sb.vertices[sb.edge_b[be]]
            if np.linalg.norm(pa0 - pb1) > 1e-2 or np.linalg.norm(pa1 - pb0) > 1e-2:
                bad.append((a, b, k))
    return bad


class TileStitchTest(unittest.TestCase):
    def test_corner_face_split_by_a_later_neighbour(self) -> None:
        """Tile (0,0)'s one quad borders both (1,0) and (0,1); (0,1) is split at x = 5, so stitching it inserts a
        T-junction into that quad ahead of the edge already matched with (1,0). Matching each pair as it was split
        left that match pointing at the wrong edge (2026-12-10: the mushroom district's install failed verify with
        "streamingSet (2,3) connection 0 vertices mismatch")."""
        tiles = [
            _tile(0, 0, [[(0, 0), (0, 10), (10, 10), (10, 0)]]),
            _tile(1, 0, [[(10, 0), (10, 10), (20, 10), (20, 0)]]),
            _tile(0, 1, [[(0, 10), (0, 20), (5, 20), (5, 10)], [(5, 10), (5, 20), (10, 20), (10, 10)]]),
        ]
        nav = import_navmesh.assemble_tiles(tiles, import_navmesh.BakeConfig(large=False).resolved())
        self.assertEqual(sorted(nav.mesh_connections), [(0, 1), (0, 2)])
        self.assertEqual([len(nav.mesh_connections[k]) for k in ((0, 1), (0, 2))], [1, 2])
        self.assertEqual(_connection_mismatches(nav), [])


@unittest.skipIf(edf6native.lib() is None, 'edf6cmpl.dll not built')
class NavMesh3DBakeTest(unittest.TestCase):
    def test_multi_story_stairs_and_bridge_connectivity(self) -> None:
        """Ground floor + stairs + upper floor spanning 2x2 tiles must be path-connected in 3D."""
        tris = [
            # Ground floor y=0 covering [0, 80] x [0, 80]
            _quad([0, 0, 0], [0, 0, 80], [80, 0, 80], [80, 0, 0]),
            # Upper floor / bridge deck y=4 covering [20, 60] x [20, 60] (crosses x=40 and z=40)
            _quad([20, 4, 20], [20, 4, 60], [60, 4, 60], [60, 4, 20]),
        ]
        # 10-step staircase (0.4m rise per step, 1.0m tread) from x=10..20, z=25..35
        for s in range(10):
            x0, x1 = 10.0 + s, 11.0 + s
            y = 0.4 * (s + 1)
            tris.append(_quad([x0, y, 25], [x0, y, 35], [x1, y, 35], [x1, y, 25]))
            tris.append(_quad([x0, y - 0.4, 25], [x0, y - 0.4, 35], [x0, y, 35], [x0, y, 25]))

        verts, idx = _tris_to_indexed(tris)
        cfg = import_navmesh.BakeConfig(large=False, cell_size=0.35, cell_height=0.2, tile_size_m=40.0)
        nav = import_navmesh.bake_triangles(verts, idx, config=cfg)

        self.assertEqual(len(nav.sections), 4)
        self.assertGreater(len(nav.mesh_connections), 0)
        self.assertGreater(len(nav.graph_connections), 0)

        adj, centres = _build_global_face_graph(nav)
        # Start on ground in tile (0,0) -> climb stairs -> cross tile borders onto upper floor in tile (1,1).
        start = _nearest_face(centres, (5.0, 0.0, 30.0), y_range=(-0.5, 1.0))
        upper_far = _nearest_face(centres, (52.0, 4.0, 52.0), y_range=(3.5, 5.0))
        under_bridge = _nearest_face(centres, (52.0, 0.0, 52.0), y_range=(-0.5, 1.0))
        self.assertLess(centres[start][1], 1.0)
        self.assertGreater(centres[upper_far][1], 3.5)
        self.assertLess(centres[under_bridge][1], 1.0)
        self.assertNotEqual(start[0], upper_far[0])  # different sections!
        self.assertTrue(_reachable(adj, start, upper_far), 'expected 3D path up stairs and across tile borders')
        self.assertTrue(_reachable(adj, start, under_bridge), 'expected walkable ground under the bridge')

    def test_bake_without_scipy(self) -> None:
        tris = [_quad([0, 0, 0], [0, 0, 80], [80, 0, 80], [80, 0, 0]),
                _quad([20, 4, 20], [20, 4, 60], [60, 4, 60], [60, 4, 20])]
        verts, idx = _tris_to_indexed(tris)
        cfg = import_navmesh.BakeConfig(large=False, cell_size=0.35, cell_height=0.2, tile_size_m=40.0)
        with patch.dict(sys.modules, NO_SCIPY):
            nav = import_navmesh.bake_triangles(verts, idx, config=cfg)
        self.assertEqual(len(nav.sections), 4)
        self.assertGreater(nav.total_faces, 0)

    def test_bridge_headroom_distinguishes_small_and_large_agents(self) -> None:
        """A bridge at y=3.5 lets small agents (2m) walk underneath, blocks large agents (5m) underneath,
        while BOTH can walk on top of the bridge."""
        tris = [
            _quad([0, 0, 0], [0, 0, 50], [50, 0, 50], [50, 0, 0]),
            _quad([10, 3.5, 10], [10, 3.5, 40], [40, 3.5, 40], [40, 3.5, 10]),
        ]
        verts, idx = _tris_to_indexed(tris)

        small_nav = import_navmesh.bake_triangles(verts, idx, large=False)
        large_nav = import_navmesh.bake_triangles(verts, idx, large=True)

        def has_face_near(nav: import_navmesh.TiledNavMesh, x: float, y: float, z: float, tol: float = 1.0) -> bool:
            _, centres = _build_global_face_graph(nav)
            return any(
                abs(c[0] - x) < 5.0 and abs(c[2] - z) < 5.0 and abs(c[1] - y) < tol
                for c in centres.values()
            )

        self.assertTrue(has_face_near(small_nav, 25.0, 0.0, 25.0), 'small agent should walk under bridge')
        self.assertTrue(has_face_near(small_nav, 25.0, 3.5, 25.0), 'small agent should walk on top of bridge')
        self.assertFalse(has_face_near(large_nav, 25.0, 0.0, 25.0), 'large agent should be blocked under 3.5m bridge')
        self.assertTrue(has_face_near(large_nav, 25.0, 3.5, 25.0), 'large agent should walk on top of bridge')

    def test_scaled_map_multi_tile_and_obj_export(self) -> None:
        """A 2x scaled map spanning 240m x 240m with 80m tiles produces connected multi-section output."""
        base = _quad([0, 0, 0], [0, 0, 120], [120, 0, 120], [120, 0, 0])
        verts, idx = _tris_to_indexed([base * 2.0])  # 2x scaled -> 240m x 240m
        cfg = import_navmesh.BakeConfig(large=False, cell_size=0.5, cell_height=0.2, tile_size_m=80.0)
        nav = import_navmesh.bake_triangles(verts, idx, config=cfg)
        self.assertGreaterEqual(len(nav.sections), 9)
        adj, centres = _build_global_face_graph(nav)
        p0 = _nearest_face(centres, (10.0, 0.0, 10.0))
        p1 = _nearest_face(centres, (230.0, 0.0, 230.0))
        self.assertTrue(_reachable(adj, p0, p1), 'scaled multi-tile map should be connected corner-to-corner')

        with tempfile.TemporaryDirectory() as td:
            obj_path = os.path.join(td, 'nav.obj')
            import_navmesh.export_obj(nav, obj_path)
            with open(obj_path, encoding='utf-8') as f:
                text = f.read()
            self.assertIn('g section_0_', text)
            self.assertIn('\nf ', text)

    def test_multi_section_hkt_roundtrip_with_stock_template(self) -> None:
        import edf41_maps
        import gamedir

        root = gamedir.find()
        if not root:
            self.skipTest('EDF6 game directory not present')
        arc = edf41_maps.Archives(root)
        tpl = arc.read('IG_HEIGEN601.NAVMESH.HKT')

        tris = [
            _quad([0, 0, 0], [0, 0, 80], [80, 0, 80], [80, 0, 0]),
            _quad([20, 4, 20], [20, 4, 60], [60, 4, 60], [60, 4, 20]),
        ]
        verts, idx = _tris_to_indexed(tris)
        cfg = import_navmesh.BakeConfig(large=False, cell_size=0.4, cell_height=0.2, tile_size_m=40.0)
        nav = import_navmesh.bake_triangles(verts, idx, config=cfg)

        blob = import_navmesh.hkt(tpl, nav)
        verified_faces = import_navmesh.verify(blob)
        self.assertEqual(verified_faces, nav.total_faces)
        nvmd_blob = nvmd.sections(len(nav.sections))
        self.assertEqual(nvmd.validate(nvmd_blob, expected_sections=len(nav.sections)), len(nav.sections))


if __name__ == '__main__':
    unittest.main()
