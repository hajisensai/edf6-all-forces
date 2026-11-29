"""tools/terrain_check.py: the open-edge classifier (holes, step seams, buried rims, wall-closed seams, cracks the render
has too), non-manifold edges and the report's limits on synthetic meshes; with EDF6 (the developer's machine) a stock
city map's ground against its collision, and with the model pack an X-Morph map as tools/make_xm_maps.py gates it.
"""
from __future__ import annotations

import os
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'pylib')]

import numpy as np

import terrain_check as tc
import xm_map


def sheet(x0: float, x1: float, z0: float, z1: float, y: float = 0.0, n: int = 10, skip: set | None = None) -> np.ndarray:
    """A level grid of n x n quads (2 triangles each); `skip`: (i, k) quads left out."""
    xs, zs = np.linspace(x0, x1, n + 1), np.linspace(z0, z1, n + 1)
    out = []
    for i in range(n):
        for k in range(n):
            if skip and (i, k) in skip:
                continue
            p00, p10 = (xs[i], y, zs[k]), (xs[i + 1], y, zs[k])
            p01, p11 = (xs[i], y, zs[k + 1]), (xs[i + 1], y, zs[k + 1])
            out += [(p00, p01, p10), (p10, p01, p11)]
    return np.array(out, float)


def wall(x: float, y0: float, y1: float, z0: float, z1: float) -> np.ndarray:
    """A vertical quad in the plane x = `x`."""
    a, b, c, d = (x, y0, z0), (x, y0, z1), (x, y1, z0), (x, y1, z1)
    return np.array([(a, b, c), (c, b, d)], float)


def probe(tri: np.ndarray, render: np.ndarray | None = None, step: float = 0.1) -> dict:
    return tc.crack_probe(tc.Grid(tri), tri, tc.open_edges(tri), step,
                          tc.Grid(render) if render is not None else None)


class CrackProbe(unittest.TestCase):
    def test_flat_sheet_is_all_border(self) -> None:
        t = sheet(0, 10, 0, 10)
        r = probe(t)
        self.assertEqual(len(tc.open_edges(t)), 40)
        self.assertEqual((r['border'], r['holes'], r['steps']), (40, 0, 0))
        self.assertEqual(tc.nonmanifold_edges(t), 0)

    def test_missing_quad_is_a_hole(self) -> None:
        r = probe(sheet(0, 10, 0, 10, skip={(5, 5)}))
        self.assertEqual(r['holes'], 4)
        self.assertEqual(r['steps'], 0)
        x, _, z = r['hole_at'][0]
        self.assertTrue(5 <= x <= 6 and 5 <= z <= 6, r['hole_at'])

    def test_hole_the_render_has_too_is_drawn(self) -> None:
        t = sheet(0, 10, 0, 10, skip={(5, 5)})
        r = probe(t, render=t)
        self.assertEqual((r['holes'], r['drawn']), (0, 4))
        r = probe(t, render=sheet(0, 10, 0, 10))        # drawn closed, walkable open: a trap
        self.assertEqual((r['holes'], r['drawn']), (4, 0))

    def test_raised_half_is_a_step(self) -> None:
        t = np.concatenate([sheet(0, 5, 0, 10, 0.0, 5), sheet(5, 10, 0, 10, 0.5, 5)])
        r = probe(t)
        self.assertGreater(r['steps'], 0)
        self.assertEqual(r['holes'], 0)
        self.assertTrue(all(abs(p[0] - 5) < 0.1 for p in r['step_at']), r['step_at'])
        self.assertEqual(probe(t, step=1.0)['steps'], 0)     # within the limit

    def test_buried_rim_is_not_a_hole(self) -> None:
        t = np.concatenate([sheet(0, 10, 0, 10), sheet(4, 6, 4, 6, -0.3, 2)])
        r = probe(t)
        self.assertEqual(r['buried'], 8)
        self.assertEqual((r['holes'], r['steps']), (0, 0))

    def test_seam_a_wall_closes(self) -> None:
        low, high = sheet(0, 5, 0, 10, 0.0, 5), sheet(5.05, 10, 0, 10, 2.0, 5)
        open_seam = probe(np.concatenate([low, high]))
        self.assertGreater(open_seam['holes'] + open_seam['steps'], 0)
        r = probe(np.concatenate([low, high, wall(5.02, -0.5, 2.5, 0, 10)]))
        self.assertEqual((r['holes'], r['steps']), (0, 0))
        self.assertGreater(r['walled'], 0)
        self.assertGreater(r['walls'], 0)

    def test_non_manifold_edge(self) -> None:
        t = sheet(0, 2, 0, 2, n=1)
        fin = np.array([[(0, 0, 0), (0, 0, 2), (0, 1, 1)]], float)   # a third triangle on the quad's x = 0 edge
        flap = np.array([[(0, 0, 0), (0, 0, 2), (-1, 0, 1)]], float)
        self.assertEqual(tc.nonmanifold_edges(np.concatenate([t, fin, flap])), 1)
        self.assertEqual(tc.nonmanifold_edges(np.concatenate([t, flap])), 0)

    def test_welds_within_a_centimetre(self) -> None:
        a = sheet(0, 5, 0, 10, 0.0, 5)
        b = sheet(5.004, 10, 0, 10, 0.003, 5)                   # rounding off a converter: still one surface
        self.assertEqual(len(tc.open_edges(np.concatenate([a, b]))), 30)      # the outline only
        apart = sheet(5.05, 10, 0, 10, 0.0, 5)
        self.assertEqual(len(tc.open_edges(np.concatenate([a, apart]))), 40)  # plus both sides of the seam


