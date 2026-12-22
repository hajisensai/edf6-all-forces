"""Everything the land battleship moves, measured from the supplied GLB.

The builder and the native plugin used to carry separate hand-typed positions of the turrets, thrusters and tracks.
Both now read this one measurement: `measure` finds the parts by their connected shells, `header` writes the table the
plugin compiles (native/landship_layout.h, tools/gen_landship_layout.py), and the builder refuses a header that does
not match the model it is packing.

Coordinates are the GLB's own metres: +X port, +Y up, +Z bow.
"""
from __future__ import annotations

import re
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components

import landship_revision

# The stock hull bone's height, which the hull's parts hang from.
BODY_PIVOT = 152.965
HULL_SIZE = (76.6613, 63.9325, 467.7332)

# Texture sheets, by the UV set their material is named after.
MAIN_GUNS, FITTINGS, TWIN_GUNS, MAIN_BELTS, SIDE_BELTS = '1', '2', '3', '4', '5'

YAW_BINS = 180
YAW_STEP = 360. / YAW_BINS
MARGIN = .3   # clear air kept between any part of a barrel and the hull
FLOOR = -12.  # no gun is asked to point lower than this
LINE = .35    # radius kept clear round the line of fire beyond the muzzle


@dataclass
class Gun:
    name: str
    kind: str            # main, twin, ciws
    house: np.ndarray    # triangle indices that turn
    barrels: np.ndarray  # triangle indices that also elevate
    pivot: np.ndarray    # centre of the mount ring at the lowest point of the house
    facing: int          # +1 bow, -1 stern
    trunnion: np.ndarray = None  # (0, up, forward) from the pivot
    bores: list = field(default_factory=list)  # (across, forward of the trunnion), one per barrel
    lo: np.ndarray = None  # lowest free elevation in each yaw bin, degrees
    ring: tuple = (0., 0.)  # plan radius and height of the fixed mount under the house
    hi: float = 0.
    radius: float = 0.  # thickest part of a barrel ahead of its breech
    arc: tuple = (0., 0.)  # reachable yaw from rest, degrees. 360 wide when nothing interrupts it.


@dataclass
class Nozzle:
    key: str
    faces: np.ndarray
    trunnion: np.ndarray
    side: int
    row: int       # +1 swings a nozzle that is stowed pointing at the bow, -1 one that points at the stern
    exit: np.ndarray  # centre of the exit ring once swung down
    radius: float


@dataclass
class Bay:
    key: str
    cover: np.ndarray
    hinge: np.ndarray
    side: int


@dataclass
class Belts:
    sheet: str
    faces: np.ndarray
    axis: int      # texture coordinate that runs along the belt
    rate: float    # texture units per metre of ground run
    across: float  # mean X of their centre lines, positive to port


@dataclass
class Layout:
    scene: object
    shift: np.ndarray
    guns: list
    nozzles: list
    bays: list
    belts: list
    owner: np.ndarray    # 0 hull, i + 1 for gun i
    elevates: np.ndarray


class Shells:
    """Connected shells of the whole ship, welded over texture seams."""

    def __init__(self, scene):
        self.scene = scene
        self.sheet = np.array([m.name.rsplit('_UV', 1)[1] for m in scene.materials])[scene.material]
        _, weld = np.unique(np.rint(scene.positions * 500).astype(np.int64), axis=0, return_inverse=True)
        corners = weld.reshape(-1)[scene.triangles]
        size = int(corners.max()) + 1
        graph = coo_matrix((np.ones(corners.size, bool), (corners.ravel(), corners[:, (1, 2, 0)].ravel())), (size, size))
        _, labels = connected_components(graph, directed=False)
        _, self.of = np.unique(labels[corners[:, 0]], return_inverse=True)
        self.count = np.bincount(self.of)
        points = scene.positions[scene.triangles]
        self.lo, self.hi = np.full((len(self.count), 3), np.inf), np.full((len(self.count), 3), -np.inf)
        np.minimum.at(self.lo, self.of, points.min(axis=1))
        np.maximum.at(self.hi, self.of, points.max(axis=1))
        first = np.full(len(self.count), -1)
        first[self.of[::-1]] = np.arange(len(self.of))[::-1]
        self.sheets = self.sheet[first]
        self.centre = (self.lo + self.hi) / 2
        self.size = self.hi - self.lo

    def find(self, sheet, count, expect=None):
        ids = np.flatnonzero((self.sheets == sheet) & (self.count == count))
        if expect is not None and len(ids) != expect:
            raise ValueError(f'UV{sheet}: {len(ids)} shells of {count} triangles, expected {expect}')
        return ids

    def near(self, sheet, centre, reach):
        return np.flatnonzero((self.sheets == sheet) & (np.abs(self.centre - centre) < reach).all(axis=1))

    def faces(self, ids):
        return np.flatnonzero(np.isin(self.of, ids))

    def points(self, ids):
        return self.scene.positions[np.unique(self.scene.triangles[self.faces(ids)])]


