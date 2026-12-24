"""Pictures of a real place's ground as the game is given it: the very buffers src/streamworld_surface.h makes (vertices, splat
weights, road meshes, water, the five far tiles; build/streamworld_surface_check.exe) and the woods of worldsurface_trees, drawn by
the check program's small rasteriser. Colours are the class weights' mean with the detail's light and dark over it; the game's
sky, shadows and haze are not here. A map from above, a view over the place, a view at a soldier's height, a crater before and
after. For looking at; nothing here is read by the game (tools/worldmap_surface.py preview).
"""
from __future__ import annotations

import math
import os
import subprocess
import tempfile

import numpy as np

import streamworld_layers as sl
import worldsurface as ws
import worldsurface_trees as wt

LEAVES, LEAF_VERTS = 64, 33 * 33
SPLAT, ASPHALT, DIRT, PAINT = range(4)
SKY = np.array([176, 200, 224], np.float64)
LIGHT = np.array([-0.45, 0.78, -0.43])
TREE_LIT = 2.2
NEAR = 3                                  # blocks each way that are drawn as near ones


class Built:
    """What streamworld_surface_check dumped of a block or a far tile; `corner` is in the world's frame, y the altitude."""

    def __init__(self, path: str):
        with open(path, 'rb') as f:
            b = f.read()
        self.cells = int(np.frombuffer(b, '<i4', 1)[0])
        self.cell, *self.corner = np.frombuffer(b, '<f8', 4, 4).tolist()
        at = 36
        self.ground = np.frombuffer(b, '<f4', LEAVES * LEAF_VERTS * 6, at).reshape(LEAVES, LEAF_VERTS, 6)
        at += self.ground.nbytes
        n = self.cells * self.cells
        self.splat = np.frombuffer(b, np.uint8, n * 0x50, at).reshape(self.cells, self.cells, 0x50)
        at += n * 0x50
        self.mixed = np.frombuffer(b, np.uint8, LEAVES, at).astype(bool)
        at += LEAVES
        self.box = np.frombuffer(b, '<f4', 2 * LEAVES, at).reshape(LEAVES, 2)
        at += 8 * LEAVES
        self.own, self.index = [], []
        for _ in range(LEAVES):
            head = np.frombuffer(b, '<u4', 5, at)
            at += 20
            self.own.append(np.frombuffer(b, '<f4', int(head[0]) * 6, at).reshape(-1, 6))
            at += int(head[0]) * 24
            idx = []
            for k in head[1:]:
                idx.append(np.frombuffer(b, '<u2', int(k), at).reshape(-1, 3).astype(np.int64))
                at += 2 * int(k)
            self.index.append(idx)
        if at != len(b):
            raise ValueError(f'{path}: {len(b) - at} bytes over')

    def list(self) -> np.ndarray:
        return self.splat[..., :4].copy().view('<u4')[..., 0]

    def weights(self) -> np.ndarray:
        return self.splat[..., 16:].reshape(self.cells, self.cells, 4, 16).astype(np.int64)

    def triangles(self, leaf: int, kind: int) -> np.ndarray:
        """(n, 3, 3) world corners of a leaf's own mesh."""
        v = np.concatenate([self.ground[leaf], self.own[leaf]])[:, :3].astype(np.float64) + self.corner
        return v[self.index[leaf][kind]]

    def grid(self, leaf: int) -> np.ndarray:
        """(2048, 3, 3): the leaf's own 32 x 32 cells, two triangles each, in the ground's fold (B-C) and winding."""
        v = self.ground[leaf][:, :3].astype(np.float64) + self.corner
        a = (np.arange(32)[:, None] * 33 + np.arange(32)[None, :]).ravel()
        return v[np.concatenate([np.stack([a, a + 1, a + 33], 1), np.stack([a + 34, a + 33, a + 1], 1)])]

    def colours(self) -> np.ndarray:
        """(cells, cells, 3): what each splat cell shows, display 0..255 (the shader's sum over the detail's mean)."""
        pairs = [(a, b) for a in range(sl.CLASSES) for b in range(a, sl.CLASSES)]
        of = np.zeros((max(sl.list_index(a, b) for a, b in pairs) + 1, 8, 3))
        for a, b in pairs:
            of[sl.list_index(a, b)] = [_tint(c, k) for c in (a, b) for k in range(4)]
        w = self.weights()[..., :8].mean(axis=2) / 255.0
        return np.einsum('ijk,ijkc->ijc', w, of[self.list()]) * sl.DETAIL_MEAN * sl.GROUND_LIT


def _tint(cls: int, k: int) -> tuple[float, float, float]:
    t = sl.TINTS[(0, 1, 4 if cls == ws.WATER else 2, 3)[k]]
    return tuple(v / 255.0 for v in t)


def _flat(tris: np.ndarray, colour: np.ndarray, lit: float = 1.0) -> np.ndarray:
    """(n, 3, 6): triangles with one colour each, shaded by their face."""
    n = np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    shade = lit * (0.55 + 0.45 * np.maximum(n @ (LIGHT / np.linalg.norm(LIGHT)), 0.0) / LIGHT[1])
    c = np.broadcast_to(colour, (len(tris), 3)) * shade[:, None]
    return np.concatenate([tris, np.repeat(c[:, None, :], 3, axis=1)], axis=2)


