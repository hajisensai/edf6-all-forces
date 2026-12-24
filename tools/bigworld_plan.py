"""The developer's side of the big-world missions (tools/bigworld_mission.py): where every point of each place's battle stands.

  python tools/bigworld_plan.py plan  [PLACE ...]     write edf5campaign/places.json (no names: every place there is data of)
  python tools/bigworld_plan.py thumb [PLACE ...]     write their pictures into edf5campaign/places.rab

plan reads the model packs' own files, those the game installs (worldmap_hires, worldmap_buildings), so a point's height is the
running game's ground there. A point stands on dry, open ground, clear of every wall and tree by WALL and TREE and its own radius, and one can walk from the
start to each of them round the buildings (the same steepness as the navigation mesh, pylib/placenav.py).
thumb draws the place's ground, roads, trees and houses from the start towards the last site (no game needed; the surface tool's
inputs and build/streamworld_surface_check.exe are)."""
from __future__ import annotations

import argparse
import json
import math
import os
import sys
import tempfile

import numpy as np

import _paths
import bigworld_mission as bm
import building_plan
import hires_format as hf
import mdb
import placeground
import placenav as pn
import streamworld
import texfile
import texfile_accel
import worldhires_pack as wp
import worldmap
import worldmap_surface as tool
import worldsurface as ws
import worldsurface_preview as wv
import worldsurface_trees

BUILDINGS = r'D:\APP\edf6-models\worldmap_buildings'
REACH = 1500                     # m from the origin, either axis: well inside the ground that stays (placenav.HALF)
WALL, TREE = 2.0, 3.0            # m of ground a wall and a trunk keep for themselves: the 1 m drawing of the walls (1.5 m off at most) is
FINE = 4                         # inside the first; wall pixels a grid cell
SITE_SPREAD = 140                # m: a site's points round its middle
GROUPS_APART = 50.0
FLAT = 0.35                      # a vehicle's or a squad's place: the ground's slope over 8 m
STEP = 8                         # cells between the middles tried
THUMB = (440, 220)


