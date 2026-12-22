"""Preview images of generated buildings (pylib/building_gen.py): a plan of every footprint coloured by height with the
stream blocks (one pack each), and a shaded view of the generated models as placed (back faces culled by the meshes'
own winding, so a wrongly wound wall shows as a hole). PIL only; nothing here is read by the game."""
from __future__ import annotations

import math
import os

import numpy as np
from PIL import Image, ImageDraw

import building_footprints as bf
import building_gen as bg

PLAN_PX = 2000


def _ramp(h: float) -> tuple[int, int, int]:
    t = max(0.0, min(1.0, math.log1p(h) / math.log1p(120.0)))
    stops = [(0.0, (60, 120, 200)), (0.4, (80, 190, 120)), (0.7, (240, 200, 60)), (1.0, (220, 60, 50))]
    for (t0, c0), (t1, c1) in zip(stops, stops[1:]):
        if t <= t1:
            k = (t - t0) / max(t1 - t0, 1e-9)
            return tuple(int(c0[i] + (c1[i] - c0[i]) * k) for i in range(3))
    return stops[-1][1]


def plan(res: bg.Result, fps: list[bf.Footprint], path: str) -> str:
    pts = np.vstack([f.outer for f in fps])
    lo, hi = pts.min(0) - 20, pts.max(0) + 20
    scale = PLAN_PX / float(max(hi - lo))
    w, h = int((hi[0] - lo[0]) * scale) + 1, int((hi[1] - lo[1]) * scale) + 1
    img = Image.new('RGB', (w, h), (24, 24, 28))
    dr = ImageDraw.Draw(img)

    def px(p: np.ndarray) -> list[tuple[float, float]]:
        return [((x - lo[0]) * scale, (hi[1] - y) * scale) for x, y in p]
    top = {p.source: p.height for p in res.placed}
    for f in fps:
        dr.polygon(px(f.outer), fill=_ramp(top.get(f.key, f.height)), outline=(10, 10, 10))
        for hole in f.holes:
            dr.polygon(px(hole), fill=(24, 24, 28))
    for blk in res.table['blocks']:       # the stream blocks (EDF x = -east, z = north)
        e0, n1 = -(blk['cx'] + 1) * bg.BLOCK, (blk['cz'] + 1) * bg.BLOCK
        box = px(np.array([[e0, n1], [e0 + bg.BLOCK, n1 - bg.BLOCK]]))
        dr.rectangle([min(box[0][0], box[1][0]), min(box[0][1], box[1][1]), max(box[0][0], box[1][0]),
                      max(box[0][1], box[1][1])], outline=(255, 255, 255), width=2)
        packs = sorted({o['pack'] for o in blk['objects']})
        dr.text((min(box[0][0], box[1][0]) + 6, min(box[0][1], box[1][1]) + 6),
                f'{",".join(packs)}\n{len(blk["objects"])} objects', fill=(255, 255, 255))
    img.save(path)
    return path


def _look(eye: np.ndarray, at: np.ndarray) -> np.ndarray:
    f = at - eye
    f /= np.linalg.norm(f)
    r = np.cross(f, np.array([0.0, 1.0, 0.0]))
    r /= np.linalg.norm(r)
    u = np.cross(r, f)
    return np.array([r, u, f])


def view(res: bg.Result, path: str, centre: tuple[float, float] | None = None, radius: float = 180.0,
         size: tuple[int, int] = (1600, 1000)) -> str:
    """The models around `centre` (east, north; default the densest stream block's middle) seen from the south-east."""
    placed = res.placed
    if centre is None:
        xy = np.array([p.centre for p in placed])
        k = int(np.argmax([np.sum(np.hypot(*(xy - c).T) < radius) for c in xy]))
        centre = (float(xy[k, 0]), float(xy[k, 1]))
    cx, cz = -centre[0], centre[1]
    near = [p for p in placed if math.hypot(p.centre[0] - centre[0], p.centre[1] - centre[1]) < radius]
    gy = float(np.median([p.ground for p in near])) if near else 0.0
    at = np.array([cx, gy + 10.0, cz])
    eye = at + np.array([-radius * 0.9, radius * 0.75, -radius * 1.1])
    m = _look(eye, at)
    light = np.array([-0.4, 0.8, -0.45])
    light /= np.linalg.norm(light)
    W, H = size
    fpx = W * 0.9
    colour = {}
    faces = []
    for p in near:
        yaw = math.radians(p.yaw_deg())
        c, s = math.cos(yaw), math.sin(yaw)
        x0, y0, z0 = p.pos()
        for part in bg.model_parts(p.shape):
            if part.tex not in colour:
                colour[part.tex] = bg.texture_pixels(part.tex).reshape(-1, 3).mean(0)
            q = part.pos.astype(np.float64)
            wx = q[:, 0] * c + q[:, 2] * s + x0
            wz = -q[:, 0] * s + q[:, 2] * c + z0
            wpos = np.c_[wx, q[:, 1] + y0, wz]
            for t in part.tris:
                a, b, d = wpos[t]
                n = np.cross(b - a, d - a)
                ln = np.linalg.norm(n)
                if ln < 1e-9 or np.dot(n, eye - a) <= 0:         # back face (the stock winding: front = cross along n)
                    continue
                cam = (wpos[t] - eye) @ m.T
                if (cam[:, 2] < 1.0).any():
                    continue
                scr = [(W / 2 + fpx * v[0] / v[2], H / 2 - fpx * v[1] / v[2]) for v in cam]
                shade = 0.35 + 0.65 * max(0.0, float(np.dot(n / ln, light)))
                faces.append((float(cam[:, 2].mean()), scr, tuple(int(v) for v in np.clip(colour[part.tex] * shade, 0, 255))))
    img = Image.new('RGB', size, (150, 175, 200))
    dr = ImageDraw.Draw(img)
    ground = [np.array([cx + dx, gy, cz + dz]) for dx, dz in ((-radius, -radius), (radius, -radius), (radius, radius),
                                                               (-radius, radius))]
    gc = [(g - eye) @ m.T for g in ground]
    if all(v[2] > 1 for v in gc):
        dr.polygon([(W / 2 + fpx * v[0] / v[2], H / 2 - fpx * v[1] / v[2]) for v in gc], fill=(96, 104, 90))
    for _, scr, col in sorted(faces, key=lambda f: -f[0]):
        dr.polygon(scr, fill=col, outline=(30, 30, 30))
    dr.text((8, 8), f'{len(near)} buildings within {radius:.0f} m of ({centre[0]:.0f}, {centre[1]:.0f}), '
                    f'{len(faces)} front faces', fill=(0, 0, 0))
    img.save(path)
    return path


def write(res: bg.Result, fps: list[bf.Footprint], folder: str, tag: str) -> list[str]:
    os.makedirs(folder, exist_ok=True)
    out = [plan(res, fps, os.path.join(folder, f'{tag}_plan.png'))]
    radius = 180.0 if len(res.placed) > 10 else 120.0
    out.append(view(res, os.path.join(folder, f'{tag}_view.png'), radius=radius))
    return out
