"""Real building footprints (OSM, PLATEAU) as plain polygons in a site's plane (docs/notes/streamworld-buildings.md).

The input is downloaded data: untrusted. It is only parsed (JSON / numbers), every value is range-checked, anything
that does not fit is dropped and counted, nothing in it is ever executed or followed.

    Footprint                         one building: outer ring (CCW) + holes (CW), east / north metres in the site
                                      frame (pylib/geoproj.py, the same frame as tools/worldmap_hires.py), heights
    from_overpass(doc, lat0, lon0)    an Overpass `out geom` JSON (ways and multipolygon relations tagged building)
    from_mesh(key, v, tris, ...)      one building's triangles (a PLATEAU b3dm batch: east, north, up): the footprint
                                      is the outline of its downward faces (the LOD1 / LOD2 solid's ground surface)
    clean_ring(ring), simplify(ring, tol), area(ring), point_in_ring(p, ring)
    Stats                             what was kept and why the rest was dropped
"""
from __future__ import annotations

import math
from collections import Counter
from dataclasses import dataclass, field

import numpy as np

import detmath
import geoproj

MIN_AREA = 12.0          # m2: smaller outlines (sheds, kiosks, mapping noise) are not buildings worth a model
MAX_AREA = 40000.0       # m2: a 200 x 200 m footprint is a mapping error or a whole block, not one building
MAX_HEIGHT = 400.0       # m
MIN_HEIGHT = 2.0         # m
MAX_VERTS = 400          # a ring with more vertices after simplification is dropped (counted)
SIMPLIFY_M = 0.25        # m: Douglas-Peucker tolerance of every ring
STOREY_M = 3.0           # m per OSM building:levels when no height is tagged
SKIP_BUILDING = frozenset({'no', 'roof', 'carport', 'ruins', 'construction', 'collapsed', 'destroyed', 'demolished',
                           'canopy', 'shelter'})
PITCHED = {'gabled': 'gabled', 'hipped': 'hipped', 'pyramidal': 'hipped', 'half-hipped': 'hipped', 'mansard': 'hipped',
           'gambrel': 'gabled', 'saltbox': 'gabled'}


@dataclass
class Footprint:
    key: str                         # the source's id ('osm:w123', 'osm:r45', 'plateau:<id>')
    outer: np.ndarray                # (n, 2) east, north; CCW seen from above; not closed (first != last)
    holes: list[np.ndarray] = field(default_factory=list)   # (k, 2) each, CW
    height: float = 9.0              # m, ground to the top of the walls (the eaves of a pitched roof)
    roof: str = 'flat'               # 'flat' | 'gabled' | 'hipped'
    roof_height: float = 0.0         # m above `height` (pitched roofs)
    levels: int | None = None        # storeys above ground, when the source says
    kind: str = 'other'              # 'house' | 'apartments' | 'commercial' | 'industrial' | 'religious' | 'other'
    ground: float | None = None      # the source's own ground height (PLATEAU: ellipsoidal metres), when it has one
    source: str = ''                 # 'osm' | 'plateau'


@dataclass
class Stats:
    kept: int = 0
    dropped: Counter = field(default_factory=Counter)
    height_from: Counter = field(default_factory=Counter)

    def line(self) -> str:
        d = ', '.join(f'{k} {v}' for k, v in sorted(self.dropped.items())) or 'none'
        h = ', '.join(f'{k} {v}' for k, v in sorted(self.height_from.items()))
        return f'kept {self.kept}; dropped: {d}; height from: {h}'


# ------------------------------------------------------------------------------------------------ ring maths
def _lengths(v: np.ndarray) -> np.ndarray:
    return np.sqrt((v * v).sum(-1))


def area(ring: np.ndarray) -> float:
    """Signed area (CCW positive) of a closed ring given without its repeated last point."""
    x, y = ring[:, 0], ring[:, 1]
    return 0.5 * float((x * np.roll(y, -1) - np.roll(x, -1) * y).sum())


def _dp(pts: np.ndarray, tol: float) -> list[int]:
    """Douglas-Peucker on an open polyline: kept indices (first and last always)."""
    keep = [0, len(pts) - 1]
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        if b <= a + 1:
            continue
        p, q = pts[a], pts[b]
        d = q - p
        ln = detmath.length(d[0], d[1])
        seg = pts[a + 1:b] - p
        if ln < 1e-9:
            dist = _lengths(seg)
        else:
            dist = np.abs(seg[:, 0] * d[1] - seg[:, 1] * d[0]) / ln
        k = int(np.argmax(dist))
        if dist[k] > tol:
            m = a + 1 + k
            keep.append(m)
            stack += [(a, m), (m, b)]
    return sorted(set(keep))


