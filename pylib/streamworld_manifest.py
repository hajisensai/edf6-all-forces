"""Portable ground profiles paired with a single streaming pool.

World metres, a fixed original footprint and immutable edge heights. The
optional interior is used for converted large terrains, and for coarse
background prediction on intact maps. The native interior always wins.
"""
from __future__ import annotations

from array import array
import math
import re
import struct
import sys

HEADER = struct.Struct('<4s5I5d6I2Q')
TRAILER = struct.Struct('<4sIQ')
CHECKSUM = struct.Struct('<Q')
VERSION = 1
MAX_VALUES = 48 * 1024 * 1024
MAX_EDGE = 131073
MAX_CORE = 16385


def fnv(data: bytes) -> int:
    value = 0xcbf29ce484222325
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & 0xffff_ffff_ffff_ffff
    return value


def _name(name: str) -> int:
    if not re.fullmatch(r'[a-zA-Z0-9_-]{1,127}', name):
        raise ValueError(f'invalid map name {name!r}')
    return fnv(name.upper().encode('ascii'))


def _validate(kind, streamed_core, bounds, sizes):
    if kind not in (1, 2, 3, 4, 5) or streamed_core not in (0, 1) or (kind == 5 and streamed_core):
        raise ValueError('invalid terrain mode')
    x0, z0, x1, z1, sea = bounds
    if not all(math.isfinite(x) and abs(x) <= 1e7 for x in bounds) or x0 >= x1 or z0 >= z1:
        raise ValueError('invalid original ground extent')
    if any(n > MAX_EDGE or n < (0 if kind == 5 else 2) for n in sizes[:4]):
        raise ValueError('invalid shore or edge samples')
    cols, rows = sizes[4:]
    if ((cols == 0) != (rows == 0) or min(cols, rows) < 0 or min(cols, rows) == 1 or
            max(cols, rows) > MAX_CORE or (streamed_core and not cols)):
        raise ValueError('invalid interior dimensions')
    count = sum(sizes[:4]) + cols * rows
    if count > MAX_VALUES:
        raise ValueError('ground data exceeds the runtime budget')
    return count


def pack(name: str, profile, *, props_hash: int = 0) -> bytes:
    """Encode the samples in the same order as streamworld_manifest.h."""
    mode = int(profile.kind)
    full = int(profile.streamed_core)
    limits = tuple(float(getattr(profile, key)) for key in ('x0', 'z0', 'x1', 'z1', 'sea'))
    edges = [getattr(profile, key) for key in ('west', 'east', 'south', 'north')]
    sizes = tuple(map(len, edges)) + (int(profile.cols), int(profile.rows))
    expected = _validate(mode, full, limits, sizes)
    if mode == 5 and props_hash:
        raise ValueError('an underground space cannot use the exterior prop pool')
    mask = getattr(profile, 'mask', None)
    mask_size = 0 if mask is None else len(mask)
    if mask_size and (full or mode == 5 or mask_size != sizes[-1] * sizes[-2]):
        raise ValueError('invalid native footprint')
    urban = bool(getattr(profile, 'urban', False))
    if urban and mode != 4:
        raise ValueError('urban coastline flag requires a coast')
    header = HEADER.pack(b'AFGR', VERSION, mode, int(profile.seed), full | int(urban) << 1, mask_size, *limits, *sizes,
                         _name(name), props_hash)
    body = bytearray(header)
    for values in (*edges, profile.core):
        # The installer provides either a flat Python sequence or a numpy
        # grid. Enforce a single layout for both and reject NaN/Inf on disk.
        if values is None:
            continue
        if hasattr(values, 'ravel'):
            import numpy as np
            floats = np.asarray(values, dtype='<f4').ravel(order='C')
            if not np.isfinite(floats).all() or (floats.size and np.abs(floats).max() > 1e6):
                raise ValueError('invalid height')
            body.extend(floats.tobytes())
        else:
            floats = array('f', values)
            if not all(math.isfinite(v) and abs(v) <= 1e6 for v in floats):
                raise ValueError('invalid height')
            if sys.byteorder != 'little':
                floats.byteswap()
            body.extend(floats.tobytes())
    if len(body) != HEADER.size + expected * 4:
        raise ValueError('interior dimension mismatch')
    if mask_size:
        raw = bytes(mask)
        if len(raw) != mask_size or raw.count(0) + raw.count(1) != mask_size:
            raise ValueError('non-binary footprint')
        body.extend(raw)
    body.extend(CHECKSUM.pack(fnv(body)))
    return bytes(body)


def inspect(name: str, data: bytes) -> dict:
    if len(data) < HEADER.size + 8:
        raise ValueError('truncated terrain manifest')
    magic, version, kind, seed, mode, mask_size, *rest = HEADER.unpack_from(data)
    limits, sizes = rest[:5], rest[5:11]
    if magic != b'AFGR' or version != VERSION or rest[-2] != _name(name):
        raise ValueError('terrain manifest header mismatch')
    if mode > 3 or (mode & 2 and kind != 4):
        raise ValueError('invalid terrain flags')
    urban = bool(mode & 2)
    mode &= 1
    count = _validate(kind, mode, limits, sizes)
    if mask_size and (mode or kind == 5 or mask_size != sizes[-1] * sizes[-2]):
        raise ValueError('inconsistent native footprint')
    if len(data) != HEADER.size + 4 * count + mask_size + 8 or fnv(memoryview(data)[:-8]) != CHECKSUM.unpack_from(data, -8)[0]:
        raise ValueError('terrain checksum or payload mismatch')
    if kind == 5 and rest[-1]:
        raise ValueError('unexpected underground prop pool')
    return dict(kind=kind, seed=seed, streamed_core=bool(mode), urban=urban, bounds=tuple(limits),
                cols=sizes[-2], rows=sizes[-1], mask_size=mask_size, props_hash=rest[-1])


def bind_pool(pool: bytes, manifest: bytes) -> bytes:
    """Bind exact profile to legacy pool. A missing sidecar must fail closed."""
    import streamworld as sw

    if pool[:4] != b'EDSW' or len(pool) < 40 or pool[38:40] != b'\0\0':
        raise ValueError('requires a streaming block pool')
    if len(pool) != 40 + struct.unpack_from('<I', pool, 8)[0] * 112:
        raise ValueError('mismatched block pool length')
    if len(manifest) < HEADER.size + 8 or manifest[:4] != b'AFGR' or struct.unpack_from('<I', manifest, 8)[0] == 5:
        raise ValueError('requires an outdoor terrain manifest')
    # Slot names, parking, geometry and count form one contract. A large
    # plain by itself is not a reason to load the Steel Tide-only resources.
    expected = sw.STEEL_POOL if HEADER.unpack_from(manifest)[-2] == _name(sw.STEEL_MAP) else sw.POOL
    if pool != sw.pack_stream(sw.default_stream(expected)):
        raise ValueError(f'map profile requires the canonical {expected}-slot pool')
    return pool + TRAILER.pack(b'AFEX', VERSION, CHECKSUM.unpack_from(manifest, -8)[0])