def _frame(points, gun):
    """Ship metres to the gun's own frame: pivot at the origin, muzzles along +Z."""
    return (points - gun.pivot) * (gun.facing, 1., gun.facing)


def _guns(shells):
    guns = []

    def add(name, kind, house, barrels, ring):
        house, barrels = np.atleast_1d(house), np.atleast_1d(barrels)
        body = shells.points(house)
        ends = shells.points(barrels)
        pivot = np.array((shells.centre[ring][0], body[:, 1].min(), shells.centre[ring][2]))
        facing = 1 if ends[:, 2].mean() > pivot[2] else -1
        gun = Gun(name, kind, shells.faces(house), shells.faces(barrels), pivot, facing)
        local = _frame(ends, gun)
        tip = local[local[:, 2] > local[:, 2].max() - (.04 if kind != 'ciws' else .2)]
        bore = (tip[:, 1].min() + tip[:, 1].max()) / 2
        rear = local[:, 2].min()
        breech = local[local[:, 2] < rear + .25]
        # The breech turns inside the house about its own half height, so it never sweeps out behind the mantlet.
        gun.trunnion = np.array((0., bore, rear + np.ptp(local[:, 1]) / 2))
        gun.ring = (float(np.hypot(*shells.size[ring][[0, 2]]) / 2 + 1.8) if kind != 'ciws' else 1.8,
                    float(max(shells.hi[ring][1] - pivot[1], .1) + .05))
        if len(breech) < 4 or bore <= 0:
            raise ValueError(f'{name}: no breech or bore')
        reach = local[:, 2].max() - gun.trunnion[2]
        for shell in barrels if kind != 'ciws' else barrels[:1]:
            box = _frame(np.array((shells.lo[shell], shells.hi[shell])), gun)
            gun.bores.append((float(box[:, 0].mean()), float(reach)))
        gun.bores.sort()
        guns.append(gun)

    houses, tubes, rings = (shells.find(MAIN_GUNS, n, k) for n, k in ((616, 3), (157, 9), (48, 3)))
    # Bow, forward superfiring, stern: the order of the mission's part slots.
    for i, house in enumerate(sorted(houses, key=lambda s: -shells.centre[s][2])):
        own = [t for t in tubes if shells.lo[t][2] < shells.hi[house][2] + 1 and shells.hi[t][2] > shells.lo[house][2] - 1
               and abs(shells.centre[t][1] - shells.centre[house][1]) < 1.5]
        ring = min(rings, key=lambda s: np.linalg.norm(shells.centre[s] - shells.centre[house]))
        if len(own) != 3:
            raise ValueError(f'Main turret {i + 1} has {len(own)} barrels')
        add(f'GUN_{i + 1}', 'main', house, own, ring)
    houses, tubes, rings = (shells.find(TWIN_GUNS, n, k) for n, k in ((426, 4), (366, 8), (92, 4)))
    for i, house in enumerate(sorted(houses, key=lambda s: (-shells.centre[s][2] // 10, -shells.centre[s][0]))):
        own = [t for t in tubes if np.linalg.norm(shells.centre[t] - shells.centre[house]) < 12]
        ring = min(rings, key=lambda s: np.linalg.norm(shells.centre[s] - shells.centre[house]))
        if len(own) != 2:
            raise ValueError(f'Twin turret {i + 1} has {len(own)} barrels')
        add(f'TWIN_{i + 1}', 'twin', house, own, ring)
    domes = shells.find(FITTINGS, 438, 6)
    for i, dome in enumerate(sorted(domes, key=lambda s: (-shells.centre[s][2] // 10, -shells.centre[s][0]))):
        centre = shells.centre[dome]
        around = shells.near(FITTINGS, centre, (1.6, 1.6, 3.2))
        away = shells.centre[around] - centre
        facing = 1 if away[np.argmax(np.abs(away[:, 2])), 2] > 0 else -1
        rings = [s for s in around if shells.count[s] in (72, 82) and shells.size[s][0] > 1.8]
        if len(rings) != 2:
            raise ValueError(f'CIWS {i + 1}: no two-part base')
        rear = np.minimum(shells.lo[around][:, 2] * facing, shells.hi[around][:, 2] * facing) - centre[2] * facing
        half = np.abs(away[:, 0]) + shells.size[around][:, 0] / 2
        guns_ = around[(rear > .7) & (half < .4)]
        house = np.setdiff1d(around, [*guns_, *rings])
        big = guns_[np.argsort(-shells.count[guns_], kind='stable')]
        # The long receiver first: it holds the two rotary clusters on one centre line.
        big = np.r_[big[shells.size[big][:, 2] > 1.3], big[shells.size[big][:, 2] <= 1.3]]
        add(f'CIWS_{i + 1}', 'ciws', house, big, rings[0])
    return guns


def _thrusters(shells):
    """Twelve nozzles in four belly bays. The shells that repeat round every nozzle are what turns with it."""
    cans = shells.find(FITTINGS, 1548, 12)
    repeated = None
    for can in cans:
        centre = shells.centre[can]
        frame = np.array((np.sign(centre[0]), 1., np.sign(centre[2])))
        ids = shells.near(FITTINGS, centre, (5., 6.2, 9.))
        here = {}
        for s in ids:
            here.setdefault(int(shells.count[s]), []).append(((shells.centre[s] - centre) * frame, shells.size[s]))
        if repeated is None:
            repeated = [(n, *v) for n, vs in here.items() for v in vs]
        repeated = [(n, at, size) for n, at, size in repeated
                    if any(np.abs(at - a).max() < .12 and np.abs(size - b).max() < .06 for a, b in here.get(n, ()))]
    # The two tall brackets carry the pin up to the housing roof and stay with it.
    moving = [r for r in repeated if not (r[0] == 40 and r[2][1] > 2.)]
    pins = [r for r in moving if r[0] == 32 and np.allclose(r[2], (1.3, .19, .19), atol=.03)]
    if len(repeated) - len(moving) != 2 or len(moving) != 25 or len(pins) != 1:
        raise ValueError(f'Thruster shells changed: {len(repeated)} repeat, {len(moving)} turn, {len(pins)} pins')
    nozzles = []
    for side, bank in ((1, 'L'), (-1, 'R')):
        for row, digit in ((1, '1'), (-1, '2')):
            own = [c for c in cans if np.sign(shells.centre[c][0]) == side and np.sign(shells.centre[c][2]) == row]
            inner = sorted((c for c in own if abs(shells.centre[c][0]) < 20), key=lambda c: abs(shells.centre[c][2]))
            outer = [c for c in own if abs(shells.centre[c][0]) >= 20]
            if len(inner) != 2 or len(outer) != 1:
                raise ValueError(f'Bay {bank}{digit}: unexpected nozzle positions')
            for number, can in zip(('01', '02', '03'), (*inner, *outer)):
                centre = shells.centre[can]
                frame = np.array((side, 1., row))
                ids = []
                for count, at, _ in moving:
                    near = [s for s in shells.near(FITTINGS, centre + at * frame, .13) if shells.count[s] == count]
                    if len(near) != 1:
                        raise ValueError(f'{bank}{digit}_{number}: {len(near)} shells of {count} triangles')
                    ids.append(near[0])
                _, at, _ = pins[0]
                pin = shells.centre[next(s for s in ids if shells.count[s] == 32)]
                rim = max(abs(shells.lo[can][2] - pin[2]), abs(shells.hi[can][2] - pin[2]))
                # Quarter turn about the pin: what pointed along the ship points at the ground.
                exit_ = np.array((centre[0], pin[1] - rim, pin[2] + row * (centre[1] - pin[1])))
                nozzles.append(Nozzle(f'{bank}{digit}_{number}', shells.faces(ids), pin, side, row, exit_,
                                      float(shells.size[can][0] / 2)))
    bays = []
    for plate in shells.find(FITTINGS, 274, 4):
        centre = shells.centre[plate]
        side, row = int(np.sign(centre[0])), 1 if centre[2] > 0 else -1
        ids = [s for s in shells.near(FITTINGS, centre, (6., 1.6, 11.5))
               if shells.hi[s][1] < shells.hi[plate][1] + .9 and shells.count[s] in (274, 78, 34, 8)]
        rods = [s for s in ids if shells.count[s] == 8 and shells.size[s][2] > 12]
        if len(ids) != 8 or len(rods) != 1:
            raise ValueError(f'Thruster cover: {len(ids)} shells, {len(rods)} hinge rods')
        hinge = shells.centre[rods[0]].copy()
        bays.append(Bay(f"{'L' if side > 0 else 'R'}{'1' if row > 0 else '2'}_Cover", shells.faces(ids), hinge, side))
    return nozzles, sorted(bays, key=lambda b: b.key)


def _belts(shells):
    scene, result = shells.scene, []
    for sheet, count, axis in ((MAIN_BELTS, 960, 0), (SIDE_BELTS, 136, 1)):
        ids = shells.find(sheet, count, 8)
        rates = np.zeros(len(ids))
        for n, s in enumerate(ids):
            faces = scene.triangles[shells.of == s]
            p, uv = scene.positions[faces], scene.uvs[faces]
            # The ground run: flat triangles along the lowest edge.
            flat = np.ptp(p[:, :, 1], axis=1) < .02
            level = p[:, :, 1].mean(axis=1)
            down = flat & (level < level[flat].min() + .1)
            z, u = p[down, :, 2].ravel(), uv[down][:, :, axis].ravel()
            if len(z) < 6 or np.ptp(z) < 5:
                raise ValueError(f'UV{sheet}: a belt has no ground run')
            slope, base = np.polyfit(z, u, 1)
            if np.abs(slope * z + base - u).max() > .01:
                raise ValueError(f'UV{sheet}: the belt texture does not run along the belt')
            rates[n] = slope
        for side in (1, -1):
            # Belts on one side roll together, so they have to agree on the texture's direction and scale.
            mine = np.sign(shells.centre[ids][:, 0]) == side
            if mine.sum() != 4 or np.ptp(rates[mine]) > .02 * abs(rates[mine].mean()):
                raise ValueError(f'UV{sheet}: the belts of one side disagree: {np.round(rates, 5)}')
            result.append(Belts(sheet, shells.faces(ids[mine]), axis, float(rates[mine].mean()),
                                float(shells.centre[ids[mine]][:, 0].mean())))
    return result


def sample(points, triangles, spacing):
    """Points on every triangle no further apart than `spacing`, corners included."""
    corners = points[triangles]
    edges = np.linalg.norm(corners - np.roll(corners, 1, axis=1), axis=2).max(axis=1)
    steps = np.maximum(1, np.ceil(edges / spacing)).astype(int)
    out = []
    for n in np.unique(steps):
        i, j = np.meshgrid(np.arange(n + 1), np.arange(n + 1), indexing='ij')
        keep = i + j <= n
        a, b = i[keep] / n, j[keep] / n
        weight = np.stack((1 - a - b, a, b), axis=1)
        group = corners[steps == n]
        for part in range(0, len(group), 20000):
            out.append(np.einsum('kc,tcx->tkx', weight, group[part:part + 20000]).reshape(-1, 3))
    return np.concatenate(out)


def spread(points, count):
    """At most `count` of the points, each the farthest from those before it."""
    if len(points) <= count:
        return points
    chosen = [int(np.argmax(np.linalg.norm(points - points.mean(axis=0), axis=1)))]
    away = np.linalg.norm(points - points[chosen[0]], axis=1)
    while len(chosen) < count:
        chosen.append(int(np.argmax(away)))
        away = np.minimum(away, np.linalg.norm(points - points[chosen[-1]], axis=1))
    return points[chosen]


def thin(points, cell):
    _, first = np.unique(np.floor(points / cell).astype(np.int32), axis=0, return_index=True)
    return points[first]


def swept(points, pivot, step=6.):
    """The volume a house covers over a full turn, as its points repeated round the mount."""
    out = []
    for angle in np.radians(np.arange(0., 360., step)):
        c, s = np.cos(angle), np.sin(angle)
        p = points - pivot
        out.append(np.column_stack((c * p[:, 0] + s * p[:, 2], p[:, 1], c * p[:, 2] - s * p[:, 0])) + pivot)
    return thin(np.concatenate(out), .3)


def profile(points, gun, station=.5):
    """Half width, highest and lowest barrel surface relative to each bore at stations along it."""
    local = _frame(points, gun) - gun.trunnion
    across = np.array([b[0] for b in gun.bores])
    which = np.abs(local[:, None, 0] - across).argmin(axis=1)
    side = np.abs(local[:, 0] - across[which])
    count = int(np.ceil((gun.bores[0][1]) / station)) + 1
    index = np.clip(np.floor(local[:, 2] / station).astype(int), 0, count - 1)
    wide, low, high = np.zeros(count), np.zeros(count), np.zeros(count)
    np.maximum.at(wide, index, side)
    np.minimum.at(low, index, local[:, 1])
    np.maximum.at(high, index, local[:, 1])
    return station, wide, low, high


LIMITS = {'main': 40., 'twin': 60., 'ciws': 75.}


RINGS = (1., 3., 6., 12., 24., 48., 96., 192., 600.)


def _mounted(points, gun):
    """Points of the ring and brackets the house stands on. They belong inside it."""
    local = _frame(points, gun)
    return (np.hypot(local[:, 0], local[:, 2]) < gun.ring[0]) & (local[:, 1] < gun.ring[1])


def bearings_blocked(gun, hull, house):
    """Bearings at which the house would cut into the hull it stands on."""
    turret, near = _frame(house, gun), _frame(hull, gun)
    near = near[np.hypot(near[:, 0], near[:, 2]) < np.hypot(turret[:, 0], turret[:, 2]).max() + .5]
    size, cell = 80, .4

    def cells(x, z):
        i = np.clip(np.floor(x / cell).astype(int) + size // 2, 0, size - 1)
        return i * size + np.clip(np.floor(z / cell).astype(int) + size // 2, 0, size - 1)
    at = cells(near[:, 0], near[:, 2])
    result = np.zeros(YAW_BINS, bool)
    for i in range(YAW_BINS):
        yaw = np.radians(i * YAW_STEP)
        c, s = np.cos(yaw), np.sin(yaw)
        key = cells(turret[:, 0] * c + turret[:, 2] * s, turret[:, 2] * c - turret[:, 0] * s)
        under, roof = np.full(size * size, np.inf), np.full(size * size, -np.inf)
        np.minimum.at(under, key, turret[:, 1])
        np.maximum.at(roof, key, turret[:, 1])
        result[i] = np.any((near[:, 1] > under[at] + .35) & (near[:, 1] < roof[at]))
    return result


def envelope(gun, hull, covers, barrel, house):
    """Lowest free elevation for each bearing, with the barrels and the line of fire clear of the ship.

    Any elevation between it and the upper limit is free as well, so a gun can always climb over what is next to it."""
    station, wide, low, high = profile(barrel, gun)
    outer = slice(len(wide) // 4, None)
    gun.radius = float(max(wide[outer].max(), high[outer].max(), -low[outer].min()))
    length = gun.bores[0][1]
    top = LIMITS[gun.kind]
    hull = hull[~_mounted(hull, gun)]
    blocked = bearings_blocked(gun, hull, house)
    local = _frame(np.concatenate((hull, covers)), gun) - (0., gun.trunnion[1], 0.)
    away = np.hypot(local[:, 0], local[:, 2])
    bearing = np.degrees(np.arctan2(local[:, 0], local[:, 2]))
    reach = max(abs(b[0]) for b in gun.bores) + wide.max() + MARGIN
    slack = np.tan(np.radians(YAW_STEP * .55))
    lo = np.full(YAW_BINS, FLOOR)
    for inner, outer in zip(RINGS, RINGS[1:]):
        ring = np.flatnonzero((away >= inner) & (away < outer) & (local[:, 1] > -outer * .25 - 3.))
        order = ring[np.argsort(bearing[ring])]
        angles = bearing[order]
        window = min(180., np.degrees(np.arcsin(min(1., reach / inner + slack))) + YAW_STEP)
        angles3 = np.concatenate((angles - 360., angles, angles + 360.))
        order3 = np.tile(order, 3)
        for i in np.flatnonzero(~blocked):
            degrees = (i * YAW_STEP + 180.) % 360. - 180.
            a, b = np.searchsorted(angles3, (degrees - window, degrees + window))
            q = local[order3[a:b]]
            if not len(q):
                continue
            yaw = np.radians(degrees)
            fore = q[:, 0] * np.sin(yaw) + q[:, 2] * np.cos(yaw) - gun.trunnion[2]
            side = q[:, 0] * np.cos(yaw) - q[:, 2] * np.sin(yaw)
            pick = fore > 0.
            fore, side, up = fore[pick], side[pick], q[pick, 1]
            far_ = np.hypot(fore, up)
            tilt = np.arctan2(up, fore)
            j = np.clip((far_ / station).astype(int), 0, len(wide) - 1)
            solid = far_ < length + MARGIN
            half = np.where(solid, wide[j] + MARGIN, LINE)
            below = np.where(solid, MARGIN - low[j], LINE)
            above = np.where(solid, MARGIN + high[j], LINE)
            # The bearing at which the target sits between two table entries is covered by widening with distance.
            hit = (np.abs(side[:, None] - np.array([b[0] for b in gun.bores])).min(axis=1)
                   < half + fore * slack) & (far_ > .5)
            if not hit.any():
                continue
            down = tilt[hit] - np.arcsin(np.minimum(1., above[hit] / far_[hit]))
            over = tilt[hit] + np.arcsin(np.minimum(1., below[hit] / far_[hit]))
            over = over[np.degrees(down) < top]
            if len(over):
                lo[i] = max(lo[i], np.degrees(over.max()))
    blocked |= lo > top
    gun.lo, gun.hi = np.where(blocked, np.nan, lo), top
    if blocked[0]:
        raise ValueError(f'{gun.name}: blocked in its rest position, needs {lo[0]:.1f} degrees')
    if not blocked.any():
        gun.arc = (-180., 180.)
        return
    # A turret trains only through bearings that connect to the one it is stowed on.
    right = next(k for k in range(YAW_BINS) if blocked[k + 1])
    left = next(k for k in range(YAW_BINS) if blocked[-k - 1])
    gun.arc = (-left * YAW_STEP, right * YAW_STEP)
    gun.lo[right + 1:YAW_BINS - left] = np.nan


def measure(scene, arcs=True):
    lo, hi = scene.positions.min(axis=0), scene.positions.max(axis=0)
    if not np.allclose(hi - lo, HULL_SIZE, atol=.03, rtol=0):
        raise ValueError(f'Unexpected land battleship size: {hi - lo} m')
    shells = Shells(scene)
    guns = _guns(shells)
    nozzles, bays = _thrusters(shells)
    owner, elevates = np.zeros(len(scene.triangles), int), np.zeros(len(scene.triangles), bool)
    for i, gun in enumerate(guns, 1):
        both = np.r_[gun.house, gun.barrels]
        if owner[both].any():
            raise ValueError(f'{gun.name}: shares a shell with another gun')
        owner[both] = i
        elevates[gun.barrels] = True
    layout = Layout(scene, np.array((0., -lo[1], -(lo[2] + hi[2]) / 2)), guns, nozzles, bays, _belts(shells), owner, elevates)
    if arcs:
        fit_arcs(scene, layout)
    return layout


def fit_arcs(scene, layout):
    hull = thin(sample(scene.positions, scene.triangles[layout.owner == 0], .35), .2)
    houses = [sample(scene.positions, scene.triangles[g.house], .3) for g in layout.guns]
    covered = [swept(p, g.pivot) for p, g in zip(houses, layout.guns)]
    from landship_motion import DECK_PORTS
    # The launch covers stand upright once the ship has landed.
    lids = np.array([(x, y + rise, z) for _, x, y, z in DECK_PORTS for rise in (.3, .85)])
    for i, gun in enumerate(layout.guns):
        others = [c for j, c in enumerate(covered) if j != i]
        barrel = scene.positions[np.unique(scene.triangles[gun.barrels])]
        envelope(gun, hull, np.concatenate((lids, *others)), barrel, houses[i])


def body(point, shift):
    return np.asarray(point) + shift - (0., BODY_PIVOT, 0.)


HEADER = Path(__file__).resolve().parents[1] / 'native/landship_layout.h'


def require_header(layout):
    """The plugin moves these parts by the same numbers the builder packs."""
    if HEADER.read_text(encoding='utf-8') != header(layout):
        raise ValueError(f'{HEADER.name} does not match the model: run python tools/gen_landship_layout.py <glb> and '
                         'rebuild EDF6LandBattleship')


def header_guns():
    """{gun name: its place in the hull's ground frame} as the plugin has it, without the model."""
    rows = re.findall(r'\{([^{}]+)\},  // (\w+_\d)$', HEADER.read_text(encoding='utf-8'), re.M)
    return {name: (float(v[0]), float(v[1]) + BODY_PIVOT, float(v[2]))
            for name, v in ((name, values.replace('f', '').split(',')) for values, name in rows)}


def header(layout) -> str:
    def number(v):
        text = f'{float(v):.7g}'
        return (text if any(c in text for c in '.e') else text + '.') + 'f'

    def row(values):
        return '{' + ','.join(number(v) for v in values) + '}'

    shift = layout.shift
    lines = ['#pragma once',
             '// Generated by tools/gen_landship_layout.py from the supplied model. Do not edit.',
             '// Positions are metres from the hull\'s `body` bone, angles are degrees.',
             'namespace landship::layout {',
             f'constexpr int revision={landship_revision.REVISION};',
             f'#define LANDSHIP_REVISION {landship_revision.REVISION}',
             f'#define LANDSHIP_REBUILD "{landship_revision.REBUILD}"',
             f'constexpr float bodyPivot={number(BODY_PIVOT)};',
             'struct Nozzle { float x,y,z,row; };',
             'inline constexpr Nozzle nozzles[]={']
    lines += [f'    {row((*body(n.trunnion, shift), n.row))},  // {n.key}' for n in layout.nozzles]
    lines += ['};', 'struct Cover { float x,y,z,side; };', 'inline constexpr Cover covers[]={']
    lines += [f'    {row((*body(b.hinge, shift), b.side))},  // {b.key}' for b in layout.bays]
    lines += ['};', f'constexpr float exitY={number(body(layout.nozzles[0].exit, shift)[1])};',
              '// Texture travel for one metre of ground, and the distance of the belts from the centre line.',
              'struct Belt { float u,v,across; };', 'inline constexpr Belt belts[]={']
    lines += [f'    {row((b.rate if b.axis == 0 else 0, b.rate if b.axis == 1 else 0, b.across))},  // UV{b.sheet}'
              for b in layout.belts]
    lines += ['};', '// `lowest` is the least free elevation on each bearing from the stowed one. The centre line leaves `across` for a side bore.',
              'struct Gun { float x,y,z,up,forward,length,radius,high,facing; };',
              f'constexpr int bearings={YAW_BINS};', f'constexpr int gunCount={len(layout.guns)};',
              'inline constexpr Gun guns[gunCount]={']
    for g in layout.guns:
        x, y, z = body(g.pivot, shift)
        lines.append(f'    {row((x, y, z, g.trunnion[1], g.trunnion[2], g.bores[0][1], g.radius, g.hi, g.facing))},  // {g.name}')
    lines += ['};', 'inline constexpr signed char lowest[gunCount][bearings]={']
    for g in layout.guns:
        if np.isnan(g.lo).any():
            raise ValueError(f'{g.name}: cannot train all the way round, the plugin has no stops')
        low = [int(np.ceil(v)) for v in g.lo]
        lines.append('    {' + ','.join(map(str, low)) + '},')
    lines += ['};', 'inline constexpr float acrossShip[gunCount]={' + ','.join(number(max(b[0] for b in g.bores)) for g in layout.guns) + '};',
              '}', '']
    return '\n'.join(lines)
