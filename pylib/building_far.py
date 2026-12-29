"""Far groups: a street block of generated buildings merged into one collision-free low model (SWPR v3,
docs/notes/streamworld-props.md §8.2; docs/notes/streamworld-buildings.md §far).

A group is the buildings of one grid cell (FAR_CELL m) of one stream block, cut in halves along its longer side while
it has more than FAR_MOST members or its footprints span more than FAR_DIAG_MAX. Its low model is one .mdb in the group's frame: origin at the group's pos (the
members' centroid, y the lowest member's ground), y 0 the ground, every member's parts over the ground, those it has near, turned by its yaw and moved to its
place relative to that origin, their bottoms pushed down by their own skirt, at least FAR_SKIRT m
(cover the ground's ups and downs). No collision,
no _lod, its own stem (never a building's). Groups with the same members' shapes at the same offsets share a model.
"""
from __future__ import annotations

import hashlib
import math
from types import SimpleNamespace

import numpy as np

import detmath

FAR_CELL = 160.0                  # m: the grid of a block that groups buildings
FAR_MOST = 64                     # members, at most
FAR_SKIRT = 2.0                   # m: each member's bottom pushed down this much at least
FAR_DIAG_MAX = 300.0              # m: a group's footprints' diagonal, at most (the format's advice, §8.2)


def _cells(members: list, pos) -> list[list]:  # noqa: ANN001 - Placed, pos(p) -> (x, y, z)
    """The members cut in halves (by x or z, the longer spread, at the median) until each has at most FAR_MOST and
    its footprints' diagonal is at most FAR_DIAG_MAX (a lone building is a group whatever its size)."""
    if len(members) <= 1 or (len(members) <= FAR_MOST and _diag(members) <= FAR_DIAG_MAX):
        return [members]
    xz = np.array([[pos(p)[0], pos(p)[2]] for p in members])
    axis = int(np.ptp(xz[:, 1]) > np.ptp(xz[:, 0]))
    order = np.argsort(xz[:, axis], kind='stable')
    half = len(members) // 2
    return _cells([members[i] for i in order[:half]], pos) + _cells([members[i] for i in order[half:]], pos)


def groups(placed: list, block_of, ground=None) -> list[SimpleNamespace]:  # noqa: ANN001
    """The far groups of `placed` (Placed): SimpleNamespace(block, members, pos, dy) with pos the members' centroid, y the
    lowest member's and `dy` that over the ground there (`ground(e, n)` arrays: what the runtime stands the group on)."""
    by: dict[tuple, list] = {}
    for p in placed:
        x, _, z = p.pos()
        cx, cz = block_of(p)
        key = (cx, cz, int(math.floor((x - cx * 1024.0) / FAR_CELL)), int(math.floor((z - cz * 1024.0) / FAR_CELL)))
        by.setdefault(key, []).append(p)
    out = []
    for key in sorted(by):
        for ms in _cells(sorted(by[key], key=lambda p: p.source), lambda p: p.pos()):
            xs = np.array([m.pos() for m in ms])
            cx, cz = float(xs[:, 0].mean()), float(xs[:, 2].mean())
            cx, y, cz = round(cx, 3), round(float(xs[:, 1].min()), 3), round(cz, 3)
            dy = 0.0 if ground is None else round(y - float(np.asarray(ground(np.array([-cx]), np.array([cz])), np.float64)[0]), 3)
            out.append(SimpleNamespace(block=key[:2], members=ms, pos=(cx, y, cz), dy=dy))
    return out


def _turned(parts: list[SimpleNamespace], yaw: float, off: np.ndarray, skirt: float) -> list[SimpleNamespace]:
    """Model parts turned by `yaw` (degrees, the runtime's: local (x, z) -> (c x + s z, -s x + c z)) and moved by `off`,
    their bottom vertices (y <= 0) `skirt` lower."""
    c, s = detmath.turn(yaw)

    def rot(p: np.ndarray) -> np.ndarray:
        return np.stack([p[:, 0] * c + p[:, 2] * s, p[:, 1], p[:, 2] * c - p[:, 0] * s], 1)
    out = []
    for pt in parts:
        pos = pt.pos.astype(np.float64).copy()
        pos[pos[:, 1] <= 1e-6, 1] -= skirt
        out.append(SimpleNamespace(tex=pt.tex, pos=(rot(pos) + off).astype(np.float32),
                                   nrm=rot(pt.nrm.astype(np.float64)).astype(np.float32), uv=pt.uv, tris=pt.tris))
    return out


def merged_parts(group: SimpleNamespace, parts_of) -> list[SimpleNamespace]:  # noqa: ANN001 - parts_of(shape)
    """The group's low model: its members' `parts_of(shape)` placed in the group frame, one part per texture."""
    by_tex: dict[str, list[SimpleNamespace]] = {}
    g = np.array(group.pos)
    for m in group.members:
        off = np.array(m.pos()) - g
        for pt in _turned(parts_of(m.shape), m.yaw_deg(), off, max(FAR_SKIRT, m.shape.skirt)):
            by_tex.setdefault(pt.tex, []).append(pt)
    out = []
    for tex in sorted(by_tex):
        ps = by_tex[tex]
        base = np.cumsum([0] + [len(p.pos) for p in ps[:-1]])
        out.append(SimpleNamespace(tex=tex, pos=np.concatenate([p.pos for p in ps]), nrm=np.concatenate([p.nrm for p in ps]),
                                   uv=np.concatenate([p.uv for p in ps]),
                                   tris=np.concatenate([p.tris + b for p, b in zip(ps, base)])))
    return out


def layout_key(group: SimpleNamespace) -> str:
    """Equal for groups whose low models are equal (the same shapes at the same offsets and yaws, to 1 cm / 0.01 deg)."""
    g = np.array(group.pos)
    items = sorted((m.shape.key(), tuple(np.round(np.array(m.pos()) - g, 2)), round(m.yaw_deg(), 2))
                   for m in group.members)
    return hashlib.sha1(repr(items).encode()).hexdigest()[:16]


def diagonal(group: SimpleNamespace) -> float:
    """m: the diagonal of the members' footprints' box (x / z)."""
    return _diag(group.members)


def _diag(members: list) -> float:
    pts = []
    for m in members:
        o = m.shape.outer()
        c, s = (-v for v in detmath.turn(m.yaw_deg()))          # yaw = the outline's angle + 180
        x, _, z = m.pos()
        # local (a, b) -> world (x + a c - b s, z - (a s + b c))
        pts.append(np.stack([x + o[:, 0] * c - o[:, 1] * s, z - (o[:, 0] * s + o[:, 1] * c)], 1))
    p = np.concatenate(pts)
    return detmath.norm(p.max(0) - p.min(0))
