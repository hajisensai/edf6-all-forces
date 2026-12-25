"""Cockpit texture acceleration with byte-identical DDS and CMPL outputs.

The pure texfile codec remains available to lightweight tools. NumPy is imported
only when a cockpit image needs encoding. Caches retain at most 64 MiB each and
use source content, never paths or timestamps, as identity.
"""
from __future__ import annotations

from collections import OrderedDict
import hashlib
from io import BytesIO
from pathlib import Path
from typing import Any

import texfile
from mdb import cmpl_compress


class _ByteCache:
    def __init__(self, limit: int) -> None:
        self.limit = limit
        self.size = 0
        self.items: OrderedDict[str, bytes] = OrderedDict()

    def get(self, key: str) -> bytes | None:
        value = self.items.get(key)
        if value is not None:
            self.items.move_to_end(key)
        return value

    def put(self, key: str, value: bytes) -> bytes:
        previous = self.items.pop(key, None)
        if previous is not None:
            self.size -= len(previous)
        if len(value) <= self.limit:
            while self.size + len(value) > self.limit:
                _, old = self.items.popitem(last=False)
                self.size -= len(old)
            self.items[key] = value
            self.size += len(value)
        return value


_dds_cache = _ByteCache(64 * 1024 * 1024)
_packed_cache = _ByteCache(64 * 1024 * 1024)


