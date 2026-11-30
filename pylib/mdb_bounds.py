"""The model-space AABB of an MDB's vertices, shared by the map steps that need a prop's or a building's box
(tools/make_destruct_data.py: hard footprints; tools/make_map_underlay.py: basements).

Every map's RAB carries its own copy of the same stock models, and each step parsed (and CMPL-decompressed) them once per
map: a process now remembers the box of every model it has seen, keyed by the sha256 of the model's content, so the next
map's identical copy costs a hash. Process-wide only (an installer worker handles many maps; nothing is written to disk,
so nothing can go stale): the key is the content itself, the box a pure function of it.
"""
from __future__ import annotations

import hashlib

import numpy as np

import mdb

Box = tuple[tuple[float, float, float], tuple[float, float, float]]

_BOXES: dict[bytes, Box | None] = {}


def compute(data: bytes) -> Box | None:
    """Model-space AABB of an MDB's vertices (rigid meshes moved by their object's bone bind matrix); None when it has
    no position vertices."""
    md = mdb.mdb_read(data)
    world = mdb.bind_world(md)
    lo, hi = np.full(3, np.inf), np.full(3, -np.inf)
    fmts = {1: ('<f4', 4), 4: ('<f4', 3), 7: ('<f2', 4)}
    for ob in md.objects:
        for me in ob.meshes:
            e = next((x for x in me.elems if x.name.lower() == 'position' and x.channel == 0), None)
            if e is None or e.fmt not in fmts or not me.nverts:
                continue
            dt, n = fmts[e.fmt]
            raw = np.frombuffer(me.vdata, np.uint8).reshape(me.nverts, me.vsize)
            p = raw[:, e.offset:e.offset + np.dtype(dt).itemsize * n].copy().view(dt).reshape(me.nverts, n)
            p = p[:, :3].astype(np.float64)
            if not me.flags[1] and 0 <= ob.bone < len(world):
                m = np.asarray(world[ob.bone], dtype=np.float64).reshape(4, 4)
                p = p @ m[:3, :3] + m[3, :3]
            lo = np.minimum(lo, p.min(axis=0))
            hi = np.maximum(hi, p.max(axis=0))
    if not np.isfinite(lo).all():
        return None
    return tuple(float(x) for x in lo), tuple(float(x) for x in hi)   # type: ignore[return-value]


def aabb(data: bytes) -> Box | None:
    """compute(data), once per distinct content in this process."""
    key = b'D' + hashlib.sha256(data).digest()
    if key not in _BOXES:
        _BOXES[key] = compute(data)
    return _BOXES[key]


def aabb_stored(stored: bytes) -> Box | None:
    """compute of the model a RAB member stores (RabFile.stored, raw or CMPL): a model seen before is not even
    decompressed (the key is the stored bytes; the same model stored differently only misses)."""
    key = b'S' + hashlib.sha256(stored).digest()
    if key not in _BOXES:
        _BOXES[key] = aabb(mdb.cmpl_decompress(stored))
    return _BOXES[key]
