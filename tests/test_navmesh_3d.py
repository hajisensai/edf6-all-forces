"""Tests for 3D tiled Recast NavMesh baking and multi-section Havok HKT/NVMD serialization."""
from __future__ import annotations

from collections import deque
import os
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

import numpy as np

import edf6native
import hkshape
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


class NavigationInstallTest(unittest.TestCase):
    def test_steel_tide_uses_its_own_navigation_receipt(self) -> None:
        import json
        from pathlib import Path
        from unittest.mock import Mock

        import land_battleship_mission as pack
        import ledger
        import modfiles
        import rebuild_navigation as nav

        name = pack.PLAIN
        assets = [f'MAP/{name}.MAC', f'MAP/{name}.MAD', *nav._paths(name).values()]
        files = {path: path.encode() for path in assets}
        record = json.dumps({'files': {path: modfiles.sha256(data) for path, data in files.items()}}).encode()
        maps = Mock()
        maps.names.return_value = [name, 'STOCK']
        maps.key.return_value = 'geometry'
        baked = {suffix: suffix.encode() for suffix in nav.FILES}
        with tempfile.TemporaryDirectory() as root, patch.object(nav.nav_geometry, 'Maps', return_value=maps), \
                patch.object(nav.model_workers, 'ordered_jobs', return_value=[('STOCK', baked)]) as jobs, \
                patch.object(nav.mapcache, 'trim'):
            led = ledger.Ledger(root)
            led.put_files(pack.OWNER, {**files, pack.MANIFEST: record})
            nav.install(root)
            maps.key.assert_called_once_with('STOCK')
            self.assertEqual([job[2] for job in jobs.call_args.args[0]], ['NAV STOCK'])
            self.assertEqual(nav.check(root), [])
            nav.install(root)
            jobs.assert_called_once()
            led = ledger.Ledger(root)
            self.assertFalse(Path(led.disk(nav._receipt(name))).exists())
            for rel, data in files.items():
                self.assertEqual(led.owners(rel), [pack.OWNER])
                self.assertEqual(Path(led.disk(rel)).read_bytes(), data)
                self.assertFalse(nav.finalized(led, rel))
            # Even a new digest in the general ledger cannot authorize a
            # mismatched sidecar under the dedicated package manifest.
            rel = assets[-1]
            led.put(pack.OWNER, rel, b'wrong pair')
            self.assertIn(rel, nav.check(root)[0])
            maps.key.return_value = 'changed geometry'
            with self.assertRaisesRegex(ValueError, name):
                nav.install(root)
            self.assertEqual(jobs.call_count, 2)
            self.assertEqual(len(nav.check(root)), 1)
            self.assertEqual(Path(led.disk(rel)).read_bytes(), b'wrong pair')
            Path(led.disk(rel)).unlink()
            with self.assertRaisesRegex(ValueError, name):
                nav.install(root)
            self.assertFalse(Path(led.disk(rel)).exists())
            led.put(pack.OWNER, rel, files[rel])
            led.need('edf5dlc', rel)
            with self.assertRaisesRegex(ValueError, name):
                nav.install(root)
            self.assertIn(rel, nav.check(root)[0])
            nav.uninstall(root)
            self.assertEqual(Path(led.disk(rel)).read_bytes(), files[rel])

    def test_dedicated_owner_is_not_a_general_writer(self) -> None:
        from unittest.mock import Mock
        import land_battleship_mission as pack
        import ledger
        import rebuild_navigation as nav

        maps = Mock()
        maps.names.return_value = ['ANOTHER']
        maps.key.return_value = 'geometry'
        with tempfile.TemporaryDirectory() as root, patch.object(nav.nav_geometry, 'Maps', return_value=maps):
            ledger.Ledger(root).put(pack.OWNER, 'MAP/ANOTHER.NAVMESH.HKT', b'private')
            try:
                with self.assertRaisesRegex(ValueError, 'ANOTHER'):
                    nav.install(root)
            finally:
                ledger.clear_refused()

    def test_final_geometry_and_ownership(self) -> None:
        import ledger
        import mapcache
        import rebuild_navigation as nav
        from pathlib import Path
        from unittest.mock import Mock

        maps = Mock()
        maps.names.return_value = ['STOCK', 'PORT', 'EDF41']
        maps.key.side_effect = lambda name: name + str(version[name])
        maps.read.side_effect = lambda name: (name.encode(), str(version[name]).encode())
        version = {'STOCK': 1, 'PORT': 1, 'EDF41': 1}

        def bake(mac, mad, *_, **__):
            return {ext: mac + mad + ext.encode() for ext in nav.FILES}

        with tempfile.TemporaryDirectory() as root, patch.dict(os.environ, {mapcache.ENV: root + '/cache'}), \
                patch.object(nav.nav_geometry, 'Maps', return_value=maps), \
                patch.object(nav, '_workers', return_value=(1, 1)), \
                patch.object(nav.import_navmesh, 'bake_map_navigation', side_effect=bake) as cooked:
            port = 'MAP/PORT.NAVMESH.HKT'
            led = ledger.Ledger(root)
            led.put('edf5dlc', port, b'donor')
            led.put('edf41maps', 'MAP/EDF41.MAC', b'geometry')
            nav.install(root)
            self.assertEqual(nav.check(root), [])
            self.assertEqual(cooked.call_count, 3)
            self.assertEqual(ledger.Ledger(root).owners(port), ['edf5dlc'])
            self.assertTrue(nav.finalized(ledger.Ledger(root), port))
            self.assertEqual(ledger.Ledger(root).owners('MAP/EDF41.NAVMESH_H.HKT'), ['edf41maps'])
            # The original map installer rewrites a donor on upgrade.
            ledger.Ledger(root).put('edf5dlc', port, b'donor')
            nav.install(root)
            self.assertEqual(cooked.call_count, 3)
            self.assertEqual(Path(led.disk(port)).read_bytes(), b'PORT1NAVMESH.HKT')
            # Only the edited map is baked again.
            version['STOCK'] = 2
            self.assertEqual(len(nav.check(root)), 1)
            nav.install(root)
            self.assertEqual(cooked.call_count, 4)
            stock = Path(led.disk('MAP/STOCK.NAVMESH_H.NVMD'))
            stock.write_bytes(b'foreign')
            self.assertFalse(nav.finalized(ledger.Ledger(root), 'MAP/STOCK.NAVMESH_H.NVMD'))
            with self.assertRaisesRegex(ValueError, 'STOCK'):
                nav.install(root)
            nav.uninstall(root)
            self.assertEqual(stock.read_bytes(), b'foreign')
            self.assertTrue(Path(led.disk(port)).is_file())
            self.assertFalse(Path(led.disk('MAP/STOCK.NAVMESH.HKT')).exists())
            ledger.clear_refused()
            nav._worker_maps.cache_clear()


