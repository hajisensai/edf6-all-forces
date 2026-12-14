"""The hi-res world data container (EDWH) and the integer maths the runtime must repeat bit for bit.
The byte-level specification is docs/streamworld-data.md section 5; this file is its reference implementation
(tests/worldmap_hires_test.py).

Everything is little-endian. Geometry, per SITE (one or several overlapping mission places merged):
  frame     local transverse Mercator (pylib/geoproj.py) centred on (lat0, lon0): east / north in metres.
  rectangle [e_min, e_min + nx * BLOCK_M) east  x  [n_min, n_min + ny * BLOCK_M) north, in whole BLOCKS of 5120 m.
  imagery   10 m pixels, a block is 512 x 512 px JPEG; image pixel (i, j) of block (bx, by) has its centre at
            east = e_min + (bx * 512 + i + 0.5) * 10, north = n_min + ny * 5120 - (by * 512 + j + 0.5) * 10.
  heights   32 m NODES (corner registered), a block is 160 x 160 cells; its chunk holds the 163 x 163 nodes from one
            node before to two after the block (so the bicubic needs no neighbour chunk); node (c, r) of chunk (bx, by)
            sits at east = e_min + (bx * 160 + c - 1) * 32, north = n_min + ny * 5120 - (by * 160 + r - 1) * 32.
            Value q (u16): height = q / 4 - 500 m. A 4 m height is derived by upsample() below, in integers.
  blocks    (bx, by) with by = 0 the northernmost row; a block with size 0 in the index is absent (no data: the runtime
            shows the global base map / the coarse heights there).
"""
from __future__ import annotations

import io
import math
import os
import struct
import zlib
from dataclasses import dataclass, field

import numpy as np

MAGIC = b'EDWH'
VERSION = 1
BLOCK_M = 5120
IMG_M = 10
IMG_BLOCK_PX = BLOCK_M // IMG_M            # 512
CELL_M = 32
BLOCK_CELLS = BLOCK_M // CELL_M            # 160
CHUNK_NODES = BLOCK_CELLS + 3              # 163: nodes -1 .. +161
PLACE_SIDE_M = 8 * BLOCK_M                 # 40960: what one place gets (8 x 8 blocks)
MAX_SITE_BLOCKS = 20                       # a merged site is at most 102.4 km on a side
FEATHER_M = 2560                           # the blend band inside the rectangle's edge
H_OFFSET = -500.0
H_STEP = 0.25
UP = CELL_M // 4                           # 8: 4 m samples per cell
COARSE_CHUNK = 256
JPEG_QUALITY = 85

HEADER = struct.Struct('<4s5I4Q2I')        # 64 bytes
SITE = struct.Struct('<32s2d2i2I4IiI2Q')
PLACE = struct.Struct('<32s2dIIdd')
INDEX = struct.Struct('<QI')
COARSE = struct.Struct('<8I')              # cols, rows, chunk, arcsec, 4 x reserved
assert HEADER.size == 64


# ------------------------------------------------------------------------------------------- quantisation
def quantize_height(h: np.ndarray) -> np.ndarray:
    """metres -> u16 q (height = q / 4 - 500), round half away from zero is not needed: floor(x + 0.5), clamped."""
    q = np.floor((np.asarray(h, dtype=np.float64) - H_OFFSET) / H_STEP + 0.5)
    return np.clip(q, 0, 65535).astype(np.uint16)


def dequantize_height(q) -> np.ndarray:
    return np.asarray(q, dtype=np.float64) * H_STEP + H_OFFSET


# ------------------------------------------------------------------------- the 32 m -> 4 m integer upsampling
def _catmull_rom_weights() -> np.ndarray:
    """W[k][m + 1], m = -1..2, k = 0..7 (t = k / 8), exactly the Catmull-Rom weights times 1024 (they sum to 1024)."""
    w = np.zeros((UP, 4), dtype=np.int64)
    for k in range(UP):
        w[k] = (-k ** 3 + 16 * k ** 2 - 64 * k, 3 * k ** 3 - 40 * k ** 2 + 1024, -3 * k ** 3 + 32 * k ** 2 + 64 * k,
                k ** 3 - 8 * k ** 2)
    assert (w.sum(axis=1) == 1024).all()
    return w


CR_WEIGHTS = _catmull_rom_weights()


