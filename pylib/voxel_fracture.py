"""The fracture material of the voxel buildings (src/voxel_surface.h): what shows where a building is broken.

One material, `voxel_fracture.mdb`, on an atlas of ATLAS_COLUMNS x ATLAS_ROWS tiles (src/voxel_shaders.h, enum Tile): the
broken faces of concrete, a slab, bricks, a curtain wall, the steel, the plaster and floor of the rooms behind, rubble. A
tile is TILE_PERIOD metres of a pattern that repeats, with TILE_GUTTER metres of it again all round, so a face may run over
the period's edge and the mips do not bleed for six levels. The compute shader writes the vertices; the mdb's own quad (a
face of each tile, under the origin) is there for its layout and its material.

Everything is made here from seeded noise: nothing taken from a game or a picture. tests/test_voxel_fracture.py compares the
numbers with the C++ and checks that the tiles repeat.
"""
from __future__ import annotations

import functools

import numpy as np

import graft_pure
import map_build
import mdb
import texfile
import texfile_accel

NAME = 'voxel_fracture'
ALBEDO, NORMAL, RMO = f'{NAME}.dds', f'{NAME}_n.dds', f'{NAME}_rmo.dds'
ATLAS_COLUMNS, ATLAS_ROWS = 4, 2
TILE_PERIOD, TILE_GUTTER = 2.0, 1 / 3                  # m
TILES = ('concrete', 'slab', 'brick', 'steel', 'plaster', 'floor', 'panel', 'rubble')
PERIOD_PX = 384
GUTTER_PX = 64
TILE_PX = PERIOD_PX + 2 * GUTTER_PX
PX_M = PERIOD_PX / TILE_PERIOD


# ------------------------------------------------------------------------------------------------ noise that repeats

def _value(rng: np.random.Generator, nx: int, ny: int | None = None) -> np.ndarray:
    """Smooth noise, 0 .. 1, nx x ny lumps to the period."""
    ny = nx if ny is None else ny
    grid = rng.random((ny, nx))
    at = lambda n: (np.arange(PERIOD_PX) + 0.5) * n / PERIOD_PX  # noqa: E731
    y, x = at(ny), at(nx)
    y0, x0 = np.floor(y).astype(int), np.floor(x).astype(int)
    fy, fx = y - y0, x - x0
    fy, fx = (fy * fy * (3 - 2 * fy))[:, None], (fx * fx * (3 - 2 * fx))[None, :]
    g = lambda dy, dx: grid[np.ix_((y0 + dy) % ny, (x0 + dx) % nx)]  # noqa: E731
    return (g(0, 0) * (1 - fx) + g(0, 1) * fx) * (1 - fy) + (g(1, 0) * (1 - fx) + g(1, 1) * fx) * fy


def _fbm(rng: np.random.Generator, first: int, octaves: int, fall: float = 0.55) -> np.ndarray:
    out, weight, total = np.zeros((PERIOD_PX, PERIOD_PX)), 1.0, 0.0
    for i in range(octaves):
        out += _value(rng, first << i) * weight
        total += weight
        weight *= fall
    return out / total


def _cells(rng: np.random.Generator, n: int) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """A Voronoi diagram of n x n jittered points that repeats: the distance to the nearest point and to the border (both in
    cells) and the nearest point's number."""
    jitter = rng.random((n, n, 2)) * 0.9 + 0.05
    at = (np.arange(PERIOD_PX) + 0.5) * n / PERIOD_PX
    y, x = np.meshgrid(at, at, indexing='ij')
    cy, cx = np.floor(y).astype(int), np.floor(x).astype(int)
    first, second = np.full(y.shape, 9.0), np.full(y.shape, 9.0)
    which = np.zeros(y.shape, int)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            j, i = (cy + dy) % n, (cx + dx) % n
            d = np.hypot(cy + dy + jitter[j, i, 0] - y, cx + dx + jitter[j, i, 1] - x)
            nearer = d < first
            second = np.where(nearer, first, np.minimum(second, d))
            which = np.where(nearer, j * n + i, which)
            first = np.minimum(first, d)
    return first, second - first, which


def _spread(a: np.ndarray, r: float) -> np.ndarray:
    """`a` blurred over r pixels, round the period's ends."""
    fy, fx = np.fft.fftfreq(PERIOD_PX)[:, None], np.fft.rfftfreq(PERIOD_PX)[None, :]
    return np.fft.irfft2(np.fft.rfft2(a) * np.exp(-2 * (np.pi * r) ** 2 * (fx * fx + fy * fy)), a.shape)


