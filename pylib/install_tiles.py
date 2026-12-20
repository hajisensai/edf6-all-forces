"""Rust collision mesh tiling for the Windows installer."""
import ctypes
import functools
import sys
from pathlib import Path

import numpy as np


@functools.lru_cache(maxsize=1)
def kernel():
    root = Path(sys._MEIPASS) if hasattr(sys, '_MEIPASS') else Path(__file__).resolve().parents[1] / 'build' / 'pylib'
    path = root / 'edf_tiles.dll'
    if not path.is_file():
        return None
    fn = ctypes.CDLL(str(path)).edf_tiles_v1
    ptr = ctypes.c_void_p
    fn.argtypes = [ctypes.c_size_t, ptr, ptr, ptr, ctypes.c_bool, ptr, ptr, ptr, ptr]
    fn.restype = ctypes.c_ssize_t
    return fn


def tiles(tris, vals, quads):
    n = len(tris)
    fn = kernel()
    if (fn is None or not n or tris.shape != (n, 3, 3) or tris.dtype != np.float64
            or vals.shape != (n,) or vals.dtype != np.uint16):
        return None
    points = np.require(np.round(tris, 6), requirements=['C', 'A'])
    centers = np.require(tris.mean(1), requirements=['C', 'A'])
    vals = np.require(vals, requirements=['C', 'A'])
    if not np.isfinite(points).all() or not np.isfinite(centers).all():
        return None
    verts = np.empty((3*n, 3), dtype=np.float64)
    prims = np.empty((n, 4), dtype=np.int64)
    values = np.empty(n, dtype=np.uint16)
    sizes = np.empty((n, 2), dtype=np.uintp)
    count = fn(n, points.ctypes.data, centers.ctypes.data, vals.ctypes.data, quads,
               verts.ctypes.data, prims.ctypes.data, values.ctypes.data, sizes.ctypes.data)
    if not 0 <= count <= n:
        raise RuntimeError('Rust collision tiling failed')
    out = []
    i = j = 0
    for nv, np_ in sizes[:count].tolist():
        out.append((verts[i:i+nv], prims[j:j+np_], values[j:j+np_]))
        i += nv
        j += np_
    return out
