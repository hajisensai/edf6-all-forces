"""pylib/placenav.py: a place's navigation mesh is on its ground, whole, without cracks, and off what is too steep."""
from __future__ import annotations

import os
import sys
import unittest

import numpy as np

sys.dont_write_bytecode = True

import import_navmesh as nm  # noqa: E402
import nvmd  # noqa: E402
import placenav as pn  # noqa: E402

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


class Files(unittest.TestCase):
    def test_a_place(self) -> None:
        """A prepared place through the serializer (the templates are the game's, the ground the model pack's)."""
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
        files = wb.navigation('SAKAE', *ground, donors)
        self.assertEqual(sorted(files), sorted(f'AF_PLACE_SAKAE.{k}' for k in pn.SUFFIXES))
        with open(ground[0], 'rb') as f:
            g = placeground.PlaceGround(f.read(), *ground[1:], pn.CELLS)
        for kind, large in pn.KINDS:
            hkt = files[f'AF_PLACE_SAKAE.{kind}.HKT']
            self.assertGreater(nvmd.verify_pair(hkt, files[f'AF_PLACE_SAKAE.{kind}.NVMD']), 100)
            t = pn.network(g.y, pn.steep(g.y), pn.TOLERANCE[large])
            for x, z in np.random.default_rng(2).integers(0, pn.CELLS + 1, (60, 2)):
                for y in surface(t, g.y, x, z):
                    self.assertLessEqual(abs(y - g.height((x - 512) * 4.0, (z - 512) * 4.0)), 2 * pn.TOLERANCE[large])


if __name__ == '__main__':
    unittest.main()
