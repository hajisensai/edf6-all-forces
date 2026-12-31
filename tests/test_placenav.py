"""pylib/placenav.py: a place's navigation mesh is on its ground, whole, without cracks, off what is too steep, and its paths go
round what stands on it."""
from __future__ import annotations

import heapq
import math
import os
import struct
import sys
import unittest
from unittest import mock

import numpy as np

sys.dont_write_bytecode = True

import import_navmesh as nm  # noqa: E402
import nvmd  # noqa: E402
import placenav as pn  # noqa: E402
import streamworld_props as swp  # noqa: E402

N = 256          # a small square: 4 sections a side


def hills(seed: int = 3) -> np.ndarray:
    x, z = np.meshgrid(np.arange(N + 1) * 4.0, np.arange(N + 1) * 4.0)
    r = np.random.default_rng(seed)
    h = sum(a * np.sin(x / w + p) * np.cos(z / v + q) for a, w, v, p, q in zip((9, 5, 2), (70, 33, 17), (90, 25, 15), *r.uniform(0, 6, (2, 3))))
    return h.astype('<f4').astype(np.float64)


def surface(t: np.ndarray, h: np.ndarray, x: float, z: float) -> list[float]:
    """The heights of the network's triangles over grid position (x, z)."""
    a, b, c = (t[:, k].astype(np.float64) for k in range(3))
    det = (b[:, 0] - a[:, 0]) * (c[:, 1] - a[:, 1]) - (b[:, 1] - a[:, 1]) * (c[:, 0] - a[:, 0])
    u = ((x - a[:, 0]) * (c[:, 1] - a[:, 1]) - (z - a[:, 1]) * (c[:, 0] - a[:, 0])) / det
    v = ((b[:, 0] - a[:, 0]) * (z - a[:, 1]) - (b[:, 1] - a[:, 1]) * (x - a[:, 0])) / det
    at = np.flatnonzero((u >= 0) & (v >= 0) & (u + v <= 1))
    y = [h[t[at, k, 1], t[at, k, 0]] for k in range(3)]
    return list(y[0] * (1 - u[at] - v[at]) + y[1] * u[at] + y[2] * v[at])


