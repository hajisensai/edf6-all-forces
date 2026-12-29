"""Map projections for the hi-res world data (docs/notes/streamworld-data.md): numpy only, no pyproj.

The game-side grid of a site is a LOCAL TRANSVERSE MERCATOR on WGS84 with scale 1.0 on the central meridian, centred on
(lat0, lon0): east / north in metres from that point. Over the +-50 km a site spans the scale error is
x^2 / (2 R^2) = 1.2e-5 at 50 km (0.3 m over 25 km) and the grid convergence under 0.4 deg: metres on the grid are metres
on the ground, which is what the game world needs (1 unit = 1 m). Sentinel-2 scenes are in UTM (the same maths with
k0 = 0.9996 and false easting 500000), the DEMs in plain longitude / latitude.

The series are Kruger's (n^6): millimetres inside a UTM zone. tests/worldmap_hires_test.py checks them against known
UTM coordinates.
"""
from __future__ import annotations

import math

import numpy as np

A = 6378137.0
F = 1 / 298.257223563
N = F / (2 - F)
_A_ = A / (1 + N) * (1 + N * N / 4 + N ** 4 / 64 + N ** 6 / 256)
_ALPHA = (N / 2 - 2 * N ** 2 / 3 + 5 * N ** 3 / 16 + 41 * N ** 4 / 180 - 127 * N ** 5 / 288 + 7891 * N ** 6 / 37800,
          13 * N ** 2 / 48 - 3 * N ** 3 / 5 + 557 * N ** 4 / 1440 + 281 * N ** 5 / 630 - 1983433 * N ** 6 / 1935360,
          61 * N ** 3 / 240 - 103 * N ** 4 / 140 + 15061 * N ** 5 / 26880 + 167603 * N ** 6 / 181440,
          49561 * N ** 4 / 161280 - 179 * N ** 5 / 168 + 6601661 * N ** 6 / 7257600,
          34729 * N ** 5 / 80640 - 3418889 * N ** 6 / 1995840,
          212378941 * N ** 6 / 319334400)
_BETA = (N / 2 - 2 * N ** 2 / 3 + 37 * N ** 3 / 96 - N ** 4 / 360 - 81 * N ** 5 / 512 + 96199 * N ** 6 / 604800,
         N ** 2 / 48 + N ** 3 / 15 - 437 * N ** 4 / 1440 + 46 * N ** 5 / 105 - 1118711 * N ** 6 / 3870720,
         17 * N ** 3 / 480 - 37 * N ** 4 / 840 - 209 * N ** 5 / 4480 + 5569 * N ** 6 / 90720,
         4397 * N ** 4 / 161280 - 11 * N ** 5 / 504 - 830251 * N ** 6 / 7257600,
         4583 * N ** 5 / 161280 - 108847 * N ** 6 / 3991680,
         20648693 * N ** 6 / 638668800)
_E = math.sqrt(F * (2 - F))


def _wrap(d):
    return (d + 180.0) % 360.0 - 180.0


def tm_forward(lat, lon, lat0: float, lon0: float, k0: float = 1.0, fe: float = 0.0, fn: float = 0.0):
    """(east, north) in metres of (lat, lon) degrees (arrays or scalars) in the TM projection centred on lon0, with
    the origin of northing at lat0."""
    phi, lam = np.radians(lat), np.radians(_wrap(np.asarray(lon, dtype=np.float64) - lon0))
    t = np.sinh(np.arctanh(np.sin(phi)) - _E * np.arctanh(_E * np.sin(phi)))
    xi_ = np.arctan2(t, np.cos(lam))
    eta_ = np.arctanh(np.sin(lam) / np.sqrt(1 + t * t))
    xi, eta = xi_.copy(), eta_.copy()
    for j, a in enumerate(_ALPHA, 1):
        xi = xi + a * np.sin(2 * j * xi_) * np.cosh(2 * j * eta_)
        eta = eta + a * np.cos(2 * j * xi_) * np.sinh(2 * j * eta_)
    return fe + k0 * _A_ * eta, fn + k0 * _A_ * (xi - _xi0(lat0))


def _xi0(lat0: float) -> float:
    if lat0 == 0.0:
        return 0.0
    phi = math.radians(lat0)
    t = math.sinh(math.atanh(math.sin(phi)) - _E * math.atanh(_E * math.sin(phi)))
    xi = math.atan2(t, 1.0)
    return xi + sum(a * math.sin(2 * j * math.atan2(t, 1.0)) for j, a in enumerate(_ALPHA, 1))


def tm_inverse(east, north, lat0: float, lon0: float, k0: float = 1.0, fe: float = 0.0, fn: float = 0.0):
    """(lat, lon) in degrees of a TM (east, north); the inverse of tm_forward."""
    xi = (np.asarray(north, dtype=np.float64) - fn) / (k0 * _A_) + _xi0(lat0)
    eta = (np.asarray(east, dtype=np.float64) - fe) / (k0 * _A_)
    xi_, eta_ = xi.copy(), eta.copy()
    for j, b in enumerate(_BETA, 1):
        xi_ = xi_ - b * np.sin(2 * j * xi) * np.cosh(2 * j * eta)
        eta_ = eta_ - b * np.cos(2 * j * xi) * np.sinh(2 * j * eta)
    chi = np.arcsin(np.sin(xi_) / np.cosh(eta_))
    phi = chi.copy()
    for _ in range(6):     # the conformal latitude back to the geodetic one
        s = np.sin(phi)
        phi = np.arcsin(np.tanh(np.arctanh(np.sin(chi)) + _E * np.arctanh(_E * s)))
    lam = np.arctan2(np.sinh(eta_), np.cos(xi_))
    return np.degrees(phi), _wrap(np.degrees(lam) + lon0)


def utm_zone(lon: float) -> int:
    return int((_wrap(lon) + 180.0) // 6) + 1


def utm_forward(lat, lon, zone: int, south: bool):
    """UTM (east, north) of lat / lon in the given zone."""
    return tm_forward(lat, lon, 0.0, zone * 6.0 - 183.0, 0.9996, 500000.0, 10000000.0 if south else 0.0)


def site_to_geo(east, north, lat0: float, lon0: float):
    return tm_inverse(east, north, lat0, lon0)


def geo_to_site(lat, lon, lat0: float, lon0: float):
    return tm_forward(lat, lon, lat0, lon0)