def simplify(ring: np.ndarray, tol: float = SIMPLIFY_M) -> np.ndarray:
    """A closed ring simplified to `tol` metres (split at the vertex farthest from the first, each half by DP)."""
    n = len(ring)
    if n <= 4:
        return ring
    far = int(np.argmax(_lengths(ring - ring[0])))
    a = np.vstack([ring[:far + 1]])
    b = np.vstack([ring[far:], ring[:1]])
    ia = _dp(a, tol)
    ib = _dp(b, tol)
    out = [a[i] for i in ia] + [b[i] for i in ib[1:-1]]
    return np.array(out, dtype=np.float64)


def clean_ring(ring: np.ndarray) -> np.ndarray:
    """Closing point, repeated points (< 2 cm) and collinear points (< 2 cm off the line) removed."""
    r = np.asarray(ring, dtype=np.float64).reshape(-1, 2)
    if len(r) > 1 and detmath.norm(r[0] - r[-1]) < 0.02:
        r = r[:-1]
    changed = True
    while changed and len(r) >= 3:
        changed = False
        nxt = np.roll(r, -1, 0)
        keep = _lengths(nxt - r) >= 0.02
        if not keep.all():
            r = r[keep]
            changed = True
            continue
        prv, nxt = np.roll(r, 1, 0), np.roll(r, -1, 0)
        d = nxt - prv
        ln = np.maximum(_lengths(d), 1e-9)
        off = np.abs((r - prv)[:, 0] * d[:, 1] - (r - prv)[:, 1] * d[:, 0]) / ln
        k = int(np.argmin(off))
        if off[k] < 0.02:
            r = np.delete(r, k, 0)
            changed = True
    return r


def point_in_ring(p: np.ndarray, ring: np.ndarray) -> bool:
    x, y = float(p[0]), float(p[1])
    inside = False
    n = len(ring)
    for i in range(n):
        x1, y1 = ring[i]
        x2, y2 = ring[(i + 1) % n]
        if (y1 > y) != (y2 > y) and x < x1 + (y - y1) * (x2 - x1) / (y2 - y1):
            inside = not inside
    return inside