class Network(unittest.TestCase):
    def test_on_the_ground_and_whole(self) -> None:
        h, none = hills(), np.zeros((N, N), bool)
        t = pn.network(h, none, 1.0)
        self.assertLess(len(t), 2 * N * N // 3)
        e, f = t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]
        cross = e[:, 0] * f[:, 1] - e[:, 1] * f[:, 0]
        self.assertTrue((cross < 0).all())                                       # all one way round, the normal up
        self.assertEqual(-cross.sum(), 2 * N * N)                                # every cell once
        for x, z in np.random.default_rng(1).integers(0, N + 1, (400, 2)):
            for y in surface(t, h, x, z):
                self.assertLessEqual(abs(y - h[z, x]), 2.0)

    def test_flat_ground_takes_few(self) -> None:
        self.assertEqual(len(pn.network(np.zeros((N + 1, N + 1)), np.zeros((N, N), bool), 1.0)), 2 * (N // pn.TILE_CELLS) ** 2)

    def test_steep_ground_and_islands_are_out(self) -> None:
        h = np.zeros((N + 1, N + 1))
        h[:, 100:] = 40.0                                                       # a cliff right across, a pillar on the low side
        h[50:53, 40:43] = 30.0
        steep = pn.steep(h)
        t = pn.network(h, steep, 1.0)
        mid = t.mean(axis=1)
        self.assertFalse(((mid[:, 0] > 99) & (mid[:, 0] < 100)).any())
        self.assertFalse(((abs(mid[:, 0] - 41) < 1) & (abs(mid[:, 1] - 51) < 1)).any())
        self.assertTrue((mid[:, 0] > 101).any())
        # neither side is joined to the other
        mesh = nm.assemble_tiles(pn.tiles(h, t), nm.BakeConfig().resolved())
        y = [s.vertices[:, 1] for s in mesh.sections]
        for (a, b), links in mesh.mesh_connections.items():
            for fa, _, fb, _ in links:
                self.assertEqual(y[a][mesh.sections[a].edge_a[mesh.sections[a].poly_starts[fa]]],
                                 y[b][mesh.sections[b].edge_a[mesh.sections[b].poly_starts[fb]]])

    def test_sections_meet_along_every_border(self) -> None:
        h = hills(5)
        t = pn.network(h, np.zeros((N, N), bool), 1.0)
        mesh = nm.assemble_tiles(pn.tiles(h, t, -N * 2.0), nm.BakeConfig().resolved())
        per = N // pn.TILE_CELLS
        self.assertEqual(len(mesh.sections), per * per)
        self.assertEqual(len(mesh.mesh_connections), 2 * per * (per - 1))
        length = 0.0
        for (a, _), links in mesh.mesh_connections.items():
            s = mesh.sections[a]
            for _, e, _, _ in links:
                d = s.vertices[s.edge_a[e]] - s.vertices[s.edge_b[e]]
                length += float(np.hypot(d[0], d[2]))
        self.assertAlmostEqual(length, 2 * (per - 1) * N * 4.0, delta=0.01)       # no gap in any of them


def house(w: float, d: float, top: float) -> swp.Template:
    """A template with the outline tools/streamworld_props_buildings.py gives a box."""
    pts = tuple((x, y, z) for y in (0.0, top) for x, z in ((-w / 2, -d / 2), (w / 2, -d / 2), (w / 2, d / 2), (-w / 2, d / 2)))
    return swp.Template(f'h{w:g}x{d:g}', '', 0, 100.0, b'', ('', '', ''), 0.0, (), b'', pts)


def path(mesh, meta: bytes, start: tuple[float, float], goal: tuple[float, float], opened: tuple[int, ...] = ()) -> tuple[list, set[int]]:
    """The cheapest way over the faces as the stock's cost modifier prices it (0xF1440: metres times the price of the ground, and a
    standing group's toll for every edge crossed into its ground), and the records whose ground it crosses."""
    index = nvmd.read(meta)
    metre, = {(4.0, 1.0)[s[2]] for s in index.face_states[1:]}
    record = {g: r for r, g in enumerate(index.links) if g != -1}
    group = [index.face_states[int(v)][1] for s in mesh.sections for v in (np.ones(s.nfaces) if s.face_data is None else s.face_data)]
    toll = [0.0 if g == 0 or record[g] in opened else struct.unpack('<f', struct.pack('<I', index.groups[g][1]))[0] for g in group]
    first = np.cumsum([0] + [s.nfaces for s in mesh.sections])
    edges0 = np.cumsum([0] + [len(s.edge_a) for s in mesh.sections])
    a = np.concatenate([s.vertices[s.edge_a] for s in mesh.sections])[:, [0, 2]]
    b = np.concatenate([s.vertices[s.edge_b] for s in mesh.sections])[:, [0, 2]]
    face = np.concatenate([s.edge_face + first[i] for i, s in enumerate(mesh.sections)])
    into = np.concatenate([np.where(s.opposite >= 0, s.opposite + edges0[i], -1) for i, s in enumerate(mesh.sections)])
    for (i, j), links in mesh.mesh_connections.items():
        for _, ea, _, eb in links:
            into[edges0[i] + ea], into[edges0[j] + eb] = edges0[j] + eb, edges0[i] + ea
    of: dict[int, list[int]] = {}
    for e, f in enumerate(face):
        of.setdefault(int(f), []).append(e)

    def holding(p: tuple[float, float]) -> int:
        for f, es in of.items():
            side = [(b[e][0] - a[e][0]) * (p[1] - a[e][1]) - (b[e][1] - a[e][1]) * (p[0] - a[e][0]) for e in es]
            if max(side) <= 1e-6 or min(side) >= -1e-6:
                return f
        raise AssertionError(f'{p} is on no face')
    at, end = holding(start), holding(goal)
    # Several points an edge: a long edge's middle alone is no way round a corner.
    steps = np.linspace(0.02, 0.98, 13)
    heap, best, back = [(0.0, 0, at, start, None)], {}, {}
    n = 1
    while heap:
        cost, _, f, p, key = heapq.heappop(heap)
        if key == 'goal':
            way, crossed = [goal], set()
            k = back['goal']
            while k is not None:
                way.append(tuple(a[k[0]] + (b[k[0]] - a[k[0]]) * k[1]))
                g = group[int(face[into[k[0]]])]
                crossed |= {record[g]} if g else set()
                k = back[k]
            return [start, *way[::-1]], crossed
        if f == end:
            c = cost + metre * math.dist(p, goal)
            if c < best.get('goal', 1e30):
                best['goal'], back['goal'] = c, key
                heapq.heappush(heap, (c, n, f, goal, 'goal'))
                n += 1
        for e in of[f]:
            if into[e] < 0:
                continue
            g = int(face[into[e]])
            for u in steps:
                q = tuple(a[e] + (b[e] - a[e]) * u)
                c = cost + metre * math.dist(p, q) + toll[g]
                if c < best.get((e, u), 1e30):
                    best[e, u], back[e, u] = c, key
                    heapq.heappush(heap, (c, n, g, q, (e, u)))
                    n += 1
    raise AssertionError('no way')


class Buildings(unittest.TestCase):
    def baked(self, table: swp.Table, large: bool = False, h: np.ndarray | None = None, outlines: dict | None = None):
        h = np.zeros((N + 1, N + 1)) if h is None else h
        cfg = nm.BakeConfig(large=large).resolved()
        lo = -N * 2.0
        cut = pn.tiles(h, pn.network(h, np.zeros((N, N), bool), pn.TOLERANCE[large]), lo)
        meta = pn.block(cut, pn.buildings(table, h, cfg.agent_radius, lo, outlines))
        mesh = nm.assemble_tiles(cut, cfg)
        self.assertEqual(nvmd.validate(meta, len(mesh.sections)), len(mesh.sections))
        return mesh, meta

    def test_a_path_goes_round_a_house_and_through_its_ground_once_it_fell(self) -> None:
        """Low houses too: 4 m high, 30 m long (the stock's toll, the height, is less than the way round)."""
        table = swp.Table((house(10, 30, 4),), {(0, 0): (swp.Prop(1, 20.0, 0.0, 40.0, 0.3, 0),)})
        for large in (False, True):
            mesh, meta = self.baked(table, large)
            self.assertEqual(path(mesh, meta, (5.0, 40.0), (35.0, 40.0))[1], set())
            self.assertEqual(path(mesh, meta, (5.0, 40.0), (35.0, 40.0), opened=(0,))[1], {0})

    def test_the_records_are_the_places_in_the_file(self) -> None:
        """src/streamworld_props.cpp Item::index: by block, then by id."""
        t = (house(8, 8, 6),)
        props = [swp.Prop(9, 100.0, 0.0, 100.0, 0.0, 0), swp.Prop(3, 60.0, 0.0, 100.0, 0.0, 0), swp.Prop(5, -100.0, 0.0, 100.0, 0.0, 0)]
        table = swp.Table(t, {(0, 0): (props[1], props[0]), (-1, 0): (props[2],)})
        mesh, meta = self.baked(table)
        for record, x in ((0, -100.0), (1, 60.0), (2, 100.0)):
            self.assertEqual(path(mesh, meta, (x - 12, 100.0), (x + 12, 100.0), opened=(record,))[1], {record})

    def test_one_across_the_edge_is_cut_too(self) -> None:
        """Its middle is past the network's side, a third of it on it: the ground there is as shut as under any other."""
        side = N * 2.0
        long = (house(60, 24, 40),)
        for prop, a, b in ((swp.Prop(1, side + 10.0, 0.0, 0.0, 0.0, 0), (side - 10.0, -40.0), (side - 10.0, 40.0)),
                           (swp.Prop(1, 0.0, 0.0, -side - 10.0, math.pi / 2, 0), (-40.0, -side + 10.0), (40.0, -side + 10.0))):
            mesh, meta = self.baked(swp.Table(long, {(0, 0): (prop,)}))
            self.assertEqual(path(mesh, meta, a, b)[1], set())
            self.assertEqual(path(mesh, meta, a, b, opened=(0,))[1], {0})
        _, meta = self.baked(swp.Table(long, {(0, 0): (swp.Prop(1, side + 40.0, 0.0, 0.0, 0.0, 0),)}))     # wholly off it: no ground of its
        self.assertEqual(set(nvmd.read(meta).links), {-1})

    def test_a_row_is_gone_round_whole(self) -> None:
        """Six houses wall to wall: the toll of the one in the way is the way round all six."""
        row = tuple(swp.Prop(i + 1, 40.0, 0.0, 40.0 + 10.2 * i, 0.0, 0) for i in range(6))
        mesh, meta = self.baked(swp.Table((house(10, 10, 5),), {(0, 0): row}))
        self.assertEqual(path(mesh, meta, (28.0, 66.0), (52.0, 66.0))[1], set())

    def test_the_alley_between_two_houses_stays_open(self) -> None:
        pair = (swp.Prop(1, 40.0, 0.0, 40.0, 0.0, 0), swp.Prop(2, 40.0, 0.0, 53.0, 0.0, 0))          # 3 m between them
        mesh, meta = self.baked(swp.Table((house(20, 10, 5),), {(0, 0): pair}))
        way, crossed = path(mesh, meta, (25.0, 46.5), (55.0, 46.5))
        self.assertEqual(crossed, set())
        self.assertLess(sum(math.dist(p, q) for p, q in zip(way, way[1:])), 31.0)

    def test_out_of_the_yard_of_an_l_not_through_its_wing(self) -> None:
        """The box round an L has its yard in it: ground of the group's, from which out through the wing costs nothing."""
        import shapely
        ring = np.array([(30.0, 30.0), (50.0, 30.0), (50.0, 50.0), (40.0, 50.0), (40.0, 40.0), (30.0, 40.0)])      # the yard: x 30..40, z 40..50
        table = swp.Table((house(20, 20, 9),), {(0, 0): (swp.Prop(1, 40.0, 0.0, 40.0, 0.0, 0),)})
        walls = shapely.Polygon(ring).buffer(-0.05)
        for large in (False, True):
            mesh, meta = self.baked(table, large, outlines={(40.0, 40.0): ring})
            r = nm.BakeConfig(large=large).resolved().agent_radius * 1.2                # pressed into the yard's corner
            for a, b in (((40.0 - r, 44.0), (60.0, 44.0)), ((40.0 - r, 40.0 + r), (60.0, 35.0)), ((36.0, 44.0), (60.0, 44.0)), ((37.0, 43.0), (37.0, 20.0)), ((20.0, 35.0), (60.0, 35.0))):
                way, crossed = path(mesh, meta, a, b)
                self.assertEqual((crossed, shapely.LineString(way).intersection(walls).length), (set(), 0.0), (large, a, b))
            self.assertEqual(path(mesh, meta, (20.0, 35.0), (60.0, 35.0), opened=(0,))[1], {0})

    def test_the_ground_of_any_ring_is_one_ring_round_all_of_it(self) -> None:
        """Real footprints: a mitred outline that falls into two pieces (it stopped the whole install), and one that crosses itself."""
        import shapely
        # To the last digit: rounded, it comes out whole.
        notched = [(-153.77963941666442, -357.564467637666),
                   (-159.9916916221565, -358.2521502652208),
                   (-160.23925736807627, -356.01581147124364),
                   (-163.46952451493217, -356.37340643757216),
                   (-163.22195876901242, -358.6097452315493),
                   (-174.1551706506785, -359.8200666560458),
                   (-174.67780944762018, -355.0989069798718),
                   (-171.1990602125446, -354.7138047084411),
                   (-171.39161134825997, -352.9744300909033),
                   (-154.49482934932146, -351.10393334395417)]
        crossed = [(0, 0), (10, 0), (10, 4), (20, 4), (20, -4), (10.5, -4), (10.5, 5), (0, 5)]
        for ring in (notched, crossed):
            for large in (False, True):
                r = nm.BakeConfig(large=large).resolved().agent_radius
                at = pn.grown(np.array(ring), r)
                self.assertEqual((at.geom_type, len(at.interiors)), ('Polygon', 0))
                left = shapely.LinearRing(ring).buffer(r).difference(at)
                self.assertLess(left.area, 1e-6, (ring[0], large))

    def test_a_face_of_many_sides_is_divided(self) -> None:
        side = [(x, 0.0) for x in range(40)]                                        # one long side with 39 joints in it
        for ring in (side + [(39.0, 30.0), (0.0, 30.0)], [(20 * math.cos(a / 9), 20 * math.sin(a / 9)) for a in range(56)], side[:7],
                     (side + [(39.0, 30.0), (0.0, 30.0)])[::-1]):
            ring = np.array(ring)
            parts = nm.divided(ring) if len(ring) > 7 else [list(range(7))]
            area = [np.sum(q[:, 0] * np.roll(q[:, 1], -1) - q[:, 1] * np.roll(q[:, 0], -1)) / 2 for q in (ring[p] for p in parts)]
            whole = np.sum(ring[:, 0] * np.roll(ring[:, 1], -1) - ring[:, 1] * np.roll(ring[:, 0], -1)) / 2
            self.assertLessEqual(max(map(len, parts)), nm.MAX_EDGES)
            self.assertAlmostEqual(sum(area), whole, places=6)
            if whole:
                self.assertTrue(all(a * whole > 0 for a in area))
            # every side of the ring is one part's, and every cut two parts'
            sides = [(u, v) for p in parts for u, v in zip(p, p[1:] + p[:1])]
            inner = [s for s in sides if (s[1] - s[0]) % len(ring) != 1]
            self.assertEqual(len(sides), len(set(sides)))
            self.assertEqual({(v, u) for u, v in inner}, set(inner))
        sliver = np.array([(x, 0.0) for x in range(20)] + [(19.5, 0.05)])
        self.assertEqual(nm.divided(sliver), [list(range(21))])

    def test_no_face_of_a_town_has_many_sides(self) -> None:
        row = [swp.Prop(i + 1, -150.0 + 11.0 * i, 0.0, 100.0 + 6.0 * (i % 3), 0.1 * i, 0) for i in range(28)]
        table = swp.Table((house(9, 14, 8),), {})
        for p in row:
            table.buckets[swp.block_of(p.x, p.z)] = (*table.buckets.get(swp.block_of(p.x, p.z), ()), p)
        for large in (False, True):
            mesh, meta = self.baked(table, large)
            k = np.concatenate([s.poly_nverts for s in mesh.sections])
            self.assertLessEqual(k.max(), nm.MAX_EDGES, large)          # nor along a section's side, against the many faces across it
            self.assertEqual({s[2] for s in nvmd.read(meta).face_states[1:]}, {nvmd.GROUND})

    def test_a_ring_in_convex_pieces(self) -> None:
        import shapely
        for ring in ([(0, 0), (9, 0), (9, 9), (0, 9)], [(0, 0), (20, 0), (20, 5), (12, 5), (12, 12), (8, 12), (8, 5), (0, 5)],
                     [(0, 0), (9, 1), (12, 8), (6, 4), (1, 9)]):
            whole = shapely.Polygon(ring)
            pieces = [shapely.Polygon(p) for p in pn.convex(whole)]
            self.assertAlmostEqual(sum(p.area for p in pieces), whole.area)
            self.assertAlmostEqual(shapely.union_all(pieces).area, whole.area)
            for p in pieces:
                self.assertTrue(p.exterior.is_ccw)
                self.assertAlmostEqual(p.convex_hull.area, p.area)
        self.assertEqual(len(pn.convex(shapely.Polygon([(0, 0), (9, 0), (9, 9), (0, 9)]))), 1)

    def test_on_a_slope_all_of_it_is_cut(self) -> None:
        h = np.tile(np.arange(N + 1) * 2.0, (N + 1, 1))                         # 30 m of house over 15 m of rise,
        h[132:146:2, 128:150:2] += 3.0                                          # rough there: no face from its top to its bottom
        mesh, meta = self.baked(swp.Table((house(30, 12, 6),), {(0, 0): (swp.Prop(1, 40.0, 0.0, 40.0, 0.0, 0),)}), h=h)
        for x in (30.0, 50.0):
            self.assertEqual(path(mesh, meta, (x, 32.0), (x, 48.0))[1], set())
            self.assertEqual(path(mesh, meta, (x, 32.0), (x, 48.0), opened=(0,))[1], {0})


class Files(unittest.TestCase):
    def test_world_ids(self) -> None:
        # File names come from the game's two world lookups, not from
        # the number of vertices or the order in which they were baked.
        self.assertEqual(dict(pn.KINDS), {'NAVMESH_H': False, 'NAVMESH': True})
        self.assertEqual(set(pn.SUFFIXES), {'NAVMESH.HKT', 'NAVMESH_H.HKT', 'NAVMESH.NVMD', 'NAVMESH_H.NVMD'})

    def test_a_place(self) -> None:
        """A prepared place through the serializer (the templates are the game's, the ground the model pack's)."""
        import building_plan
        import edf41_maps
        import gamedir
        import obj_model
        import placeground
        import worldbuildings_pack as wb
        import worldhires_pack as wp
        game, folder = gamedir.find(), obj_model.model_dir(wp.MODEL_DIR)
        if not game or not os.path.isfile(os.path.join(folder or '', wp.PACK_FILE)):
            self.skipTest('needs the game and the model pack')
        archives = edf41_maps.Archives(game)
        donors = {k: archives.read(f'{wb.NAV_DONOR}.{k}.HKT') for k, _ in pn.KINDS}
        ground = [os.path.join(folder, n) for n in ('AF_PLACE_SAKAE.STREAM', wp.PACK_FILE, wp.SURFACE_FILE)]
        # One long box in each quarter: the place's own table needs its buildings made first, which takes a minute.
        boxes = [swp.Prop(i + 1, x, 0.0, z, 0.4, 0) for i, (x, z) in enumerate(((-90.0, 60.0), (150.0, 90.0), (-60.0, -140.0), (200.0, -70.0)))]
        table = swp.Table((house(12, 40, 9),), {})
        for p in boxes:
            table.buckets[swp.block_of(p.x, p.z)] = (p,)
        with mock.patch.object(swp, 'read', return_value=table):
            none = building_plan.dump(building_plan.Plan('sakae', '', 1000.0, 'boxes only', [], []))
            files = wb.navigation('SAKAE', none, b'', *ground, donors)
        self.assertEqual(sorted(files), sorted(f'AF_PLACE_SAKAE.{k}' for k in pn.SUFFIXES))
        with open(ground[0], 'rb') as f:
            g = placeground.PlaceGround(f.read(), *ground[1:], pn.CELLS)
        for kind, large in pn.KINDS:
            hkt = files[f'AF_PLACE_SAKAE.{kind}.HKT']
            self.assertGreater(nvmd.verify_pair(hkt, files[f'AF_PLACE_SAKAE.{kind}.NVMD']), 100)
            self.assertEqual(sum(g != -1 for g in nvmd.read(files[f'AF_PLACE_SAKAE.{kind}.NVMD']).links), len(boxes))
            t = pn.network(g.y, pn.steep(g.y), pn.TOLERANCE[large])
            for x, z in np.random.default_rng(2).integers(0, pn.CELLS + 1, (60, 2)):
                for y in surface(t, g.y, x, z):
                    self.assertLessEqual(abs(y - g.height((x - 512) * 4.0, (z - 512) * 4.0)), 2 * pn.TOLERANCE[large])


if __name__ == '__main__':
    unittest.main()
