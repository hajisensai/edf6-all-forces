"""The streamed ground's materials (docs/notes/streamworld-data.md section 10): the detail textures, the tints that give them the
imagery's colours, the pool FMB's layer table and layer lists. All made here, from nothing but numbers: no stock texel, no
picture of anywhere.

The stock terrain shader multiplies a layer's colour slice with its multiplier slice and mixes a list's layers by a corner's
weights. Slices 0..11 are the detail classes (pylib/worldsurface.py CLASSES), grey, each channel's mean DETAIL_MEAN; 12..16
are plain tints. Class c has the layers 4c .. 4c + 3: its detail times black, white, orange (water: blue) and green; four
weights over them make any ground colour (src/streamworld_surface.h Mix, mix() here). A list holds two classes' eight layers;
there is one for every pair a <= b, so a block's own grid only ever names a list.

Elementary arithmetic and integer noise only: the arrays' bytes are the same on every machine.
"""
from __future__ import annotations

import struct

import numpy as np

import fmb_build
import texfile
import worldsurface as ws

COLOR_SIZE, COLOR_LOD = 1024, 256
NORMAL_SIZE, NORMAL_LOD = 512, 128
DETAIL_MEAN = 107                          # of 255: kDetailMean
GROUND_LIT = 2.2
DXGI_BC1_UNORM = 71
# each class's tile, m: a block's side is a whole number of them, so the ground keeps still when its piece moves
TILE = (16.0, 16.0, 8.0, 16.0, 8.0, 16.0, 32.0, 32.0, 16.0, 8.0, 8.0, 8.0)
ORANGE, GREEN, BLUE = (255, 138, 49), (115, 255, 66), (90, 178, 255)
TINTS = ((0, 0, 0), (255, 255, 255), ORANGE, GREEN, BLUE)
CLASSES = len(ws.CLASSES)
COLOR_SLICES = CLASSES + len(TINTS)
LISTS = CLASSES * (CLASSES + 1) // 2
SHADER_COUNTS = [4, 8]                     # layers a leaf is drawn with: one class a cell, or two
# the pool FMB's own three splat cells, a row in x: what roads are drawn with (src/streamworld.cpp picks one by the origin)
ROAD_CELL = 1.0e5
ROAD_LOOK = ((ws.ASPHALT, (84, 83, 80)), (ws.PAINT, (205, 204, 198)), (ws.BARE, (120, 102, 80)))


def list_index(a: int, b: int) -> int:
    return a * CLASSES - a * (a - 1) // 2 + (b - a)


# ---------------------------------------------------------------------------------------------------------- the noise
def _lattice(n: int, seed: int) -> np.ndarray:
    j, i = np.meshgrid(np.arange(n), np.arange(n), indexing='ij')
    return ws._hash2(i, j, seed).astype(np.float64) / 4294967296.0


def noise(size: int, cells: tuple[int, int], seed: int) -> np.ndarray:
    """Tileable value noise in [0, 1): (cells across, cells down) lattice, smoothed between."""
    cx, cy = cells
    lat = _lattice(max(cx, cy), seed)[:cy, :cx]
    def ax(n: int) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
        t = (np.arange(size) + 0.5) * n / size
        i = np.floor(t).astype(np.int64)
        f = t - i
        return i % n, (i + 1) % n, f * f * (3.0 - 2.0 * f)
    x0, x1, fx = ax(cx)
    y0, y1, fy = ax(cy)
    top = lat[y0][:, x0] * (1.0 - fx) + lat[y0][:, x1] * fx
    low = lat[y1][:, x0] * (1.0 - fx) + lat[y1][:, x1] * fx
    return top * (1.0 - fy)[:, None] + low * fy[:, None]


def fractal(size: int, first: int, octaves: int, seed: int, keep: float = 0.55, stretch: int = 1) -> np.ndarray:
    """Octaves of noise about 0, some [-1, 1]; stretch: longer along y."""
    out, amp, total = np.zeros((size, size)), 1.0, 0.0
    for k in range(octaves):
        n = first << k
        if n * 2 > size * 2:
            break
        out += amp * (2.0 * noise(size, (min(n * stretch, size), n), seed + 31 * k) - 1.0)
        total += amp
        amp *= keep
    return out / total * 1.8


def stones(size: int, cells: int, seed: int) -> np.ndarray:
    """1 at a stone's middle to 0 at its rim (one stone a cell, tileable)."""
    lx, ly, lr = _lattice(cells, seed), _lattice(cells, seed + 1), _lattice(cells, seed + 2)
    t = (np.arange(size) + 0.5) * cells / size
    x, y = np.meshgrid(t, t)
    x = x + 0.5 * fractal(size, 2 * cells, 2, seed + 3)          # broken outlines, not discs
    y = y + 0.5 * fractal(size, 2 * cells, 2, seed + 4)
    i, j = np.floor(x).astype(np.int64), np.floor(y).astype(np.int64)
    best = np.zeros((size, size))
    for dj in (-1, 0, 1):
        for di in (-1, 0, 1):
            a, b = (i + di) % cells, (j + dj) % cells
            cx, cy = i + di + 0.2 + 0.6 * lx[b, a], j + dj + 0.2 + 0.6 * ly[b, a]
            r = 0.12 + 0.36 * lr[b, a] * lr[b, a]
            best = np.maximum(best, 1.0 - ((x - cx) ** 2 + (y - cy) ** 2) / (r * r))
    return np.maximum(best, 0.0)