def _ground(b: Built, grain: bool) -> np.ndarray:
    look = b.colours()
    road = [sl.ROAD_LOOK[k][1] for k in range(3)]
    kinds = {ASPHALT: road[0], PAINT: road[1], DIRT: road[2]}
    out = []
    for leaf in range(LEAVES):
        for kind in range(4):
            t = b.triangles(leaf, kind)
            if kind == SPLAT:
                t = np.concatenate([b.grid(leaf), t])
            if not len(t):
                continue
            t = t[:, ::-1]                                    # the ground's winding is the other way round from a model's
            if kind == SPLAT:
                c = t.mean(1)
                i = np.clip((c[:, 0] - b.corner[0]) / b.cell, 0, b.cells - 1).astype(int)
                j = np.clip((c[:, 2] - b.corner[2]) / b.cell, 0, b.cells - 1).astype(int)
                col = look[j, i]
                if grain:
                    h = ws._hash2(np.floor(c[:, 0] * 2).astype(np.int64), np.floor(c[:, 2] * 2).astype(np.int64), 5) >> np.uint32(16)
                    col = col * (0.93 + 0.14 * h.astype(np.float64) / 65535.0)[:, None]
            else:
                col = np.array(kinds[kind], np.float64)
            out.append(_flat(t, col))
    return np.concatenate(out)


def _woods(trees: list[ws.Tree], height, eye: np.ndarray | None, reach: float) -> np.ndarray:  # noqa: ANN001
    near, far = {}, {}
    for t in trees:
        close = eye is not None and math.hypot(t.x - eye[0], t.z - eye[2]) < reach
        (near if close else far).setdefault((t.kind, t.slope), []).append(t)
    out = []
    for group, fine in ((near, True), (far, False)):
        for key, ts in sorted(group.items()):
            for foot, one in wt.members(*key):
                parts = wt.tree_parts(one, fine)
                tri = np.concatenate([p.pos[p.tris] for p in parts]).astype(np.float64) + np.array(foot)
                col = np.concatenate([np.repeat(wt.texture_pixels(p.tex).reshape(-1, 3).mean(0)[None], len(p.tris), 0) for p in parts])
                for t in ts:
                    a = math.radians(t.yaw_deg)
                    c, s = math.cos(a), math.sin(a)
                    x, y, z = tri[..., 0], tri[..., 1], tri[..., 2]
                    w = np.stack([t.x + c * x + s * z, y + height(t.x, t.z), t.z - s * x + c * z], -1)
                    if not fine:                               # the far mesh stands each tree on its own ground
                        fx, fz = t.x + c * foot[0] + s * foot[2], t.z - s * foot[0] + c * foot[2]
                        w[..., 1] += height(fx, fz) - height(t.x, t.z) - foot[1]
                    out.append(_flat(w, col, TREE_LIT))
    return np.concatenate(out) if out else np.zeros((0, 3, 6))


def _houses(rings: list[np.ndarray], height) -> np.ndarray:  # noqa: ANN001
    """The buildings' outlines as plain walls, only to show where they stand (they are not part of the ground)."""
    out = []
    for r in rings:
        if np.abs(r).max() > ws.WOODS_HALF:
            continue
        y = height(float(r[:, 0].mean()), float(r[:, 1].mean()))
        a, b = r, np.roll(r, -1, axis=0)
        p = lambda q, h: np.stack([q[:, 0], np.full(len(q), y + h), q[:, 1]], 1)  # noqa: E731
        for tri in ((p(a, -3), p(b, -3), p(b, 9)), (p(a, -3), p(b, 9), p(a, 9))):
            t = np.stack(tri, 1)
            out += [t, t[:, ::-1]]
        m = np.repeat(p(r.mean(0)[None], 9), len(r), 0)
        t = np.stack([m, p(a, 9), p(b, 9)], 1)
        out += [t, t[:, ::-1]]
    return _flat(np.concatenate(out), np.array([150.0, 146.0, 140.0])) if out else np.zeros((0, 3, 6))