def upsample(q: np.ndarray, p0x: int, p0y: int, nx: int, ny: int) -> np.ndarray:
    """The 4 m heights (u16, same q units) at 4 m positions p0x .. p0x + nx - 1 and p0y .. p0y + ny - 1 (position p is
    4 m * p from node 0), from the node grid `q` (rows = y, columns = x; neighbours outside it replicate the edge).
    Bicubic Catmull-Rom on integers: with c = p >> 3, k = p & 7: horizontally s = sum W[k][m] * q[row][c + m]
    (m = -1..2), then vertically t = sum W[k'][m] * s[r + m]; the result is clamp((t + 2^19) >> 20, 0, 65535)
    (arithmetic shift, i.e. floor). No intermediate rounding. Identical on every machine: pure int64."""
    q = np.asarray(q, dtype=np.int64)
    h, w = q.shape
    px = np.arange(p0x, p0x + nx, dtype=np.int64)
    py = np.arange(p0y, p0y + ny, dtype=np.int64)
    cx, kx = px >> 3, px & 7
    cy, ky = py >> 3, py & 7
    r0, r1 = int(cy.min()) - 1, int(cy.max()) + 2
    rows = np.clip(np.arange(r0, r1 + 1), 0, h - 1)
    qs = q[rows]                                    # rows r0 .. r1
    s = np.zeros((qs.shape[0], nx), dtype=np.int64)
    for m in range(-1, 3):
        s += CR_WEIGHTS[kx, m + 1][None, :] * qs[:, np.clip(cx + m, 0, w - 1)]
    t = np.zeros((ny, nx), dtype=np.int64)
    for m in range(-1, 3):
        t += CR_WEIGHTS[ky, m + 1][:, None] * s[cy + m - r0]
    return np.clip((t + (1 << 19)) >> 20, 0, 65535).astype(np.uint16)