class Grid(unittest.TestCase):
    def test_nearest_top_any(self) -> None:
        g = tc.Grid(np.concatenate([sheet(0, 10, 0, 10, 0.0), sheet(0, 10, 0, 10, 3.0)]))
        p = np.array([[5.0, 1.0, 5.0], [5.0, 2.5, 5.0], [20.0, 0.0, 20.0]])
        np.testing.assert_allclose(g.nearest_dy(p)[:2], [1.0, -0.5])
        np.testing.assert_allclose(g.nearest_dy(p, 'top')[:2], [-2.0, -0.5])
        self.assertTrue(np.isnan(g.nearest_dy(p)[2]))
        self.assertTrue(np.isnan(g.nearest_dy(p, 'any')[2]))

    def test_crosses(self) -> None:
        g = tc.Grid(wall(5, 0, 2, 0, 10))
        hit = g.crosses(np.array([[4.0, 1.0, 5.0], [4.0, 3.0, 5.0]]), np.array([[6.0, 1.0, 5.0], [6.0, 3.0, 5.0]]))
        self.assertEqual(hit.tolist(), [True, False])


class Report(unittest.TestCase):
    def report(self, **kw) -> tc.MapReport:
        rep = tc.MapReport('T', tc.Limits())
        rep.pieces = [tc.PieceReport('ground', 1, ['ground.0'], tris=200, area=100.0),
                      tc.PieceReport('xmjp_o3b', 1, [], area=50.0, miss=50.0)]
        rep.decor = ['xmjp_o3b']
        for k, v in kw.items():
            setattr(rep, k, v)
        return rep

    def test_clean(self) -> None:
        rep = self.report()
        self.assertTrue(rep.ok, rep.problems())
        self.assertTrue(rep.lines()[0].startswith('## T: OK'))

    def test_each_problem_fails(self) -> None:
        for kw in (dict(holes=1, hole_at=[(1.0, 2.0, 3.0)]), dict(steps=2, step_at=[(0.0, 0.0, 0.0)]),
                   dict(missing=['rock'])):
            self.assertFalse(self.report(**kw).ok, kw)

    def test_render_above_and_missing_collision(self) -> None:
        rep = self.report()
        rep.pieces[0].above = 2.0                      # 2 % of the hit area
        self.assertEqual(len(rep.problems()), 1)
        self.assertIn('above collision', rep.problems()[0])
        rep.pieces[0].above, rep.pieces[0].miss = 0.0, 5.0
        self.assertIn('no collision under', rep.problems()[0])
        rep.decor = []                                 # the overlay is then judged as ground
        self.assertEqual(len(rep.problems()), 2)

    def test_non_manifold_beyond_the_render(self) -> None:
        rep = self.report()
        rep.pieces[0].nonmanifold, rep.pieces[0].render_nonmanifold = 3, 3
        self.assertTrue(rep.ok)
        rep.pieces[0].nonmanifold = 4
        self.assertEqual(rep.nonmanifold, 1)
        self.assertFalse(rep.ok)

    def test_dict_reader(self) -> None:
        rd = tc.dict_reader({'MAP/SK_X.MAC': b'm'}, 'MAP/')
        self.assertEqual(rd('sk_x.mac'), b'm')
        self.assertIsNone(rd('SK_X.MAD'))


class Overlay(unittest.TestCase):
    def test_names(self) -> None:
        for s in ('xmjp_o3b', 'XMFR_O17B', 'xmic_o105b'):
            self.assertTrue(xm_map.is_overlay(s), s)
        for s in ('xmjp_g3a', 'dan_sk_olddanchiarea01', 'sk_obj_sikiita01b', 'ig_farmt_danti_out', 'xmjp_o3a'):
            self.assertFalse(xm_map.is_overlay(s), s)


GAME = tc.GAME
XM_DIR = Path(r'D:\APP\edf6-models\xm_maps')


@unittest.skipUnless(os.path.isfile(os.path.join(GAME, 'EDF.dll')), 'EDF6 needed (the developer machine)')
class StockCity(unittest.TestCase):
    def test_city_ground_sits_on_its_collision(self) -> None:
        """docs/map-redesign-re-colerr.md: the city ground blocks' render is not 0.3 m over their collision (the 6 to
        12 % of vertices that looked so are convex-edge vertices; by area, at triangle centroids, it is 0.01 % at most)."""
        rep = tc.check_map('NW_KOUSOUBLD601', tc.stock_reader())
        by = {p.stem: p for p in rep.pieces}
        for stem in ('ksm_sk_cntpark01', 'ksm_nw_enkeiike01', 'ksm_sk_dmentslope_p'):
            self.assertLess(by[stem].above_frac, 0.001, stem)
            self.assertGreater(by[stem].area, 100.0, stem)
        self.assertEqual(rep.holes, 0)


@unittest.skipUnless((XM_DIR / 'XM_STORY_JAPAN.MAC').is_file(), 'the model pack\'s X-Morph maps needed')
class XMorphPack(unittest.TestCase):
    def test_story_japan_passes(self) -> None:
        rep = tc.check_map('XM_STORY_JAPAN', tc.dir_reader(str(XM_DIR)), decor=xm_map.is_overlay)
        self.assertTrue(rep.ok, rep.problems())
        self.assertTrue(rep.decor and all(xm_map.is_overlay(s) for s in rep.decor), rep.decor)


if __name__ == '__main__':
    unittest.main()
