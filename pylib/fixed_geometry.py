"""Fixed-order vector and matrix operations for serialized model geometry.

The selected BLAS kernel can change low bits even after conversion to float32 near zero.
Keep the order of products and additions stable across machines.
"""
from __future__ import annotations

import numpy as np


def mul(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    """a @ b for a 2-D `b` (a: a row vector, rows, or a matrix), summed in index order (module doc: not BLAS)."""
    a, b = np.asarray(a, dtype=np.float64), np.asarray(b, dtype=np.float64)
    out = a[..., 0, None] * b[0]
    for k in range(1, b.shape[0]):
        out = out + a[..., k, None] * b[k]
    return out


def dot(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    """sum of a[..., k] * b[..., k] over the last axis, in index order."""
    a, b = np.asarray(a, dtype=np.float64), np.asarray(b, dtype=np.float64)
    out = a[..., 0] * b[..., 0]
    for k in range(1, a.shape[-1]):
        out = out + a[..., k] * b[..., k]
    return out


def norm(a: np.ndarray) -> np.ndarray:
    """Length over the last axis (a float for one vector)."""
    n = np.sqrt(dot(a, a))
    return float(n) if n.ndim == 0 else n


def rows_by(p: np.ndarray, m: np.ndarray) -> np.ndarray:
    """p[n] @ m[n] for every n (p: (n, k), m: (n, k, j)), in index order."""
    out = p[:, 0, None] * m[:, 0, :]
    for k in range(1, m.shape[1]):
        out = out + p[:, k, None] * m[:, k, :]
    return out


def det3(m: np.ndarray) -> float:
    m = [[float(x) for x in r] for r in m]
    return (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
            + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]))


def inv3(m: np.ndarray) -> np.ndarray:
    """The inverse of a 3x3 matrix by its adjugate."""
    a = [[float(x) for x in r] for r in m]
    adj = [[a[(j + 1) % 3][(i + 1) % 3] * a[(j + 2) % 3][(i + 2) % 3] - a[(j + 1) % 3][(i + 2) % 3] * a[(j + 2) % 3][(i + 1) % 3]
            for j in range(3)] for i in range(3)]
    d = det3(a)
    if d == 0.0:
        raise ValueError('a singular 3x3 matrix')
    return np.array(adj, dtype=np.float64) / d