def feather_weight_q16(d_m: int, feather_m: int = FEATHER_M) -> int:
    """The share of the hi-res data (16.16, 0 .. 65536) at d_m >= 0 whole metres inside the site rectangle's edge:
    smoothstep over `feather_m`; 0 at the edge, 65536 from feather_m on. The runtime blends
    result = (coarse * (65536 - w) + hires * w) >> 16 for heights and alpha-blends the imagery over the base map."""
    t = max(0, min(65536, (d_m << 16) // feather_m))
    return (t * t * ((3 << 16) - 2 * t)) >> 32


# ------------------------------------------------------------------------------------- planning the sites
@dataclass
class Member:
    place: str
    lat: float
    lon: float
    east: float = 0.0       # in the site frame
    north: float = 0.0


@dataclass
class SitePlan:
    id: str
    lat0: float
    lon0: float
    e_min: int
    n_min: int
    nx: int
    ny: int
    members: list[Member] = field(default_factory=list)

    @property
    def n_max(self) -> int:
        return self.n_min + self.ny * BLOCK_M


def _offset_m(a: tuple[float, float], b: tuple[float, float]) -> tuple[float, float]:
    """(east, north) of b from a, metres, good to about 1 % (only to decide which places overlap)."""
    return ((b[1] - a[1]) * 111320.0 * math.cos(math.radians((a[0] + b[0]) / 2)), (b[0] - a[0]) * 110574.0)


def plan_sites(places: dict[str, tuple[float, float]], side_m: int = PLACE_SIDE_M,
               max_blocks: int = MAX_SITE_BLOCKS) -> list[SitePlan]:
    """Group places {id: (lat, lon)} whose side_m squares overlap into sites no bigger than max_blocks blocks a side
    (greedy, in id order: a place joins the first group it overlaps that stays small enough), so overlapping
    surroundings are stored once. Deterministic."""
    from geoproj import tm_forward
    groups: list[list[str]] = []
    for pid in sorted(places):
        for g in groups:
            ok = False
            for other in g:
                de, dn = _offset_m(places[pid], places[other])
                if abs(de) < side_m and abs(dn) < side_m:
                    ok = True
                    break
            if not ok:
                continue
            members = g + [pid]
            es, ns = zip(*[_offset_m(places[members[0]], places[m]) for m in members])
            if (max(es) - min(es) + side_m) / BLOCK_M <= max_blocks and (max(ns) - min(ns) + side_m) / BLOCK_M <= max_blocks:
                g.append(pid)
                break
        else:
            groups.append([pid])
    out = []
    for g in groups:
        lat0 = round(sum(places[m][0] for m in g) / len(g), 6)
        lon0 = round(sum(places[m][1] for m in g) / len(g), 6)
        mem = []
        for m in g:
            e, n = tm_forward(places[m][0], places[m][1], lat0, lon0)
            mem.append(Member(m, places[m][0], places[m][1], float(e), float(n)))
        half = side_m / 2
        e_min = math.floor((min(m.east for m in mem) - half) / BLOCK_M) * BLOCK_M
        e_max = math.ceil((max(m.east for m in mem) + half) / BLOCK_M) * BLOCK_M
        n_min = math.floor((min(m.north for m in mem) - half) / BLOCK_M) * BLOCK_M
        n_max = math.ceil((max(m.north for m in mem) + half) / BLOCK_M) * BLOCK_M
        out.append(SitePlan(g[0], lat0, lon0, e_min, n_min, (e_max - e_min) // BLOCK_M, (n_max - n_min) // BLOCK_M, mem))
    return out


# -------------------------------------------------------------------------------------------- the chunks
def encode_heights(q: np.ndarray) -> bytes:
    """A 163 x 163 u16 chunk: row-wise delta (mod 65536), little-endian, zlib 9."""
    q = np.asarray(q, dtype=np.uint16)
    if q.shape != (CHUNK_NODES, CHUNK_NODES):
        raise ValueError(f'a height chunk is {CHUNK_NODES} x {CHUNK_NODES}, not {q.shape}')
    d = q.copy()
    d[:, 1:] = (q[:, 1:].astype(np.int32) - q[:, :-1].astype(np.int32)).astype(np.int64).astype(np.uint16)
    return zlib.compress(d.astype('<u2').tobytes(), 9)


def decode_heights(b: bytes) -> np.ndarray:
    d = np.frombuffer(zlib.decompress(b), '<u2').reshape(CHUNK_NODES, CHUNK_NODES)
    return np.cumsum(d, axis=1, dtype=np.uint16)


def encode_coarse(m: np.ndarray) -> bytes:
    m = np.asarray(m, dtype=np.int16)
    d = m.copy()
    d[:, 1:] = (m[:, 1:].astype(np.int32) - m[:, :-1].astype(np.int32)).astype(np.int16)
    return zlib.compress(d.astype('<i2').tobytes(), 9)


def decode_coarse(b: bytes, rows: int, cols: int) -> np.ndarray:
    d = np.frombuffer(zlib.decompress(b), '<i2').reshape(rows, cols)
    return np.cumsum(d, axis=1, dtype=np.int16)


# ------------------------------------------------------------------------------------------- the file
@dataclass
class SiteData:
    plan: SitePlan
    images: dict[tuple[int, int], bytes]        # (bx, by) -> JPEG
    heights: dict[tuple[int, int], bytes]       # (bx, by) -> encode_heights
    rim_bias_q: int = 0                         # mean (hi-res - coarse) along the rectangle's rim, in q units


@dataclass
class Coarse:
    cols: int
    rows: int
    arcsec: int
    chunks: dict[tuple[int, int], bytes]        # (cx, cy) -> encode_coarse of the clipped chunk


def _id32(s: str) -> bytes:
    b = s.encode('ascii')
    if len(b) > 31:
        raise ValueError(f'id too long: {s}')
    return b.ljust(32, b'\0')


def pack(sites: list[SiteData], coarse: Coarse | None, credit: str) -> bytes:
    """The whole file. Layout: header, site table, place table, [coarse record + chunk index], credit, then the
    index tables and payloads of every site (images, then heights) and of the coarse chunks."""
    places = [(m, i) for i, s in enumerate(sites) for m in s.plan.members]
    off = HEADER.size
    site_off = off
    off += SITE.size * len(sites)
    place_off = off
    off += PLACE.size * len(places)
    coarse_off = 0
    coarse_tab = b''
    if coarse is not None:
        coarse_off = off
        n = len(coarse_grid(coarse))
        off += COARSE.size + INDEX.size * n
    credit_b = credit.encode('utf-8')
    credit_off = off
    off += len(credit_b)
    body = io.BytesIO()
    base = off

    def put(blob: bytes) -> tuple[int, int]:
        pos = base + body.tell()
        body.write(blob)
        return pos, len(blob)

    site_rows = []
    for s in sites:
        p = s.plan
        tabs = []
        for blobs in (s.images, s.heights):
            ents = [put(blobs[(bx, by)]) if (bx, by) in blobs else (0, 0) for by in range(p.ny) for bx in range(p.nx)]
            tabs.append(ents)
        index_off = []
        for ents in tabs:
            index_off.append(base + body.tell())
            body.write(b''.join(INDEX.pack(*e) for e in ents))
        site_rows.append(SITE.pack(_id32(p.id), p.lat0, p.lon0, p.e_min, p.n_min, p.nx, p.ny, IMG_M, CELL_M, BLOCK_M,
                                   FEATHER_M, s.rim_bias_q, 0, index_off[0], index_off[1]))
    coarse_rec = b''
    if coarse is not None:
        ents = [put(coarse.chunks[k]) for k in coarse_grid(coarse)]
        coarse_rec = COARSE.pack(coarse.cols, coarse.rows, COARSE_CHUNK, coarse.arcsec, 0, 0, 0, 0) + \
            b''.join(INDEX.pack(*e) for e in ents)
    head = HEADER.pack(MAGIC, VERSION, len(sites), len(places), 1 if coarse else 0, 0, site_off, place_off, coarse_off,
                       credit_off, len(credit_b), 0)
    place_rows = [PLACE.pack(_id32(m.place), m.lat, m.lon, i, 0, m.east, m.north) for m, i in places]
    return b''.join([head, *site_rows, *place_rows, coarse_rec, credit_b, body.getvalue()])


def coarse_grid(c: Coarse) -> list[tuple[int, int]]:
    return [(cx, cy) for cy in range(-(-c.rows // COARSE_CHUNK)) for cx in range(-(-c.cols // COARSE_CHUNK))]


class Pack:
    """Random access over a packed file (what the plugin does): open a path, take blocks by (site, bx, by)."""

    def __init__(self, path: str):
        self.f = open(path, 'rb')
        try:
            self._read_tables()
        except BaseException:
            self.f.close()
            raise

    def _read_tables(self) -> None:
        (magic, ver, ns, npl, flags, _r, so, po, co, cro, crl, _p) = HEADER.unpack(self.f.read(HEADER.size))
        if magic != MAGIC or ver != VERSION:
            raise ValueError('not an EDWH v1 file')
        self.sites = []
        self.f.seek(so)
        for _ in range(ns):
            (sid, lat0, lon0, e_min, n_min, nx, ny, img_m, cell_m, block_m, feather, bias, _z, io_, ho) = \
                SITE.unpack(self.f.read(SITE.size))
            self.sites.append(dict(id=sid.rstrip(b'\0').decode(), lat0=lat0, lon0=lon0, e_min=e_min, n_min=n_min, nx=nx,
                                   ny=ny, img_m=img_m, cell_m=cell_m, block_m=block_m, feather_m=feather,
                                   rim_bias_q=bias, img_off=io_, hgt_off=ho))
        self.places = {}
        self.f.seek(po)
        for _ in range(npl):
            pid, lat, lon, site, _z, e, n = PLACE.unpack(self.f.read(PLACE.size))
            self.places[pid.rstrip(b'\0').decode()] = dict(lat=lat, lon=lon, site=site, east=e, north=n)
        self.coarse = None
        if flags & 1:
            self.f.seek(co)
            cols, rows, chunk, arcsec = COARSE.unpack(self.f.read(COARSE.size))[:4]
            n = (-(-rows // chunk)) * (-(-cols // chunk))
            self.coarse = dict(cols=cols, rows=rows, chunk=chunk, arcsec=arcsec,
                               index=[INDEX.unpack(self.f.read(INDEX.size)) for _ in range(n)])
        self.f.seek(cro)
        self.credit = self.f.read(crl).decode('utf-8')

    def _block(self, site: int, which: str, bx: int, by: int) -> bytes | None:
        s = self.sites[site]
        if not (0 <= bx < s['nx'] and 0 <= by < s['ny']):
            raise IndexError('block outside the site')
        self.f.seek(s[which] + INDEX.size * (by * s['nx'] + bx))
        off, size = INDEX.unpack(self.f.read(INDEX.size))
        if size == 0:
            return None
        self.f.seek(off)
        return self.f.read(size)

    def image(self, site: int, bx: int, by: int) -> bytes | None:
        return self._block(site, 'img_off', bx, by)

    def heights(self, site: int, bx: int, by: int) -> np.ndarray | None:
        b = self._block(site, 'hgt_off', bx, by)
        return None if b is None else decode_heights(b)

    def coarse_chunk(self, cx: int, cy: int) -> np.ndarray:
        c = self.coarse
        per = -(-c['cols'] // c['chunk'])
        off, size = c['index'][cy * per + cx]
        self.f.seek(off)
        cols = min(c['chunk'], c['cols'] - cx * c['chunk'])
        rows = min(c['chunk'], c['rows'] - cy * c['chunk'])
        return decode_coarse(self.f.read(size), rows, cols)

    def close(self) -> None:
        self.f.close()