class NvmdMultiSectionTest(unittest.TestCase):
    def test_sections_roundtrip(self) -> None:
        for count in (1, 4, 16, 1023):
            blob = nvmd.sections(count)
            self.assertEqual(nvmd.validate(blob, expected_sections=count), count)
        with self.assertRaises(ValueError):
            nvmd.sections(0)

    def test_section_keys_fit_engine(self) -> None:
        for count in (1024, 1763, 1764):
            with self.assertRaises(ValueError):
                nvmd.sections(count)
            with self.assertRaises(ValueError):
                nvmd.obstacles(count, {17: 5.0})
            # A legacy file can still be read to migrate it, but cannot
            # pass as safe to install simply because all its offsets fit.
            blob = bytearray(nvmd.sections(1))
            struct.pack_into('<I', blob, 40, count)
            blob.extend(struct.pack(f'<{count - 1}I', *range(1, count)))
            self.assertEqual(len(nvmd.read(bytes(blob)).section_ids), count)
            with self.assertRaises(ValueError):
                nvmd.validate(bytes(blob))
        tiles = [{'tx': x - 21, 'tz': z - 21} for z in range(42) for x in range(42)]
        self.assertEqual(import_navmesh.section_count(tiles), 882)
        self.assertEqual(import_navmesh.section_count(tiles[:-1]), 882)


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
    @staticmethod
    def square(x, z):
        a, b = x * 10, z * 10
        return _tile(x, z, [[(a, b), (a, b+10), (a+10, b+10), (a+10, b)]])

    def test_repacked_opposites_and_reversed_seams(self) -> None:
        # Two vertical connections have opposite original section order.
        tiles = [self.square(x, z) for x, z in ((0, 0), (1, 1), (1, 0), (0, 1))]
        for i, t in enumerate(tiles):
            t['face_data'] = np.array([i+1], dtype='<i4')
        nav = import_navmesh.assemble_tiles(tiles, import_navmesh.BakeConfig().resolved())
        self.assertIs(import_navmesh.compact_sections(nav), nav)
        for limit in (2, 1):
            folded = import_navmesh.compact_sections(nav, limit)
            self.assertEqual(len(folded.sections), limit)
            self.assertEqual(folded.total_faces, 4)
            self.assertEqual(folded.total_clusters, 4)
            self.assertEqual(_connection_mismatches(folded), [])
            self.assertEqual(sum(len(v) for v in folded.mesh_connections.values()), 2 if limit == 2 else 0)
            self.assertEqual(sum(len(s.links) for s in folded.sections) +
                             2*sum(len(v) for v in folded.graph_connections.values()), 8)
            adj, centres = _build_global_face_graph(folded)
            self.assertTrue(all(len(neighbours) == 2 for neighbours in adj.values()))
            for si, s in enumerate(folded.sections):
                self.assertEqual(s.poly_starts.tolist(), list(range(0, s.nfaces*4, 4)))
                for ei, rev in enumerate(s.opposite):
                    if rev >= 0:
                        self.assertEqual(s.opposite[rev], ei)
                        self.assertEqual(s.edge_a[ei], s.edge_b[rev])
                for fi, tag in enumerate(s.face_data):
                    np.testing.assert_array_equal(centres[si, fi], nav.sections[tag-1].centres[0])
        self.assertTrue(all(np.all(s.opposite == -1) for s in nav.sections))

    def test_report_153_section_alias_never_reaches_runtime(self):
        # The dump had 0x6e3 entries and query keys B140000C / B1400012.
        # A 10-bit section field cannot distinguish 1733 from 709. Model
        # those two possible owners with deliberately different face counts.
        count = 0x6e3
        for index, key in ((12, 0xb140000c), (18, 0xb1400012)):
            self.assertEqual(((1733 << 22) | index) & 0xffffffff, key)
            self.assertEqual(key >> 22, 709)
        tiles = [self.square(i % 42, i // 42) for i in range(count)]
        x, z = 1733 % 42, 1733 // 42
        # Leave these narrow strips inside their tile so the fixture
        # exercises face renumbering separately from boundary stitching.
        a, b = x*10 + 1, z*10 + 1
        tiles[1733] = _tile(x, z, [[(a+i*.4, b), (a+i*.4, b+8), (a+(i+1)*.4, b+8),
                                     (a+(i+1)*.4, b)] for i in range(19)])
        for tile in tiles:
            tile['face_data'] = np.ones(len(tile['polys']), dtype='<i4')
        tiles[1733]['face_data'] = np.arange(2, 21, dtype='<i4')
        mesh = import_navmesh.assemble_tiles(tiles, import_navmesh.BakeConfig().resolved())
        self.assertLessEqual(len(mesh.sections), nvmd.MAX_SECTIONS)
        self.assertEqual(mesh.total_faces, count+18)
        self.assertEqual(len(mesh.sections), import_navmesh.section_count(tiles))
        marked = [(s, i, int(tag)) for s, section in enumerate(mesh.sections)
                  for i, tag in enumerate(section.face_data) if tag in (14, 20)]
        self.assertEqual(len(marked), 2)
        for section, face, tag in marked:
            key = (section << 22) | face
            self.assertLess(key, 1 << 32)
            self.assertEqual(mesh.sections[key >> 22].face_data[key & 0x3fffff], tag)

    def test_full_array_before_packing(self) -> None:
        # Exactly the original 3 x 3 plain's layout, with one active
        # quad per tile. Check the route across the old 985/1027 seam.
        tiles = [self.square(x, z) for z in range(42) for x in range(42)]
        for i, t in enumerate(tiles):
            t['face_data'] = np.array([2 if i == 1027 else 1], dtype='<i4')
        cfg = import_navmesh.BakeConfig().resolved()
        mesh = import_navmesh.assemble_tiles(tiles, cfg)
        self.assertEqual(len(mesh.sections), import_navmesh.section_count(tiles))
        self.assertEqual((len(mesh.sections), mesh.total_faces), (882, 1764))
        adj, pos = _build_global_face_graph(mesh)
        self.assertIn((1027//2, 1), adj[985//2, 1])
        self.assertTrue(_reachable(adj, (0, 0), (881, 1)))
        self.assertEqual(mesh.sections[1027//2].face_data.tolist(), [1, 2])
        self.assertEqual([pos[k][0] for k in sorted(pos)], [(i % 42)*10+5 for i in range(1764)])
        self.assertEqual(sum(map(len, adj.values())), 4*42*41)

    def test_building_blocker_splits_both_sides_and_preserves_bridge(self) -> None:
        from types import SimpleNamespace
        import nav_obstacles

        tile = _tile(0, 0, [[(0, 0), (0, 10), (5, 10), (5, 0)],
                            [(5, 0), (5, 10), (10, 10), (10, 0)]])
        bridge = _tile(0, 0, [[(0, 0), (0, 10), (10, 10), (10, 0)]])
        bridge['verts'][:, 1] = 12
        hull = np.array([[3, 3], [3, 7], [7, 7], [7, 3]], dtype=float)
        building = SimpleNamespace(hulls=[hull], height=8.0, base_y=0., record=37)
        nav_obstacles.partition([tile, bridge], [building], 0.5)
        self.assertNotIn('records', bridge)   # untouched tile retains implicit static face data
        sec = import_navmesh._finalize_section(tile)
        area = {37: 0., -1: 0.}
        for record, poly in zip(tile['records'], tile['polys']):
            x, z = tile['verts'][poly][:, (0, 2)].T
            area[record] += abs(float(np.dot(x, np.roll(z, 1)) - np.dot(z, np.roll(x, 1))))/2
        self.assertAlmostEqual(area[37], 25.)
        self.assertAlmostEqual(area[-1], 75.)
        # Removing the blocker restores an unbroken floor across the old lot.
        for edge in np.flatnonzero(sec.opposite == -1):
            a, b = sec.vertices[[sec.edge_a[edge], sec.edge_b[edge]]]
            self.assertTrue(any(a[d] == b[d] and a[d] in (0., 10.) for d in (0, 2)), (a, b))
        meta, ids = nvmd.obstacles(1, {37: 8.})
        index = nvmd.read(meta)
        self.assertEqual(index.links[37], index.face_states[ids[37]][1])
        self.assertEqual(index.links[36], -1)
        self.assertEqual(nvmd.validate(meta), 1)

    def test_composite_floor_without_same_named_body(self) -> None:
        import nav_buildings
        from types import SimpleNamespace
        tri = np.array([[[0, 1, 0], [0, 1, 6], [8, 1, 0]]], dtype='<f4')
        with patch('bigmap.Marc.parse', return_value={'collision.hkt': b'hkt'}), \
                patch('map_underlay.MapLookup.from_mac', return_value=SimpleNamespace(placements={})), \
                patch('map_underlay.Shapes', return_value=SimpleNamespace(bodies=[])), \
                patch.object(nav_buildings, 'static_triangles', return_value=[tri]):
            v, idx = import_navmesh.map_triangles(b'mac', b'mad')
            np.testing.assert_array_equal(v[idx], tri)

    def test_different_cut_order_preserves_shared_boundary(self) -> None:
        import nav_obstacles
        cutter = nav_obstacles.Cutter(_tile(0, 0, [[(0, 0), (0, 10), (10, 10), (10, 0)]]))
        first = cutter.cut_edge(0, 1, .3)
        last = cutter.cut_edge(1, 0, .2)
        self.assertEqual(cutter.cut_edge(first, 1, 5/7), last)
        middle = cutter.cut_edge(0, last, 5/8)
        self.assertEqual(cutter.conform([first, last, 2]), [first, middle, last, 2])

    def test_staggered_boundary_breaks_keep_both_passages(self) -> None:
        a = _tile(0, 0, [[(0, 0), (0, 5), (10, 5), (10, 0)], [(0, 5), (0, 10), (10, 10), (10, 5)]])
        b = _tile(1, 0, [[(10, 0), (10, 5.0015), (20, 5.0015), (20, 0)],
                         [(10, 5.0015), (10, 10), (20, 10), (20, 5.0015)]])
        a['face_data'] = np.array([1, 2])
        nav = import_navmesh.assemble_tiles([a, b], import_navmesh.BakeConfig().resolved())
        self.assertGreaterEqual(len(nav.mesh_connections[0, 1]), 2)
        self.assertEqual(_connection_mismatches(nav), [])
        self.assertEqual(nav.sections[0].face_data.dtype, np.dtype('<i4'))

    def test_rounding_at_lot_boundary_preserves_shared_edges(self) -> None:
        import nav_obstacles
        # The middle point of a long thin lot edge is almost collinear in XZ.
        verts = np.array([(457.804443, 0, 145.92560), (457.805573, 0, 141.87091),
                          (457.805145, 0, 143.46220), (456, 0, 144), (460, 0, 144)], dtype='<f4')
        rings, owners = nav_obstacles._weld(verts, [[0, 1, 2], [1, 0, 4], [0, 2, 1, 3]], [1, 1, -1])
        self.assertEqual(owners, [1, -1])
        self.assertEqual(rings[0], [1, 2, 0, 4])
        self.assertEqual(rings[1], [0, 2, 1, 3])

    def test_submillimetre_strip_cannot_flip_at_final_snap(self) -> None:
        import nav_obstacles
        verts = np.array([(0, 0, 10), (0, 0, 0), (.00001, 0, 5), (-5, 0, 5), (5, 0, 5)], dtype='<f4')
        rings, owners = nav_obstacles._weld(verts, [[0, 1, 2], [1, 0, 4], [0, 2, 1, 3]], [2, 2, -1])
        self.assertEqual(rings, [[1, 2, 0, 4], [0, 2, 1, 3]])
        self.assertEqual(owners, [2, -1])

    def test_no_face_has_many_sides(self) -> None:
        """A wide face against forty narrow ones across the border, half of it a building's: cut, each part in its state, and
        joined to all forty still."""
        a = _tile(0, 0, [[(0, 0), (0, 20), (10, 20), (10, 0)], [(0, 20), (0, 40), (10, 40), (10, 20)]])
        a['face_data'] = np.array([1, 2], dtype='<i4')
        b = _tile(1, 0, [[(10, z), (10, z + 1), (20, z + 1), (20, z)] for z in range(40)])
        nav = import_navmesh.assemble_tiles([a, b], import_navmesh.BakeConfig().resolved())
        sec = nav.sections[0]
        self.assertLessEqual(int(sec.poly_nverts.max()), import_navmesh.MAX_EDGES)
        area = {1: 0., 2: 0.}
        for start, k, state in zip(sec.poly_starts, sec.poly_nverts, sec.face_data):
            x, z = sec.vertices[sec.edge_a[start:start + k]][:, (0, 2)].T.astype(float)
            part = (np.dot(z, np.roll(x, -1)) - np.dot(x, np.roll(z, -1))) / 2
            self.assertGreater(part, 0.)
            area[int(state)] += part
        self.assertAlmostEqual(area[1], 200., places=3)
        self.assertAlmostEqual(area[2], 200., places=3)
        self.assertEqual(len(nav.mesh_connections[0, 1]), 40)
        self.assertEqual(_connection_mismatches(nav), [])
        self.assertEqual(import_navmesh.components(sec.nfaces, sec.edge_face[sec.opposite >= 0],
                                                   sec.edge_face[sec.opposite[sec.opposite >= 0]])[0], 1)

    def test_lot_along_seam_does_not_move_the_street(self) -> None:
        # 4.1 M515. The original half-cell tolerance captured a parallel
        # interior cut 6 cm away and folded a narrow face onto the tile border.
        a = _tile(0, 0, [[(0, 0), (0, 10), (10, 10), (10, 0)]])
        b = _tile(1, 0, [[(10.06, 0), (10.06, 10), (10.16, 10), (10.16, 0)]])
        b['face_data'] = np.array([2], dtype='<i4')
        original = b['verts'].copy()
        nav = import_navmesh.assemble_tiles([a, b], import_navmesh.BakeConfig(large=True).resolved())
        self.assertFalse(nav.mesh_connections)
        np.testing.assert_array_equal(original, nav.sections[1].vertices)
        self.assertEqual(nav.sections[1].face_data[0], 2)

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
class FaceTreeTest(unittest.TestCase):
    def test_a_level_at_a_time_is_the_tree_built_node_by_node(self) -> None:
        def by_node(boxes):
            data = bytearray()
            centres = boxes.mean(axis=1)

            def node(ids, parent):
                lo, hi = boxes[ids, 0].min(axis=0), boxes[ids, 1].max(axis=0)
                xyz = hkshape.encode_box(parent, (lo, hi))
                split = len(ids) // 2
                value = split if split else int(ids[0])
                data.extend(xyz + struct.pack('<BH', (0x80 if split else 0) | (value >> 16), value & 0xffff))
                if split:
                    order = ids[np.argsort(centres[ids, int((hi - lo).argmax())], kind='stable')]
                    box = hkshape.decode_box(parent, xyz)
                    node(order[:split], box)
                    node(order[split:], box)
            node(np.arange(len(boxes)), np.stack([boxes[:, 0].min(axis=0), boxes[:, 1].max(axis=0)]))
            return bytes(data)
        r = np.random.default_rng(1)
        for n in (1, 2, 3, 7, 64, 500, 901):
            for grid, flat in ((False, False), (True, False), (True, True)):      # on a grid: ties; flat: an axis without size
                lo = r.uniform(-2100, 2100, (n, 3)) * (1, 0 if flat else 0.03, 1)
                lo = np.round(lo / 4) * 4 if grid else lo
                boxes = np.stack([lo, lo + r.uniform(0, 30, (n, 3)) * (1, 0 if flat else 1, 1)], 1).astype('<f4')
                self.assertEqual(import_navmesh.tree6(boxes)[1], by_node(boxes), (n, grid, flat))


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
        folded = import_navmesh.compact_sections(nav, 1)
        self.assertEqual(folded.total_faces, nav.total_faces)
        self.assertEqual(len(folded.sections), 1)
        merged = import_navmesh.hkt(tpl, folded)
        self.assertEqual(import_navmesh.verify(merged), nav.total_faces)
        self.assertEqual(nvmd.verify_pair(merged, nvmd.sections(1)), nav.total_faces)

    def test_crew_world_uses_tutorial_route_after_install(self) -> None:
        """Check the files read by the live human world, not just Recast's in-memory output."""
        import gamedir
        import hkfile
        import mapcache
        import nav_geometry
        import rebuild_navigation
        import rmpa_legacy
        import rootcpk
        import sgo
        from pathlib import Path
        from shapely.geometry import Point, Polygon

        root = gamedir.find()
        if not root:
            self.skipTest('EDF6 game directory not present')
        stock = rootcpk.Game(root)
        tree, _ = rmpa_legacy.decode6(stock.read('MISSION/EDF6/M000B', 'MISSION.RMPA'))
        radius = sgo.load(data=stock.read('OBJECT', 'N602_PROFESSOR_NOWEAPON.SGO'))['game_object_ai_route_update_distance']

        def path(suffix):
            for section in tree['routes']['list']:
                points = section['wps']
                for i, wp in enumerate(points):
                    if wp['name'] != 'プロフェッサー移動' + suffix:
                        continue
                    route, seen = [], set()
                    while i not in seen:
                        seen.add(i)
                        route.append(tuple(struct.unpack('>f', v)[0] for v in points[i]['pos'][:3]))
                        if not points[i]['links']:
                            break
                        i = points[i]['links'][0]
                    return route
            self.fail('tutorial route not found')

        # Last point on arrival, the two stops before opening the door, then the first beyond it.
        goals = [path('0')[-1], *path('0_2'), path('0_4')[0]]
        self.assertEqual(len(goals), 4)

        def connected(blob):
            variants = hkfile.read(blob).root.value['namedVariants'].target
            for k in range(0, variants.count, 3):
                nav = variants[k]['variant'].target.value
                vertices = np.frombuffer(nav['vertices'].target.data, '<f4').reshape(-1, 4)
                # This short indoor walk stays in one section and on one floor.
                lower, upper = vertices[:, :3].min(0) - radius, vertices[:, :3].max(0) + radius
                if not all(np.all((lower <= p) & (upper >= p)) for p in goals):
                    continue
                faces = np.frombuffer(nav['faces'].target.data, '<i4').reshape(-1, 4)
                edges = np.frombuffer(nav['edges'].target.data, '<i4').reshape(-1, 5)
                candidates = [set() for p in goals]
                graph = {}
                for i, (start, _, count, _) in enumerate(faces):
                    loop = edges[start:start + (count & 0xffff)]
                    graph[i] = [int(n) for n in loop[:, 3] if n >= 0]
                    xyz = vertices[loop[:, 0], :3]
                    for j, p in enumerate(goals):
                        if np.any(xyz.min(0) - radius >= p) or np.any(xyz.max(0) + radius <= p):
                            continue
                        # Same floor, not a path on the level above or below.
                        if np.max(np.abs(xyz[:, 1] - p[1])) < radius and Polygon(xyz[:, (0, 2)]).covers(Point(p[0], p[2])):
                            candidates[j].add(i)
                if not all(candidates):
                    continue
                for first in candidates[0]:
                    if all(any(_reachable(graph, first, n) for n in layer) for layer in candidates[1:]):
                        return True
            return False

        name = 'IG_EDFBASEMENT01'
        # Keep the user's selected profile out of both the bake and the receipt.
        with tempfile.TemporaryDirectory() as folder:
            mods = Path(folder, 'Mods')
            mods.mkdir()
            maps = nav_geometry.Maps(root, mods=str(mods))
            self.assertTrue(connected(maps.e6.read(name + '.NAVMESH_H.HKT')))
            self.assertFalse(connected(maps.e6.read(name + '.NAVMESH.HKT')))
            with patch.object(maps, 'names', return_value=[name]), \
                 patch.object(nav_geometry, 'Maps', return_value=maps), \
                 patch.dict(os.environ, {mapcache.ENV: str(Path(folder, 'cache'))}):
                try:
                    rebuild_navigation.install(folder)
                    self.assertEqual(rebuild_navigation.check(folder), [])
                finally:
                    rebuild_navigation._worker_maps.cache_clear()
            for stem, human in (('NAVMESH_H', True), ('NAVMESH', False)):
                hkt = (mods / 'MAP' / f'{name}.{stem}.HKT').read_bytes()
                meta = (mods / 'MAP' / f'{name}.{stem}.NVMD').read_bytes()
                self.assertEqual(nvmd.verify_pair(hkt, meta), import_navmesh.verify(hkt))
                self.assertEqual(connected(hkt), human, stem)

    def test_narrow_indoor_doorway_passable_by_default_human(self) -> None:
        """Default human BakeConfig must keep EDF6's 1.68 m indoor doorways (e.g. IG_EDFBASEMENT01 hdoor5) connected."""
        # Two rooms on y=0 connected through a wall at x=10 with a 1.68 m opening in Z (z in [9.16, 10.84], height 2.43 m).
        tris = [
            _quad([0, 0, 0], [0, 0, 20], [20, 0, 20], [20, 0, 0]),
            # Left wall jamb (z: 0..9.16, y: 0..4)
            _quad([9.8, 0, 0], [9.8, 4, 0], [9.8, 4, 9.16], [9.8, 0, 9.16]),
            _quad([10.2, 0, 9.16], [10.2, 4, 9.16], [10.2, 4, 0], [10.2, 0, 0]),
            # Right wall jamb (z: 10.84..20, y: 0..4)
            _quad([9.8, 0, 10.84], [9.8, 4, 10.84], [9.8, 4, 20], [9.8, 0, 20]),
            _quad([10.2, 0, 20], [10.2, 4, 20], [10.2, 4, 10.84], [10.2, 0, 10.84]),
            # Lintel above doorway (y: 2.43..4.0)
            _quad([9.8, 2.43, 9.16], [9.8, 4, 9.16], [9.8, 4, 10.84], [9.8, 2.43, 10.84]),
        ]
        verts, idx = _tris_to_indexed(tris)
        through = {}
        for stem, large in import_navmesh.AGENT_MESHES:
            nav = import_navmesh.bake_triangles(verts, idx, large=large)
            adj, centres = _build_global_face_graph(nav)
            room_a = _nearest_face(centres, (5.0, 0.0, 10.0))
            room_b = _nearest_face(centres, (15.0, 0.0, 10.0))
            through[stem] = _reachable(adj, room_a, room_b)
        self.assertEqual(through, {'NAVMESH_H': True, 'NAVMESH': False},
                         '1.68 m indoor doorway must admit the human world only')


if __name__ == '__main__':
    unittest.main()