def _segments_cross(a, b, c, d) -> bool:  # noqa: ANN001
    def orient(p, q, r):  # noqa: ANN001, ANN202
        return (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
    o1, o2, o3, o4 = orient(a, b, c), orient(a, b, d), orient(c, d, a), orient(c, d, b)
    return o1 * o2 < 0 and o3 * o4 < 0


def first_crossing(a: np.ndarray, b: np.ndarray, block: int = 1 << 20) -> tuple[int, int] | None:
    """The first two (i, then j > i) of the edges a[i] -> b[i] that cross, as _segments_cross; whole numbers under 2^29."""
    a, b = np.asarray(a, np.int64).reshape(-1, 2), np.asarray(b, np.int64).reshape(-1, 2)
    if len(a) and max(int(np.abs(a).max()), int(np.abs(b).max())) >= 1 << 29:
        raise ValueError('an outline too far out')

    def side(p, q, r):  # noqa: ANN001, ANN202
        return np.sign((q[..., 0] - p[..., 0]) * (r[..., 1] - p[..., 1]) - (q[..., 1] - p[..., 1]) * (r[..., 0] - p[..., 0]))
    rows = max(1, block // max(1, len(a)))
    for i in range(0, len(a), rows):
        p, q, c, d = a[i:i + rows, None], b[i:i + rows, None], a[None, i:], b[None, i:]
        hit = (side(p, q, c) * side(p, q, d) < 0) & (side(c, d, p) * side(c, d, q) < 0)
        hit &= np.arange(hit.shape[1]) > np.arange(len(hit))[:, None]
        if hit.any():
            n = int(hit.argmax()) if hit.any(1)[0] else int(np.flatnonzero(hit.any(1))[0]) * hit.shape[1] + int(hit[hit.any(1)][0].argmax())
            return i + n // hit.shape[1], i + n % hit.shape[1]
    return None


def self_intersects(ring: np.ndarray) -> bool:
    n = len(ring)
    for i in range(n):
        a, b = ring[i], ring[(i + 1) % n]
        for j in range(i + 2, n):
            if i == 0 and j == n - 1:
                continue
            if _segments_cross(a, b, ring[j], ring[(j + 1) % n]):
                return True
    return False


def normalise(fp: Footprint, stats: Stats) -> Footprint | None:
    """The footprint cleaned, simplified and oriented (outer CCW, holes CW), or None (counted in stats) when it is no
    building worth a model or not a simple polygon."""
    outer = clean_ring(fp.outer)
    if len(outer) < 3:
        stats.dropped['degenerate'] += 1
        return None
    outer = clean_ring(simplify(outer))
    if len(outer) < 3:
        stats.dropped['degenerate'] += 1
        return None
    if area(outer) < 0:
        outer = outer[::-1].copy()
    a = area(outer)
    if a < MIN_AREA:
        stats.dropped['small'] += 1
        return None
    if a > MAX_AREA:
        stats.dropped['huge'] += 1
        return None
    holes = []
    for h in fp.holes:
        h = clean_ring(simplify(clean_ring(h)))
        if len(h) < 3 or abs(area(h)) < 1.0 or not point_in_ring(h.mean(0), outer):
            continue
        holes.append(h[::-1].copy() if area(h) > 0 else h)
    if len(outer) + sum(len(h) for h in holes) > MAX_VERTS:
        stats.dropped['too_many_vertices'] += 1
        return None
    if self_intersects(outer) or any(self_intersects(h) for h in holes):
        stats.dropped['self_intersecting'] += 1
        return None
    if not (MIN_HEIGHT <= fp.height <= MAX_HEIGHT) or not math.isfinite(fp.height):
        stats.dropped['height'] += 1
        return None
    fp.outer, fp.holes = outer, holes
    stats.kept += 1
    return fp


# ------------------------------------------------------------------------------------------------ OSM
def _num(s: object) -> float | None:
    if s is None:
        return None
    t = str(s).strip().lower().replace(',', '.')
    for unit in ('meters', 'metres', 'meter', 'metre', 'm'):
        if t.endswith(unit):
            t = t[:-len(unit)].strip()
            break
    try:
        v = float(t.split(';')[0])
    except ValueError:
        return None
    return v if math.isfinite(v) else None


def osm_kind(tags: dict) -> str:
    b = str(tags.get('building', 'yes')).lower()
    if b in ('house', 'detached', 'semidetached_house', 'terrace', 'bungalow', 'residential', 'farm', 'cabin', 'hut'):
        return 'house' if b != 'residential' else 'apartments'
    if b in ('apartments', 'dormitory', 'hotel'):
        return 'apartments'
    if b in ('commercial', 'office', 'retail', 'supermarket', 'public', 'civic', 'government', 'hospital', 'school',
             'university', 'college', 'train_station', 'transportation', 'kindergarten'):
        return 'commercial'
    if b in ('industrial', 'warehouse', 'factory', 'manufacture', 'garage', 'garages', 'hangar', 'shed', 'storage_tank'):
        return 'industrial'
    if b in ('church', 'cathedral', 'chapel', 'mosque', 'synagogue', 'temple', 'shrine', 'religious', 'monastery'):
        return 'religious'
    return 'other'


def osm_height(tags: dict, stats: Stats) -> tuple[float, str, float, int | None]:
    """(wall height, roof shape, roof height, levels) from the tags. `height` is the top of the roof in OSM."""
    shape = PITCHED.get(str(tags.get('roof:shape', '')).lower(), 'flat')
    levels = _num(tags.get('building:levels'))
    lv = int(levels) if levels is not None and 0 < levels < 200 else None
    rh = _num(tags.get('roof:height'))
    rl = _num(tags.get('roof:levels'))
    h = _num(tags.get('height'))
    if h is not None and 0 < h < MAX_HEIGHT:
        stats.height_from['height'] += 1
        roof_h = rh if rh is not None and 0 <= rh < h else (min(h * 0.3, 4.0) if shape != 'flat' else 0.0)
        return h - roof_h, shape, roof_h, lv
    if lv is not None:
        stats.height_from['levels'] += 1
        roof_h = rh if rh is not None and 0 <= rh < 30 else ((rl or 1.0) * STOREY_M * 0.8 if shape != 'flat' else 0.0)
        return lv * STOREY_M, shape, roof_h, lv
    stats.height_from['default'] += 1
    kind = osm_kind(tags)
    walls = {'house': 2, 'industrial': 2}.get(kind, 3) * STOREY_M
    return walls, shape, (STOREY_M * 0.8 if shape != 'flat' else 0.0), None


def _rings_from_members(members: list[dict]) -> tuple[list[np.ndarray], list[np.ndarray]]:
    """Outer and inner rings of a multipolygon: member ways (lat / lon lists) joined end to end."""
    out: dict[str, list[list[tuple[float, float]]]] = {'outer': [], 'inner': []}
    for m in members:
        if m.get('type') != 'way' or not isinstance(m.get('geometry'), list):
            continue
        role = 'inner' if m.get('role') == 'inner' else 'outer'
        pts = [(float(g['lat']), float(g['lon'])) for g in m['geometry'] if isinstance(g, dict) and 'lat' in g]
        if len(pts) >= 2:
            out[role].append(pts)
    res: dict[str, list[list[tuple[float, float]]]] = {'outer': [], 'inner': []}
    for role, parts in out.items():
        parts = [list(p) for p in parts]
        while parts:
            ring = parts.pop(0)
            grown = True
            while ring[0] != ring[-1] and grown:
                grown = False
                for k, p in enumerate(parts):
                    if p[0] == ring[-1]:
                        ring += p[1:]
                    elif p[-1] == ring[-1]:
                        ring += p[::-1][1:]
                    elif p[-1] == ring[0]:
                        ring = p[:-1] + ring
                    elif p[0] == ring[0]:
                        ring = p[::-1][:-1] + ring
                    else:
                        continue
                    parts.pop(k)
                    grown = True
                    break
            if ring[0] == ring[-1] and len(ring) >= 4:
                res[role].append(ring)
    return res['outer'], res['inner']


def from_overpass(doc: dict, lat0: float, lon0: float, stats: Stats | None = None) -> list[Footprint]:
    """Footprints of an Overpass `out geom` answer (ways and relations tagged building). Untrusted: every field is
    type-checked, a malformed element is dropped and counted."""
    stats = stats if stats is not None else Stats()
    out: list[Footprint] = []
    elements = doc.get('elements') if isinstance(doc, dict) else None
    if not isinstance(elements, list):
        raise ValueError('not an Overpass answer')

    def to_site(ring: list[tuple[float, float]]) -> np.ndarray:
        la = np.array([p[0] for p in ring], np.float64)
        lo = np.array([p[1] for p in ring], np.float64)
        e, n = geoproj.geo_to_site(la, lo, lat0, lon0)
        return np.c_[e, n]

    for el in elements:
        if not isinstance(el, dict):
            stats.dropped['malformed'] += 1
            continue
        tags = el.get('tags') if isinstance(el.get('tags'), dict) else {}
        if 'building' not in tags:
            continue
        if str(tags['building']).lower() in SKIP_BUILDING or _num(tags.get('min_height')) or _num(tags.get('building:min_level')):
            stats.dropped['not_a_building'] += 1
            continue
        try:
            if el.get('type') == 'way':
                g = el.get('geometry')
                pts = [(float(p['lat']), float(p['lon'])) for p in g] if isinstance(g, list) else []
                if len(pts) < 4 or pts[0] != pts[-1]:
                    stats.dropped['open_way'] += 1
                    continue
                outers, inners = [pts], []
            elif el.get('type') == 'relation':
                outers, inners = _rings_from_members(el.get('members') if isinstance(el.get('members'), list) else [])
                if not outers:
                    stats.dropped['open_relation'] += 1
                    continue
            else:
                continue
        except (KeyError, TypeError, ValueError):
            stats.dropped['malformed'] += 1
            continue
        h, shape, rh, lv = osm_height(tags, stats)
        kind = osm_kind(tags)
        site_inners = [to_site(r) for r in inners]
        for k, o in enumerate(outers):
            ring = to_site(o)
            holes = [h_ for h_ in site_inners if point_in_ring(h_.mean(0), ring)]
            key = f'osm:{str(el.get("type", "?"))[0]}{int(el.get("id", 0))}' + (f'.{k}' if len(outers) > 1 else '')
            fp = normalise(Footprint(key, ring, holes, h, shape, rh, lv, kind, None, 'osm'), stats)
            if fp is not None:
                out.append(fp)
    return out


# ------------------------------------------------------------------------------------------------ meshes (PLATEAU)
def _loops(edges: list[tuple[int, int]]) -> list[list[int]]:
    """Directed boundary edges chained into closed loops (vertex index lists)."""
    nxt: dict[int, list[int]] = {}
    for a, b in edges:
        nxt.setdefault(a, []).append(b)
    loops = []
    while nxt:
        start = next(iter(nxt))
        loop = [start]
        cur = start
        while True:
            outs = nxt.get(cur)
            if not outs:
                break
            b = outs.pop()
            if not outs:
                del nxt[cur]
            if b == start:
                loops.append(loop)
                break
            loop.append(b)
            cur = b
            if len(loop) > 100000:
                break
    return loops


def from_mesh(key: str, v: np.ndarray, tris: np.ndarray, measured: float | None, levels: int | None,
              stats: Stats | None = None) -> Footprint | None:
    """A footprint from one building's closed mesh (v: (n, 3) east, north, up; tris: (m, 3)). The outline is the boundary
    of the downward-facing triangles (the ground surface of the LOD1 / LOD2 solid); the wall height is `measured` (the
    source's 計測高さ) when given, else the mesh's height; a roof is pitched when much of the upward area slopes."""
    stats = stats if stats is not None else Stats()
    v = np.asarray(v, np.float64)
    t = np.asarray(tris, np.int64).reshape(-1, 3)
    if len(t) == 0 or not np.isfinite(v).all():
        stats.dropped['malformed'] += 1
        return None
    q = np.round(v * 100).astype(np.int64)                       # weld to 1 cm
    uq, inv = np.unique(q, axis=0, return_inverse=True)
    inv = inv.reshape(-1)
    tt = inv[t]
    p = uq.astype(np.float64) / 100.0
    a, b, c = p[tt[:, 0]], p[tt[:, 1]], p[tt[:, 2]]
    nrm = np.cross(b - a, c - a)
    ln = np.linalg.norm(nrm, axis=1)
    ok = ln > 1e-6
    nz = np.zeros(len(tt))
    nz[ok] = nrm[ok, 2] / ln[ok]
    down = tt[ok & (nz < -0.7)]
    ground = float(p[:, 2].min())
    top = float(p[:, 2].max())
    if not len(down):
        stats.dropped['no_ground_surface'] += 1
        return None
    ed = np.concatenate([down[:, [0, 1]], down[:, [1, 2]], down[:, [2, 0]]])
    nv = len(p)
    code = np.unique(ed[:, 0] * nv + ed[:, 1])
    rev = (code % nv) * nv + code // nv
    bnd = code[~np.isin(rev, code)]
    boundary = list(zip((bnd // nv).tolist(), (bnd % nv).tolist()))
    loops = [lp for lp in _loops(boundary) if len(lp) >= 3]
    if not loops:
        stats.dropped['no_outline'] += 1
        return None
    rings = [p[lp][:, :2] for lp in loops]
    # the downward faces seen from above run clockwise: the outer ring is the one of largest |area|
    rings.sort(key=lambda r: -abs(area(r)))
    outer = rings[0]
    # a courtyard's boundary runs against the outer ring; a ring running with it is another block's own underside (an
    # overhang, a second shell stacked in the same solid), under the same roof
    way = area(outer) > 0
    holes = [r for r in rings[1:] if (area(r) > 0) != way and point_in_ring(r.mean(0), outer)]
    up = ok & (nz > 0.2)
    up_area = ln[up] / 2
    sloped = float(up_area[nz[up] < 0.97].sum()) / max(float(up_area.sum()), 1e-9)
    mesh_h = top - ground
    if measured is not None and math.isfinite(measured) and 0 < measured < MAX_HEIGHT:
        stats.height_from['measured'] += 1
        total = float(measured)
    else:
        stats.height_from['mesh'] += 1
        total = mesh_h
    roof, roof_h = 'flat', 0.0
    if sloped > 0.5 and mesh_h > 3.0:
        flat_top = float(np.percentile(p[np.unique(tt[up])][:, 2], 10)) - ground if up.any() else mesh_h
        roof_h = float(np.clip(mesh_h - flat_top, 0.5, 8.0))
        roof = 'gabled'
    fp = Footprint(key, outer, holes, max(total - roof_h, MIN_HEIGHT), roof, roof_h, levels, 'other', ground, 'plateau')
    return normalise(fp, stats)
