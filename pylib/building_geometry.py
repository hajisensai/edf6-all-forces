"""A map.mapo's name pool, and a building part's points where its descriptor puts them."""
from __future__ import annotations

import numpy as np


def _pool_string(mo, offset):
    end = min(len(mo.raw), mo.pool_off + 2 * mo.pool_n)
    if offset < mo.pool_off or offset % 2:
        return ''
    for at in range(offset, end - 1, 2):
        if mo.raw[at:at + 2] == b'\0\0':
            try:
                return mo.raw[offset:at].decode('utf-16-le')
            except UnicodeDecodeError:
                return ''
    return ''


def placed(points, pos, rotation):
    q = np.asarray(rotation, dtype=np.float64)
    norm = np.linalg.norm(q)
    if not np.isfinite(norm) or norm < 1e-5 or not np.isfinite(pos).all():
        raise ValueError('invalid MAPO part transform')
    x, y, z, w = q / norm
    rot = np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                    [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                    [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])
    return points @ rot.T + pos
