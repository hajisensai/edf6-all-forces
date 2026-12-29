"""Arithmetic with the same bits on every machine (docs/notes/streamworld-buildings.md "每台机器同一份字节").

What the installer generates out of the shipped building data is part of the room's fingerprint, so two players' runs must
give the same bytes. IEEE 754 fixes + - * / and the square root to the last bit; the C runtime's sin / cos / hypot (another
ucrtbase.dll, another code path with FMA) and BLAS (np.dot, `@`, np.linalg.norm of a vector: a kernel per CPU) it does not.
The generator uses these instead of those.

    length(x, y[, z])    dot(a, b)    norm(v)    turn(deg) -> (cos, sin)    shoelace(ring)
"""
from __future__ import annotations

import math

import numpy as np

RAD = math.pi / 180.0


def length(x: float, y: float, z: float = 0.0) -> float:
    x, y, z = float(x), float(y), float(z)
    return math.sqrt(x * x + y * y + z * z)


def dot(a: np.ndarray, b: np.ndarray) -> float:
    total = 0.0
    for x, y in zip(np.asarray(a, np.float64).ravel().tolist(), np.asarray(b, np.float64).ravel().tolist()):
        total += x * y
    return total


def norm(v: np.ndarray) -> float:
    return math.sqrt(dot(v, v))


def _series(x: float, first: float, k: int) -> float:
    """The Taylor series of sin (first = x, k = 1) or cos (first = 1, k = 0), |x| <= pi / 4."""
    total = term = first
    for n in range(1, 11):
        term = term * -(x * x) / ((2 * n + k - 1) * (2 * n + k))
        total += term
    return total


def turn(deg: float) -> tuple[float, float]:
    """(cos, sin) of an angle in degrees, exact at the quarter turns."""
    d = math.fmod(float(deg), 360.0)                  # exact in every runtime
    q = math.floor(d / 90.0 + 0.5)
    x = (d - 90.0 * q) * RAD
    c, s = _series(x, 1.0, 0), _series(x, x, 1)
    return ((c, s), (-s, c), (-c, -s), (s, -c))[q % 4]


def shoelace(ring: np.ndarray) -> float:
    """A ring's signed area (counter-clockwise positive)."""
    p = np.asarray(ring, np.float64)
    x, y = p[:, 0], p[:, 1]
    return 0.5 * float((x * np.roll(y, -1) - np.roll(x, -1) * y).sum())
