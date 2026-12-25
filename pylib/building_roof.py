"""A hipped roof on any simple outline: the faces of its straight skeleton (docs/notes/streamworld-buildings.md "网格").

The outline shrinks inwards at 1 m of height a metre (scaled by the caller); every side sweeps a plane. A side ends where it
has shrunk to nothing, a loop is cut in two where an inner corner reaches a side across it.

    faces(ring) -> (faces, top)     faces: (side index, [(a, b, t), ...] counter-clockwise seen from above), t the distance
                                    from the side the face stands on; top: the largest t (the ridge)
    None when the faces do not cover the outline (a corner the arithmetic could not tell apart): no pitched roof there
"""
from __future__ import annotations

from dataclasses import dataclass

import numpy as np

import detmath

EPS = 1e-6
COVER = 1e-3                      # of the area


@dataclass
class _Side:
    side: int
    a: tuple[float, float]        # where it starts now
    left: int = -1                # its neighbours when `foot` was set
    right: int = -1
    foot: tuple | None = None     # (t, start, end) its open face began with


def _sub(p, q) -> tuple[float, float]:  # noqa: ANN001
    return p[0] - q[0], p[1] - q[1]


def _dot(p, q) -> float:  # noqa: ANN001
    return p[0] * q[0] + p[1] * q[1]


def _clean(loop: list[_Side], dirs: list) -> list[list[_Side]]:
    """The loop without its vanished sides, cut wherever a corner lies on a side it is no end of."""
    while True:
        n = len(loop)
        if n < 3:
            return []
        gone = next((k for k in range(n) if detmath.length(*_sub(loop[(k + 1) % n].a, loop[k].a)) < EPS), None)
        if gone is None:
            break
        loop = loop[:gone] + loop[gone + 1:]
    for k in range(n):
        p = loop[k].a
        for step in range(1, n - 1):
            j = (k + step) % n
            a, b = loop[j].a, loop[(j + 1) % n].a
            d = _sub(b, a)
            ln = detmath.length(*d)
            u = (d[0] / ln, d[1] / ln)
            r = _sub(p, a)
            if abs(u[0] * r[1] - u[1] * r[0]) < EPS and EPS < _dot(r, u) < ln - EPS:
                first = [loop[(k + i) % n] for i in range(step + 1)]                  # p's side .. side j up to p
                rest = [_Side(loop[j].side, p, loop[j].left, loop[j].right, loop[j].foot)]
                rest += [loop[(j + i) % n] for i in range(1, n - step)]
                return _clean(first, dirs) + _clean(rest, dirs)
            if step < n - 1 and detmath.length(*r) < EPS:                             # two corners met
                first = [loop[(k + i) % n] for i in range(step)]
                rest = [loop[(j + i) % n] for i in range(n - step)]
                return _clean(first, dirs) + _clean(rest, dirs)
    return [loop]


def faces(ring: np.ndarray) -> tuple[list[tuple[int, list[tuple[float, float, float]]]], float] | None:
    pts = [(float(p[0]), float(p[1])) for p in ring]
    n = len(pts)
    dirs = []
    for k in range(n):
        d = _sub(pts[(k + 1) % n], pts[k])
        ln = detmath.length(*d)
        if ln < EPS:
            return None
        dirs.append((d[0] / ln, d[1] / ln))
    norm = [(-d[1], d[0]) for d in dirs]                       # inwards: left of a counter-clockwise side
    out: list[tuple[int, list[tuple[float, float, float]]]] = []
    t = 0.0

    def close(s: _Side, end: tuple[float, float], a: tuple[float, float]) -> None:
        t0, a0, b0 = s.foot
        if t - t0 < EPS:
            return
        poly = [(*a0, t0), (*b0, t0), (*end, t)]
        if detmath.length(*_sub(end, a)) >= EPS:
            poly.append((*a, t))
        if detmath.length(*_sub(a0, b0)) < EPS:
            poly.pop(0)
        if len(poly) >= 3:
            out.append((s.side, poly))

    def opened(loop: list[_Side]) -> None:
        """The faces of the sides whose neighbours are new begin here."""
        m = len(loop)
        for k, s in enumerate(loop):
            left, right = loop[k - 1].side, loop[(k + 1) % m].side
            if s.foot is None or (left, right) != (s.left, s.right):
                s.left, s.right, s.foot = left, right, (t, s.a, loop[(k + 1) % m].a)

    loops = [[_Side(k, pts[k]) for k in range(n)]]
    opened(loops[0])
    for _ in range(4 * n * n):
        if not loops:
            break
        soon, moves = None, []
        for loop in loops:
            m = len(loop)
            v = []
            for k in range(m):
                n0, n1 = norm[loop[k - 1].side], norm[loop[k].side]
                q = 1.0 + _dot(n0, n1)
                if q < 1e-9:
                    return None
                v.append(((n0[0] + n1[0]) / q, (n0[1] + n1[1]) / q))
            moves.append(v)
            for k in range(m):
                d = dirs[loop[k].side]
                ln = _dot(_sub(loop[(k + 1) % m].a, loop[k].a), d)
                rate = _dot(_sub(v[(k + 1) % m], v[k]), d)
                if rate < -1e-12 and (soon is None or ln / -rate < soon):
                    soon = ln / -rate
                d0 = dirs[loop[k - 1].side]
                if d0[0] * d[1] - d0[1] * d[0] >= -1e-12:
                    continue                                    # not an inner corner
                for step in range(1, m - 1):
                    j = (k + step) % m
                    s = loop[j]
                    gap = _dot(_sub(loop[k].a, s.a), norm[s.side])
                    speed = 1.0 - _dot(v[k], norm[s.side])
                    if gap < -EPS or speed < 1e-12:
                        continue
                    dt = max(gap, 0.0) / speed
                    if soon is not None and dt >= soon:
                        continue
                    p = (loop[k].a[0] + v[k][0] * dt, loop[k].a[1] + v[k][1] * dt)
                    lo = (s.a[0] + v[j][0] * dt, s.a[1] + v[j][1] * dt)
                    hi = (loop[(j + 1) % m].a[0] + v[(j + 1) % m][0] * dt, loop[(j + 1) % m].a[1] + v[(j + 1) % m][1] * dt)
                    d1 = dirs[s.side]
                    if _dot(_sub(p, lo), d1) >= -EPS and _dot(_sub(hi, p), d1) >= -EPS:
                        soon = dt
        if soon is None:
            return None
        t += soon
        after: list[list[_Side]] = []
        for loop, v in zip(loops, moves):
            m = len(loop)
            now = [(s.a[0] + w[0] * soon, s.a[1] + w[1] * soon) for s, w in zip(loop, v)]
            moved = [_Side(s.side, p, s.left, s.right, s.foot) for s, p in zip(loop, now)]
            parts = _clean(moved, dirs)
            ends = {}                                           # a side goes on as it is: same feet, same neighbours
            for part in parts:
                for k, s in enumerate(part):
                    if (part[k - 1].side, part[(k + 1) % len(part)].side) == (s.left, s.right):
                        ends[id(s.foot)] = True
            for k, s in enumerate(loop):
                if id(s.foot) not in ends:
                    close(s, now[(k + 1) % m], now[k])
            for part in parts:
                opened(part)
            after += parts
        loops = after
    if loops:
        return None
    area = detmath.shoelace(ring)
    got = sum(detmath.shoelace(np.array([(a, b) for a, b, _ in poly])) for _, poly in out)
    if any(detmath.shoelace(np.array([(a, b) for a, b, _ in poly])) < -EPS for _, poly in out) or abs(got - area) > COVER * area:
        return None
    return out, t