class Scene:
    def __init__(self, check: str, folder: str, tmp: str, place: str, surface: str):
        self.check, self.tmp = check, tmp
        self.files = [os.path.join(folder, 'EDF6VehicleCrew.worldhires.bin'), os.path.join(folder, f'AF_PLACE_{place.upper()}.STREAM'), surface]

    def run(self, *args) -> None:
        r = subprocess.run([self.check, *map(str, args)], capture_output=True, text=True, check=False)
        if r.returncode:
            raise ValueError(f'{args[0]}: exit {r.returncode:#x} {r.stdout}{r.stderr}')

    def built(self, *what) -> Built:
        out = os.path.join(self.tmp, 'dump.bin')
        cmd, args = what[0], what[1]
        self.run(cmd, *self.files, *args, out, *what[2:])
        return Built(out)

    def draw(self, tris: np.ndarray, eye: np.ndarray, at: np.ndarray, size: tuple[int, int], focal: float, haze: float) -> np.ndarray:
        f = (at - eye) / np.linalg.norm(at - eye)
        up = np.array([0.0, 1.0, 0.0]) if abs(f[1]) < 0.999 else np.array([0.0, 0.0, 1.0])
        # x runs west, z north: looking north the right hand is east (-x)
        r = np.cross(f, up)
        r /= np.linalg.norm(r)
        u = np.cross(r, f)
        view, src, out = (os.path.join(self.tmp, n) for n in ('view.bin', 'tris.bin', 'img.bin'))
        np.array([*eye, *r, *u, *f, focal], '<f8').tofile(view)
        tris.astype('<f4').tofile(src)
        w, h = size
        self.run('raster', src, view, w, h, out)
        px = np.fromfile(out, '<f4').reshape(h, w, 4).astype(np.float64)
        d = px[..., 3:]
        k = np.where(d > 0, 1.0 - np.exp(-d / haze), 1.0) if haze else np.where(d > 0, 0.0, 1.0)
        return np.clip(px[..., :3] * (1 - k) + SKY * k, 0, 255).astype(np.uint8)


def write(place: str, s: ws.Surface, inp: ws.Inputs, trees: list[ws.Tree], height, models: str, check: str,  # noqa: ANN001
          out: str) -> list[str]:
    from PIL import Image

    done = []

    def save(tag: str, img: np.ndarray) -> None:
        path = os.path.join(out, f'{place}_{tag}.png')
        Image.fromarray(img).save(path)
        done.append(path)
    with tempfile.TemporaryDirectory() as tmp:
        cover = os.path.join(tmp, 'surface.bin')
        with open(cover, 'wb') as f:
            f.write(ws.pack({place: s}, 'preview'))
        sc = Scene(check, models, tmp, place, cover)
        grid = [(bx, bz) for bx in range(-NEAR, NEAR) for bz in range(-NEAR, NEAR)]
        near = np.concatenate([_ground(sc.built('block', b), True) for b in grid])
        far = [_ground(sc.built('far', (k, 0, 0)), False) for k in range(5)]
        edge = NEAR * ws.BLOCK
        far = np.concatenate(far)
        mid = far.mean(1)
        far = far[~((np.abs(mid[:, 0]) < edge) & (np.abs(mid[:, 2]) < edge))]   # (the game shows them lower there)
        houses = _houses(inp.buildings, height)
        crowns = _woods(trees, height, None, 0.0)
        whole = np.concatenate([near, far, crowns, houses])
        save('map', sc.draw(whole, np.array([0.0, 60000.0, 0.0]), np.array([0.0, 0.0, 0.0]), (1600, 1600), 1600 * 60000 / 5600, 0.0))
        g = height(0.0, 0.0)
        save('over', sc.draw(whole, np.array([1500.0, g + 700.0, -2300.0]), np.array([0.0, g, 300.0]), (1920, 1080), 1200.0, 24000.0))
        spot = _stand(s, trees)
        y = height(*spot)
        eye = np.array([spot[0], y + 6.0, spot[1]])
        t = min(trees, key=lambda t: abs(math.hypot(t.x - spot[0], t.z - spot[1]) - 90.0)) if trees else ws.Tree(0, 0, 0, 0, (0, 0))
        look = np.array([t.x, y + 3.0, t.z])
        full = np.concatenate([near, far, _woods(trees, height, eye, 500.0), houses])
        save('ground', sc.draw(full, eye, look, (1920, 1080), 1100.0, 24000.0))
        # a crater of 300 m, 60 m deep, 4.5 km out: the far ground's answer to the edit table
        dig = (4600.0, 4600.0, 300.0, 60.0)
        pair = []
        for digs in ((), dig):
            f2 = np.concatenate([_ground(sc.built('far', (k, 0, 0), *digs), False) for k in range(5)])
            y = float(f2[np.hypot(f2[..., 0] - 4600, f2[..., 2] - 4600) < 600][:, 1].max())
            pair.append(sc.draw(f2, np.array([3300.0, y + 700, 3300.0]), np.array([4600.0, y - 30, 4600.0]), (960, 720), 900.0, 24000.0))
        save('crater', np.concatenate(pair, axis=1))
    return done


def _stand(s: ws.Surface, trees: list[ws.Tree]) -> tuple[float, float]:
    """A road's point near the origin with trees round it."""
    pts = np.concatenate([r.pts for r in s.roads if r.width >= 6.0] or [np.zeros((1, 2))])
    pts = pts[np.abs(pts).max(1) < 1500.0]
    if not trees or not len(pts):
        return 0.0, 0.0
    at = np.array([(t.x, t.z) for t in trees])
    n = [int((np.hypot(*(at - p).T) < 160.0).sum()) for p in pts]
    k = int(np.argmin(np.abs(np.array(n) - 12) * 40.0 + np.hypot(*pts.T) / 100.0))
    return float(pts[k][0]), float(pts[k][1])
