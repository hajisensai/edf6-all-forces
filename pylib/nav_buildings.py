"""Placed MOSB collision for the destructible obstruction layer of the navigation mesh.

MAPB places one structure, MAPO supplies its intact parts, and MAD supplies their
collision bodies. A navigation obstruction belongs to the MAPB record, never to a
model name: two copies of the same house disappear independently.
"""
from __future__ import annotations

import collections
from collections.abc import Iterator
from dataclasses import dataclass
from functools import cache
import struct

import numpy as np

import bigmap
import building_geometry
import map_underlay


@dataclass
class Building:
    record: int
    base_y: float
    height: float                       # top above the placement, in metres
    lo: np.ndarray                      # world-space bounds of the structural collision
    hi: np.ndarray
    hulls: tuple[np.ndarray, ...]       # world XZ, CCW, no closing duplicate, largest first
    _pieces: tuple[np.ndarray, ...]     # model-space collision, shared among placements
    _rotation: np.ndarray
    _position: np.ndarray

    @property
    def hull(self) -> np.ndarray | None:
        return self.hulls[0] if self.hulls else None

    @property
    def triangles(self) -> np.ndarray:
        """World XYZ triangles (N,3,3), materialized only for consumers needing full geometry."""
        return (np.concatenate(self._pieces) @ self._rotation.T + self._position).astype(np.float32)


def _footprints(tri: np.ndarray) -> tuple[np.ndarray, ...]:
    """Clip steep collision to the walker band. Keep disconnected piers separate under a bridge."""
    import shapely
    from import_navmesh import components

    # Do not turn the walkable top of a basement plinth or a suspended roof into a roadblock.
    foot, head = .5, 2.
    y = tri[:, :, 1]
    tri = tri[(y.min(axis=1) < head) & (y.max(axis=1) > foot)]
    if not len(tri):
        return ()
    normal = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    tri = tri[normal[:, 0]**2 + normal[:, 2]**2 > normal[:, 1]**2]
    if not len(tri):
        return ()
    # The projected polygon of each clipped triangle is the hull of its surviving edge endpoints.
    a = tri.reshape(-1, 3)
    b = tri[:, [1, 2, 0]].reshape(-1, 3)
    use = (np.minimum(a[:, 1], b[:, 1]) <= head) & (np.maximum(a[:, 1], b[:, 1]) >= foot)
    idx = np.flatnonzero(use) // 3
    a, b = a[use], b[use]
    d = b - a
    def cut(p: np.ndarray) -> np.ndarray:
        t = np.divide(np.clip(p[:, 1], foot, head) - p[:, 1], d[:, 1],
                      out=np.zeros(len(p)), where=d[:, 1] != 0)
        return p[:, [0, 2]] + t[:, None] * d[:, [0, 2]]
    xz = np.stack((cut(a), cut(b)), axis=1).reshape(-1, 2)
    owner = np.repeat(idx, 2)
    pieces = shapely.convex_hull(shapely.multipoints(xz, indices=owner))
    # Mesh faces can have separate vertices at a seam. Join across rounding error only.
    left, right = shapely.STRtree(pieces).query(pieces, predicate='dwithin', distance=.03)
    count, label = components(len(pieces), left, right)
    accepted = []
    for i in range(count):
        poly = shapely.MultiPoint(xz[label[owner] == i]).convex_hull
        if poly.area < .25:
            continue
        poly = shapely.orient_polygons(poly.simplify(.04))
        accepted.append((poly.area, np.asarray(poly.exterior.coords)[:-1]))
    return tuple(h for _, h in sorted(accepted, key=lambda p: -p[0]))


def extract(mac: bytes, mad: bytes) -> list[Building]:
    """Return destructible structures in MAPB order; an empty hulls tuple means no ground obstruction."""
    return list(_placed(mac, mad, static=False))


def static_triangles(mac: bytes, mad: bytes) -> list[np.ndarray]:
    """Permanent type-3 MOSB collision not already placed directly by map_triangles.

    Include horizontal faces and below-origin floors. The underground corridors have
    their walkable floor on type-2 descriptors inside the composite.
    """
    return [b.triangles for b in _placed(mac, mad, static=True)]


