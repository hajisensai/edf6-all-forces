"""A real place's ground as the running game has it, on the 4 m grid round its origin, from the installed files: its STREAM
(pylib/streamworld.py), the hi-res pack (pylib/hires_format.py) and the surface pack (pylib/worldsurface.py). Scene metres: x = -east,
z = north, y over the place's origin height. What stands on the ground stands on the water's bed where there is water."""
from __future__ import annotations

import mmap
from types import SimpleNamespace

import numpy as np

import hires_format as hf
import streamworld
import worldsurface as ws

CELL = 4


class PlaceGround:
    def __init__(self, stream: bytes, hires: str, surface: str, cells: int) -> None:
        """`cells` 4 m cells a side (even), the place in the middle."""
        self.bound = p = streamworld.parse_place(stream)
        pack = hf.Pack(hires)
        try:
            site = next((i for i, s in enumerate(pack.sites) if s['id'] == p.site), None)
            if site is None:
                raise ValueError(f'{p.place}: {hires} has no site {p.site}')
            g = hf.SiteGround(pack, site, p.e0, p.n0, (list(p.col), list(p.row)))
        finally:
            pack.close()
        if g.hash != p.data_hash:
            raise ValueError(f'{p.place}: {hires} holds other heights than its STREAM was made of')
        self.cells, self.half = cells, cells // 2
        k = np.arange(-self.half, self.half + 1)
        n = ws.NEAR_BLOCKS * (ws.NODES - 1)
        depth, self.cls = np.zeros((n + 1, n + 1), np.uint8), np.zeros((n + 1, n + 1), np.uint8)
        self.roads: list[ws.Road] = []
        lo, hi = -self.half * CELL, self.half * CELL
        with open(surface, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
            cover = ws.Pack(data)
            for bz in range(ws.NEAR_BLOCKS):
                for bx in range(ws.NEAR_BLOCKS):
                    x0, z0 = (bx + ws.NEAR_FIRST) * ws.BLOCK, (bz + ws.NEAR_FIRST) * ws.BLOCK
                    if x0 >= hi or x0 + ws.BLOCK <= lo or z0 >= hi or z0 + ws.BLOCK <= lo:
                        continue
                    b = cover.block(p.place, bx + ws.NEAR_FIRST, bz + ws.NEAR_FIRST)
                    y, x = bz * (ws.NODES - 1), bx * (ws.NODES - 1)
                    depth[y:y + ws.NODES, x:x + ws.NODES], self.cls[y:y + ws.NODES, x:x + ws.NODES] = b.depth, b.cls
                    self.roads += b.roads
            cover.data = b''
        self.depth = ws.depth_at(SimpleNamespace(depth=depth), k[None, :], k[:, None]) / 65536.0
        self.y = g.grid16(-self.half, -self.half, cells + 1, cells + 1) / 65536.0 - self.depth - p.origin_y

    def _at(self, grid: np.ndarray, x: float, z: float) -> float:
        """A grid's value on the two triangles the game cuts a cell into (hires_format.SiteGround.height)."""
        u, v = x / CELL + self.half, z / CELL + self.half
        i, j = (min(max(int(np.floor(c)), 0), self.cells - 1) for c in (u, v))
        a, b, c, d = (float(grid[j + dj, i + di]) for dj, di in ((0, 0), (0, 1), (1, 0), (1, 1)))
        fx, fz = u - i, v - j
        if fx + fz <= 1.0:
            return a + fx * (b - a) + fz * (c - a)
        return d + (1.0 - fx) * (c - d) + (1.0 - fz) * (b - d)

    def height(self, x: float, z: float) -> float:
        return self._at(self.y, x, z)

    def water(self, x: float, z: float) -> float:
        """The water's depth, m."""
        return self._at(self.depth, x, z)
