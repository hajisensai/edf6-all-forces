"""A minimal reader for tiled GeoTIFFs (cloud-optimised GeoTIFF) over a byte-range callback: numpy + zlib only.

Enough for the three sources tools/worldmap_hires.py reads (Sentinel-2 L2A COGs: 8-bit, Deflate, predictor 2;
Copernicus DEM / ETOPO 2022: float32 / int16, Deflate, predictor 3 / 2): baseline TIFF (little or big endian), one
full-resolution IFD (overviews are ignored), tiles, no planar separation. Anything else raises ValueError.

    fetch(a, b) -> bytes     the bytes a..b inclusive of the file (HTTP Range, or a local file)
    t = Tiff.open(fetch)     parses the header (the first HEADER_BYTES of the file)
    t.tile_range(tx, ty) -> (offset, size)      where a tile is (to cache the compressed bytes)
    t.decode_tile(raw)  -> ndarray (tile_h, tile_w[, samples])
    t.read(x0, y0, x1, y1, tile_bytes=None) -> ndarray of the pixel window [x0, x1) x [y0, y1), clipped to the image
"""
from __future__ import annotations

import struct
import zlib
from dataclasses import dataclass, field
from typing import Callable

import numpy as np

HEADER_BYTES = 65536
_SIZES = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 6: 1, 7: 1, 8: 2, 9: 4, 10: 8, 11: 4, 12: 8, 16: 8}
_FMT = {1: 'B', 2: 'c', 3: 'H', 4: 'I', 6: 'b', 7: 'B', 8: 'h', 9: 'i', 11: 'f', 12: 'd', 16: 'Q'}


def _entries(data: bytes, e: str) -> dict[int, tuple]:
    magic, off = struct.unpack(e + 'HI', data[2:8])
    if magic != 42:
        raise ValueError('not a classic TIFF (BigTIFF is not supported)')
    n, = struct.unpack(e + 'H', data[off:off + 2])
    out: dict[int, tuple] = {}
    for i in range(n):
        tag, typ, cnt, val = struct.unpack(e + 'HHI4s', data[off + 2 + 12 * i:off + 14 + 12 * i])
        size = _SIZES.get(typ, 1) * cnt
        if size <= 4:
            raw = val[:size]
        else:
            o, = struct.unpack(e + 'I', val)
            if o + size > len(data):
                raise ValueError(f'tag {tag} lies beyond the header bytes read')
            raw = data[o:o + size]
        if typ == 2:
            out[tag] = (raw.rstrip(b'\0').decode('latin-1'),)
        elif typ in (5, 10):
            v = struct.unpack(e + ('I' if typ == 5 else 'i') * (2 * cnt), raw)
            out[tag] = tuple(v[k] / v[k + 1] for k in range(0, len(v), 2))
        else:
            out[tag] = struct.unpack(e + _FMT[typ] * cnt, raw)
    return out


