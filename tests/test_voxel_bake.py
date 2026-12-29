"""Voxel buildings offline (docs/plan-2026-12-22-voxel-buildings.md §4), without the game's files.

- pylib/voxel_recipe.py build and src/voxel_source.cpp Build (edf6cmpl.dll) give the same bytes for shapes of every form
  the world's generator makes, and the game's Sound takes them; the cells' outline is the model's.
- pylib/voxel_bake.py makes a sound building with an inside of a made-up stock building (boxes of triangles, as an MDB's
  parts); nothing is put where somebody walks in, nothing of the model is taken out; it is the same twice and wherever its parts are listed from; what cannot be one is refused, with its reason.
"""
from __future__ import annotations

import collections
import contextlib
import ctypes
import dataclasses
import importlib.util
import io
import os
import random
import subprocess
import sys
import tempfile
import types
import unittest
import unittest.mock

import numpy as np

import bigmap
import building_footprints as bf
import building_gen as bg
import edf6native
import rootcpk
import voxel_bake as vb
import voxel_check
import voxel_hold_ref as ref
import voxel_measure_ref as measure_ref
import voxel_recipe as vr
import voxel_stock
import voxel_thin

M = vr.UNIT
TWIN = 'src/voxel_source.cpp'     # in edf6cmpl.dll (tools/test_domains.py reads it here: a change there runs this)
FORMS = 'src/voxel_forms.cpp'     # likewise


def shape(rings, height=10.5, roof='flat', style='apartment', skirt=1.0, rise=0.0):  # noqa: ANN001, ANN201
    """In metres, (a, b) with b against z, as building_gen's: the outer counter-clockwise, holes clockwise."""
    return bg.Shape(tuple(tuple((round(a * 4), round(b * 4)) for a, b in r) for r in rings), 0.25, height, roof, rise, style, 0,
                    skirt, '')


def box(a0, b0, a1, b1):  # noqa: ANN001, ANN201
    return [(a0, b0), (a1, b0), (a1, b1), (a0, b1)]


ELL = [(0, 0), (22, 0), (22, 8), (8, 8), (8, 20), (0, 20)]
SHAPES = {
    'block': shape([box(-12, -9, 12, 9)], 21, style='office'),
    'court': shape([box(-15, -15, 15, 15), box(-6, -6, 6, 6)[::-1]], 17.5),
    'gable': shape([box(-4, -6, 4, 6)], 7, 'gable', 'house', rise=3.0),
    'hip': shape([box(-5, -7, 5, 7)], 7, 'hip', 'house', rise=2.5),
    'steep': shape([[(-12.5, -4.25), (-.5, -4.5), (-.5, -4), (10.25, -4), (10.25, -2.25), (12.5, -2.25), (12.5, 4), (-.5, 4), (-.5, 4.5), (-12.5, 4.5)]],
                   30, 'hipped', 'office', rise=7.5),
    'hipped L': shape([ELL], 7, 'hip', 'house', rise=2.5),
    'L': shape([ELL], 10.5, style='old_eu'),
    'slope': shape([box(-8, -8, 8, 8)], 10.5, skirt=15.0),
    'tower': shape([box(-20, -20, 20, 20)], 150, style='office'),
    'hall': shape([box(-50, -25, 50, 25)], 6, style='industrial'),
    'slit': shape([[(-10, -10), (-.5, -10), (-.25, 4), (0, -10), (10, -10), (10, 10), (-10, 10)]], 10.5, style='office'),
    'thin slit': shape([[(-10, -10), (0, -10), (0, 5), (.25, 5), (.25, -10), (10, -10), (10, 10), (-10, 10)]], 10.5),
    'touching courts': shape([box(-14, -14, 14, 14), [(0, 12), (-12, 0), (-12, 12)], [(-12, 0), (0, -12), (-12, -12)],
                              box(-4, -4, 4, 4)[::-1], [(12, 12), (12, 0), (0, 12)]], 14, style='office'),
    'bridges in line': shape([[(-24, -11.5), (17.75, -11.5), (17.75, -10), (24, -10), (24, -2), (17.75, -2), (17.75, 11.5), (-24, 11.5)],
                              [(-17.75, .25), (-15, 3), (-15, -2.5)], [(-17.75, -6.25), (-15, -3.25), (-15, -9)],
                              [(2.75, -2.75), (5.5, 0), (8.25, -2.75)], [(5.75, -6), (8.5, -3.25), (8.5, -8.75)]], 14, style='office'),
    'side on side': shape([[(-16, -10), (-2, -10), (-2, 0), (4, 0), (4, 4), (0, 4), (0, 0), (-6, 0), (-6, 6), (-16, 6)]], 10.5),
    'point past the last cell': shape([[(0, 0), (20, 0), (3, 47.75)]], 6),
    'points': shape([[(-9, -9), (9, -9), (-9, 9)]], 10.5, style='office'),
}


def native_build(recipe: vr.Recipe) -> bytes:
    return vb.built(recipe)[0]


def twin(grid: vr.Grid, recipe: vr.Recipe) -> bytes:
    """The Python grid's bytes, naming the forms the game made: those are made in C++ alone."""
    grid.forms = vb.built(recipe)[1]
    return vr.encode(grid)


def around(x0, y0, z0, x1, y1, z1, faces='xXyYzZ') -> list:  # noqa: ANN001
    """A box's faces as triangles, metres."""
    p = [(x, y, z) for x in (x0, x1) for y in (y0, y1) for z in (z0, z1)]
    quads = {'x': (0, 1, 3, 2), 'X': (4, 6, 7, 5), 'y': (0, 4, 5, 1), 'Y': (2, 3, 7, 6), 'z': (0, 2, 6, 4), 'Z': (1, 5, 7, 3)}
    out = []
    for f in faces:
        a, b, c, d = (p[k] for k in quads[f])
        out += [(a, b, c), (a, c, d)]
    return out


STILL = (0.0, 0.0, 0.0, 1.0)


def stock() -> tuple[tuple, dict]:
    """A plinth, a ground floor, three equal storeys and a roof: 20 x 15 m, and a sign on the wall."""
    ring = np.array(around(-10, 0, -7.5, 10, 3.5, 7.5, 'xXzZ'))
    models = {'foot.mdb': np.array(around(-10, 0, -7.5, 10, 1, 7.5)), 'wall.mdb': ring, 'sign.mdb': np.array(around(0, 0, 0, 2, 1, 0.2)),
              'roof.mdb': np.array(around(-10, 0, -7.5, 10, 0.5, 7.5))}
    parts = [('foot.mdb', (0.0, 0.0, 0.0), STILL)]
    parts += [('wall.mdb', (0.0, 1 + 3.5 * k, 0.0), STILL) for k in range(4)]
    parts += [('roof.mdb', (0.0, 15.0, 0.0), STILL), ('sign.mdb', (3.0, 4.0, 7.5), STILL)]
    return tuple(parts), models


def arcade() -> tuple[tuple, tuple, dict]:
    """Three storeys on a ground floor whose front 9.5 m are open but for four posts."""
    models = {'back.mdb': np.array(around(-10, 0, -7.5, 10, 3.5, -2, 'xXzZ')), 'post.mdb': np.array(around(-.5, 0, -.5, .5, 3.5, .5)),
              'wall.mdb': np.array(around(-10, 0, -7.5, 10, 3.5, 7.5, 'xXyzZ')), 'roof.mdb': np.array(around(-10, 0, -7.5, 10, .5, 7.5)),
              'front.mdb': np.array(around(-10, 0, 0, 10, 3.5, .1)), 'side.mdb': np.array(around(0, 0, -2, .1, 3.5, 7.5))}
    parts = [('back.mdb', (0., 0., 0.), STILL)] + [('wall.mdb', (0., 3.5 * k, 0.), STILL) for k in (1, 2, 3)] + [('roof.mdb', (0., 14., 0.), STILL)]
    posts = [('post.mdb', (x, 0., 7.), STILL) for x in (-9.5, -3., 3., 9.5)]
    return tuple(parts), tuple(posts), models