def _step(low: float, high: float, v: np.ndarray) -> np.ndarray:
    t = np.clip((v - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


def _mix(a, b, t: np.ndarray) -> np.ndarray:  # noqa: ANN001
    a, b = np.asarray(a, float), np.asarray(b, float)
    return a + (b - a) * t[..., None]


# ------------------------------------------------------------------------------------------------ the tiles
#
# Each gives (albedo 0..255 sRGB H x W x 3, height in metres, roughness 0..1, metallic 0..1) over one period, row 0 on top.
# The colours are those of the stuff itself, and what is lightest of it is then taken down furthest. The game's clear day gives a face
# square to the sun nine times its albedo (linear; measured on the photos of a broken roof, NW_KITAGUNICITY, 2026-12-24, with the pale
# plaster at 146 and at 102), so all over a tone of 94 is plain white there, and a break has faces every way, some always square to it.
# The game's own walls are 64 in the middle and 84 at three quarters, its roofs darker than those: with the lightest at 85 a break in one was
# 1.6 to 2 times as light as the roof round it under the same sun (city-hole.png, 2026-12-24). A break is no lighter than what it is a break
# of. The tone of the lightest here, the others by the root between:
LIGHTEST, WAS = 60.0, 146.0


def tone(colour: np.ndarray) -> np.ndarray:
    """The colours taken down to the game's daylight (linear mean, gamma 2.2)."""
    mean = float(np.mean((colour / 255) ** 2.2) ** (1 / 2.2) * 255)
    return colour * (LIGHTEST * (mean / WAS) ** 0.5 / mean)

def _aggregate(rng: np.random.Generator, cement, stones: int = 34) -> tuple[np.ndarray, np.ndarray]:  # noqa: ANN001
    """Broken concrete: the cement's rough breaks, facets meeting in blunt edges, and the crushed stone broken with it, of all
    sizes, hardly standing out; a hole here and there where one went with the other half."""
    lumps, fine, grit = _fbm(rng, 5, 5, 0.6), _fbm(rng, 48, 3), _fbm(rng, 20, 4, 0.75)
    ragged = (grit - 0.5) * 0.9
    facets = np.zeros(lumps.shape)
    for n, tall in ((7, 0.030), (15, 0.016)):
        near, _, which = _cells(rng, n)
        facets += (rng.random(n * n)[which] * 0.6 + near) * tall * (0.5 + rng.random(n * n)[which])
    colour = _mix(np.asarray(cement) * 0.72, np.asarray(cement) * 1.20, 0.5 * lumps + 0.2 * fine + 0.3 * grit)
    height = (lumps - 0.5) * 0.05 + (grit - 0.5) * 0.018 + (fine - 0.5) * 0.008 + _spread(facets, 3.0) * 0.8
    for n, share in ((stones, 0.34), (stones * 2, 0.30)):
        _, border, which = _cells(rng, n)
        kind, size = rng.random(n * n)[which], 0.16 + 0.5 * rng.random(n * n)[which] ** 2
        inside = _step(size, size + 0.10, border + ragged * 0.35)
        stone, hole = inside * (kind < share), inside * (kind > 0.985)
        tint = np.asarray(cement) * (0.68 + 0.56 * rng.random((n * n, 1))) + rng.normal(0, 4, (n * n, 3))
        colour = colour * (1 - 0.55 * stone[..., None]) + (tint[which] * (0.85 + 0.3 * fine)[..., None]) * 0.55 * stone[..., None]
        colour *= (1 - 0.25 * hole)[..., None]
        height += stone * 0.0015 - hole * 0.004
    return colour, height


def _concrete(rng: np.random.Generator):  # noqa: ANN202
    colour, height = _aggregate(rng, (142, 139, 132))
    return colour, height, np.full(height.shape, 0.92), np.zeros(height.shape)


def _slab(rng: np.random.Generator):  # noqa: ANN202
    """A broken floor's edge: the screed on top, a dark joint, concrete, the ends of its mesh, a pale skim below; four floors'
    cells to the period."""
    colour, height = _aggregate(rng, (148, 145, 138))
    row = PERIOD_PX // 4
    y = (np.arange(PERIOD_PX)[:, None] % row) / row + (_value(rng, 14) - 0.5) * 0.06
    screed, joint, skim = 1 - _step(0.13, 0.15, y), np.exp(-((y - 0.155) / 0.014) ** 2), _step(0.94, 0.96, y)
    grain = _fbm(rng, 40, 3)
    colour = _mix(colour, 0, screed * 0) * (1 - 0.75 * screed[..., None]) + (np.array([164.0, 160, 151]) * (0.82 + 0.3 * grain)[..., None]) * 0.75 * screed[..., None]
    colour = colour * (1 - 0.5 * joint)[..., None]
    colour = colour * (1 - 0.7 * skim[..., None]) + np.array([180.0, 177, 168]) * 0.7 * skim[..., None]
    height += screed * 0.008 - joint * 0.010
    metal = np.zeros(height.shape)
    yy, xx = np.meshgrid(np.arange(PERIOD_PX), np.arange(PERIOD_PX), indexing='ij')
    for floor in range(4):                      # the mesh's cut ends, and the rust they run
        for i in range(12):
            cx, cy = (i + 0.5 + rng.uniform(-0.2, 0.2)) * PERIOD_PX / 12, (floor + rng.uniform(0.68, 0.76)) * row
            dx = (xx - cx + PERIOD_PX / 2) % PERIOD_PX - PERIOD_PX / 2
            end = 1 - _step(2.4, 3.6, np.hypot(dx, yy - cy))
            run = np.exp(-(dx / 5) ** 2) * _step(-2, 4, yy - cy) * (1 - _step(4, 24, yy - cy)) * 0.55
            colour = colour * (1 - run[..., None]) + np.array([104.0, 66, 40]) * run[..., None]
            colour = colour * (1 - end[..., None]) + np.array([70.0, 47, 36]) * end[..., None]
            height += end * 0.006
            metal = np.maximum(metal, end * 0.4)
    return colour, height, np.full(height.shape, 0.9), metal


def _brick(rng: np.random.Generator):  # noqa: ANN202
    """Bricks broken across: courses of 8.3 cm, no two alike, some gone from the face, mortar between and smeared over."""
    courses, across = 24, 10
    bend = (_value(rng, 9) - 0.5) * 3.0
    yy, xx = np.meshgrid(np.arange(PERIOD_PX) + 0.5, np.arange(PERIOD_PX) + 0.5, indexing='ij')
    v = ((yy + bend) / PERIOD_PX * courses) % courses
    course = np.floor(v).astype(int) % courses
    u = (xx / PERIOD_PX * across + (course % 2) * 0.5 + (_value(rng, 9) - 0.5) * 0.1) % across
    brick = np.floor(u).astype(int) % across
    fv, fu = v - np.floor(v), u - np.floor(u)
    edge = np.minimum(np.minimum(fv, 1 - fv) * PERIOD_PX / courses, np.minimum(fu, 1 - fu) * PERIOD_PX / across)
    fine, lumps = _fbm(rng, 32, 4), _fbm(rng, 6, 5, 0.6)
    body = _step(1.0, 2.6, edge + (fine - 0.5) * 2.4)
    number = course * across + brick
    shade, depth = rng.random(courses * across), rng.random(courses * across)
    tint = np.array([[118.0, 80, 64]]) + (shade[:, None] - 0.5) * np.array([[44.0, 34, 28]])
    gone = (depth < 0.05)[number] * body
    red = tint[number] * (0.72 + 0.56 * fine)[..., None]
    mortar = np.array([134.0, 127, 116]) * (0.72 + 0.45 * lumps)[..., None]
    colour = mortar * (1 - body[..., None]) + red * body[..., None]
    smear = _step(0.60, 0.72, _fbm(rng, 10, 4)) * 0.6
    colour = colour * (1 - smear[..., None]) + mortar * smear[..., None]
    colour *= (1 - 0.3 * gone)[..., None]
    height = (lumps - 0.5) * 0.05 + body * (0.004 + 0.022 * (depth[number] - 0.5)) - gone * 0.02 + (fine - 0.5) * 0.007
    return colour, height, np.full(height.shape, 0.93), np.zeros(height.shape)


def _steel(rng: np.random.Generator):  # noqa: ANN202
    """Ribbed bar steel, rusty: ribs across, 2 cm apart."""
    yy = np.arange(PERIOD_PX)[:, None] / PERIOD_PX * np.ones((1, PERIOD_PX))
    rib = 0.5 + 0.5 * np.cos(yy * 2 * np.pi * 96)
    rust, fine = _fbm(rng, 12, 5), _fbm(rng, 48, 3)
    colour = _mix((58, 45, 39), (104, 68, 48), _step(0.35, 0.65, rust)) * (0.75 + 0.35 * fine + 0.15 * rib)[..., None]
    return colour, rib * 0.0015 + fine * 0.001, 0.62 + 0.25 * rust, np.full(rust.shape, 0.45)


def _plaster(rng: np.random.Generator):  # noqa: ANN202
    """A room's painted wall: nearly even, stained, a few hair cracks."""
    stain, fine = _fbm(rng, 3, 5, 0.6), _fbm(rng, 64, 2)
    # Faint and wandering: the tile comes round every two metres, and what stands out in it makes a pattern of a long wall.
    _, border, _ = _cells(rng, 3)
    warp = _fbm(rng, 8, 5, 0.65)
    crack = np.exp(-((border + (warp - 0.5) * 0.5) / 0.009) ** 2) * _step(0.60, 0.80, _value(rng, 5))
    colour = _mix((145, 140, 129), (155, 150, 139), _step(0.25, 0.7, stain)) * (0.96 + 0.08 * fine)[..., None]
    colour *= (1 - 0.16 * crack)[..., None]
    return colour, (fine - 0.5) * 0.0012 - crack * 0.0008, np.full(stain.shape, 0.85), np.zeros(stain.shape)


def _floor(rng: np.random.Generator):  # noqa: ANN202
    """A room's floor: half-metre tiles under dust."""
    at = np.arange(PERIOD_PX) * 4 / PERIOD_PX
    line = np.minimum(at % 1, 1 - at % 1) * PERIOD_PX / 4
    joint = 1 - _step(0.6, 1.8, np.minimum(line[:, None], line[None, :]))
    number = (np.floor(at).astype(int)[:, None] * 4 + np.floor(at).astype(int)[None, :])
    dust, fine = _fbm(rng, 4, 5, 0.6), _fbm(rng, 64, 2)
    colour = np.array([104.0, 100, 93]) * (0.9 + 0.2 * rng.random(16)[number] * 0.6)[..., None]
    colour = _mix(1, 1, dust) * colour * (1 - 0.4 * joint)[..., None]
    grey = _step(0.4, 0.75, dust)[..., None] * 0.6
    colour = colour * (1 - grey) + np.array([133.0, 127, 117]) * grey
    return colour * (0.95 + 0.1 * fine)[..., None], (fine - 0.5) * 0.0012 - joint * 0.002, 0.55 + 0.35 * dust, np.zeros(dust.shape)


def _panel(rng: np.random.Generator):  # noqa: ANN202
    """A curtain wall broken: crushed insulation between sheet edges and frame, every half metre."""
    wool, fine = _fbm(rng, 7, 5, 0.65), _fbm(rng, 48, 3)
    at = (np.arange(PERIOD_PX)[None, :] + (_value(rng, 10) - 0.5) * 7) * 4 / PERIOD_PX
    frame = 1 - _step(0.06, 0.09, np.minimum(at % 1, 1 - at % 1))
    colour = _mix((96, 88, 70), (158, 146, 116), 0.6 * wool + 0.4 * fine)
    metal = np.array([112.0, 114, 116]) * (0.75 + 0.4 * fine)[..., None]
    colour = colour * (1 - frame[..., None]) + metal * frame[..., None]
    return colour, (wool - 0.5) * 0.05 + frame * 0.018, 0.95 - 0.45 * frame, frame * 0.6


def _rubble(rng: np.random.Generator):  # noqa: ANN202
    """A heap of broken concrete: angular lumps, each a few flat breaks that meet in sharp edges, the small ones lying on and
    between the large, some with a face of the paint or a brick among them, all under the dust of it."""
    n = PERIOD_PX
    fine, grit, dust = _fbm(rng, 48, 3), _fbm(rng, 24, 4, 0.7), _fbm(rng, 5, 5, 0.6)
    height = -0.05 + (_fbm(rng, 3, 3) - 0.5) * 0.10 + (grit - 0.5) * 0.02
    colour = np.array([120.0, 115, 106]) * (0.80 + 0.40 * fine)[..., None]
    bare = np.zeros((n, n))                             # 1: a lump's own face, 0: the dust between them
    wx, wy = ((_fbm(rng, 16, 3) - 0.5) * 5 for _ in range(2))
    for radius, count in ((0.24, 11), (0.15, 34), (0.085, 110), (0.045, 380), (0.022, 1300)):
        for _ in range(count):
            r = radius * PX_M * rng.uniform(0.75, 1.25)
            cx, cy, half = rng.uniform(0, n), rng.uniform(0, n), int(r * 1.5) + 2
            ix, iy = np.arange(int(cx) - half, int(cx) + half + 1), np.arange(int(cy) - half, int(cy) + half + 1)
            at = np.ix_(iy % n, ix % n)
            rough = min(1.0, r / 16)                    # a break wanders, a pebble's cannot
            x, y = ix[None, :] - cx + wx[at] * rough, iy[:, None] - cy + wy[at] * rough
            way, long = rng.uniform(0, np.pi), rng.uniform(0.62, 0.95)
            sides = rng.integers(4, 7)
            turn = (np.arange(sides) + rng.uniform(-0.3, 0.3, sides)) * 2 * np.pi / sides + way
            tilt = rng.normal(0, 0.22, 2)
            shape = r * rng.uniform(0.35, 0.6) + tilt[0] * x + tilt[1] * y
            face = np.zeros(x.shape, int)
            for k, a in enumerate(turn):
                reach = r * rng.uniform(0.62, 1.0) * (long if abs(np.cos(a - way)) < 0.5 else 1.0)
                side = (reach - np.cos(a) * x - np.sin(a) * y) * rng.uniform(0.7, 2.6)
                face = np.where(side < shape, k + 1, face)
                shape = np.minimum(shape, side)
            sunk = height[int(cy) % n, int(cx) % n] - r / PX_M * rng.uniform(0.15, 0.45)
            top = sunk + shape / PX_M + (grit[at] - 0.5) * 0.012 * rough
            over = (shape > 0) & (top > height[at])
            tone = np.array([124.0, 121, 114]) * rng.uniform(0.80, 1.14) + rng.normal(0, 2.0, 3)
            kind = rng.random()
            if kind < 0.05:
                tone = np.array([116.0, 82, 68]) * rng.uniform(0.85, 1.1)
            faces = rng.uniform(0.90, 1.08, sides + 1)
            if kind > 0.90:
                faces[0] = 1.28                         # what is left of the wall's outer skin
            own = tone * (faces[face] * (0.80 + 0.40 * fine[at]))[..., None]
            colour[at] = np.where(over[..., None], own, colour[at])
            bare[at] = np.where(over, 1.0, bare[at])
            height[at] = np.where(over, top, height[at])
    # Dust lies where it is low and level.
    dx, dy = ((np.roll(height, -1, a) - np.roll(height, 1, a)) * PX_M / 2 for a in (1, 0))
    level = 1 / (1 + (dx * dx + dy * dy) * 6)
    lies = np.clip(level * _step(0.42, 0.62, dust) * 0.75 + (1 - bare) * 0.6, 0, 0.8)[..., None]
    colour = colour * (1 - lies) + np.array([138.0, 132, 121]) * (0.82 + 0.36 * fine)[..., None] * lies
    return colour, _spread(height, 1.0), np.full(height.shape, 0.94), np.zeros(height.shape)


def _shade(height: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """The normals (green down, as the game's) and the light the hollows lose, of a height map that repeats."""
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * PX_M / 2
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * PX_M / 2
    n = np.stack((-dx, -dy, np.ones(height.shape)), -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    dark = sum(np.maximum(_spread(height, r) - height, 0) * PX_M / r for r in (3, 8, 20))
    return n, np.clip(1 - dark * 0.6, 0.45, 1)


@functools.lru_cache(maxsize=1)
def atlas() -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """The three pictures, H x W x 3 uint8: albedo, normal (x, y, z), roughness / metallic / occlusion."""
    size = (ATLAS_ROWS * TILE_PX, ATLAS_COLUMNS * TILE_PX, 3)
    albedo, normal, rmo = (np.zeros(size, np.uint8) for _ in range(3))
    makers = {'concrete': _concrete, 'slab': _slab, 'brick': _brick, 'steel': _steel, 'plaster': _plaster, 'floor': _floor,
              'panel': _panel, 'rubble': _rubble}
    for i, name in enumerate(TILES):
        colour, height, rough, metal = makers[name](np.random.default_rng((0x5EED, i)))
        n, open_ = _shade(height)
        # What the hollows lose is the occlusion map's to say, once; the colour keeps a trace, for the sun.
        colour = tone(colour * (0.88 + 0.12 * open_)[..., None])
        rows, columns = (np.arange(-GUTTER_PX, PERIOD_PX + GUTTER_PX) % PERIOD_PX for _ in range(2))
        at = (slice(i // ATLAS_COLUMNS * TILE_PX, (i // ATLAS_COLUMNS + 1) * TILE_PX),
              slice(i % ATLAS_COLUMNS * TILE_PX, (i % ATLAS_COLUMNS + 1) * TILE_PX))
        byte = lambda v: np.clip(np.rint(v), 0, 255).astype(np.uint8)[np.ix_(rows, columns)]  # noqa: E731
        albedo[at] = byte(colour)
        normal[at] = byte(n * 127.5 + 127.5)
        rmo[at] = byte(np.stack((rough, metal, open_), -1) * 255)
    return albedo, normal, rmo


def _image(rgb: np.ndarray) -> texfile.Image:
    rgba = np.dstack((rgb, np.full(rgb.shape[:2], 255, np.uint8)))
    return texfile.Image(rgb.shape[1], rgb.shape[0], bytearray(rgba.tobytes()))


# ------------------------------------------------------------------------------------------------ files

def tile_uv(tile: int, u: float, v: float) -> tuple[float, float]:
    """The atlas place of the pattern's (u, v) metres (v down), as TileUv in src/voxel_shaders.h."""
    whole = TILE_PERIOD + 2 * TILE_GUTTER
    return (((u + TILE_GUTTER) / whole + tile % ATLAS_COLUMNS) / ATLAS_COLUMNS,
            ((v + TILE_GUTTER) / whole + tile // ATLAS_COLUMNS) / ATLAS_ROWS)


def model() -> bytes:
    """voxel_fracture.mdb: map_build's layout (64 bytes) and its opaque map material, on the three pictures."""
    pos, nrm, uv, tris = [], [], [], []
    for t in range(len(TILES)):
        base = len(pos)
        for x, z in ((0, 0), (1, 0), (1, 1), (0, 1)):
            pos.append((t + x - len(TILES) / 2, 0.0, float(z)))
            nrm.append((0.0, 1.0, 0.0))
            uv.append(tile_uv(t, x * TILE_PERIOD, z * TILE_PERIOD))
        tris += [(base, base + 2, base + 1), (base, base + 3, base + 2)]
    vertices = map_build._vertices(np.asarray(pos, float), np.asarray(nrm, float), np.asarray(uv, float))
    none = (0, 0, 0, 0, 0)
    material = mdb.Material(0, 0, map_build.B3['opaque'], 1, map_build.SHADERS['opaque'], map_build._params('opaque'),
                            [mdb.MatTex(0, 'albedo', none), mdb.MatTex(1, 'normal', none), mdb.MatTex(2, 'param_r_m_xxx_hr', none)], 3)
    mesh = mdb.Mesh(bytes((0, 1, 1, 0)), 0, 0, map_build.VERTEX.itemsize, list(map_build.ELEMS), 0, vertices,
                    np.asarray(tris, '<u2').tobytes())
    same = [float(i % 5 == 0) for i in range(16)]
    bone = mdb.Bone(0, -1, -1, -1, 0, 0, 2, 1, 1, 0, 0, list(same), list(same), [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0])
    textures = [mdb.Texture(i, name[:-4], name, 0) for i, name in enumerate((ALBEDO, NORMAL, RMO))]
    return mdb.mdb_write(graft_pure.recompute_bounds(
        mdb.Mdb(map_build.MDB_VERSION, [NAME, f'{NAME}_mat'], [bone], [mdb.Object(0, 0, [mesh])], [material], textures)))


def textures() -> dict[str, bytes]:
    """The pictures as whole DDS files by name: BC7, BC5, BC7 (the colour maps need edf6cmpl.dll, as every install has)."""
    albedo, normal, rmo = atlas()
    return {ALBEDO: texfile_accel.bc7_dds(_image(albedo)), NORMAL: texfile_accel.bc5_normal_dds(_image(normal)),
            RMO: texfile_accel.bc7_dds(_image(rmo))}


def rab() -> bytes:
    """The model and its pictures in one archive, laid out as map_build.rab's."""
    out = mdb.Rab(272, ['TEXTURE', 'MODEL', 'HD-TEXTURE'], [])
    for name, dds in textures().items():
        hd, lod = texfile.texture_pair(dds)
        mdb.insert_member(out, mdb.RabFile(f'{name[:-4]}.lod.dds', 0, 0, mdb.cmpl_compress(lod)))
        mdb.insert_member(out, mdb.RabFile(name, 2, 1, mdb.cmpl_compress(hd)))
    mdb.insert_member(out, mdb.RabFile(f'{NAME}.mdb', 1, 0, mdb.cmpl_compress(model())))
    return mdb.rab_write(out)