def _wave(size: int, periods: int) -> np.ndarray:
    """A row of smooth ridges in x, [-1, 1]."""
    t = (np.arange(size) + 0.5) * periods / size
    f = np.abs(2.0 * (t - np.floor(t)) - 1.0)
    return 2.0 * f * f * (3.0 - 2.0 * f) - 1.0


def detail(cls: int, size: int) -> tuple[np.ndarray, np.ndarray]:
    """(brightness about 1, height about 0 in m) of a class's tile."""
    f = lambda first, octaves, seed, keep=0.55, stretch=1: fractal(size, first, octaves, 1000 * (cls + 1) + seed, keep, stretch)  # noqa: E731
    big = f(4, 4, 1)
    fine = f(64, 4, 2, 0.75)
    if cls == ws.TREE:                                   # litter and moss under the crowns
        leaf = f(48, 3, 3, 0.8)
        return 1.0 + 0.30 * big + 0.34 * leaf + 0.18 * fine, 0.10 * big + 0.05 * leaf
    if cls == ws.SHRUB:
        clump = np.maximum(f(10, 3, 3), -0.35)
        return 1.0 + 0.42 * clump + 0.25 * fine, 0.22 * clump + 0.03 * fine
    if cls == ws.GRASS:
        blade = f(96, 3, 3, 0.8, 2)
        return 1.0 + 0.20 * big + 0.30 * blade + 0.16 * fine, 0.05 * big + 0.035 * blade
    if cls == ws.CROP:                                   # rows a metre apart
        row = np.broadcast_to(_wave(size, 16), (size, size)) * (0.8 + 0.3 * f(16, 3, 3))
        return 1.0 + 0.30 * row + 0.14 * big + 0.24 * fine, 0.10 * row + 0.02 * fine
    if cls == ws.BUILT:                                  # yards, slabs, gravel
        joint = np.zeros(size)
        joint[(np.arange(size) % (size // 2)) < max(1, size // 256)] = 1.0
        line = np.maximum(joint[None, :], joint[:, None])
        return 1.0 + 0.13 * big + 0.12 * f(12, 4, 3) + 0.13 * fine - 0.22 * line, 0.010 * fine - 0.02 * line
    if cls == ws.BARE:
        rock = np.sqrt(stones(size, 40, 9101))
        return 1.0 + 0.24 * big + 0.26 * fine + 0.20 * (rock - rock.mean()), 0.08 * big + 0.07 * rock + 0.02 * fine
    if cls == ws.SNOW:
        drift = f(3, 4, 3, 0.45, 2)
        return 1.0 + 0.05 * drift + 0.03 * fine, 0.16 * drift
    if cls == ws.WATER:                                  # wind ripples, two ways
        a, b = f(24, 3, 3, 0.6, 3), f(16, 3, 4, 0.6, 1).T
        return 1.0 + 0.09 * a + 0.07 * b, 0.05 * a + 0.05 * b
    if cls == ws.WETLAND:
        pool = np.minimum(f(6, 4, 3), 0.25)
        return 1.0 + 0.45 * pool + 0.22 * fine, 0.16 * pool + 0.02 * fine
    if cls == ws.MOSS:
        cushion = f(20, 4, 3, 0.65)
        return 1.0 + 0.32 * cushion + 0.10 * fine, 0.06 * cushion
    if cls == ws.ASPHALT:
        crack = np.abs(f(5, 5, 3, 0.62))
        return 1.0 + 0.07 * big + 0.15 * fine - 0.28 * np.maximum(1.0 - crack * 36.0, 0.0), 0.006 * fine
    worn = np.maximum(f(20, 5, 3, 0.75) - 0.45, 0.0)     # paint
    return 1.0 + 0.04 * fine - 0.8 * worn, 0.004 * fine


def level_mean(rgb: np.ndarray) -> np.ndarray:
    """The slice's channels brought to DETAIL_MEAN exactly enough that the weights' colours come out (within 0.5)."""
    v = rgb
    for _ in range(4):                                   # the clip moves the mean a little
        v = np.clip(v * (DETAIL_MEAN / v.mean()), 6.0, 250.0)
    return np.floor(v + 0.5).astype(np.uint8)


def color_slices(size: int = COLOR_SIZE) -> np.ndarray:
    """(COLOR_SLICES, size, size, 3) u8."""
    out = np.empty((COLOR_SLICES, size, size, 3), np.uint8)
    for c in range(CLASSES):
        out[c] = level_mean(np.maximum(detail(c, size)[0], 0.05))[..., None]
    for k, t in enumerate(TINTS):
        out[CLASSES + k] = t
    return out


def normal_slices(size: int = NORMAL_SIZE) -> np.ndarray:
    """(CLASSES, size, size, 3) u8: x in red, y in green (the shader's z from both), blue full."""
    out = np.empty((CLASSES, size, size, 3), np.uint8)
    for c in range(CLASSES):
        h = detail(c, size)[1]
        step = 2.0 * TILE[c] / size
        dx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) / step
        dy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) / step
        n = 1.0 / np.sqrt(dx * dx + dy * dy + 1.0)
        out[c, ..., 0] = np.floor(np.clip(-dx * n * 0.5 + 0.5, 0.0, 1.0) * 255.0 + 0.5)
        out[c, ..., 1] = np.floor(np.clip(dy * n * 0.5 + 0.5, 0.0, 1.0) * 255.0 + 0.5)
        out[c, ..., 2] = 255
    return out


# --------------------------------------------------------------------------------------------------------- the files
def _halved(a: np.ndarray, times: int) -> np.ndarray:
    for _ in range(times):
        b = a.astype(np.uint32)
        a = ((b[::2, ::2] + b[1::2, ::2] + b[::2, 1::2] + b[1::2, 1::2] + 2) >> 2).astype(np.uint8)
    return a


def array_dds(slices: np.ndarray, size: int) -> bytes:
    """A BC1 texture array as the stock maps' own (`<map>_color.dds`): one header, each slice's whole mip chain."""
    import texfile_accel
    times = 0
    while slices.shape[1] >> times > size:
        times += 1
    body, mips = [], 0
    for s in slices:
        px = _halved(s, times)
        rgba = np.concatenate([px, np.full((size, size, 1), 255, np.uint8)], axis=2)
        one = texfile_accel.dxt1_dds(texfile.Image(size, size, bytearray(rgba.tobytes())))
        info = texfile.dds_info(one)
        mips = info.mips
        body.append(one[info.data_at:])
    head = bytearray(texfile._dx10_header(size, size, mips, DXGI_BC1_UNORM, max(1, size // 4) ** 2 * 8))
    struct.pack_into('<I', head, 128 + 12, len(slices))
    return bytes(head) + b''.join(body)


def textures() -> dict[str, bytes]:
    """The map's four layer files by suffix (the game takes them by the map's name)."""
    color, normal = color_slices(), normal_slices()
    return {'_color.dds': array_dds(color, COLOR_SIZE), '_color.lod.dds': array_dds(color, COLOR_LOD),
            '_normal.dds': array_dds(normal, NORMAL_SIZE), '_normal.lod.dds': array_dds(normal, NORMAL_LOD)}


def layers() -> list[fmb_build.Layer]:
    out = []
    for c in range(CLASSES):
        for t in (0, 1, 4 if c == ws.WATER else 2, 3):
            out.append(fmb_build.Layer(color=c, multip=CLASSES + t, tile_color=TILE[c], tile_multip=TILE[c], normal=c))
    return out


def lists() -> bytes:
    """The layer lists, 16 ids each: list_index(a, b)'s are a's four layers, then b's."""
    out = bytearray()
    for a in range(CLASSES):
        for b in range(a, CLASSES):
            assert len(out) == 16 * list_index(a, b)
            out += bytes(range(4 * a, 4 * a + 4)) + bytes(range(4 * b, 4 * b + 4)) + b'\xff' * 8
    return bytes(out)


def mix(color: tuple[int, int, int], cls: int) -> bytes:
    """The four weights (sum 255) that show `color`: src/streamworld_surface.h Mix, for colours the tints can mix."""
    s = 1.0 / (255.0 * 0.42 * GROUND_LIT)
    t = np.minimum(np.array(color, np.float64) * s, 1.0)
    m = np.array([(255, 255, 255), BLUE if cls == ws.WATER else ORANGE, GREEN], np.float64).T / 255.0
    d = np.linalg.det(m)
    v = []
    for k in range(3):
        q = m.copy()
        q[:, k] = t
        v.append(float(np.linalg.det(q) / d))
    if min(v) < 0.0 or sum(v) > 1.0:
        raise ValueError(f'{color}: the tints cannot mix it')
    w = [int(x * 255.0 + 0.5) for x in v]
    return bytes([255 - sum(w), *w])


def road_splat() -> bytes:
    """The pool FMB's three records: asphalt, paint, dirt, the same at every corner."""
    out = bytearray()
    for cls, color in ROAD_LOOK:
        out += struct.pack('<I12x', list_index(cls, cls)) + (mix(color, cls) + bytes(12)) * 4
    return bytes(out)
