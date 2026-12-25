"""map.mapo's +0x58 table: the debris pieces' support points, per `_hk.hkt` body (docs/re/building-collapse-re.md §碎块点集).

The table (header +0x58 offset, +0x5C count) has one 0xC-byte item per `<model>_hk.hkt`: {+0 name, +4 child count,
+8 children}, offsets relative to the field's item. A child (0x14 bytes) is one body of that hkt: {+0 the body's name
after '|', +4 point count, +8 the points (relative to child +8), +0xC float, +0x10 float}; a point is 4 half floats
(x, y, z, 0) in the body's frame.

What the game does with it (EDF.dll, read from the code, 2026-12-14):
- 0x18C5E0 (the map resource load) hashes the items by name and the children by name and, for each body of a loaded
  hkt whose name matches, stores the child's address at +0x70 of that body's 0x78-byte entry (0 when none matches).
- 0x1317E0 (MapObject_CrashModel's debris entry, one per `_hk` bone bound to a body by 0x186B70 / 0x186A80) reads that
  pointer (body entry +0x70): with a child, its points (0x137EB0: half4 -> float4) go to the debris entry's point list
  (+0x20) and the two floats to +0x80 / +0xD0; without one, the same thing is computed from the body's Havok shape:
  the hull's six extreme vertices (least x, y, z, then greatest x, y, z; the first vertex wins a tie) and both floats
  0.5 x the length of the hull's box diagonal (0x1C36990 = 0.5).
So the table is a precomputed cache; a pack without it gets the same values at the break. Stock children all have 6
points and two equal floats (NW_DANTI01: 3537 of 3537); the stock exporter's points are the box corner pushed out by
the shape's convex radius along each axis (its sixth point does not follow that pattern; the runtime only uses them as a
point set).
"""
from __future__ import annotations

import struct

import numpy as np

import detmath

HDR_INTS = 24
HDR_BYTES = HDR_INTS * 4
TABLE = 22                      # header int index of the table (+0x58 offset, +0x5C count)
POOL = 18                       # header ints 18 / 19: the string pool (offset, UTF-16 units)
ITEM, CHILD, REC = 0xC, 0x14, 8


def support_points(hull: np.ndarray, radius: float = 0.0) -> tuple[np.ndarray, float]:
    """(6 x 3 points, the float) the game computes for a body without a table entry (0x1317E0): the hull vertices'
    extremes in -x, -y, -z, +x, +y, +z (first wins a tie), each pushed out by the convex `radius` along its axis, and
    half the diagonal of their box."""
    hull = np.asarray(hull, np.float64).reshape(-1, 3)
    if not len(hull):
        raise ValueError('an empty hull')
    pts = []
    for sign in (-1.0, 1.0):
        for axis in range(3):
            k = int(np.argmin(hull[:, axis]) if sign < 0 else np.argmax(hull[:, axis]))
            p = hull[k].copy()
            p[axis] += sign * radius
            pts.append(p)
    pts = np.array(pts)
    half_diag = 0.5 * detmath.norm(pts.max(0) - pts.min(0))
    return pts, half_diag


def child_bytes(points: np.ndarray, value: float) -> tuple[bytes, bytes]:
    """(the points as half4 records, the child's two trailing floats)."""
    pts = np.asarray(points, np.float64).reshape(-1, 3)
    if np.abs(pts).max(initial=0.0) > 65504.0:
        raise ValueError('a point out of half range')
    rec = np.zeros((len(pts), 4), np.float16)
    rec[:, :3] = pts
    return rec.tobytes(), struct.pack('<2f', value, value)


def write(entries: list[tuple[str, list[tuple[str, int, bytes, bytes]]]], header: list[int] | None = None) -> bytes:
    """A map.mapo holding only the table: entries [(hkt name, [(body name, point count, points, trailing 8 bytes)])];
    `header`: the 24 header ints to start from ('MAPO' and the version kept, every other table emptied)."""
    hdr = list(header) if header is not None else list(struct.unpack('<2i', b'MAPO\0\0\0\0')) + [0] * (HDR_INTS - 2)
    for i in range(2, HDR_INTS):
        hdr[i] = 0
    n = len(entries)
    items_at = HDR_BYTES
    kids_at = items_at + n * ITEM
    nkids = sum(len(k) for _, k in entries)
    blobs_at = kids_at + nkids * CHILD
    pool_at = blobs_at + sum(c[1] * REC for _, k in entries for c in k)
    pool = bytearray()
    at: dict[str, int] = {}
    for s in sorted({s for name, k in entries for s in [name, *[c[0] for c in k]]}):
        at[s] = pool_at + len(pool)
        pool += s.encode('utf-16le') + b'\0\0'
    out = bytearray(pool_at) + pool
    kid = kids_at
    blob = blobs_at
    for i, (name, kids) in enumerate(entries):
        e = items_at + i * ITEM
        struct.pack_into('<3i', out, e, at[name] - e, len(kids), kid - e)
        for cname, cnt, data, tail in kids:
            if len(data) != cnt * REC or len(tail) != CHILD - 0xC:
                raise ValueError(f'{cname}: {len(data)} bytes for {cnt} points, a {len(tail)}-byte tail')
            struct.pack_into('<3i', out, kid, at[cname] - kid, cnt, blob - (kid + 8))
            out[kid + 0xC:kid + CHILD] = tail
            out[blob:blob + len(data)] = data
            kid += CHILD
            blob += len(data)
    if n:
        hdr[TABLE], hdr[TABLE + 1] = items_at, n
    hdr[POOL], hdr[POOL + 1] = (pool_at, len(pool) // 2) if pool else (0, 0)
    struct.pack_into(f'<{HDR_INTS}i', out, 0, *hdr)
    return bytes(out)


def read(mapo: bytes) -> list[tuple[str, list[tuple[str, np.ndarray, tuple[float, float]]]]]:
    """The table: [(hkt name, [(body name, points n x 3, (float, float))])]."""
    if mapo[:4] != b'MAPO':
        raise ValueError('not a mapo')
    off, n = struct.unpack_from('<ii', mapo, TABLE * 4)

    def wstr(p: int) -> str:
        end = p
        while mapo[end:end + 2] != b'\0\0':
            end += 2
        return mapo[p:end].decode('utf-16le')
    out = []
    for i in range(n):
        e = off + i * ITEM
        no, cn, so = struct.unpack_from('<3i', mapo, e)
        kids = []
        for k in range(cn):
            c = e + so + k * CHILD
            cno, cnt, bo = struct.unpack_from('<3i', mapo, c)
            pts = np.frombuffer(mapo, np.float16, cnt * 4, c + 8 + bo).reshape(cnt, 4)[:, :3].astype(np.float64)
            kids.append((wstr(c + cno), pts, struct.unpack_from('<2f', mapo, c + 0xC)))
        out.append((wstr(e + no), kids))
    return out
