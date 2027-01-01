"""Compare the two offline base228all passes against the installed warehouse geometry.

Run with the capture/door.log from drive.py and --stock for VoxelBuildings=0.
A one-metre edge is not a player capsule. This checks for new obstructions
outside the container envelopes, not visual correctness of remaining debris.
"""
from __future__ import annotations

import argparse
from collections import Counter
from pathlib import Path
import re

import _paths_autopilot  # noqa: F401
import bigmap
import map_underlay
import numpy as np
import nav_buildings
import nav_geometry
import rootcpk


def fixed_hits(mac: bytes, mad: bytes, edges: set) -> tuple[dict, list]:
    """Intersect each remaining aisle edge with the placed static bodies at chest height."""
    shapes = map_underlay.Shapes(bigmap.Marc.parse(mad).get('collision.hkt'))
    placements = map_underlay.MapLookup.from_mac(mac).placements
    remaining = set(edges)
    counts = Counter()
    for k, (name, *_) in enumerate(shapes.bodies):
        model = name.partition('.')[0].lower()
        for pos, rot in placements.get(model, []):
            if not remaining:
                return dict(counts), []
            triangles = shapes.body(k)[0] @ map_underlay._rotation(rot).T + np.asarray(pos)
            if not len(triangles):
                continue
            low, high = triangles.min((0, 1)), triangles.max((0, 1))
            if high[0] < 91 or low[0] > 188 or high[2] < 66 or low[2] > 195:
                continue
            y = triangles[:, :, 1]
            for t in triangles[(y.max(1) > 176.2) & (y.min(1) < 176.2)]:
                cross = [(u+(v-u)*((176.2-u[1])/(v[1]-u[1])))[[0, 2]]
                         for u, v in zip(t, t[[1, 2, 0]]) if (u[1] >= 176.2) != (v[1] >= 176.2)]
                if len(cross) != 2:
                    continue
                a, b = cross
                delta = b-a
                for x, z, bit in list(remaining):
                    i = 0 if bit == 1 else 1
                    if not delta[1-i]:
                        continue
                    p = (x, z)
                    f = (p[1-i]-a[1-i])/delta[1-i]
                    if 0 <= f <= 1 and -.02 <= a[i]+f*delta[i]-p[i] <= 1.02:
                        counts[model] += 1
                        remaining.remove((x, z, bit))
    return dict(counts), sorted(remaining)


def audit(text: str, game: str, stock: bool) -> dict:
    if text.count('BUILDTEST aisle complete') != 1:
        raise ValueError('missing or repeated warehouse sweep')
    passes = [{}, {}]
    for stage, row, mask in re.findall(r'BUILDTEST aisle pass=([01]) row=(\d+) edges=(\d+)', text):
        rows = passes[int(stage)]
        if int(row) in rows or len(mask) != 96 or set(mask) - set('0145'):
            raise ValueError('invalid warehouse row')
        rows[int(row)] = mask
    if any(set(rows) != set(range(128)) for rows in passes):
        raise ValueError('incomplete warehouse coverage')
    centers = re.findall(r'BUILDTEST aisle center (\d+) ([-.\d]+) ([-.\d]+) ([-.\d]+)', text)
    geometry = nav_geometry.Maps(game).read('IG_EDFROOM02')
    buildings = {b.record: b for b in nav_buildings.extract(*geometry)
                 if 104 <= b.record <= 117}
    if len(buildings) != 14 or [int(c[0]) for c in centers] != list(range(104, 118))*2:
        raise ValueError('warehouse placement list differs')
    for key, x, y, z in centers:
        if max(abs(float(a)-float(b)) for a, b in zip((x,y,z),buildings[int(key)]._position)) > .01:
            raise ValueError(f'placement {key} does not match the installed map')

    def edges(rows):
        return {(x+91.5, z+66.5, bit) for z, mask in rows.items()
                for x, digit in enumerate(mask) for bit in (1,4) if int(digit) & bit}

    def overlaps(edge, b):
        x, z, bit = edge
        # Intersect the segment, allowing the stock collision skin at the perimeter.
        return (x <= b.hi[0]+.1 and x+(bit==1) >= b.lo[0]-.1 and
                z <= b.hi[2]+.1 and z+(bit==4) >= b.lo[2]-.1)

    before, after = map(edges, passes)
    new, removed = after-before, before-after
    outside = [e for e in new if not any(overlaps(e, b) for b in buildings.values())]
    errors = []
    counts = {}
    for key, b in buildings.items():
        counts[key] = [sum(1 for e in hits if overlaps(e, b)) for hits in (before, after)]
        if not counts[key][0] or (stock and counts[key][1]):
            errors.append(key)
    fixed, unknown = fixed_hits(*geometry, {e for e in before | after
                                           if not any(overlaps(e, b) for b in buildings.values())})
    return dict(passed=not errors and not outside and not unknown and bool(removed), fixed=fixed, unknown=unknown,
                stock=stock, before=len(before),
                after=len(after), new=len(new), cleared=len(removed), outside=sorted(outside),
                counts=counts, suspect=errors)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--game', default=rootcpk.DEFAULT_GAME)
    parser.add_argument('--stock', action='store_true')
    args = parser.parse_args()
    result = audit(args.log.read_text(encoding='utf-8', errors='replace'),args.game, args.stock)
    print(result)
    raise SystemExit(int(not result['passed']))