class Ground:
    def __init__(self, place: str, models: str, plans: str) -> None:
        name = streamworld.place_map(place)
        with open(os.path.join(models, f'{name}.STREAM'), 'rb') as f:
            stream = f.read()
        self.g = g = placeground.PlaceGround(stream, os.path.join(models, wp.PACK_FILE), os.path.join(models, wp.SURFACE_FILE), pn.CELLS)
        with open(os.path.join(plans, f'{name}{building_plan.KIND}'), 'rb') as f:
            self.plan = building_plan.load(f.read())
        with open(os.path.join(models, f'{name}{building_plan.WOODS_KIND}'), 'rb') as f:
            self.woods = building_plan.load_woods(f.read())
        from PIL import Image, ImageDraw
        from scipy import ndimage
        from scipy.spatial import cKDTree
        n = pn.CELLS + 1
        fine = pn.CELLS * FINE + 1      # drawn at 1 m: the drawing drops a corner's fraction
        walls = Image.new('1', (fine, fine))
        draw = ImageDraw.Draw(walls)
        for q in self.plan.placed:
            r = (building_plan.outline(q) / pn.CELL + g.half) * FINE
            draw.polygon([(float(x), float(z)) for x, z in r], fill=1, outline=1)
        drawn = np.array(walls, bool)
        # m from each node to a wall; a node is a wall's when one is in its cell
        wall = (ndimage.distance_transform_edt(~drawn)[::FINE, ::FINE] * (pn.CELL / FINE)).astype(np.float64) if drawn.any() else np.full((n, n), 1e6)
        self.walls = wall < pn.CELL / 2
        # m from each node to a trunk, itself and not its cell: in a wood the few metres of a cell are the room there is
        trunks = worldsurface_trees.trunks(self.woods)
        trunk = np.full((n, n), 1e6)
        if trunks:
            line = (np.arange(n) - g.half) * pn.CELL
            trunk = cKDTree(np.array(trunks)).query(np.stack(np.meshgrid(line, line), -1).reshape(-1, 2))[0].reshape(n, n)
        steep = pn.steep(g.y)
        ledge = np.zeros((n, n), bool)
        for dj, di in ((0, 0), (0, 1), (1, 0), (1, 1)):
            ledge[dj:n - 1 + dj, di:n - 1 + di] |= steep
        wet = g.depth > 0
        gz, gx = np.gradient(g.y, pn.CELL)
        slope = np.hypot(gx, gz)
        edt = lambda m: ndimage.distance_transform_edt(~m) * pn.CELL if m.any() else np.full(m.shape, 1e6)  # noqa: E731
        # the open ground round each node
        self.clear = np.minimum.reduce([wall - WALL, trunk - TREE, edt(wet), edt(ledge), edt(slope > FLAT)])
        parts, count = ndimage.label(~self.walls & ~ledge)
        sizes = np.bincount(parts.ravel())
        sizes[0] = 0
        self.walk = parts == int(sizes.argmax())
        far = np.abs((np.arange(n) - g.half) * pn.CELL) <= REACH
        self.clear[~(far[:, None] & far[None, :]) | ~self.walk] = 0.0

    def pick(self, middle: tuple[int, int], spread: float, needs: dict[str, float], apart: float = 0.0) -> dict | None:
        """Points (row, column, clear) for `needs`, the widest first, the nearest to `middle` that keep clear of each other (`apart` m at least)."""
        r = int(spread // pn.CELL)
        j0, i0 = max(middle[0] - r, 0), max(middle[1] - r, 0)
        part = self.clear[j0:middle[0] + r + 1, i0:middle[1] + r + 1]
        jj, ii = np.mgrid[j0:j0 + part.shape[0], i0:i0 + part.shape[1]]
        d = np.hypot(jj - middle[0], ii - middle[1]) * pn.CELL
        held, out = [], {}
        for name, need in sorted(needs.items(), key=lambda kv: -kv[1]):
            ok = (part >= need) & (d <= spread)
            for j, i, c in held:
                ok &= np.hypot(jj - j, ii - i) * pn.CELL >= max(need + c, apart)
            if not ok.any():
                return None
            k = np.unravel_index(np.where(ok, d, np.inf).argmin(), d.shape)
            at = (int(jj[k]), int(ii[k]), need)
            held.append(at)
            out[name] = at
        return out

    def point(self, j: int, i: int, clear: float) -> list[float]:
        x, z = (i - self.g.half) * pn.CELL, (j - self.g.half) * pn.CELL
        return [float(x), round(self.g.height(x, z), 2), float(z), clear]


def battle(g: Ground) -> dict[str, list[float]]:
    """The start nearest the middle of the place, then the four sites: each the most open ground of those far enough from the
    start and the other sites, turning round the start so the whole place is fought over."""
    m = g.g.half
    r = int(REACH // pn.CELL)
    grid = [(j, i) for j in range(m - r, m + r + 1, STEP) for i in range(m - r, m + r + 1, STEP) if g.clear[
        max(j - STEP, 0):j + STEP, max(i - STEP, 0):i + STEP].max(initial=0.0) >= bm.GROUP_CLEAR]
    start = None
    for c in sorted(grid, key=lambda c: math.hypot(c[0] - m, c[1] - m)):
        start = g.pick(c, 90.0, bm.START)
        if start:
            break
    if not start:
        raise SystemExit(f'{g.g.bound.place}: no open ground for a start')
    out = dict(start)
    s = start['player']
    dist = lambda a, b: math.hypot(a[0] - b[0], a[1] - b[1]) * pn.CELL  # noqa: E731
    needs = {str(k): bm.GROUP_CLEAR for k in range(1, bm.GROUPS + 1)}
    sites: list[tuple[int, int]] = []
    for name, near, wide in (('a', 450, 800), ('b', 700, 1200), ('c', 700, 1200), ('d', 850, 1700)):
        best, held = None, None
        for c in grid:
            if not near <= dist(c, s) <= wide or any(dist(c, o) < 550 for o in sites):
                continue
            got = g.pick(c, SITE_SPREAD, needs, GROUPS_APART)
            if not got:
                continue
            j, i = c
            open_ground = float((g.clear[max(j - 25, 0):j + 26, max(i - 25, 0):i + 26] >= bm.GROUP_CLEAR).mean())
            score = min(open_ground, 0.5) + 0.25 * min((dist(c, o) for o in sites), default=0) / 1000.0 + (0.4 * dist(c, s) / 1000.0 if name == 'd' else 0.0)
            if best is None or score > best:
                best, held = score, (c, got)
        if held is None:
            raise SystemExit(f'{g.g.bound.place}: no ground for site {name}')
        sites.append(held[0])
        out.update({name + k: v for k, v in held[1].items()})
    points = {n: g.point(*v) for n, v in out.items()}
    for name, (j, i) in zip(bm.SITES, sites):
        top = float(g.g.y[max(j - 50, 0):j + 51, max(i - 50, 0):i + 51].max())
        points[f'{name}_air'] = [float((i - m) * pn.CELL), round(top + bm.AIR, 2), float((j - m) * pn.CELL), 40.0]
    return points


def places_of(names: list[str], models: str) -> list[str]:
    have = [p for p in worldmap.PLACES if os.path.isfile(os.path.join(models, f'{streamworld.place_map(p)}.STREAM'))]
    bad = sorted(set(names) - set(have))
    if bad:
        raise SystemExit(f'no data of: {" ".join(bad)}')
    return [p for p in have if not names or p in names]


def cmd_plan(a: argparse.Namespace) -> int:
    places = places_of(a.places, a.models)
    held = bm.plans() if a.places and os.path.isfile(bm.PLANS) else {}
    order = list(worldmap.PLACES)
    for p in places:
        g = Ground(p, a.models, a.plans)
        held[p] = {'data': f'{g.g.bound.data_hash:016x}', 'theme': list(bm.THEMES)[order.index(p) % len(bm.THEMES)],
                   'plateau': g.plan.source == 'plateau', 'points': battle(g)}
        q = held[p]['points']
        print(f'  {p}: start {q["player"][:3]}, sites ' + ', '.join(f'{math.dist(q["player"][:3:2], q[s + "1"][:3:2]):.0f} m' for s in bm.SITES), flush=True)
    doc = {'version': bm.VERSION, 'places': {p: held[p] for p in order if p in held}}
    text = json.dumps(doc, ensure_ascii=False, indent=1)
    import re
    text = re.sub(r'\[\s+([-0-9., \n]+?)\s+\]', lambda k: '[' + ' '.join(k[1].split()) + ']', text)     # a point a line
    with open(bm.PLANS, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text + '\n')
    return 0


def houses(g: Ground, height) -> np.ndarray:  # noqa: ANN001
    out, col = [], []
    for q in g.plan.placed:
        r = building_plan.outline(q)
        y0 = height(float(r[:, 0].mean()), float(r[:, 1].mean())) - 6.0
        y1 = y0 + 6.0 + q.height
        a, b = r, np.roll(r, -1, axis=0)
        p = lambda k, y: np.stack([k[:, 0], np.full(len(k), y), k[:, 1]], 1)  # noqa: E731
        mid = np.repeat(p(r.mean(0)[None], y1), len(r), 0)
        for tri, c in (((p(a, y0), p(b, y0), p(b, y1)), (172, 166, 156)), ((p(a, y0), p(b, y1), p(a, y1)), (172, 166, 156)),
                       ((mid, p(a, y1), p(b, y1)), (128, 118, 112))):
            t = np.stack(tri, 1)
            out += [t, t[:, ::-1]]
            col += [np.tile(np.array(c, np.float64), (len(t), 1))] * 2
    return wv._flat(np.concatenate(out), np.concatenate(col)) if out else np.zeros((0, 3, 6))


def cmd_thumb(a: argparse.Namespace) -> int:
    from PIL import Image
    done = {}
    if os.path.isfile(bm.THUMBS):
        with open(bm.THUMBS, 'rb') as f:
            done = {x.name: x for x in mdb.rab_read(f.read()).files}
    plans = bm.plans()
    hires = hf.Pack(os.path.join(a.models, wp.PACK_FILE))
    try:
        for p in [p for p in plans if not a.places or p in a.places]:
            g = Ground(p, a.models, a.plans)
            inp = tool.inputs(a.root, hires, p)
            s = ws.build(inp)
            trees, height = tool.woods_of(inp, s, hires, p, a.plans)
            q = plans[p]['points']
            with tempfile.TemporaryDirectory() as tmp:
                cover = os.path.join(tmp, 'surface.bin')
                with open(cover, 'wb') as f:
                    f.write(ws.pack({p: s}, 'picture'))
                sc = wv.Scene(a.check, a.models, tmp, p, cover)
                near = [wv._ground(sc.built('block', (x, z)), True) for x in range(-2, 2) for z in range(-2, 2)]
                far = np.concatenate([wv._ground(sc.built('far', (k, 0, 0)), False) for k in range(5)])
                mid = far.mean(1)
                far = far[~((np.abs(mid[:, 0]) < 2048) & (np.abs(mid[:, 2]) < 2048))]
                # over the start's shoulder at the last site
                x, _, z, _ = q['player']            # (the preview's scene is in metres over the sea)
                y = height(x, z)
                d = np.array([q['d1'][0] - x, q['d1'][2] - z])
                d /= np.linalg.norm(d)
                eye = np.array([x - d[0] * 260, 0.0, z - d[1] * 260])
                eye[1] = max(float(height(*np.clip(eye[::2], -2040, 2040))), y) + 190.0
                for b in g.plan.placed:     # over every tower between it and what it looks at
                    c = building_plan.outline(b).mean(0)
                    along, off = float((c - eye[::2]) @ d), abs(float((c - eye[::2]) @ np.array([-d[1], d[0]])))
                    if -60 < along < 420 and off < 130 + along * 0.3:
                        eye[1] = max(eye[1], float(height(float(c[0]), float(c[1]))) + b.height + 30.0)
                at = np.array([x + d[0] * 420, y, z + d[1] * 420])
                img = sc.draw(np.concatenate([*near, far, wv._woods(trees, height, None, 0.0), houses(g, height)]), eye, at,
                              (THUMB[0] * 2, THUMB[1] * 2), 760.0, 16000.0)
            small = Image.fromarray(img).resize(THUMB, Image.LANCZOS)
            if a.out:
                small.save(os.path.join(a.out, f'{p}.png'))
            data = texfile_accel.dxt1_dds(texfile.Image(*THUMB, bytearray(small.convert('RGBA').tobytes())))
            name = worldmap.place_key(p).replace('/', '_') + '.dds'
            done[name] = mdb.RabFile(name, 0, 0, mdb.cmpl_compress(data))
            print(f'  {p}', flush=True)
            _write(done)
    finally:
        hires.close()
    return 0


def _write(done: dict[str, mdb.RabFile]) -> None:
    rab = mdb.Rab(272, ['TEXTURE'], [done[n] for n in sorted(done)])
    with open(bm.THUMBS, 'wb') as f:
        f.write(mdb.rab_write(rab))


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    for name, run in (('plan', cmd_plan), ('thumb', cmd_thumb)):
        c = sub.add_parser(name)
        c.add_argument('places', nargs='*')
        c.add_argument('--models', default=tool.MODEL_DIR)
        c.add_argument('--plans', default=BUILDINGS)
        c.add_argument('--root', default=tool.DEFAULT_ROOT)
        c.add_argument('--check', default=os.path.join(_paths.ROOT, 'build', 'streamworld_surface_check.exe'))
        c.add_argument('--out', help='thumb: the pictures as PNG too')
        c.set_defaults(run=run)
    a = ap.parse_args(argv)
    return a.run(a)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