def _half(pixels: Any) -> Any:
    import numpy as np
    height, width = pixels.shape[:2]
    y = np.arange(max(1, height // 2)) * 2
    x = np.arange(max(1, width // 2)) * 2
    y1, x1 = np.minimum(y + 1, height - 1), np.minimum(x + 1, width - 1)
    total = pixels[y[:, None], x].astype(np.uint16)
    total += pixels[y1[:, None], x]
    total += pixels[y[:, None], x1]
    total += pixels[y1[:, None], x1]
    return ((total + 2) >> 2).astype(np.uint8)


# texfile._dxt1_block over blocks of 16 pixels, planar (each channel an (n, 16) int32 array: contiguous, and every
# intermediate fits: covariance at most 16 x 4080^2, errors 16 x 3 x 765^2); the power iteration in int64.

def _rgb565(r: Any, g: Any, b: Any) -> Any:
    return ((r * 31 + 127) // 255) << 11 | ((g * 63 + 127) // 255) << 5 | (b * 31 + 127) // 255


def _rgb888(c: Any) -> tuple[Any, Any, Any]:
    r, g, b = c >> 11, (c >> 5) & 63, c & 31
    return (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)


_SHIFT = None


def _fit(p: tuple, c0: Any, c1: Any) -> tuple[Any, Any, Any, Any]:
    """texfile._dxt1_fit for every block: (error, colour0, colour1, indices)."""
    import numpy as np
    c0, c1 = np.maximum(c0, c1), np.minimum(c0, c1)
    e0 = [x[:, None] for x in _rgb888(c0)]
    e1 = [x[:, None] for x in _rgb888(c1)]
    d = [a - b for a, b in zip(e0, e1)]
    dd = d[0] * d[0] + d[1] * d[1] + d[2] * d[2]
    s = 6 * ((p[0] - e1[0]) * d[0] + (p[1] - e1[1]) * d[1] + (p[2] - e1[2]) * d[2])
    w = (s >= dd).astype(np.int32) + (s >= 3 * dd) + (s >= 5 * dd)      # colour0's weight in thirds
    v = 3 - w
    total = sum(((3 * p[c] - w * e0[c] - v * e1[c]) ** 2).sum(1) for c in range(3))
    idx = (np.asarray(texfile._DXT1_INDEX, dtype=np.int64)[w] << _SHIFT).sum(1)
    one = c0 == c1
    if one.any():
        flat = sum(((3 * p[c] - 3 * e0[c]) ** 2).sum(1) for c in range(3))
        total = np.where(one, flat, total)
        idx = np.where(one, 0, idx)
    return total.astype(np.int64), c0, c1, idx


def _refit(p: tuple, idx: Any) -> tuple[Any, Any, Any]:
    """texfile._dxt1_refit for every block: (colour0, colour1, whether they are fixed)."""
    import numpy as np
    x = np.asarray(texfile._DXT1_WEIGHT, dtype=np.int32)[(idx[:, None] >> _SHIFT) & 3]     # (n, 16)
    y = 3 - x
    xx, xy, yy = (x * x).sum(1).astype(np.int64), (x * y).sum(1).astype(np.int64), (y * y).sum(1).astype(np.int64)
    xp = [(x * c).sum(1).astype(np.int64) for c in p]
    yp = [(y * c).sum(1).astype(np.int64) for c in p]
    det = xx * yy - xy * xy
    ok = det != 0
    den = np.where(ok, det, 1) * 255
    ends = []
    for a, b in ((yy, -xy), (-xy, xx)):
        q = []
        for c, top in enumerate((31, 63, 31)):
            num = 3 * (a * xp[c] + b * yp[c]) * top
            q.append(np.minimum(top, np.maximum(0, (2 * num + den) // (2 * den))))
        ends.append(q[0] << 11 | q[1] << 5 | q[2])
    return ends[0], ends[1], ok


def _pick(best: tuple, got: tuple, take: Any) -> tuple:
    import numpy as np
    return tuple(np.where(take, g, b) for g, b in zip(got, best))


def _search(p: tuple, axis: Any, best: tuple) -> tuple:
    """The principal-axis candidate and the refits (texfile._dxt1_block past the range fit) for blocks `p`."""
    import numpy as np
    unit = texfile.DXT1_UNIT
    rows = np.arange(len(axis))
    d = [16 * c - c.sum(1, keepdims=True) for c in p]
    cov = [[(d[j] * d[k]).sum(1).astype(np.int64) for k in range(3)] for j in range(3)]
    v = [np.where(axis == c, unit, 0).astype(np.int64) for c in range(3)]
    for _ in range(texfile.DXT1_POWER):
        w = [cov[j][0] * v[0] + cov[j][1] * v[1] + cov[j][2] * v[2] for j in range(3)]
        m = np.maximum(np.maximum(np.abs(w[0]), np.abs(w[1])), np.abs(w[2]))
        live = m > 0
        safe = np.maximum(m, 1)
        v = [np.where(live, x * unit // safe, y) for x, y in zip(w, v)]
    t = d[0].astype(np.int64) * v[0][:, None] + d[1] * v[1][:, None] + d[2] * v[2][:, None]
    hi, lo = t.argmax(1), t.argmin(1)
    got = _fit(p, _rgb565(*(c[rows, hi] for c in p)), _rgb565(*(c[rows, lo] for c in p)))
    best = _pick(best, got, got[0] < best[0])
    active = np.ones(len(axis), dtype=bool)
    for _ in range(texfile.DXT1_REFITS):
        active &= best[1] != best[2]
        c0, c1, ok = _refit(p, best[3])
        active &= ok
        if not active.any():
            break
        got = _fit(p, np.where(ok, c0, best[1]), np.where(ok, c1, best[2]))
        active &= got[0] < best[0]
        best = _pick(best, got, active)
    return best


def _level(pixels: Any) -> bytes:
    """texfile._dxt1_level: the same candidates, integers, bytes; native/dxt1.cpp's when the DLL is there."""
    import numpy as np
    import edf6native
    lib = edf6native.lib()
    if lib is not None:
        import ctypes
        height, width = pixels.shape[:2]
        data = np.ascontiguousarray(pixels, dtype=np.uint8).tobytes()
        out = ctypes.create_string_buffer(((width + 3) // 4) * ((height + 3) // 4) * 8)
        size = lib.edf6_dxt1_level(data, width, height, out)
        return out.raw[:size]
    return _level_numpy(pixels)


def _level_numpy(pixels: Any) -> bytes:
    """_level in numpy (no DLL: a dev checkout without build.cmd)."""
    import numpy as np
    global _SHIFT
    if _SHIFT is None:
        _SHIFT = np.arange(16, dtype=np.int64) * 2
    height, width = pixels.shape[:2]
    padded = np.pad(pixels, ((0, (-height) % 4), (0, (-width) % 4), (0, 0)), mode='edge')
    blocks = padded.reshape(padded.shape[0] // 4, 4, padded.shape[1] // 4, 4, 4)
    blocks = blocks.transpose(3 + 1, 0, 2, 1, 3).reshape(4, -1, 16)[:3]      # (channel, block, pixel)
    output = []
    # Bound the temporaries independently of texture resolution.
    for start in range(0, blocks.shape[1], 16384):
        p = tuple(blocks[c, start:start + 16384].astype(np.int32) for c in range(3))
        n = len(p[0])
        rows = np.arange(n)
        span = np.stack([c.max(1) - c.min(1) for c in p], 1)
        axis = span.argmax(1)
        along = np.choose(axis[:, None], p)
        hi, lo = along.argmax(1), along.argmin(1)
        best = _fit(p, _rgb565(*(c[rows, hi] for c in p)), _rgb565(*(c[rows, lo] for c in p)))
        hard = np.flatnonzero(best[0] > texfile.DXT1_GOOD)      # the rest keep the range fit
        if len(hard):
            sub = _search(tuple(c[hard] for c in p), axis[hard], tuple(x[hard] for x in best))
            best = tuple(np.array(x) for x in best)
            for x, y in zip(best, sub):
                x[hard] = y
        packed = np.empty(n, dtype=[('c0', '<u2'), ('c1', '<u2'), ('indices', '<u4')])
        packed['c0'], packed['c1'], packed['indices'] = best[1], best[2], best[3]
        output.append(packed.tobytes())
    return b''.join(output)


def dxt1_dds(image: texfile.Image) -> bytes:
    """texfile.dxt1_dds, byte for byte (the same integer block encoder and box filter), in batches."""
    import numpy as np
    pixels = np.frombuffer(image.rgba, dtype=np.uint8).reshape(image.height, image.width, 4)
    levels = []
    while True:
        levels.append(_level(pixels))
        if pixels.shape[0] == 1 and pixels.shape[1] == 1:
            break
        pixels = _half(pixels)
    top = max(1, (image.width + 3) // 4) * max(1, (image.height + 3) // 4) * 8
    return texfile._header(image.width, image.height, len(levels), b'DXT1', 0, (0, 0, 0, 0), top) + b''.join(levels)


# ------------------------------------------------------------------------------------------ DXT5 (BC3) colour + alpha
#
# The colour maps of the external models' see-through materials (docs/notes/model-quality-1121-alpha.md): the stock
# Alpha / Clip shaders read the albedo's A (snd_BRDF_Common_Alpha: alpha = A x diffuse.w x fall-off; the *_Clip
# family and snd_BRDF_Mech_Catapillar: discard where A - alpha_clip < 0). A DXT5 block is BC4 of A (8 bytes) then a
# DXT1 colour block (8 bytes) the decoder always reads in four-colour mode; _level's blocks are colour0 >= colour1
# (equal: indices 0), the same colours there. Kept apart from the opaque maps' DXT1 path (dxt1_dds) and any other
# colour format: the opaque maps' bytes do not change.

DXT5_FOURCC = b'DXT5'
COVERAGE_STEPS = 20     # bisection steps of a mip level's alpha scale (2^-20 of the 0..4 range)


def alpha_coverage(alpha: Any, cutoff: float) -> float:
    """The fraction of texels a Clip shader keeps: A / 255 >= cutoff (it discards A - alpha_clip < 0)."""
    import numpy as np
    return float((np.asarray(alpha, dtype=np.float64) >= cutoff * 255.0).mean())


def _coverage_scaled(alpha: Any, cutoff: float, target: float) -> Any:
    """`alpha` (a mip level's, uint8) times the scale whose coverage at `cutoff` is nearest `target` (the top level's):
    box-filtered mips of a cut-out (a net's strands) fall under the cutoff and the cut-out thins away with distance;
    this keeps the kept fraction (the standard coverage-preserving mip). A level with no texel left above zero stays."""
    import numpy as np
    a = alpha.astype(np.float64)
    if not a.any() or cutoff <= 0.0:
        return alpha
    lo, hi = 0.0, 4.0
    for _ in range(COVERAGE_STEPS):
        mid = (lo + hi) / 2
        if alpha_coverage(np.minimum(a * mid, 255.0), cutoff) < target:
            lo = mid
        else:
            hi = mid
    below, above = (alpha_coverage(np.minimum(a * s, 255.0), cutoff) for s in (lo, hi))
    scale = lo if target - below < above - target else hi
    return np.clip(np.rint(a * scale), 0, 255).astype(np.uint8)


def dxt5_level(pixels: Any) -> bytes:
    """One DXT5 level of an H x W x 4 uint8 array: per 4x4 block (row-major, edges repeated) A's BC4 block, then
    _level's DXT1 colour block."""
    import numpy as np
    alpha = np.frombuffer(_bc4_blocks(_blocks16(np.ascontiguousarray(pixels[..., 3]))), np.uint8).reshape(-1, 8)
    colour = np.frombuffer(_level(pixels), np.uint8).reshape(-1, 8)
    return np.hstack((alpha, colour)).tobytes()


def dxt5_dds(image: texfile.Image, cutoff: float | None = None) -> bytes:
    """A DXT5 DDS of `image` (RGBA) with its whole mip chain (texfile._half's 2x2 box of every channel). `cutoff` (a
    Clip material's alpha_clip): each mip level's alpha is rescaled to keep the top level's coverage at it
    (_coverage_scaled); None (a blended material) keeps the box-filtered alpha."""
    import numpy as np
    pixels = np.frombuffer(image.rgba, dtype=np.uint8).reshape(image.height, image.width, 4)
    target = alpha_coverage(pixels[..., 3], cutoff) if cutoff is not None else None
    levels = []
    while True:
        level = pixels
        if target is not None and levels:
            level = pixels.copy()
            level[..., 3] = _coverage_scaled(pixels[..., 3], cutoff, target)
        levels.append(dxt5_level(level))
        if pixels.shape[0] == 1 and pixels.shape[1] == 1:
            break
        pixels = _half(pixels)
    top = max(1, (image.width + 3) // 4) * max(1, (image.height + 3) // 4) * 16
    return texfile._header(image.width, image.height, len(levels), DXT5_FOURCC, 0, (0, 0, 0, 0), top) + b''.join(levels)


# ------------------------------------------------------------------------------------------ BC7 colour maps
#
# The external models' colour maps (docs/notes/model-quality-1121-bc7.md): BC7_UNORM behind a DX10 header, as 179 stock model
# textures are, albedo maps among them. native/bc7.cpp encodes (pylib/bc7.py's encoder, the same bytes); there is no
# Python fallback for installing: bc7.py takes hours on a model's maps, and an install without edf6cmpl.dll is broken.

def _bc7_level(pixels: Any) -> bytes:
    import ctypes
    import numpy as np
    import bc7  # noqa: F401 - the encoder's definition, native/bc7.cpp its port: buildcache keys the groups on it
    import edf6native
    lib = edf6native.lib()
    if lib is None:
        raise texfile.TextureError(f'BC7 colour maps need {edf6native.NAME} (native/bc7.cpp): run build.cmd, or the '
                                   'installation is incomplete')
    height, width = pixels.shape[:2]
    data = np.ascontiguousarray(pixels, dtype=np.uint8).tobytes()
    out = ctypes.create_string_buffer(((width + 3) // 4) * ((height + 3) // 4) * 16)
    size = lib.edf6_bc7_level(data, width, height, out, 0)
    return out.raw[:size]


def bc7_dds(image: texfile.Image) -> bytes:
    """texfile.bc7_dds, byte for byte (bc7.py's encoder in native/bc7.cpp, the same box filter)."""
    import numpy as np
    pixels = np.frombuffer(image.rgba, dtype=np.uint8).reshape(image.height, image.width, 4)
    levels = []
    while True:
        levels.append(_bc7_level(pixels))
        if pixels.shape[0] == 1 and pixels.shape[1] == 1:
            break
        pixels = _half(pixels)
    top = max(1, (image.width + 3) // 4) * max(1, (image.height + 3) // 4) * 16
    return texfile._dx10_header(image.width, image.height, len(levels), texfile.DXGI_BC7_UNORM, top) + b''.join(levels)


def decode_dxt5(data: bytes, width: int, height: int) -> Any:
    """A DXT5 level as H x W x 4 float32 in 0..255 (RGB as decode_dxt1's four-colour mode, A as decode_bc4)."""
    import numpy as np
    bw, bh = max(1, (width + 3) // 4), max(1, (height + 3) // 4)
    raw = np.frombuffer(data, np.uint8, bw * bh * 16).reshape(-1, 16)
    a = decode_bc4(raw[:, :8].tobytes(), width, height)
    rgb = decode_dxt1(raw[:, 8:].tobytes(), width, height, four_only=True)
    return np.concatenate((rgb, a[..., None]), -1)


# ------------------------------------------------------------------------------------------ BC5 normal maps
#
# What the stock vehicles' normal maps are (V505 / V601 / V603 / V614 body, kyata, light; V505 / V506 EDF6BENEFITS):
# BC5U, the legacy 124-byte header with FourCC 'BC5U' (no DX10 header), flags 0xA1007, depth 1, caps 0x401008, a full mip chain
# to 1x1, the same HD / .lod pair as every other stock texture (texfile.texture_pair slices it). Their shader samples
# `t1.xywz` and takes X = R x A, Y = G, Z = sqrt(1 - X^2 - Y^2) (tmp/model-quality-re.md 3): BC5 gives R = X, G = Y,
# A = 1, the same channels DXT1 has, each with its own 8-bit endpoints and 3-bit indices (DXT1: X 5 bits, Y 6, both
# on one line through RGB space).

BC5_FOURCC = b'BC5U'


def _bc4_error(v: Any, e0: Any, e1: Any) -> tuple[Any, Any]:
    """(squared error per block, palette position per pixel 0..7: 0 = e0, 7 = e1) of BC4's 8-value mode, e0 >= e1.
    The 8-value palette is evenly spaced (D3D's decode: ((7 - p) e0 + p e1) / 7), so the nearest entry is a rounding,
    not a search; e0 == e1 is the 6-value mode's code 0, e0 itself."""
    import numpy as np
    span = (e0 - e1).astype(np.float32)
    safe = np.maximum(span, 1.0)
    pos = np.clip(np.rint((e0[:, None] - v) * 7.0 / safe[:, None]), 0, 7)
    pos[span == 0] = 0
    recon = e0[:, None] - pos * (span[:, None] / 7.0)
    return ((v - recon) ** 2).sum(1), pos


REFINE_ERROR = 4.0      # a block's squared error (16 pixels, 8-bit steps) under which max / min endpoints are kept


def _bc4_refine(v: Any, best0: Any, best1: Any, best: Any, pos: Any) -> None:
    """Better endpoints for the blocks `v` (in place): two least-squares refits of the endpoints to the indices, then a
    +-1 local search around the best; a candidate is taken only where its squared error is lower."""
    import numpy as np

    def take(e0: Any, e1: Any) -> None:
        a, b = np.maximum(e0, e1), np.minimum(e0, e1)
        err, p = _bc4_error(v, a, b)
        better = err < best
        best0[better], best1[better], best[better] = a[better], b[better], err[better]
        pos[better] = p[better]

    for _ in range(2):              # least squares: v ~ (1 - w) e0 + w e1, w = position / 7
        w = pos / 7.0
        u = 1.0 - w
        aa, bb, cc = (u * u).sum(1), (u * w).sum(1), (w * w).sum(1)
        d0, d1 = (u * v).sum(1), (w * v).sum(1)
        det = aa * cc - bb * bb
        ok = np.abs(det) > 1e-6
        det = np.where(ok, det, 1.0)
        e0 = np.where(ok, np.rint((cc * d0 - bb * d1) / det), best0)
        e1 = np.where(ok, np.rint((aa * d1 - bb * d0) / det), best1)
        take(np.clip(e0, 0, 255).astype(np.int32), np.clip(e1, 0, 255).astype(np.int32))
    b0, b1 = best0.copy(), best1.copy()
    for d0 in (-1, 0, 1):
        for d1 in (-1, 0, 1):
            if d0 or d1:
                take(np.clip(b0 + d0, 0, 255), np.clip(b1 + d1, 0, 255))


def _bc4_blocks(values: Any) -> bytes:
    """BC4 (unsigned) blocks of `values` (N x 16 uint8, pixel i = row i // 4, column i % 4): the block's max / min as
    endpoints, refined (_bc4_refine) where they leave a squared error over REFINE_ERROR (RMS half a step: the rest gain
    nothing visible, and most of a smooth map's blocks are there); e0 > e1 (the 8-value mode) unless the block is
    flat. Deterministic."""
    import numpy as np
    out = np.empty((len(values), 8), dtype=np.uint8)
    for start in range(0, len(values), 16384):
        v = values[start:start + 16384].astype(np.float32)
        best0, best1 = v.max(1).astype(np.int32), v.min(1).astype(np.int32)
        best, pos = _bc4_error(v, best0, best1)
        todo = np.flatnonzero(best > REFINE_ERROR)
        if len(todo):
            sub = [a[todo] for a in (best0, best1, best, pos)]
            _bc4_refine(v[todo], *sub)
            best0[todo], best1[todo], best[todo], pos[todo] = sub
        flat = best0 == best1
        code = np.where(pos == 0, 0, np.where(pos == 7, 1, pos + 1)).astype(np.uint64)
        code[flat] = 0
        bits = np.bitwise_or.reduce(code << (np.arange(16, dtype=np.uint64) * np.uint64(3)), axis=1)
        block = out[start:start + len(v)]
        block[:, 0], block[:, 1] = best0, best1
        for k in range(6):
            block[:, 2 + k] = (bits >> np.uint64(8 * k)) & np.uint64(0xFF)
    return out.tobytes()


def _blocks16(plane: Any) -> Any:
    """An H x W uint8 plane as (blocks, 16), blocks row-major, the edges repeated to whole blocks."""
    import numpy as np
    h, w = plane.shape
    padded = np.pad(plane, ((0, (-h) % 4), (0, (-w) % 4)), mode='edge')
    return padded.reshape(padded.shape[0] // 4, 4, padded.shape[1] // 4, 4).transpose(0, 2, 1, 3).reshape(-1, 16)


def bc5_level(xy: Any) -> bytes:
    """One BC5 mip level of an H x W x 2 uint8 array (R, G): per block R's BC4 block, then G's."""
    import numpy as np
    r = np.frombuffer(_bc4_blocks(_blocks16(xy[..., 0])), np.uint8).reshape(-1, 8)
    g = np.frombuffer(_bc4_blocks(_blocks16(xy[..., 1])), np.uint8).reshape(-1, 8)
    return np.hstack((r, g)).tobytes()


def _half_float(v: Any) -> Any:
    """texfile._half's 2x2 box (odd sizes: the last row / column repeated), in float."""
    import numpy as np
    height, width = v.shape[:2]
    y = np.arange(max(1, height // 2)) * 2
    x = np.arange(max(1, width // 2)) * 2
    y1, x1 = np.minimum(y + 1, height - 1), np.minimum(x + 1, width - 1)
    return (v[y[:, None], x] + v[y1[:, None], x] + v[y[:, None], x1] + v[y1[:, None], x1]) * 0.25


def _unit(n: Any) -> Any:
    import numpy as np
    length = np.sqrt((n * n).sum(-1, keepdims=True))
    flat = np.zeros_like(n)
    flat[..., 2] = 1.0
    return np.where(length > 1e-6, n / np.maximum(length, 1e-6), flat)


def normal_vectors(image: texfile.Image) -> Any:
    """An RGB(A)8 tangent-space normal map (R = X, G = Y, B = Z, 128 = 0) as H x W x 3 unit float32 vectors (a
    zero-length texel: straight up)."""
    import numpy as np
    px = np.frombuffer(image.rgba, dtype=np.uint8).reshape(image.height, image.width, 4)
    return _unit(px[..., :3].astype(np.float32) * (2.0 / 255.0) - 1.0)


def _xy8(n: Any) -> Any:
    import numpy as np
    return np.clip(np.rint(n[..., :2] * 127.5 + 127.5), 0, 255).astype(np.uint8)


def bc5_normal_dds(image: texfile.Image) -> bytes:
    """A BC5U DDS of a tangent-space normal map (R = X, G = Y; B and alpha dropped: the shader rebuilds Z), the stock
    layout (see above), its whole mip chain: each level the 2x2 box of the level above's unit vectors (texfile._half's
    footprint), renormalised, so a mip's normals stay unit and its X / Y are not shortened towards flat."""
    n = normal_vectors(image)
    levels = []
    while True:
        levels.append(bc5_level(_xy8(n)))
        if n.shape[0] == 1 and n.shape[1] == 1:
            break
        n = _unit(_half_float(n))
    top = max(1, (image.width + 3) // 4) * max(1, (image.height + 3) // 4) * 16
    return texfile._header(image.width, image.height, len(levels), BC5_FOURCC, 0, (0, 0, 0, 0), top, 1) + b''.join(levels)


def bc5_normal_file(path: str) -> bytes:
    """A PNG / JPEG normal map file as bc5_normal_dds (Pillow decodes it)."""
    from PIL import Image
    with Image.open(path) as source:
        rgba = source.convert('RGBA')
        return bc5_normal_dds(texfile.Image(rgba.width, rgba.height, bytearray(rgba.tobytes())))


def green_down_score(rgb: Any) -> float:
    """Which way a tangent-space normal map's green points, measured: the correlation of dX/d(row) with dY/d(column)
    (R = X, G = Y). A height field's normals are its gradient, whose curl is zero: with +G the texture's down (DirectX,
    the stock vehicles' maps and the binormal our meshes carry: +v) the two are equal, with +G up (OpenGL) opposite.
    > 0: DirectX; < 0: OpenGL; near 0: no relief to tell by (stock vehicle maps +0.4 .. +0.9)."""
    import numpy as np
    x = rgb[..., 0].astype(np.float32)
    y = rgb[..., 1].astype(np.float32)
    a = (x[2:, 1:-1] - x[:-2, 1:-1]).ravel()
    b = (y[1:-1, 2:] - y[1:-1, :-2]).ravel()
    if a.std() == 0 or b.std() == 0:
        return 0.0
    return float(np.corrcoef(a, b)[0, 1])


def directx_normals(rgb: Any, green: str, label: str) -> Any:
    """An RGB normal map (H x W x 3 uint8) in DirectX green (the game's), from a source whose convention `green` the
    caller declares ('down': DirectX, as it is; 'up': OpenGL, G inverted). The declaration is checked against the
    measurement (green_down_score): a clear disagreement is an error, not a guess."""
    import numpy as np
    if green not in ('down', 'up'):
        raise texfile.TextureError(f'{label}: normal map green {green!r} is neither "down" nor "up"')
    score = green_down_score(rgb)
    if score * (1 if green == 'down' else -1) < -0.05:
        raise texfile.TextureError(f'{label}: declared green {green}, measured {score:+.3f} (the other way)')
    out = np.array(rgb[..., :3], dtype=np.uint8, copy=True)
    if green == 'up':
        out[..., 1] = 255 - out[..., 1]
    return out


def decode_bc4(data: bytes, width: int, height: int) -> Any:
    """A BC4U level (as the D3D decoder: 8-value mode when e0 > e1, else 6 values plus 0 and 255) as H x W float32
    in 0..255."""
    import numpy as np
    bw, bh = max(1, (width + 3) // 4), max(1, (height + 3) // 4)
    raw = np.frombuffer(data, np.uint8, bw * bh * 8).reshape(-1, 8)
    e0, e1 = raw[:, 0].astype(np.float32), raw[:, 1].astype(np.float32)
    bits = np.zeros(len(raw), np.uint64)
    for k in range(6):
        bits |= raw[:, 2 + k].astype(np.uint64) << np.uint64(8 * k)
    code = ((bits[:, None] >> (np.arange(16, dtype=np.uint64) * np.uint64(3))) & np.uint64(7)).astype(np.int32)
    eight = (e0 > e1)[:, None]
    i = code.astype(np.float32)
    val8 = np.where(code == 0, e0[:, None], np.where(code == 1, e1[:, None],
                                                    ((8 - i) * e0[:, None] + (i - 1) * e1[:, None]) / 7.0))
    val6 = np.where(code == 0, e0[:, None], np.where(code == 1, e1[:, None],
                    np.where(code == 6, 0.0, np.where(code == 7, 255.0,
                                                      ((6 - i) * e0[:, None] + (i - 1) * e1[:, None]) / 5.0))))
    val = np.where(eight, val8, val6).reshape(bh, bw, 4, 4).transpose(0, 2, 1, 3).reshape(bh * 4, bw * 4)
    return val[:height, :width]


def decode_bc5(data: bytes, width: int, height: int) -> Any:
    """A BC5U level as H x W x 2 float32 (R, G) in 0..255."""
    import numpy as np
    bw, bh = max(1, (width + 3) // 4), max(1, (height + 3) // 4)
    raw = np.frombuffer(data, np.uint8, bw * bh * 16).reshape(-1, 16)
    r = decode_bc4(raw[:, :8].tobytes(), width, height)
    g = decode_bc4(raw[:, 8:].tobytes(), width, height)
    return np.stack((r, g), -1)


def decode_dxt1(data: bytes, width: int, height: int, four_only: bool = False) -> Any:
    """A DXT1 level as H x W x 3 float32 in 0..255 (the 4-colour mode as D3D; 3-colour mode: index 3 black;
    `four_only`: every block in the 4-colour mode, as a DXT5 block's colour half is read)."""
    import numpy as np
    bw, bh = max(1, (width + 3) // 4), max(1, (height + 3) // 4)
    raw = np.frombuffer(data, np.dtype([('c0', '<u2'), ('c1', '<u2'), ('i', '<u4')]), bw * bh)

    def rgb(c: Any) -> Any:
        c = c.astype(np.int32)
        return np.stack(((c >> 11) * 255.0 / 31, ((c >> 5) & 63) * 255.0 / 63, (c & 31) * 255.0 / 31), -1)
    a, b = rgb(raw['c0']), rgb(raw['c1'])
    four = (raw['c0'] > raw['c1'])[:, None] | four_only
    pal = np.stack((a, b, np.where(four, (2 * a + b) / 3, (a + b) / 2), np.where(four, (a + 2 * b) / 3, 0.0)), 1)
    idx = ((raw['i'][:, None].astype(np.int64) >> (np.arange(16) * 2)) & 3)
    px = pal[np.arange(len(raw))[:, None], idx]
    return px.reshape(bh, bw, 4, 4, 3).transpose(0, 2, 1, 3, 4).reshape(bh * 4, bw * 4, 3)[:height, :width]


def texture_dds(path: str) -> bytes:
    """A cockpit colour map file as a DDS: a .dds as it is (validated), a PNG / JPEG as BC7_UNORM."""
    data = Path(path).read_bytes()
    key = hashlib.sha256(data).hexdigest()
    cached = _dds_cache.get(key)
    if cached is not None:
        return cached
    if data[:4] == texfile.DDS_MAGIC:
        texfile.texture_pair(data)
        encoded = data
    elif data[:8] == b'\x89PNG\r\n\x1a\n':
        # The authored cockpit PNGs are non-interlaced RGB/RGBA8. Pillow's C
        # decoder avoids the Python unfilter loop; other PNG forms keep the
        # reference decoder (notably its exact high-byte rule for 16-bit PNGs).
        if len(data) >= 29 and data[12:16] == b'IHDR' and data[24] == 8 and data[25] in (2, 6) and data[28] == 0:
            from PIL import Image
            with Image.open(BytesIO(data)) as source:
                image = texfile.Image(source.width, source.height, bytearray(source.convert('RGBA').tobytes()))
        else:
            image = texfile.decode_png(data)
        encoded = bc7_dds(image)
    elif data[:2] == b'\xff\xd8':
        encoded = bc7_dds(texfile.decode_jpeg(data))
    else:
        raise texfile.TextureError(f'{path}: neither PNG nor JPEG')
    return _dds_cache.put(key, encoded)


def compress_texture(data: bytes) -> bytes:
    key = hashlib.sha256(data).hexdigest()
    cached = _packed_cache.get(key)
    if cached is not None:
        return cached
    return _packed_cache.put(key, cmpl_compress(data))