def region(grid: vr.Grid, low, high) -> list[slice]:  # noqa: ANN001
    """The cells (y, z, x) between two points, metres."""
    out = []
    for k in (1, 2, 0):
        a, b = (int((v[k] * M - grid.origin[k]) // grid.cell[k]) for v in (low, high))
        out.append(slice(max(0, a), b + 1))
    return out


def solid_in(grid: vr.Grid, low, high) -> np.ndarray:  # noqa: ANN001
    return grid.cells[tuple(region(grid, low, high))] & vr.MATERIAL != 0


def bare(b: vb.Baked, group, models) -> int:  # noqa: ANN001
    """How many of the points on the parts' triangles (0.1 m apart at most) have no solid cell among the 27 round theirs."""
    solid = np.pad(b.grid.cells & vr.MATERIAL != 0, 1)
    some = sum(np.roll(solid, d, (0, 1, 2)).astype(int) for d in np.ndindex(3, 3, 3))
    some = np.roll(some, -1, (0, 1, 2)) > 0
    out = 0
    for k in b.parts:
        for p, q, r in models[group[k][0]] + np.array(group[k][1]):
            n = int(max(np.abs(q - p).max(), np.abs(r - p).max()) / .1) + 1
            u, v = (g.ravel() / n for g in np.meshgrid(range(n + 1), range(n + 1)))
            u, v = u[u + v <= 1], v[u + v <= 1]
            at = np.floor(((p + u[:, None] * (q - p) + v[:, None] * (r - p)) * M - b.grid.origin) / b.grid.cell).astype(int) + 1
            out += int(np.count_nonzero(~some[at[:, 1], at[:, 2], at[:, 0]]))
    return out


# Three outlines of real places as their plans hold them (steps of 0.25 m, the outer one counter-clockwise): the rounding laid
# one side of a sliver over the other, or a hole on the outline.
CROSSED = (
    (((-32, -20), (12, -16), (28, -20), (32, 17), (28, -14), (8, -11), (12, 20), (8, -14), (-22, -11), (-23, -19)),),
    (((-93, 27), (-87, -28), (-69, -26), (-69, -27), (-20, -20), (-20, -22), (32, -14), (26, 38), (35, -45), (93, -38), (83, 45),
      (36, 39), (36, 41), (-9, 36), (-10, 45), (-24, 42), (-23, 37)),),
    (((-42, -26), (36, -26), (42, -12), (42, 7), (40, 21), (32, 21), (31, 26), (8, 26), (8, 20), (-41, 20)),
     ((7, -25), (8, 26), (31, 26), (33, 14), (33, -10), (30, -24))))


def crossings(rings) -> int:  # noqa: ANN001
    def side(a, b, c):  # noqa: ANN001, ANN202
        v = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
        return (v > 0) - (v < 0)
    edges = [(a, b) for r in rings for a, b in zip(r, r[1:] + r[:1])]
    return sum(side(a, b, c) * side(a, b, d) < 0 and side(c, d, a) * side(c, d, b) < 0
               for k, (a, b) in enumerate(edges) for c, d in edges[k + 1:])


def covers(rings, x: float, y: float) -> bool:  # noqa: ANN001
    odd = False
    for r in rings:
        for (ax, ay), (bx, by) in zip(r, r[1:] + r[:1]):
            odd ^= (ay > y) != (by > y) and x < ax + (y - ay) * (bx - ax) / (by - ay)
    return odd


class Outlines(unittest.TestCase):
    def test_triangles_cover_rings_that_touch(self) -> None:
        for name in ('block', 'court', 'ell', 'touching courts', 'bridges in line', 'side on side', 'thin slit'):
            s = SHAPES.get(name) or shape([ELL])
            t = bg.triangulate(s.outer(), s.holes())
            low, high = s.outer().min(0), s.outer().max(0)
            at = np.random.default_rng(7).uniform(low, high, (4000, 2))
            e = np.roll(t, -1, 1) - t
            side = e[None, ..., 0] * (at[:, None, None, 1] - t[None, ..., 1]) - e[None, ..., 1] * (at[:, None, None, 0] - t[None, ..., 0])
            want = [covers(s.rings, *(p * 4)) for p in at]
            with self.subTest(name):
                self.assertEqual(int(((side > 0).all(2).sum(1) != np.array(want, int)).sum()), 0, 'points covered not once, or outside')

    def test_crossed_by_the_rounding_they_are_mended(self) -> None:
        for k, rings in enumerate(CROSSED):
            with self.subTest(k):
                if k < 2:
                    self.assertGreater(crossings(rings), 0)
                good = bg.uncrossed(rings)
                self.assertEqual(crossings(good), 0)
                s = bg.Shape(good, 0.25, 10.5, 'flat', 0.0, 'apartment', 0, 1.0, 'roof_flat')
                r = vr.of_shape(s)
                self.assertIsNotNone(vr.build(r))
                self.assertNotEqual(native_build(r), b'')
                # the same ground but for the sliver: points between the lattice's, inside the one and not the other
                spots = [(x + .5, y + .5) for x in range(-95, 95) for y in range(-47, 47)]
                self.assertLess(sum(covers(rings, *p) != covers(good, *p) for p in spots), 60)
                top = sum(abs((b[0] - a[0]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[0] - a[0])) / 2
                          for p in bg.model_parts(s) if p.tex == s.roof_tex for a, b, c in np.asarray(p.pos, float)[p.tris])
                self.assertAlmostEqual(top, sum(covers(good, *p) for p in spots) / 16, delta=top * .05, msg='the model\'s roof is whole')

    def test_the_others_are_left_alone(self) -> None:
        for name, s in SHAPES.items():
            self.assertIs(bg.uncrossed(s.rings), s.rings, name)
        # The same court twice in the source (a building of Prague's): once, or its walls stand twice and the air beside them is matter.
        court = ((-8, -8), (-8, 8), (8, 8), (8, -8))
        outer = ((-20, -20), (20, -20), (20, 20), (-20, 20))
        self.assertEqual(bg.uncrossed((outer, court, court)), (outer, court))

    def test_the_first_crossing_is_the_one_a_look_at_each_pair_finds(self) -> None:
        rng = np.random.default_rng(5)
        some = 0
        for _ in range(200):
            a, b = rng.integers(-9, 10, (2, int(rng.integers(1, 14)), 2)).tolist()
            pairs = ((i, j) for i in range(len(a)) for j in range(i + 1, len(a)) if bf._segments_cross(a[i], b[i], a[j], b[j]))
            first = next(pairs, None)
            some += first is not None
            for block in (1, 40, 1 << 20):
                self.assertEqual(bf.first_crossing(a, b, block), first)
        self.assertTrue(20 < some < 180)

    def test_what_nobody_builds_is_turned_away_at_once(self) -> None:
        """More corners than any plan has, more roof than fits over it, an outline that crosses itself without end."""
        self.assertEqual(vr.MOST_CORNERS, bg.MOST_CORNERS)

        def comb(n: int) -> list:                       # n corners, none of whose edges cross
            return [(0, -8), *((k, -6 + k % 2) for k in range(n - 3)), (n, -6), (n, -8)]
        with self.assertRaisesRegex(ValueError, 'too many corners'):
            bg.uncrossed((comb(vr.MOST_CORNERS + 1),))
        star = [(int(3000 * np.cos(k * 2.9)), int(3000 * np.sin(k * 2.9))) for k in range(2000)]
        with self.assertRaisesRegex(ValueError, 'goes on'):
            bg.uncrossed((star,))
        for corners, built in ((vr.MOST_CORNERS, True), (vr.MOST_CORNERS + 1, False)):
            ring = [(x * 40, z * M) for x, z in comb(corners)]
            r = vr.Recipe([ring], -M, 0, 3 * M, 2)
            self.assertEqual((vr.build(r) is not None, bool(native_build(r))), (built, built), corners)
        whole = ((0, 0, 0), (0, M, 80 * M), (80 * M, 0, 0))
        for n, built in ((60, True), (70, False)):      # each one's bounds the whole plan
            r = vr.Recipe([[(0, 0), (0, 80 * M), (80 * M, 80 * M), (80 * M, 0)]], -M, 0, 3 * M, 2, M, [whole] * n, vr.HALL)
            self.assertEqual((vr.build(r) is not None, bool(native_build(r))), (built, built), n)


@unittest.skipUnless(importlib.util.find_spec('scipy'), 'needs scipy')
class Checker(unittest.TestCase):
    """tools/voxel_check.py measures what it says."""

    def measured(self, group, b: vb.Baked, models) -> tuple[int, int, dict]:  # noqa: ANN001
        tri = np.concatenate([vb.placed(models[group[k][0]], *group[k][1:]) for k in b.parts])
        out = self.told(b.grid, tri)
        return out['ways'], out['bare'], out['off']

    def told(self, grid: vr.Grid, tri: np.ndarray) -> dict:
        grid = dataclasses.replace(grid, health=np.where(grid.cells & vr.MATERIAL, 255, 0).astype(np.uint8))
        return voxel_check.measured(grid, tri)

    def test_what_is_wrong_is_found(self) -> None:
        parts, posts, models = arcade()
        group = (*parts, *posts)
        b = vb.bake(group, models)
        ways, some, top = self.measured(group, b, models)
        self.assertEqual((ways, some), (0, 0))
        for what in ('top flat', 'side flat'):
            self.assertLess(voxel_check._within(top[what], 99), .05, what)
        far = voxel_check.OFF + 13                                  # more than 5 cm
        self.assertEqual(top['top flat'][far:].sum(), 0)
        cells = b.grid.cells
        y, z, x = region(b.grid, (0, .5, 2), (.1, 2.9, 2.1))
        kept = cells.copy()
        cells[y, z, x] = vr.COLUMN                                  # a column in the open
        self.assertEqual(self.measured(group, b, models)[:2], (cells[y, z, x].size, 0))
        cells[:] = kept
        y, z, x = region(b.grid, (-5, 11, -5), (5, 14.4, 5))        # a hole in the roof, down to the next floor
        cells[y, z, x] = vr.OUTSIDE
        ways, some, top = self.measured(group, b, models)
        self.assertGreater(some, 0)
        self.assertGreater(top['top flat'][0], 0)                   # a metre or more under it
        self.assertEqual(top['top flat'][far:-1].sum(), 0, 'what is too low is not counted as too high')
        cells[:] = kept
        y, z, x = region(b.grid, (0, 14.6, 0), (.1, 14.6, .1))      # half a metre more on it
        cells[y, z, x] = vr.COLUMN
        top = self.measured(group, b, models)[2]['top flat']
        self.assertGreater(top[voxel_check.OFF + 100:-1].sum(), 0)
        self.assertEqual(top[:voxel_check.OFF - 13].sum(), 0)

    def test_one_that_fails_takes_no_other_with_it(self) -> None:
        parts, models = stock()
        voxel_check.MODELS.clear()
        voxel_check.MODELS.update(models)
        self.addCleanup(voxel_check.MODELS.clear)
        real = vb.bake

        def bake(group, *more):  # noqa: ANN001, ANN002, ANN202
            if len(group) == 1:
                raise MemoryError
            return real(group, *more)
        with unittest.mock.patch.object(vb, 'bake', bake), contextlib.redirect_stdout(io.StringIO()) as said:
            rows = [voxel_check._stock(('nw_bd.mosb', g, n)) for g, n in ((parts, 3), (parts[:1], 2))]
            out = voxel_check.report('stock', rows)
        self.assertEqual((out['taken'], out['placements']), (3, 5))
        self.assertEqual(out['failed'], {'placements': 2, 'buildings': {'nw_bd.mosb': {'MemoryError': 2}}})
        self.assertIn('nw_bd.mosb', said.getvalue())
        self.assertIn('2 failed', voxel_check.failures('stock', out | {'taken': 5}))
        with unittest.mock.patch.object(vr, 'build', side_effect=MemoryError), contextlib.redirect_stdout(io.StringIO()):
            out = voxel_check.report('generated', [voxel_check._generated(('there', SHAPES['block'], 1))])
        self.assertEqual(out['failed']['placements'], 1)

    def test_placements_of_one_body_share_what_is_measured(self) -> None:
        parts, models = stock()
        voxel_check.MODELS.clear()
        voxel_check.MODELS.update(models)
        self.addCleanup(voxel_check.MODELS.clear)
        jobs = [('nw_bd.mosb', g, 1) for g in (parts, parts[:-1], (*parts[:-1], (parts[-1][0], (3., 4., 7.5), STILL)))]
        alone = [voxel_check._stock(j) for j in jobs]
        self.keep()
        with unittest.mock.patch.object(voxel_check, 'measured', wraps=voxel_check.measured) as off:
            rows = voxel_check._body(jobs)
        self.assertEqual(off.call_count, 1)
        for a, b in zip(rows, alone):
            self.assertFalse(a.get('failed') or a['why'], a)
            self.assertEqual([a[k] for k in ('sha', 'ways', 'bare', 'steel', 'bytes')], [b[k] for k in ('sha', 'ways', 'bare', 'steel', 'bytes')])

    def keep(self) -> str:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        kept = voxel_check.Kept()
        path = os.path.join(folder.name, 'kept.sqlite')
        kept.open(False, path)
        self.addCleanup(lambda: kept.db.close())
        patch = unittest.mock.patch.object(voxel_check, 'KEPT', kept)
        patch.start()
        self.addCleanup(patch.stop)
        return path

    def test_what_is_kept_is_what_it_was_made_of_and_by(self) -> None:
        path, made = self.keep(), []

        def ask(kept, what: str, of) -> int:  # noqa: ANN001
            return kept.get(what, of, lambda: made.append(of) or len(made))
        first = voxel_check.KEPT
        self.assertEqual([ask(first, 'forms', 'a'), ask(first, 'forms', 'b'), ask(first, 'forms', 'a'), ask(first, 'bake', 'a')], [1, 2, 1, 3])
        for fresh, by, want in ((False, None, 1), (False, b'another source', 4), (True, None, 5)):
            kept = voxel_check.Kept()
            kept.open(fresh, path)
            kept.run = 'another run'
            kept.by['forms'] = by or kept.by['forms']
            self.assertEqual([ask(kept, 'forms', 'a')] * 2, [want] * 2)
            self.assertEqual(ask(kept, 'forms', 'a'), want, 'in the same run it is not made again')
            kept.db.close()
        for what, files in voxel_check.MADE_BY.items():
            for name in files:
                self.assertTrue(os.path.isfile(os.path.join(voxel_check.ROOT, name)), (what, name))

    def test_the_hardest_come_first(self) -> None:
        work = list(range(100))
        out = voxel_check._hardest(work, lambda v: ('ab'[v % 2], (v, -v)), False)
        self.assertEqual(sorted(out), work)
        self.assertEqual(out[:5], [98, 96, 94, 92, 90])
        self.assertLessEqual(len(voxel_check._hardest(work, lambda v: ('ab'[v % 2], (v, -v)), True)), 30)

    def test_what_is_wrong_is_said_at_once(self) -> None:
        good = {k: np.eye(1, 2 * voxel_check.OFF + 2, voxel_check.OFF, dtype=np.int64)[0] for k in voxel_check.KINDS}
        row = {'name': 'a.mosb', 'count': 2, 'why': '', 'ways': 0, 'bare': 0, 'off': good}
        rows = [row, row | {'ways': 3}, row | {'why': 'too big'}, row | {'why': 'MemoryError', 'failed': True}, row | {'same': False},
                row | {'off': good | {'side flat': np.roll(good['side flat'], 20)}}]
        with contextlib.redirect_stdout(io.StringIO()) as said:
            for k, _ in enumerate(voxel_check._go(iter(rows), len(rows))):
                self.assertEqual(said.getvalue().count('\n'), k)
        for some in ('3 ways', 'refused: too big', 'FAILED MemoryError', 'C++ and Python differ', 'side flat 0.078 m off'):
            self.assertIn(some, said.getvalue())

    def test_the_same_as_the_reference(self) -> None:
        """native/voxel_measure.cpp and tests/voxel_measure_ref.py: whole ones, with holes, with matter in the open, with what stands beside."""
        rng, some = np.random.default_rng(23), []
        parts, posts, models = arcade()
        for group, own in (((*parts, *posts), models), stock()):
            b = vb.bake(group, own)
            some.append((b.grid, *vb.stands_for(b, group, own)))
        for name in ('gable', 'steep', 'court'):
            r = vr.of_shape(SHAPES[name])
            g = vr.build(r)
            g.forms = vb.built(r)[1]
            some.append((g, np.concatenate([np.floor(p.pos.astype(np.float64)[p.tris] * vr.UNIT + .5) for p in bg.model_parts(SHAPES[name])]).astype(np.int64), None))
        found = collections.Counter()
        for turn in range(30):
            g, tri, others = some[turn % len(some)]
            g = dataclasses.replace(g, cells=g.cells.copy(), forms=g.forms if turn % 3 else b'')
            for _ in range(turn // len(some)):
                at = tuple(slice(a, a + rng.integers(1, 6)) for a in (int(rng.integers(0, n)) for n in g.cells.shape))
                g.cells[at] = vr.CONCRETE if rng.integers(2) else vr.OUTSIDE
            g.health = np.where(g.cells & vr.MATERIAL, 255, 0).astype(np.uint8)
            if turn % 2:
                far = tri.reshape(-1, 3)
                more = far[rng.integers(0, len(far), (12, 1))] + rng.integers(-900, 900, (12, 3, 3))
                others = more if others is None else np.concatenate([others, more])
            want, got = measure_ref.measure(g, tri, others), voxel_check.measured(g, tri, others)
            with self.subTest(turn):
                self.assertEqual([got[k] for k in ('ways', 'bare')], [want[k] for k in ('ways', 'bare')])
                for k in voxel_check.KINDS:
                    np.testing.assert_array_equal(got['off'][k], want['off'][k], k)
                boxes, slabs = vb.solids(g)
                self.assertEqual(got['pieces'].sum(1).tolist(), [len(boxes), len(slabs)])
            found += collections.Counter(ways=want['ways'] > 0, bare=want['bare'] > 0, off=bool(voxel_check.amiss(want['off'])))
        self.assertGreater(min(found[k] for k in ('ways', 'bare', 'off')), 3, found)

    def test_walls_that_lean_across_the_cells(self) -> None:
        """A wall that ends at a corner a finger's breadth into the next cell, or runs that near to a cell's side."""
        for ring, height, roof, rise in ((((-6, -4.25), (6, -3.75), (5.5, 3.5), (-6, 4.25)), 26, 'flat', 0), (((-3, -1.75), (3, -1.75), (3, 1.5), (-2.75, 1.75)), 7.5, 'hipped', 1),
                                         (((-3.75, -3.5), (3.75, -.25), (3.25, 3.25), (-3.75, 3.5)), 12, 'flat', 0),
                                         (((-23.5, -9), (24, -9), (24, 9.25), (-22.5, 10)), 3, 'flat', 0),
                                         (((-4.5, -2.75), (-2.25, -2.75), (-2.25, -2.25), (.75, -1.5), (4.5, -1.5), (4.5, 2.75), (-3.25, 2.75), (-3.25, 1.75), (-4.5, 1.75)), 9.5, 'hipped', 1.5)):
            s = shape([ring], height, roof, rise=rise)
            r = vr.of_shape(s)
            g = vr.build(r)
            g.forms = vb.built(r)[1]
            tri = np.concatenate([np.floor(p.pos.astype(np.float64)[p.tris] * vr.UNIT + .5) for p in bg.model_parts(s)]).astype(np.int64)
            off = voxel_check.measured(g, tri)['off']
            with self.subTest(ring):
                self.assertEqual({k: voxel_check._within(off[k], 99) for k in voxel_check.amiss(off)}, {})

    def test_a_part_of_the_stock_s_only_ever_brings_a_place_nearer(self) -> None:
        """voxel_check measures without them first: what passes so passes with them."""
        parts, models = stock()
        b = vb.bake(parts, models)
        tri, rest = vb.stands_for(b, parts, models)
        self.assertTrue(len(rest))
        for what in ('top flat', 'top other', 'side flat', 'side other'):
            far = [voxel_check._within(voxel_check.measured(b.grid, tri, o)['off'][what], 100) for o in (None, rest)]
            self.assertLessEqual(far[1], far[0], what)

    def test_steel_and_what_narrows_a_way_are_counted(self) -> None:
        parts, models = stock()
        b = vb.bake(parts, models)
        self.assertEqual((b.steel, b.narrowed), (0, 0))
        cells = np.zeros((4, 6, 6), np.uint8)
        cells[:, 1, 1] = vr.CONCRETE
        cells[3, 1, 2:5] = vr.SLAB
        none = np.zeros(cells.shape, bool)
        one = types.SimpleNamespace(kind=vb.BUILDING, tips=False, cells=cells, solid=cells != 0, drawn=np.ones(cells.shape, bool), inside=none.copy(), free=~none,
                                    steel=none.copy(), narrowed=none.copy())
        self.assertTrue(ref._beam(one, np.flatnonzero(cells == vr.SLAB), vr.COLUMN))
        self.assertEqual(np.count_nonzero(one.steel), 3)
        before = np.count_nonzero(cells)
        self.assertFalse(ref._fill(one, np.flatnonzero(cells == vr.COLUMN), 0, False))
        self.assertTrue(ref._fill(one, np.flatnonzero(cells == vr.COLUMN), 0, True))
        self.assertEqual(np.count_nonzero(one.narrowed), np.count_nonzero(cells) - before)
        row = {'name': 'a.mosb', 'count': 2, 'why': '', 'left': 0, 'crumbs': 0, 'seconds': 0., 'steel': 3, 'narrowed': 5, 'ways': 0, 'bare': 0, 'bytes': 1,
               'zlib': 1, 'forms': 1, 'forms zlib': 1, 'sha': '', 'cell': .5, 'pieces': np.array([[0, 7, 1200], [0, 0, 10]])}
        counts = np.zeros(2 * voxel_check.OFF + 2, np.int64)
        counts[[voxel_check.OFF, voxel_check.OFF + 128, 0, -1]] = 96, 2, 1, 1
        row['off'] = {k: counts for k in ('top flat', 'top other', 'side flat', 'side other')}
        with contextlib.redirect_stdout(io.StringIO()):
            out = voxel_check.report('stock', [row, row | {'name': 'b.mosb', 'steel': 0, 'narrowed': 0}])
        self.assertEqual(out['steel'], {'cells': 3, 'buildings': 1, 'placements': 2, 'names': {'a.mosb': 3}})
        self.assertEqual(out['narrowed'], {'cells': 5, 'buildings': 1, 'placements': 2, 'names': {'a.mosb': 5}})
        self.assertEqual(out['top flat'], {'places': 200, '50%': 0., '99%': 1., 'over 5 cm, %': 2., 'under 5 cm, %': 1., 'missed, %': 1.,
                                           'buildings within 5 cm at 99%': [0, 2]})
        self.assertEqual((out['pieces']['chunks'], out['pieces']['to make, ms'][2]), (4, 1.504))
        self.assertIn('2 off the model', voxel_check.failures('stock', out))

    def test_every_building_is_judged_by_itself(self) -> None:
        good, bad = (np.zeros(2 * voxel_check.OFF + 2, np.int64) for _ in range(2))
        good[voxel_check.OFF] = 100000
        bad[[voxel_check.OFF, voxel_check.OFF + 20]] = 97, 3            # all of them together: 99.997 of 100 within 5 cm
        row = {'name': 'a.mosb', 'count': 1, 'why': '', 'left': 0, 'crumbs': 0, 'seconds': 0., 'steel': 0, 'narrowed': 0, 'ways': 0, 'bare': 0, 'bytes': 1,
               'zlib': 1, 'forms': 1, 'forms zlib': 1, 'sha': '', 'cell': .5, 'pieces': np.array([[7], [0]])}
        for k in ('top flat', 'top other', 'side flat', 'side other'):
            off = {n: bad if n == k else good for n in ('top flat', 'top other', 'side flat', 'side other')}
            self.assertEqual(voxel_check.amiss(off), [k])
            with contextlib.redirect_stdout(io.StringIO()):
                out = voxel_check.report('stock', [row | {'off': dict.fromkeys(off, good)}, row | {'name': 'b.mosb', 'count': 4, 'off': off}])
            self.assertEqual(out['off the model'], {'buildings': 1, 'placements': 4, 'names': {'b.mosb': {f'{k} 0.078': 4}}})
            self.assertEqual(voxel_check.failures('stock', out), ['1 off the model'])

    def test_heights(self) -> None:
        tri = np.array([[(0, 0, 10), (100, 0, 20), (0, 100, 10)], [(0, 0, 0), (40, 0, 0), (0, 40, 0)]])
        out = measure_ref.heights(tri, np.array((5., 5.)), np.array((10., 10.)), (12, 12)).reshape(12, 12)
        self.assertAlmostEqual(out[0, 0], 10.5)
        self.assertAlmostEqual(out[2, 6], 16.5)
        self.assertEqual(out[6, 6], -np.inf)


class Lists(unittest.TestCase):
    def test_every_name_is_a_definition_s_and_in_one_list(self) -> None:
        names = [f'nw_{n}01.mosb' for n in (*vb.FRAMES, *vb.MASSES)]
        self.assertEqual(vb.misnamed(names), [])
        self.assertEqual(vb.misnamed(names[1:]), [f'{vb.FRAMES[0]}: no such definition'])
        self.assertEqual(vb.misnamed([*names, 'SK_ROCK_towercrane.mosb']), ['sk_rock_towercrane.mosb: a frame and a mass'])
        self.assertEqual([vb.kind_of(n) for n in ('NW_TowerCrane01.mosb', 'sk_rock02.mosb', 'nw_bd4030.mosb')], [vb.FRAME, vb.MASS, vb.BUILDING])

    @unittest.skipUnless(os.path.isfile(os.path.join(rootcpk.DEFAULT_GAME, 'Root.cpk')), 'needs the game')
    def test_the_game_s_own_definitions(self) -> None:
        """A game update with other definitions: look at the new ones, name those without storeys, then change the count."""
        names = set()
        for archive in voxel_stock.ARCHIVES:
            game = rootcpk.Game(rootcpk.DEFAULT_GAME, archive)
            for n in game.names('MAP'):
                if n.upper().endswith('.MAC'):
                    mb = bigmap.MapB(bigmap.Marc.parse(game.read('MAP', n)).get('map.mapb'))
                    names |= {mb.def_name(mb.def_index(i)).lower() for i in range(mb.rec_n) if mb.def_type(mb.def_index(i)) in voxel_stock.TYPES}
        names = {n for n in names if n.endswith('.mosb')}
        self.assertEqual(vb.misnamed(names), [])
        self.assertEqual(len(names), 158)

    def test_what_has_no_voxels_is_said(self) -> None:
        grid = vr.build(vr.of_shape(SHAPES['block']))
        none, held, whole = vb.Baked(None, why='nothing holds it'), vb.Baked(grid, (0,), left=(1,)), vb.Baked(grid, (0,))
        self.assertEqual(vb.refusals([('B', 'a.mosb', 7, whole), ('B', 'crane.mosb', 9, none), ('A', 'crane.mosb', 5, none), ('A', 'crane.mosb', 2, none),
                                      ('A', 'rock.mosb', 3, vb.Baked(None, why='too big')), ('A', 'a.mosb', 1, held)]),
                         ['no voxels: crane.mosb x3: nothing holds it (A 2 5; B 9)', 'no voxels: rock.mosb x1: too big (A 3)',
                          'voxels: a.mosb x1: parts stay the stock\'s (A 1)'])
        self.assertEqual(vb.refusals([('B', 'a.mosb', 7, whole)]), [])


class Touched(unittest.TestCase):
    def test_what_goes_on_past_the_grid_is_where_it_is(self) -> None:
        """The part of a triangle in the grid, whatever is beyond it: found again with points on the triangle."""
        rng, origin, cell, size = np.random.default_rng(3), np.zeros(3, np.int64), np.array((128, 128, 128)), (10, 10, 10)
        for turn in range(40):
            t = rng.integers(-3000, 4000, (1, 3, 3))
            t[0, 0] = rng.integers(200, 1000, 3)
            boxes = vb._touched(t, origin, cell, size, 1) != 0
            p = np.concatenate(list(measure_ref.points(t, 16)))
            p = p[((p > 1) & (p < 1279) & (np.mod(p, 128) < 126) & (np.mod(p, 128) > 1)).all(1)]
            k = np.unique((p // 128).astype(int), axis=0)
            with self.subTest(turn):
                self.assertTrue(boxes[k[:, 1], k[:, 2], k[:, 0]].all(), 'where the surface is')
                y, z, x = np.nonzero(boxes)
                n = np.cross(t[0, 1] - t[0, 0], t[0, 2] - t[0, 0]).astype(float)
                off = np.abs((np.stack([x, y, z], 1) * 128 + 64 - t[0, 0]) @ n) / np.abs(n).sum()
                self.assertLess(off.max(), 65, 'and nowhere off its plane')


    def test_on_the_far_side_it_is_the_last_ones(self) -> None:
        zero, cell, size = np.zeros(3, np.int64), np.array((128, 128, 128)), (4, 4, 4)
        for k in range(3):
            for at in (0, 512):
                t = np.zeros((1, 3, 3), np.int64)
                t[0, :, k] = at
                t[0, 1, (k + 1) % 3] = t[0, 2, (k + 2) % 3] = 300
                boxes = np.moveaxis(vb._touched(t, zero, cell, size, 1), (2, 0, 1)[k], 0)
                with self.subTest(axis=k, at=at):
                    self.assertEqual(np.flatnonzero(boxes.any((1, 2))).tolist(), [3 if at else 0])
                    self.assertEqual(len(vb._within(t, zero, cell, size)), 1)


class Open(unittest.TestCase):
    def test_up_to_what_stays_the_stocks_is_a_way(self) -> None:
        """A box of the stock's 40/256 m into a cell: somebody beside it is in that cell, and nothing may be put there."""
        size, cell = (12, 12, 12), np.array((128, 128, 128))
        box = np.floor(np.array(around(3 + 40 / 256, 0, 3 + 40 / 256, 5.4, 5.4, 5.4)) * 256).astype(np.int64).reshape(-1, 3, 3)
        way = vb._open(np.array([[(0, 0, 0), (9, 0, 0), (0, 0, 9)]], np.int64), box, np.zeros(size, bool), np.zeros(3, np.int64), cell)
        self.assertEqual(way[4, 8, 6], vb.WAY)
        self.assertEqual(way[4, 6, 8], vb.WAY)
        self.assertGreaterEqual(way[4, 8, 8], vb.CORNER, 'within it nobody is')

    def test_over_a_ledge_at_a_ways_side_is_a_way(self) -> None:
        """A way 1.05 m wide, ending 0.15 m into a cell that has nothing in it but for a ledge further down."""
        size, cell = (8, 16, 14), np.array((128, 128, 128))
        walls = around(2.4, 0, 2, 3.1, 2.6, 6) + around(4.15, 0, 2, 5.4, 1.1, 6) + around(4.6, 1.1, 2, 5.4, 2.6, 6) + around(2.4, 2.6, 2, 5.4, 3.4, 6)
        own = np.floor(np.array(walls) * 256).astype(np.int64)
        way = vb._open(own, np.zeros((0, 3, 3), np.int64), np.zeros(size, bool), np.zeros(3, np.int64), cell)
        self.assertEqual(way[3, 8, 7], vb.WAY)
        self.assertEqual(way[3, 8, 8], vb.WAY)


    def by_hand(self, own, others, solid, cell) -> np.ndarray:  # noqa: ANN001
        """What the same words say, a box at a time and as slowly as can be."""
        parts, wide, high = vb.passage(tuple(int(v) for v in cell), int((cell * solid.shape[::-1]).max()))
        zero = np.zeros(3, np.int64)
        mine, rest = (vb._touched(t, zero, cell, solid.shape, parts) != 0 for t in (own, others))
        room = ((0, high), (wide, wide), (wide, wide))
        inner = np.s_[:mine.shape[0], wide:-wide, wide:-wide]

        def stands(blocked):  # noqa: ANN001, ANN202 - by the box's low corner
            out = np.zeros(np.add(blocked.shape, (high, 2 * wide, 2 * wide)), bool)
            blocked = np.pad(blocked, room)
            for at in np.ndindex(*(n - k + 1 for n, k in zip(out.shape, (high, wide, wide)))):
                out[at] = not blocked[tuple(slice(a, a + k) for a, k in zip(at, (high, wide, wide)))].any()
            return out

        def reach(may, has):  # noqa: ANN001, ANN202
            while True:
                more = has | vb._beside(has) & may
                if (more == has).all():
                    return has
                has = more

        def swept(at):  # noqa: ANN001, ANN202
            out = np.zeros_like(at)
            for y, z, x in np.argwhere(at):
                out[y:y + high, z:z + wide, x:x + wide] = True
            return out
        fits, hollow = stands(mine | rest), stands(mine)
        reached = np.zeros_like(fits)
        reached[0, 0, 0] = True
        reached = reach(fits, reached)
        inside = fits & ~reached | hollow & ~fits & ~reach(hollow, fits)
        out, room = swept(reached), swept(inside)[inner]
        out = (out | vb._around(out) & ~np.pad(mine, ((0, high), (wide, wide), (wide, wide))))[inner]

        def by_cell(v):  # noqa: ANN001, ANN202
            y, z, x = solid.shape
            return v.reshape(y, parts, z, parts, x, parts).any((1, 3, 5))
        way = np.where(by_cell(out), vb.WAY, np.where(by_cell(room), vb.ROOM, 255)).astype(np.uint8)
        fronts = {k: (way == v) & ~solid for k, v in ((vb.WAYSIDE, vb.WAY), (vb.CORNER, vb.ROOM))}
        while any(f.any() for f in fronts.values()):
            for k in fronts:
                fronts[k] = vb._beside(fronts[k]) & (way == 255) & ~solid
                way[fronts[k]] = k
        way[way == 255] = vb.CORNER
        return way

    def test_random_rooms_as_by_hand(self) -> None:
        rng = np.random.default_rng(11)
        seen = np.zeros(4, int)
        for turn in range(40):
            cell = np.array([(128, 128, 128), (150, 170, 140), (260, 300, 256)][turn % 3])
            size = tuple(int(v) for v in rng.integers(4, 9, 3))
            most = cell[[0, 1, 2]] * (size[2], size[0], size[1])

            def boxes(n: int) -> np.ndarray:
                out = [np.zeros((0, 3, 3))]
                for _ in range(n):
                    a = rng.integers(0, most)                                   # noqa: B023 - called here
                    b = np.minimum(a + rng.integers(60, 900, 3), most)          # noqa: B023
                    out.append(np.array(around(*a, *b, faces=''.join(f for f in 'xXyYzZ' if rng.random() < .9)) or np.zeros((0, 3, 3)), float))
                return np.concatenate(out).astype(np.int64)
            own, others = boxes(int(rng.integers(1, 5))), boxes(int(rng.integers(0, 3)))
            solid = vb._halves(own, np.zeros(3, np.int64), cell, size) > 2
            way = vb._open(own, others, solid, np.zeros(3, np.int64), cell)
            np.testing.assert_array_equal(way, self.by_hand(own, others, solid, cell), str(turn))
            seen += np.bincount(way.ravel(), minlength=4)
        self.assertGreater(seen.min(), 0, 'each kind of place was there')

    def test_the_biggest_takes_little_memory(self) -> None:
        """120 x 120 x 150 m, by itself in a process: the most it had at once over what it had before."""
        code = """if 1:
            import ctypes, numpy as np, voxel_bake as vb
            class Counters(ctypes.Structure):
                _fields_ = [('size', ctypes.c_uint32), ('faults', ctypes.c_uint32)] + [(n, ctypes.c_size_t) for n in
                            ('most', 'now', 'a', 'b', 'c', 'd', 'pages', 'mostPages')]
            def memory():
                c, process = Counters(), ctypes.windll.kernel32.GetCurrentProcess
                process.restype = ctypes.c_void_p
                assert ctypes.windll.psapi.GetProcessMemoryInfo(ctypes.c_void_p(process()), ctypes.byref(c), ctypes.sizeof(c))
                return c
            cell = np.array((330, 301, 330))
            size = (128, 96, 96)
            side = 120 * 256
            p = np.array([(x, z) for x in (0, side) for z in (0, side)]) + 330
            tri = np.array([[(*p[a][:1], y0, p[a][1]), (p[b][0], y1, p[b][1]), (p[c][0], y2, p[c][1])] for a, b, c, y0, y1, y2 in
                            ((0, 1, 1, 0, 0, 38000), (0, 1, 0, 0, 38000, 38000), (0, 2, 2, 0, 0, 38000), (0, 2, 0, 0, 38000, 38000),
                             (3, 1, 1, 0, 0, 38000), (3, 1, 3, 0, 38000, 38000), (3, 2, 2, 0, 0, 38000), (3, 2, 3, 0, 38000, 38000),
                             (0, 1, 2, 38000, 38000, 38000), (3, 1, 2, 38000, 38000, 38000))], np.int64)
            solid = np.zeros(size, bool)
            before = memory().pages
            way = vb._open(tri, np.zeros((0, 3, 3), np.int64), solid, np.zeros(3, np.int64), cell)
            assert way[60, 45, 45] == vb.ROOM and way[60, 0, 0] == vb.WAY
            print((memory().mostPages - before) // 1000000)
        """
        out = subprocess.run([sys.executable, '-B', '-c', code], capture_output=True, text=True, env=os.environ | {'PYTHONPATH': os.pathsep.join(p for p in sys.path if p)})
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertLess(int(out.stdout), 300, 'MB')


class Recipes(unittest.TestCase):
    def test_python_and_cpp_give_the_same_sound_building(self) -> None:
        for name, s in SHAPES.items():
            with self.subTest(name):
                r = vr.of_shape(s)
                g = vr.build(r)
                self.assertIsNotNone(g)
                self.assertEqual(twin(g, r), native_build(r), TWIN)
                ok, why, held, _ = vb.judge(g)
                self.assertTrue(ok and held, why)

    def test_the_collision_is_where_the_model_is(self) -> None:
        """The walls' top too when the height is no whole number of storeys' 1/256 m, and from all sides."""
        for name, s in (*SHAPES.items(), ('odd', shape([box(-9.3, -7.1, 9.7, 8.2)], 21.37, style='office'))):
            with self.subTest(name):
                r = vr.of_shape(s)
                g = vr.build(r)
                g.forms = vb.built(r)[1]
                tri = np.concatenate([np.floor(p.pos.astype(np.float64)[p.tris] * vr.UNIT + .5) for p in bg.model_parts(s)])
                off = voxel_check.measured(g, tri)['off']
                for what in ('top flat', 'side flat'):              # in an outline's last few centimetres is nothing
                    self.assertLessEqual(off[what][-1], .03 * off[what].sum(), what)
                    self.assertLessEqual(voxel_check._within(off[what][:-1], 99), .05, what)
                if name == 'steep':                                   # as whole cells: the case is one
                    whole = dataclasses.replace(g, forms=b'')
                    off_ = voxel_check.measured(whole, tri)['off']
                    self.assertGreater(voxel_check._within(off_['side flat'][:-1], 99), .05)
                for what in ('top flat', 'top other'):              # nobody stands in the air
                    self.assertEqual(off[what][voxel_check.OFF + 27:-1].sum(), 0, what)

    def test_a_thin_piece_without_collision_is_listed_and_a_block_nobody_drew_too(self) -> None:
        r = vr.of_shape(shape([box(-6, -5, 6, 5)]))
        grid, u = vr.build(r), vr.UNIT
        grid.forms = vb.built(r)[1]
        own = np.concatenate([np.floor(p.pos.astype(np.float64)[p.tris] * u + .5) for p in bg.model_parts(shape([box(-6, -5, 6, 5)]))]).astype(np.int64)
        none = np.zeros((0, 3, 3), np.int64)
        self.assertEqual(voxel_thin.lacking(grid, own, none, .2, .35).tolist(), [])
        bar = np.array([[[9 * u, 2 * u, 0], [9 * u, 3 * u, 0], [9 * u, 3 * u, 12]]], np.int64)     # 3 m from the wall
        rows = voxel_thin.lacking(grid, np.concatenate([own, bar]), none, .2, .35)
        self.assertEqual({int(k) for k in rows[:, 0]}, {0})
        self.assertGreater(rows[:, 1].max(), 1.9)                                                   # as far as the ground
        top = own[:, :, 1].max()
        rows = voxel_thin.lacking(grid, own[(own[:, :, 1] < top - u).any(1)], none, .2, .35)        # its roof is not drawn
        self.assertIn(1, rows[rows[:, 12] > 0, 0])

    def test_random_outlines_too(self) -> None:
        rng = random.Random(1222)
        for turn in range(40):
            w, d, a, b = (rng.randint(24, 120) / 4 for _ in range(4))
            ring = [(0, 0), (w + a, 0), (w + a, d), (w, d), (w, d + b), (0, d + b)]
            skew = rng.randint(0, 12) / 4
            ring[2:4] = [(w + a, d + skew), (w, d)]
            if skew >= b:
                continue
            s = shape([ring], rng.randint(6, 60) * 0.5, style=rng.choice(('house', 'apartment', 'office', 'industrial')), skirt=rng.randint(1, 12) / 2)
            r = vr.of_shape(s)
            g = vr.build(r)
            self.assertIsNotNone(g, turn)
            self.assertEqual(twin(g, r), native_build(r), turn)
            ok, why, _, _ = vb.judge(g)
            self.assertTrue(ok, f'{turn}: {why}')

    def test_walls_stand_where_the_models_do(self) -> None:
        for name in ('block', 'court', 'gable', 'L'):
            s = SHAPES[name]
            g = vr.build(vr.of_shape(s))
            facade = np.concatenate([np.array(p.pos) for p in bg.model_parts(s) if len(p.pos)])
            solid = g.cells & vr.MATERIAL != 0
            with self.subTest(name):
                for k, axis in ((0, 2), (1, 0), (2, 1)):            # x, y, z: the first and the last solid cell
                    on = np.flatnonzero(solid.any(tuple(a for a in range(3) if a != axis)))
                    low, high = (g.origin[k] + int(v) * g.cell[k] for v in (on[0], on[-1] + 1))
                    self.assertLessEqual(abs(low - facade[:, k].min() * M), g.cell[k] * 0.75, 'xyz'[k])
                    self.assertLessEqual(abs(high - facade[:, k].max() * M), g.cell[k] * 0.75, 'xyz'[k])
        court = vr.build(vr.of_shape(SHAPES['court']))
        y, z, x = court.cells.shape
        self.assertTrue((court.cells[:, z // 2, x // 2] == vr.OUTSIDE).all(), 'the courtyard is open to the sky')

    def test_matter_wherever_the_models_draw(self) -> None:
        for name, s in SHAPES.items():
            g = vr.build(vr.of_shape(s))
            tri = np.concatenate([np.floor(np.array(p.pos, np.float64)[p.tris] * M + .5) for p in bg.model_parts(s)])
            with self.subTest(name):
                self.assertEqual(voxel_check.measured(g, tri)['bare'], 0)

    def test_no_recipe_no_building(self) -> None:
        r = vr.of_shape(SHAPES['block'])
        r.rings[0] = [r.rings[0][k] for k in (0, 2, 1, 3)]
        self.assertIsNone(vr.build(r))
        self.assertEqual(native_build(r), b'')


class Hold(unittest.TestCase):
    """native/voxel_hold.cpp and its reference make the same of the same building, held or not."""

    def scene(self, r: random.Random) -> types.SimpleNamespace:
        size = r.randint(4, 14), r.randint(6, 20), r.randint(6, 20)
        solid, drawn, free = (np.zeros(size, bool) for _ in range(3))
        cells = np.zeros(size, np.uint8)

        def some(k: int, thin: int) -> tuple:
            side = [r.randint(1, max(1, n - 5)) for n in size]
            if k < 3:
                side[k] = min(side[k], thin)
            at = [r.randint(0 if a == 0 else 2, max(0 if a == 0 else 2, n - s - (1 if a == 0 else 2))) for a, (n, s) in enumerate(zip(size, side))]
            return tuple(slice(a, min(a + s, n - (a0 > 0) * 2 - (a0 == 0))) for a0, (a, s, n) in enumerate(zip(at, side, size)))
        for _ in range(r.randint(2, 9)):
            at = some(r.randrange(4), r.randint(1, 2))
            solid[at] = drawn[at] = True
            cells[at] = r.choice((vr.MASONRY, vr.MASONRY, vr.SLAB, vr.CONCRETE, vr.CURTAIN))
        for _ in range(r.randint(0, 3)):
            drawn[some(r.randrange(3), 1)] = True
        for _ in range(r.randint(1, 4)):
            free[some(3, 1)] = True
        inside = ~solid & ~free & np.logical_or.accumulate(solid, 0) & np.array([r.random() < .9])
        cells[inside] = vr.INSIDE
        for _ in range(r.randint(0, 3)):                        # furnishing
            at = some(r.randrange(3), 1)
            cells[at] = np.where(inside[at], r.choice((vr.SLAB, vr.COLUMN, vr.MASONRY)), cells[at])
        side = r.choice((128, 192, 256, 448))
        one = types.SimpleNamespace(kind=r.choice((vb.BUILDING, vb.BUILDING, vb.FRAME)), tips=r.random() < .3, cells=cells, solid=solid, inside=inside, free=free, drawn=drawn,
                                    size=size, cell=(side, r.choice((128, 224, 300)), side), origin=(0, 0, 0), row=r.randint(0, 2))
        one._grid = types.MethodType(vb._Bake._grid, one)
        return one

    def heavy(self, r: random.Random) -> types.SimpleNamespace:
        """A block on posts that carry too much of it, rooms round them or not."""
        one = self.scene(r)
        size = high, z, x = r.randint(35, 55), r.randint(13, 15), r.randint(13, 15)
        one.size, one.cell, one.row, one.kind = size, (448, 448, 448), 0, vb.BUILDING
        one.solid, one.inside, one.free = (np.zeros(size, bool) for _ in range(3))
        one.solid[5:high - 1, 2:z - 2, 2:x - 2] = True
        one.cells = np.where(one.solid, r.choice((vr.CONCRETE, vr.COLUMN)), vr.OUTSIDE).astype(np.uint8)
        if r.random() < .8:
            one.inside[:5, 2:z - 2, r.choice((2, 6, 7)):x - 2] = True
        for w, u in [(r.randrange(3, z - 3), r.randrange(3, 6)) for _ in range(2)] if r.random() < .4 else \
                [(w, u) for w in range(4, z - 2, 4) for u in (4, 10)]:
            at = np.s_[:5, w, u]
            one.solid[at], one.inside[at], one.cells[at] = True, False, vr.COLUMN
        one.cells[one.inside & ~one.solid] = vr.INSIDE
        one.free = ~one.solid & ~one.inside
        one.drawn = one.solid.copy()
        return one

    def test_the_same_as_its_reference(self) -> None:
        r, seen = random.Random(11), collections.Counter()
        for n in range(600):
            a = self.heavy(r) if n % 10 == 0 else self.scene(r)
            b = types.SimpleNamespace(**{k: v.copy() if isinstance(v, np.ndarray) else v for k, v in vars(a).items()})
            b._grid = types.MethodType(vb._Bake._grid, b)
            with self.subTest(n=n):
                with unittest.mock.patch.object(ref, '_thicken', wraps=ref._thicken) as wide, unittest.mock.patch.object(ref, '_relieve', wraps=ref._relieve) as more:
                    (mine, hangs), (want, loose) = vb._Bake._hold(a), ref.hold(b)
                seen['thicken'] += wide.called
                seen['relieve'] += more.called
                self.assertEqual((mine.why, mine.steel, mine.narrowed), (want.why, want.steel, want.narrowed))
                self.assertEqual(hangs is None, loose is None)
                for x, y in ((hangs, loose), (a.cells, b.cells), (a.solid, b.solid), (a.inside, b.inside)):
                    self.assertTrue(np.array_equal(x, y))
                seen[want.why, loose is None, want.steel > 0, want.narrowed > 0] += 1
        for k, least in (((lambda why, *_: not why), 100), ((lambda why, *_: why == 'a part that nothing holds'), 50), ((lambda w, n, steel, m: steel), 10), ((lambda w, n, s, narrowed: narrowed), 0)):
            self.assertGreater(sum(v for key, v in seen.items() if isinstance(key, tuple) and k(*key)), least, seen)
        self.assertGreater(min(seen['thicken'], seen['relieve']), 2, seen)

    def test_halves_and_bytes(self) -> None:
        r = np.random.default_rng(4)
        for size in ((3, 4, 5), (6, 7, 9)):
            cell, origin = np.array((96, 130, 111)), np.array((5, -7, 40))
            tri = r.integers(-200, 1100, (60, 3, 3)) + origin
            half = vb._touched(tri, origin, cell, size, 2)
            self.assertTrue(np.array_equal(vb._halves(tri, origin, cell, size), half.reshape(size[0], 2, size[1], 2, size[2], 2).sum((1, 3, 5))))
        cells = np.repeat(r.integers(0, 3, 90).astype(np.uint8), 700)[:63000].reshape(10, 70, 90)
        g = vr.Grid((128, 128, 128), (-3, 0, 9), cells, np.where(cells, vr.WHOLE, 0).astype(np.uint8))
        self.assertEqual(vb.encoded(g), vr.encode(g))


class Bake(unittest.TestCase):
    def test_a_stock_building_gets_an_inside(self) -> None:
        parts, models = stock()
        b = vb.bake(parts, models)
        self.assertIsNotNone(b.grid, b.why)
        ok, why, held, _ = vb.judge(b.grid)
        self.assertTrue(ok and held, why)
        self.assertNotIn(6, b.parts, 'the sign stays the stock\'s')
        self.assertEqual(b.parts, tuple(range(6)))
        cells = b.grid.cells
        solid = cells & vr.MATERIAL != 0
        for m in (vr.SLAB, vr.COLUMN, vr.MASONRY):
            self.assertTrue((cells & vr.MATERIAL == m).any(), m)
        self.assertGreater(int((cells == vr.INSIDE).sum()), int(solid.sum()) // 2, 'rooms')
        y, z, x = solid.shape
        where = np.argwhere(solid)
        for k, axis, want in ((0, 2, (-10, 10)), (1, 0, (0, 15.5)), (2, 1, (-7.5, 7.5))):
            low = (b.grid.origin[k] + int(where[:, axis].min()) * b.grid.cell[k]) / M
            high = (b.grid.origin[k] + int(where[:, axis].max() + 1) * b.grid.cell[k]) / M
            self.assertLess(abs(low - want[0]) + abs(high - want[1]), 1.0, 'xyz'[k])
        self.assertTrue((solid & (cells & vr.ANCHORED != 0))[0].any(), 'it stands on the ground')

    def test_too_much_in_one_place_is_refused(self) -> None:
        parts, models = stock()
        self.assertIsNotNone(vb.bake(parts, models).grid)
        tooth = np.array(around(0, .5, 0, .065, .8, .065))              # all over the roof
        at = np.array([(-9.8 + .13 * a, 0, -7.3 + .13 * b) for a in range(150) for b in range(111)])
        teeth = (tooth[None] + at[:, None, None]).reshape(-1, 3, 3)
        b = vb.bake(parts, models | {'roof.mdb': np.concatenate((models['roof.mdb'], teeth))})
        self.assertEqual((b.grid, b.why), (None, 'too much in one place for its collision'))

    def test_the_same_bytes_twice(self) -> None:
        parts, models = stock()
        self.assertEqual(vr.encode(vb.bake(parts, models).grid), vr.encode(vb.bake(parts, models).grid))

    def test_a_turned_part_is_where_it_stands(self) -> None:
        tri = np.array([[(1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)]])
        got = vb.placed(tri, (10.0, 0.0, 0.0), (0.0, 1.0, 0.0, 0.0))    # half a turn about y
        self.assertEqual(got.tolist(), [[[9 * M, 0, 0], [10 * M, M, 0], [10 * M, 0, -M]]])

    def test_what_cannot_be_one_is_refused_with_its_reason(self) -> None:
        parts, models = stock()
        self.assertEqual(vb.bake(parts, {}).why, 'no surface')
        slab = {'deck.mdb': np.array(around(-35, 0, -5, 35, 0.5, 5)), 'post.mdb': np.array(around(-1, 0, -1, 1, 8, 1))}
        deck = (('post.mdb', (0.0, 0.0, 0.0), STILL), ('deck.mdb', (0.0, 8.0, 0.0), STILL))
        b = vb.bake(deck, slab, vb.FRAME)                           # 34 m out from its one post: further than steel goes
        self.assertIsNone(b.grid)
        self.assertEqual(b.why, 'a part that nothing holds')
        self.assertEqual(b.left, (), 'the deck is no trifle to leave to the stock')

    def test_a_porch_stays_as_open_as_it_was(self) -> None:
        """Three storeys on a ground floor open to the front, where its posts stand: in the arcade nothing is that is not drawn."""
        parts, posts, models = arcade()
        b = vb.bake((*parts, *posts), models)
        self.assertIsNotNone(b.grid, b.why)
        self.assertEqual(b.parts, tuple(range(len(parts) + 4)), 'the posts carry it: they are the building')
        self.assertTrue(solid_in(b.grid, (-9, .5, -6.9), (9, 3, -3)).any(), 'the closed part has its columns and walls')
        self.assertFalse(solid_in(b.grid, (-9, .5, -1), (9, 2.5, 6)).any(), 'the arcade has none')
        # What stays the stock's closes it: a shop with its window, two party walls. That is a room.
        shut = (*parts, *posts, ('front.mdb', (0., 0., 7.4), STILL), ('side.mdb', (-10., 0., 0.), STILL), ('side.mdb', (9.9, 0., 0.), STILL))
        c = vb.bake(shut, models)
        self.assertIsNotNone(c.grid, c.why)
        self.assertNotIn(len(shut) - 3, c.parts)
        cells = c.grid.cells[tuple(region(c.grid, (-9, .5, -1), (9, 2.5, 6)))]
        self.assertFalse((cells == vr.OUTSIDE).any(), 'the shop is inside')

    def test_nothing_is_propped_in_the_open(self) -> None:
        """A house on four posts at the corners, 26 m apart: only a post where people drive would hold it, so there is none."""
        models = {'post.mdb': np.array(around(-.5, 0, -.5, .5, 4, .5)), 'wall.mdb': np.array(around(-13.5, 0, -13.5, 13.5, 3.5, 13.5)),
                  'near.mdb': np.array(around(-3.5, 0, -3.5, 3.5, 3.5, 3.5))}
        def on(name, a):  # noqa: ANN001, ANN202
            return (*(('post.mdb', (x, 0., z), STILL) for x in (-a, a) for z in (-a, a)), *((name, (0., 4 + 3.5 * k, 0.), STILL) for k in range(3)))
        b = vb.bake(on('wall.mdb', 13.), models)
        self.assertIsNone(b.grid)
        self.assertEqual(b.why, 'a part that nothing holds')
        c = vb.bake(on('near.mdb', 3.), models)                     # the same 6 m apart holds
        self.assertIsNotNone(c.grid, c.why)
        self.assertFalse(solid_in(c.grid, (-2, .5, -3), (2, 3, 3)).any())
        self.assertTrue(solid_in(c.grid, (-2, 5, -2), (2, 14, 2)).any())

    def test_what_hangs_is_joined_or_left_and_never_cut_off(self) -> None:
        parts, models = stock()
        models |= {'top.mdb': np.array(around(-10, 0, -7.5, 10, 3, 7.5)), 'cube.mdb': np.array(around(-2, 0, -2, 2, 7.5, 2)),
                   'high.mdb': np.array(around(-2, 0, -2, 2, 9, 2))}
        for what, more, at in (('a seam a cell wide', 'top.mdb', (0., 16.1, 0.)), ('corner to corner', 'cube.mdb', (12.05, 15.55, 0.))):
            with self.subTest(what):
                b = vb.bake((*parts, (more, at, STILL)), models)
                self.assertIsNotNone(b.grid, b.why)
                self.assertEqual((b.parts, b.left), ((*range(6), 7), ()))
                self.assertEqual(bare(b, (*parts, (more, at, STILL)), models), 0)
                low, high = (models[more].reshape(-1, 3).min(0) + at, models[more].reshape(-1, 3).max(0) + at)
                self.assertTrue(solid_in(b.grid, (high[0] - .03, low[1] + .6, low[2] + .6), (high[0] - .03, high[1] - .6, high[2] - .6)).all(), 'all of its wall')
        away = (*parts, ('high.mdb', (0., 20., 0.), STILL))          # 4 m over the roof, on nothing
        b = vb.bake(away, models)
        self.assertIsNotNone(b.grid, b.why)
        self.assertEqual((b.parts, b.left), (tuple(range(6)), (7,)))
        self.assertFalse((b.grid.origin[1] + b.grid.cell[1] * len(b.grid.cells) > 17 * M), 'nothing of it in the grid')

    def test_a_loose_slab_within_a_part_stays_the_stock_s(self) -> None:
        parts, models = stock()
        whole = vb.bake(parts, models).grid
        roof = models['roof.mdb']
        slab = np.array(around(-1.5, 5.5, -1.5, 1.5, 6, 1.5))       # over the roof, on nothing
        models['roof.mdb'] = np.concatenate([roof[:3], slab, roof[3:]])
        b = vb.bake(parts, models)
        self.assertIsNotNone(b.grid, b.why)
        self.assertEqual((b.parts, b.left), (tuple(range(6)), ()))
        self.assertEqual([(k, t.tolist()) for k, t in b.crumbs], [(5, list(range(3, 3 + len(slab))))])
        mine, rest = vb.stands_for(b, parts, models)
        self.assertEqual(len(rest), len(slab) + len(models[parts[6][0]]))
        self.assertEqual(len(mine) + len(rest), sum(len(models[p[0]]) for p in parts))
        self.assertFalse(solid_in(b.grid, (-2, 18, -2), (2, 22, 2)).any(), 'nothing of it in the grid')
        self.assertEqual((b.grid.cells[:len(whole.cells) - 1] & vr.MATERIAL != 0).sum(), (whole.cells[:-1] & vr.MATERIAL != 0).sum())
        # One that hangs on to the roof by a corner is no piece by itself, and one as big as a storey no trifle.
        string = np.array([[(0., .5, 0.), (0., 5.5, 0.), (.01, 5.5, 0.)]]) + (roof.reshape(-1, 3)[0] - (0., .5, 0.)) * (1, 0, 1)
        tied = np.concatenate([slab + string[0, 1] - slab[0, 0], string + (0, roof.reshape(-1, 3)[0][1] - .5, 0)])
        big = np.concatenate([np.array(around(-9, 5.5 + 3 * k, -7, 9, 6 + 3 * k, 7)) for k in range(3)])
        c = vb.bake(parts, models | {'roof.mdb': np.concatenate([roof, tied])})
        self.assertIsNotNone(c.grid, c.why)
        self.assertEqual(c.crumbs, ())
        self.assertGreater(len(c.grid.cells), len(b.grid.cells) + 8, 'it is in the grid')
        c = vb.bake(parts, models | {'roof.mdb': np.concatenate([roof, big])})
        self.assertEqual((c.grid, c.crumbs, c.why), (None, (), 'a part that nothing holds'))

    def test_the_tip_of_a_ruins_slab_hangs_by_its_bars(self) -> None:
        """A slab that slid out of a ruin, 11 m of it in the air: once the whole house was refused for its last few cells."""
        parts, models = stock()
        tip = np.array(around(9, 0, 0, 20.5, .5, .6))
        b = vb.bake(parts, models | {'roof.mdb': np.concatenate((models['roof.mdb'], tip))})
        self.assertIsNotNone(b.grid, b.why)
        girder = b.grid.cells & vr.MATERIAL == vr.GIRDER
        self.assertGreater(np.count_nonzero(girder), 0)
        self.assertLess(np.count_nonzero(girder), 40)
        self.assertEqual(b.crumbs, ())
        self.assertTrue(vb.judge(b.grid)[0])

    def test_a_steel_bridge_goes_from_pier_to_pier(self) -> None:
        models = {'pier.mdb': np.array(around(-1, 0, -3, 1, 8, 3)), 'deck.mdb': np.array(around(-29, 0, -4, 29, 1.5, 4))}
        road = (*(('pier.mdb', (x, 0., 0.), STILL) for x in (-28., 0., 28.)), ('deck.mdb', (0., 8., 0.), STILL))
        b = vb.bake(road, models, vb.FRAME)
        self.assertIsNotNone(b.grid, b.why)
        self.assertTrue((b.grid.cells & vr.MATERIAL == vr.GIRDER).any())
        self.assertGreater(b.steel, 0)
        self.assertEqual(vb.bake((road[0], *road[2:]), models, vb.FRAME).why, 'a part that nothing holds', 'without the middle one')
        self.assertIsNone(vb.bake(road, models, vb.BUILDING).grid, 'no house is a bridge')

    def test_everything_drawn_has_matter_by_it(self) -> None:
        """A rail 5 cm thin along the roof's edge, a pipe up the wall, an awning: no surface further than a cell from matter."""
        parts, models = stock()
        rail = around(-10, 1.0, 7.40, 10, 1.05, 7.45) + sum((around(x, 0, 7.40, x + .05, 1, 7.45) for x in range(-10, 11, 2)), [])
        models['roof.mdb'] = np.concatenate([models['roof.mdb'], np.array(rail) + (0, .5, 0),
                                             np.array(around(4.3, -11, 7.6, 4.4, .5, 7.7)), np.array(around(-6, -10, 7.5, -2, -9.95, 9.3))])
        b = vb.bake(parts, models)
        self.assertIsNotNone(b.grid, b.why)
        self.assertEqual(bare(b, parts, models), 0)

    def test_a_face_from_both_sides_takes_no_row_more(self) -> None:
        for high in (10.5, 12.0):
            one = np.array(around(-10, 0, -7.5, 10, high, 7.5))
            for what, tri in (('once', one), ('both sides', np.concatenate([one, one[:, ::-1]])), ('inside out', one[:, ::-1])):
                with self.subTest(what, high=high):
                    b = vb.bake((('all.mdb', (0., 0., 0.), STILL),), {'all.mdb': tri})
                    self.assertIsNotNone(b.grid, b.why)
                    on = np.flatnonzero((b.grid.cells & vr.MATERIAL != 0).any((1, 2)))
                    self.assertEqual((b.grid.origin[1] + (on[-1] + 1) * b.grid.cell[1], on[0]), (high * M, 0))
                    sides = b.grid.cells & vr.MATERIAL != 0
                    self.assertFalse(sides[:, :, :2].any() or sides[:, :, -2:].any() or sides[:, :2].any() or sides[:, -2:].any())

        # ... nor does a roof lower than the part's top, which the part's bounds say nothing about
        two = np.array(around(-10, 0, -7.5, 0, 10.5, 7.5, 'xXyYzZ') + around(0, 0, -7.5, 10, 7, 7.5, 'XyYzZ'))
        for what, tri in (('once', two), ('both sides', np.concatenate([two, two[:, ::-1]]))):
            with self.subTest(what):
                b = vb.bake((('all.mdb', (0., 0., 0.), STILL),), {'all.mdb': tri})
                self.assertIsNotNone(b.grid, b.why)
                self.assertTrue(solid_in(b.grid, (2, 6.6, -6), (9, 6.9, 6)).all())
                self.assertFalse(solid_in(b.grid, (2, 7.1, -6), (9, 9, 6)).any())

    def test_a_column_grows_into_rooms_alone(self) -> None:
        cells = np.zeros((6, 7, 7), np.uint8)
        inside = np.zeros(cells.shape, bool)
        inside[:, :, 4:] = True                                     # x 0-2 the open, 3 the column's place, 4-6 a room
        cells[inside] = vr.INSIDE
        cells[:, 3, 3] = vr.COLUMN
        self.assertTrue(ref._thicken(cells, inside, np.array([np.ravel_multi_index((5, 3, 3), cells.shape)])))
        wide = cells & vr.MATERIAL == vr.COLUMN
        self.assertTrue(wide[:, 2:5, 4].all())
        self.assertFalse(wide[:, :, :3].any() or wide[:, (2, 4), 3].any(), 'nothing in the open')

    def test_behind_a_door_just_as_big_as_somebody_it_is_closed_and_says_so(self) -> None:
        """In whole cells the door is narrower: nobody comes in, and nothing is put there that the model does not have."""
        walls = around(-6, 0, -5, 6, 3.5, 5, 'xXZYy') + around(-6, 3.5, -5, 6, 7, 5)
        for x0, y0, x1, y1 in ((-6, 0, 0, 3.5), (1, 0, 6, 3.5), (0, 1.76, 1, 3.5)):
            walls += around(x0, y0, -5, x1, y1, -4.7)
        b = vb.bake((('house.mdb', (0., 0., 0.), STILL),), {'house.mdb': np.array(walls)})
        self.assertIsNotNone(b.grid, b.why)
        y, z, x = region(b.grid, (-4, 1.2, -3), (4, 2.2, 3))
        self.assertTrue((b.grid.cells[y, z, x] == vr.INSIDE).all())

    def test_what_hangs_leans_on_what_else_is_drawn_there(self) -> None:
        cells = np.zeros((6, 9, 9), np.uint8)
        cells[:, 4, 7] = vr.MASONRY                                 # a wall, a bar that ends two cells before it
        cells[3, 4, 2:6] = vr.COLUMN
        solid = cells != 0
        drawn = solid.copy()
        drawn[3, 4, 6] = drawn[2, 1:4, 2] = True                    # what is drawn between them is less than half a cell
        none = np.zeros(cells.shape, bool)
        b = types.SimpleNamespace(cells=cells, solid=solid.copy(), drawn=drawn, inside=none.copy(), free=none, narrowed=none.copy())
        self.assertTrue(ref._fill(b, np.flatnonzero(cells == vr.COLUMN), 0, False))
        self.assertTrue(cells[3, 4, 6], 'it reaches the wall')
        self.assertTrue(((cells != 0) == (solid | (drawn & (np.indices(cells.shape)[1] >= 3)))).all(), 'where something is drawn, beside it')

    def test_a_column_goes_through_a_slit_and_not_through_the_open(self) -> None:
        for gap, whole in ((2, True), (6, False)):
            cells = np.full((16, 9, 9), vr.OUTSIDE, np.uint8)
            inside = np.zeros(cells.shape, bool)
            inside[:6, 2:7, 2:7] = True
            cells[inside] = vr.INSIDE
            cells[6, 2:7, 2:7] = cells[7 + gap, 2:7, 2:7] = vr.SLAB
            loose = np.flatnonzero(np.arange(cells.size).reshape(cells.shape) // 81 == 7 + gap)
            loose = loose[cells.ravel()[loose] == vr.SLAB]
            ref._prop(cells, inside, np.zeros(cells.shape, bool), loose, 128, 0, 1)
            self.assertEqual(bool((cells[7:7 + gap] == vr.COLUMN).any()), whole, gap)

    def test_a_pier_that_cannot_grow_gets_columns_beside_it(self) -> None:
        cells = np.zeros((8, 30, 30), np.uint8)
        inside = np.zeros(cells.shape, bool)
        inside[:7, 15:28, 2:28] = True                              # a shop behind its front at z 14
        cells[inside] = vr.INSIDE
        cells[7, 2:28, 2:28] = vr.SLAB
        cells[:7, 14, 14] = vr.COLUMN
        before = cells.copy()
        self.assertTrue(ref._relieve(cells, inside, ~inside & (cells == 0), np.array([14 * 30 + 14]), 128, 0))
        new = (cells != before) & (np.arange(8) < 7)[:, None, None]
        self.assertTrue(new.any())
        self.assertFalse((new & ~inside).any())
        self.assertGreaterEqual(int(new[0].sum()), 2)

    def test_kinds(self) -> None:
        self.assertEqual(vb.kind_of('NW_MAP_BD2020_01.mosb'), vb.BUILDING)
        self.assertEqual(vb.kind_of('nw_hct_towercrane_01.mosb'), vb.FRAME)
        self.assertEqual(vb.kind_of('com_ym_tank01.mosb'), vb.MASS)


if __name__ == '__main__':
    unittest.main()