def _placed(mac: bytes, mad: bytes, *, static: bool) -> Iterator[Building]:
    archive = bigmap.Marc.parse(mac)
    mb = bigmap.MapB(archive.get('map.mapb'))
    types = (3,) if static else (1, 11)
    records = [i for i in range(mb.rec_n)
               if mb.def_type(k := mb.def_index(i)) in types and mb.def_name(k).lower().endswith('.mosb')
               and not struct.unpack_from('<i', mb.raw, mb.rec_off + i * bigmap.REC + map_underlay.FAR_ONLY)[0]]
    if not records:
        return
    mo = bigmap.MapO(archive.get('map.mapo'))
    if mo.ent_n != mb.rec_n:
        raise ValueError('MAPO and MAPB placement counts differ')
    shapes = map_underlay.Shapes(bigmap.Marc.parse(mad).get('collision.hkt'))
    bodies = collections.defaultdict(list)
    for i, (name, item, *_rest) in enumerate(shapes.bodies):
        if item and map_underlay.TAG not in name:
            bodies[name.split('.', 1)[0].lower()].append(i)

    @cache
    def mesh(stem: str):
        pieces = [shapes.body(i)[0] for i in bodies.get(stem, ())]
        return np.concatenate(pieces) if pieces else None

    @cache
    def descriptor(at: int):
        if not 0 <= at <= len(mo.raw) - 0x3c:
            raise ValueError('MAPO structure descriptor outside the file')
        # Modes 2/3 are attachments (windows, air conditioners, rails), not the enclosing shell.
        if not static and mo.raw[at] not in (0, 1):
            return None
        collision, quat, pos = struct.unpack_from('<3i', mo.raw, at + 4)
        name = collision or struct.unpack_from('<i', mo.raw, at + 0x20)[0]
        if not name:
            return None
        stem = building_geometry._pool_string(mo, at + name).rsplit('.', 1)[0].lower()
        if not stem:
            raise ValueError('invalid MAPO collision name')
        if stem not in bodies:
            return None  # mesh without a collision body
        if not 0 <= at + quat <= len(mo.raw) - 16 or not 0 <= at + pos <= len(mo.raw) - 12:
            raise ValueError('MAPO structure transform outside the file')
        return (stem, struct.unpack_from('<3f', mo.raw, at + pos) if pos else (0., 0., 0.),
                struct.unpack_from('<4f', mo.raw, at + quat) if quat else (0., 0., 0., 1.))

    @cache
    def piece(key: tuple):
        stem, pos, quat = key
        raw = mesh(stem)
        if raw is None or not len(raw):
            return None
        tri = building_geometry.placed(raw, pos, quat).astype(np.float32)
        if not np.isfinite(tri).all():
            raise ValueError(f'non-finite MOSB collision: {stem}')
        return tri, tri.min(axis=(0, 1)), tri.max(axis=(0, 1))

    @cache
    def profile(key: tuple):
        return _footprints(piece(key)[0])

    for record in records:
        if static and mb.def_name(mb.def_index(record)).rsplit('.', 1)[0].lower() in bodies:
            continue
        entry = mo.ent_off + record * bigmap.ENT
        rel, count = struct.unpack_from('<ii', mo.raw, entry + 4)
        if not count:
            continue
        first = entry + rel
        if not rel or not 0 < count <= 4096 or not 0 <= first <= len(mo.raw) - count * 4:
            raise ValueError(f'MAPO record {record}: invalid part list')
        position = np.asarray(mb.pos(record))
        angles = struct.unpack_from('<3f', mb.raw, mb.rec_off + record * bigmap.REC + 0x10)
        if not np.isfinite(position).all() or not np.isfinite(angles).all():
            raise ValueError(f'MAPB record {record}: non-finite placement')
        rot = map_underlay._rotation(angles)
        upright = angles[0] == angles[2] == 0.
        xz = position[[0, 2]]
        yaw = rot[::2, ::2]
        pieces, hulls = [], []
        low, high = np.full(3, np.inf), np.full(3, -np.inf)
        for slot in range(first, first + count * 4, 4):
            offset, = struct.unpack_from('<i', mo.raw, slot)
            key = descriptor(slot + offset) if offset else None
            if not key or (data := piece(key)) is None:
                continue
            tri, lo, hi = data
            pieces.append(tri)
            low = np.minimum(low, lo)
            high = np.maximum(high, hi)
            if static:
                continue
            if upright:
                if lo[1] < 2. and hi[1] > .5:
                    hulls.extend(h @ yaw.T + xz for h in profile(key))
            else:
                hulls.extend(h + xz for h in _footprints(tri @ rot.T))
        if not pieces:
            continue
        centre = rot @ ((low + high) * .5)
        extent = np.abs(rot) @ ((high - low) * .5)
        height = float(centre[1] + extent[1])
        if not static and height <= 0:
            continue
        hulls.sort(key=lambda p: -float(np.sum(p[:, 0] * np.roll(p[:, 1], -1) - p[:, 1] * np.roll(p[:, 0], -1))))
        yield Building(record, float(position[1]), height, centre + position - extent, centre + position + extent,
                       tuple(hulls), tuple(pieces), rot, position)