@dataclass
class Tiff:
    fetch: Callable[[int, int], bytes]
    e: str = '<'
    width: int = 0
    height: int = 0
    tile_w: int = 0
    tile_h: int = 0
    samples: int = 1
    bits: int = 8
    sample_format: int = 1
    compression: int = 8
    predictor: int = 1
    offsets: tuple = ()
    counts: tuple = ()
    scale: tuple = (1.0, 1.0)
    tie: tuple = (0.0, 0.0, 0.0, 0.0)       # raster (i, j) -> model (x, y): the TIFF ModelTiepoint
    keys: dict = field(default_factory=dict)  # GeoKeyDirectory: key id -> value (or the ASCII string)
    nodata: float | None = None

    @classmethod
    def open(cls, fetch: Callable[[int, int], bytes]) -> 'Tiff':
        data = fetch(0, HEADER_BYTES - 1)
        e = {b'II': '<', b'MM': '>'}.get(data[:2])
        if e is None:
            raise ValueError('not a TIFF')
        t = _entries(data, e)
        if t.get(284, (1,))[0] != 1:
            raise ValueError('planar configuration 2 is not supported')
        if 322 not in t:
            raise ValueError('not tiled')
        keys: dict = {}
        if 34735 in t:
            k = t[34735]
            ascii_ = t.get(34737, ('',))[0]
            for i in range(4, 4 + 4 * k[3], 4):
                kid, loc, cnt, val = k[i:i + 4]
                keys[kid] = ascii_[val:val + cnt].rstrip('|') if loc == 34737 else val
        nodata = None
        if 42113 in t:
            try:
                nodata = float(t[42113][0])
            except ValueError:
                nodata = None
        scale = t.get(33550, (1.0, 1.0, 0.0))
        return cls(fetch=fetch, e=e, width=t[256][0], height=t[257][0], tile_w=t[322][0], tile_h=t[323][0],
                   samples=t.get(277, (1,))[0], bits=t[258][0], sample_format=t.get(339, (1,))[0],
                   compression=t[259][0], predictor=t.get(317, (1,))[0], offsets=t[324], counts=t[325],
                   scale=(scale[0], scale[1]), tie=tuple(t.get(33922, (0, 0, 0, 0, 0, 0))[:5]), keys=keys, nodata=nodata)

    # ---- geometry
    @property
    def tiles_across(self) -> int:
        return -(-self.width // self.tile_w)

    @property
    def tiles_down(self) -> int:
        return -(-self.height // self.tile_h)

    @property
    def pixel_is_point(self) -> bool:
        return self.keys.get(1025, 1) == 2

    def origin(self) -> tuple[float, float]:
        """Model coordinates of the CENTRE of pixel (0, 0)."""
        half = 0.0 if self.pixel_is_point else 0.5
        return (self.tie[3] + (half - self.tie[0]) * self.scale[0], self.tie[4] - (half - self.tie[1]) * self.scale[1])

    # ---- tiles
    def tile_range(self, tx: int, ty: int) -> tuple[int, int]:
        i = ty * self.tiles_across + tx
        return self.offsets[i], self.counts[i]

    def dtype(self) -> np.dtype:
        kind = {1: 'u', 2: 'i', 3: 'f'}[self.sample_format]
        return np.dtype(f'{self.e}{kind}{self.bits // 8}')

    def decode_tile(self, raw: bytes) -> np.ndarray:
        if self.compression not in (8, 32946):
            raise ValueError(f'compression {self.compression} is not supported (only Deflate)')
        dt, h, w, s = self.dtype(), self.tile_h, self.tile_w, self.samples
        expected = dt.itemsize * h * w * s
        if min(h, w, s) < 1 or expected > 64 * 1024**2:
            raise ValueError('unexpected decoded raster tile size')
        inflater = zlib.decompressobj()
        buf = inflater.decompress(raw, expected + 1)
        if len(buf) != expected or not inflater.eof or inflater.unused_data or inflater.unconsumed_tail:
            raise ValueError('invalid raster Deflate payload')
        if self.predictor == 3:      # floating point: byte planes (most significant first), then byte-wise differencing
            if self.sample_format != 3:
                raise ValueError('predictor 3 on a non-float image')
            bps = self.bits // 8
            rows = np.frombuffer(buf, np.uint8).reshape(h, w * s * bps)
            rows = np.cumsum(rows, axis=1, dtype=np.uint8)
            planes = rows.reshape(h, bps, w * s)
            be = np.ascontiguousarray(planes.transpose(0, 2, 1)).view(np.dtype(f'>f{bps}')).reshape(h, w, s)
            arr = be.astype(np.dtype(f'=f{bps}'))
        else:
            arr = np.frombuffer(buf, dt).reshape(h, w, s)
            if self.predictor == 2:
                arr = np.cumsum(arr, axis=1, dtype=arr.dtype)
            elif self.predictor != 1:
                raise ValueError(f'predictor {self.predictor} is not supported')
            arr = arr.astype(arr.dtype.newbyteorder('='))
        return arr[:, :, 0] if s == 1 else arr

    def read(self, x0: int, y0: int, x1: int, y1: int,
             tile_bytes: Callable[[int, int, int, int], bytes] | None = None) -> np.ndarray:
        """The window [x0, x1) x [y0, y1) clipped to the image (shape (y1 - y0, x1 - x0[, samples])).
        `tile_bytes(tx, ty, offset, size)` fetches one tile's compressed bytes (default: through `fetch`)."""
        x0, y0, x1, y1 = max(0, x0), max(0, y0), min(self.width, x1), min(self.height, y1)
        if x1 <= x0 or y1 <= y0:
            raise ValueError('empty window')
        shape = (y1 - y0, x1 - x0) + ((self.samples,) if self.samples > 1 else ())
        out = np.zeros(shape, self.dtype().newbyteorder('='))
        for ty in range(y0 // self.tile_h, (y1 - 1) // self.tile_h + 1):
            for tx in range(x0 // self.tile_w, (x1 - 1) // self.tile_w + 1):
                off, size = self.tile_range(tx, ty)
                if size == 0:
                    continue
                raw = tile_bytes(tx, ty, off, size) if tile_bytes else self.fetch(off, off + size - 1)
                tile = self.decode_tile(raw)
                ax, ay = tx * self.tile_w, ty * self.tile_h
                sx0, sy0 = max(x0, ax), max(y0, ay)
                sx1, sy1 = min(x1, ax + self.tile_w), min(y1, ay + self.tile_h)
                out[sy0 - y0:sy1 - y0, sx0 - x0:sx1 - x0] = tile[sy0 - ay:sy1 - ay, sx0 - ax:sx1 - ax]
        return out
