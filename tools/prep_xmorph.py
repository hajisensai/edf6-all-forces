"""Developer-only: X-Morph: Defense's human units (pylib/xm_units.py) into the model folders the installer builds them
from, read from the developer's own copy of the game (its packs, read only; docs/notes/xmorph-port.md). The folders go into
the model pack (obj_model.DEV_MODELS, like sazabi / dreadnought), never into the public repository:

    python tools/prep_xmorph.py tracked|wheeled|emplacement|heli|jet|car|mech|infantry [unit ...] [--out DIR] [--game DIR]

    tracked     every unit of the 'tracked' family that names a like (or the named ones: 'xm_medium_tank_regular' or
                'medium_tank_regular'), whatever its status: <out>/xm_<name>/ in tools/prep_wt_tracked.py's format
                (model.json FORMAT 1, model.npz, textures/, LICENSE.txt), which pylib/wt_tracked.py builds on the V603
    wheeled     the 'wheeled' family the same way, on the same V603 (its real wheels on the wheel stations, wheels())
    emplacement the forts' guns: <out>/xm_<name>/ in tools/prep_glb_model.py's format (parts by role, pivots), which
                pylib/emplacement_model.py puts on its fortified base (prepare_emplacement)
    mech        the walkers, infantry the foot soldiers: <out>/xm_<name>/ as rigid pieces, one bone each, with the
                skeleton's bind points and the attachments (prepare_walker, WALKER_FORMAT), which pylib/xm_rig.py
                retargets onto a stock walker's or the Ranger's skeleton

It needs numpy, Pillow and scipy. The packs are data: nothing in them runs.

How a unit becomes a V603 (everything is read off its entity blueprint and skeleton; a new unit needs no entry here
unless its blueprint misleads, MOUTHS):
    the main weapon     the blueprint's first weapon aimed by a TurretComp turret whose yaw is a bone (a weapon no
                        turret aims, the missile launcher's: the blueprint's one turret that turns a bone)
    cannon_main         that turret's yaw bone and every bone under it (but the gun), and the hull's bones that stand
                        on the turret's ring (a radar mast the hull carries over the turret's axis)
                        (a turret whose yaw and pitch are one bone, the launcher's rack: a synthetic turntable at
                        that bone, hidden in the rack)
    cannon_l            the turret's pitch bone and everything under it but the recoil bones (one gun: one cradle)
    cannon_slide_l, _r  the main weapon's muzzles' recoil bones (or the gun's recoil* bones): two, by side; one, left
    muzzles             the main weapon's muzzle attachments (or bones): two, by side; one, both sides
    doppler_radar,      no mesh: the native accessory proxies, fitted to the turret's top slice, its left and right
    tracking_radar      halves (the private CAS keeps them still on the turret)
    tire_moveA..H       synthetic road wheels inside the track belts (X-Morph's wheels are baked into the hull):
                        cylinders in the hull's texture, hidden in the belt, for the V603's contact radius and stations
    catapi_body         the belts' running faces, under the native track materials' names (v603_kyata_L / _R)
    xm_<arm>, _gun      an arm with its own turret (xm_units.Arm.turret, its gunner seat): the blueprint's turret of
                        its weapon, its yaw bone's subtree (but the pitch bone's) and its pitch bone's subtree, two
                        visual leaves of `body` at those bones' binds (src/seat_turret.inc turns them)
    body                the rest (the hull, its own turrets and launchers: they stay put)

A wheeled unit (wheels()): its wheels are the hull's round pieces on the ground (one connected piece each: X-Morph's
wheels are baked into the hull, or on an axle bone across both sides), per side front to rear. The V603's six sprung
stations B..G a side are spread over them (the first on the front wheel, the last on the rear one; a wheel with
several stations is one wheel to the springs, as the Katyusha's axles on the Naegling), A on the front wheel and H on
the rear one (drawn only). Each wheel's own mesh rides its first station; its other stations get a cylinder hidden in
the tyre (WHEEL_HIDDEN of its radius: the contact the tyre's). The belts are a sliver hidden in each side's front hub
under the two track materials (the class binds both names; make_tracked_combat STATIC_TRACKS stops their scroll). It
turns as the V603 does (skid steering), not by its front wheels.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..'))

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import obj_model as om          # noqa: E402
import prep_wt_tracked as prep  # noqa: E402
import xm_model as xm           # noqa: E402
import xm_pack as xp            # noqa: E402
import xm_units                 # noqa: E402

SCALE = xm_units.SCALE   # the units' EDF size against the game's (its tanks are drawn big for its top-down view)
GROUND = 0.15        # m: a hull triangle wholly under this height is the belts' ground run
LOW_BELT = 0.35      # m: a slab face reaching under this height is the belt's lower run (between ground pads)
BELT_HOLE = 0.30     # m: a stretch of the slab this short without low geometry still joins two runs (a hole between faces)
GAP = 0.20           # m: between sibling proxies' collision (tracked_collision._sweep's M61 gap: skins + margin)
TOP_SLICE = 0.30     # the turret's top this fraction of its height: the two radar proxies' room
WHEEL_STATIONS = 'ABCDEFGH'
WHEEL_SEGMENTS = 12
MOUTH_BORE = 0.6     # m: a gun's mesh this near a muzzle's bore line is its barrel (rig(): the mouth at its end)
MIN_WHEEL = 0.12    # m: a round hull piece smaller than this in radius is no wheel (bolts, hubs, lights)
WHEEL_ROUND = 0.25   # a wheel's height and length differ by less than this fraction
WHEEL_GROUND = 0.2   # m: a wheel whose bottom is this near the ground carries the vehicle (a road wheel)
IDLER_LIFT = 1.2     # m: an idler / sprocket's bottom is under this (round things higher up are drums, lights)
FILLER = 0.8         # a filler wheel's radius and width, of the wheel it hides in (a 12-gon's flats are at 0.966)
# A wheeled unit's wheels (wheels()): a hull piece touching the ground (lower than WHEEL_GROUND) as tall as it is long
# (within TIRE_ROUND of its size), at least TIRE_MIN tall, narrower than TIRE_WIDE, off the middle.
TIRE_ROUND = 0.15
TIRE_MIN = 0.5
TIRE_WIDE = 1.0
WHEEL_HIDDEN = 0.98     # a wheel's other stations' hidden cylinders: of its radius (inside the tread)
SPRUNG = 'BCDEFG'       # the V603's sprung stations (tracked_collision._wheel_overrides); A and H are drawn only
SLIVER = 0.03           # m: the hidden belts' radius and half width
TURNTABLE = (0.5, 0.6, 0.1)   # m: a one-bone turret's turntable: its radius, its foot and top under the pivot

# A unit whose blueprint's main weapon fires from somewhere its guns are not: (left, right) attachments. The AA tank's
# main weapon names att_muzzle_3, which sits between its two gun pods at the turret's middle; att_muzzle_1 / _2 (on
# barrel_1, y +-1.52) are the pods' mouths.
MOUTHS = {'xm_medium_tank_aa': ('att_muzzle_1', 'att_muzzle_2'),
          # The missile launcher's four tubes (att_muzzle_1..4, a missile at a time): the upper pair (x +-0.66, y 3.11;
          # _3 / _4 the lower pair, y 1.98) are the native holders' two; the lower tubes ride the rack.
          'xm_medium_missile_launcher': ('att_muzzle_1', 'att_muzzle_2')}
# A unit whose belts are parts of their own (xm_model.assemble: the highway tank's left_track / right_track, closed
# 8 m loops) shows the belt's lower run from inside: an upward face 0.44 m up all along the run, which is not the
# belt's top. Its upward faces start over this height (m); the next are the road wheels' housings at 2.88 m, the
# belt's upper run at 8 m (measured 2026-10-30).
BELT_FLOOR = {'xm_highway_tank': 1.0}

MIN_SIDE = xm_units.TEXTURE_MIN_SIDE   # the maps resampled to this before block compression (wt_tracked min_side)
LIT = 16             # an emissive map with a texel over this lights its material (wt_tracked LIGHT)

LICENSE = """X-Morph: Defense (c) EXOR Studios.

{title}: converted by tools/prep_xmorph.py from the developer's own copy of the game ({entity}, {mesh}) for the
EDF6 All Forces model pack. These are the game's assets, not this project's: they are not in the public repository and
are not licensed for redistribution; the model pack carries them for the user's own installation only.
"""


class PrepError(ValueError):
    pass


def _req(ok: bool, message: str) -> None:
    if not ok:
        raise PrepError(message)


# ------------------------------------------------------------------------------------------ the rig

def model(packs: xp.Packs, unit: xm_units.Unit) -> xm.UnitModel:
    """The unit's model: a boss with its parts (xm_model.assemble: its turrets, tracks, legs are part blueprints), any
    other unit alone (the advanced tank's and the shield generator's one part is their shield bubble, not ported)."""
    return xm.assemble(packs, unit.entity) if unit.entity.startswith('bosses/') else xm.load(packs, unit.entity)


def main_weapon(um: xm.UnitModel) -> tuple[xm.Weapon, str, str]:
    """(weapon, yaw bone, pitch bone) of the blueprint's first turret-aimed weapon whose turret turns a bone; a weapon
    no turret aims (the missile launcher's ManualWeaponController) takes the blueprint's one turret that does."""
    turrets = um.turrets()
    boned = [(y, p) for y, p in turrets.values() if y in um.bind and p in um.bind]
    for w in um.weapons():
        if w.turret:
            yaw, pitch = turrets.get(w.turret, (None, None))
        else:
            yaw, pitch = boned[0] if len(boned) == 1 else (None, None)
        if yaw in um.bind and pitch in um.bind:
            return w, yaw, pitch
    raise PrepError(f'{um.entity}: no weapon on a turret with yaw and pitch bones')


def hull_bone(um: xm.UnitModel) -> str:
    """The hull's bone: 'body' (the APC's skeleton starts with its doors' roots), else the skeleton's first."""
    return 'body' if 'body' in um.bind else um.bones[0]


def meshed(um: xm.UnitModel, bones) -> list[str]:  # noqa: ANN001
    have = set(um.tri_bone)
    return [b for b in bones if b in have]


def arm_turrets(um: xm.UnitModel, unit: xm_units.Unit) -> dict[str, tuple[str, str]]:
    """The unit's arms with their own turret (Arm.turret): arm key -> the blueprint's (yaw bone, pitch bone) of the
    turret its weapon is aimed by."""
    turrets, weapons = um.turrets(), {w.name: w for w in um.weapons()}
    out = {}
    for arm in unit.arms:
        if not arm.turret:
            continue
        _req(len(arm.weapons) == 1 and arm.weapons[0] in weapons, f'{unit.key}: arm {arm.key}: one blueprint weapon a turret')
        yaw, pitch = turrets.get(weapons[arm.weapons[0]].turret, (None, None))
        if yaw in um.bind and pitch not in um.bind:
            pitch = yaw   # a one-bone mount (its pitch an attachment, the heavy tank's machine gun): the whole mount lifts
        _req(yaw in um.bind and pitch in um.bind and pitch in um.subtree(yaw),
             f'{unit.key}: arm {arm.key}: its turret has no yaw bone over a pitch bone ({yaw}, {pitch})')
        out[arm.key] = (yaw, pitch)
    return out


def rig(um: xm.UnitModel, key: str, unit: xm_units.Unit | None = None) -> dict:
    """The bone assignment (module doc): X-Morph bone -> V603 bone, the gun's sides and mouths."""
    w, yaw, pitch = main_weapon(um)
    bone: dict[str, str] = {}
    own = arm_turrets(um, unit) if unit else {}
    for k, (ty, tp) in own.items():
        tyb, tpb = xm_units.turret_bones(k)
        for b in um.subtree(tp):
            bone[b] = tpb
        for b in um.subtree(ty):
            bone.setdefault(b, tyb)
    gun = [b for b in um.subtree(pitch) if b not in bone]
    names = MOUTHS.get(key) or [a for a, _r in w.muzzles]
    # the recoil bones of the muzzles the mouths are (the missile launcher's upper tubes, not its lower pair), else of
    # all the weapon's muzzles (the AA tank's MOUTHS are on its gun pods, its weapon's one muzzle between them)
    fired = [m for m in w.muzzles if m[0] in names] or w.muzzles
    recoils = []
    for _att, r in fired:
        if r and r in um.bind and r not in recoils:
            recoils.append(r)
    if not recoils:
        recoils = [b for b in gun if b.startswith('recoil')]
    recoils = meshed(um, recoils)
    _req(len(recoils) <= 2, f'{key}: {len(recoils)} recoil bones')
    mouths = [um.point(n) for n in names]
    _req(1 <= len(mouths) <= 2, f'{key}: {len(mouths)} muzzles on the main weapon')
    # The game's muzzle attachments sit where its flash is drawn, some well inside the barrel (the battle tank's 0.6 m
    # back, at its muzzle brake's root; the artillery's 1.1 m): a round leaves from the barrel's end, the gun's
    # foremost point within MOUTH_BORE of the bore line.
    tip = um.bone_points(gun)
    for m in mouths:
        near = tip[np.hypot(tip[:, 0] - m[0], tip[:, 1] - m[1]) < MOUTH_BORE]
        if len(near):
            m[2] = max(m[2], float(near[:, 2].max()))
    if len(mouths) == 2:
        left, right = sorted(mouths, key=lambda p: -p[0])        # +x is the vehicle's left
    else:
        left = right = mouths[0]
    sides = sorted(recoils, key=lambda b: -um.bind[b][0])
    slides = dict(zip(sides, ['cannon_slide_l', 'cannon_slide_r'])) if len(sides) == 2 else \
        {b: 'cannon_slide_l' for b in sides}
    for r, slide in slides.items():
        for b in um.subtree(r):
            bone[b] = slide
    for b in gun:
        bone.setdefault(b, 'cannon_l')
    # the turret: the yaw bone's subtree, and hull bones standing on its ring (over its axis, inside its radius); a
    # turret on one bone (its yaw and pitch: the launcher's rack, the gun) a synthetic turntable under that bone
    axis = um.bind[yaw]
    turntable = None
    if yaw == pitch:
        r0, foot, top = TURNTABLE
        turntable = {'centre': [float(axis[0]), float(axis[2])], 'y': [float(axis[1] - foot), float(axis[1] - top)],
                     'radius': r0}
        ring = np.asarray([[axis[0] + r0, axis[1], axis[2]]])
    else:
        ring = um.bone_points([b for b in um.subtree(yaw) if b not in gun])
    _req(len(ring) > 0, f'{key}: the turret {yaw} has no mesh')
    radius = float(np.max(np.hypot(ring[:, 0] - axis[0], ring[:, 2] - axis[2])))
    for b in um.subtree(yaw):
        bone.setdefault(b, 'cannon_main')
    for b in um.bones:
        if b in bone or b == hull_bone(um) or um.parent[b] is None or yaw in _ancestors(um, b):
            continue
        p = um.bind[b]
        if np.hypot(p[0] - axis[0], p[2] - axis[2]) < radius and p[1] > axis[1]:
            for c in um.subtree(b):
                bone.setdefault(c, 'cannon_main')
    for b in um.bones:
        bone.setdefault(b, 'body')
    barrel = {'left': None, 'right': None}
    for side, slide in (('left', 'cannon_slide_l'), ('right', 'cannon_slide_r' if len(sides) == 2 else 'cannon_slide_l')):
        nodes = [b for b in meshed(um, um.bones) if bone[b] == slide] or meshed(um, gun)
        _req(bool(nodes), f'{key}: the gun has no mesh')
        barrel[side] = nodes[0]
    return {'weapon': w.name, 'yaw': yaw, 'pitch': pitch, 'bone': bone, 'recoils': sides, 'barrel': barrel,
            'mouths': {'left': left, 'right': right}, 'muzzle_names': list(names), 'turrets': own,
            'turntable': turntable}


def _ancestors(um: xm.UnitModel, b: str) -> list[str]:
    out = []
    while um.parent[b] is not None:
        b = um.parent[b]
        out.append(b)
    return out


# ------------------------------------------------------------------------------------------ the running gear

def _merge(intervals: list[tuple[float, float]], tol: float = 0.3) -> list[tuple[float, float]]:
    out: list[list[float]] = []
    for a, b in sorted(intervals):
        if out and a <= out[-1][1] + tol:
            out[-1][1] = max(out[-1][1], b)
        else:
            out.append([a, b])
    return [(a, b) for a, b in out]


def components(um: xm.UnitModel, sel: np.ndarray) -> np.ndarray:
    """Per triangle its connected piece among the triangles `sel` (-1 elsewhere): corners welded by position (the mesh
    splits a vertex at every UV / normal seam)."""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    _u, weld = np.unique(um.positions.round(4), axis=0, return_inverse=True)
    W = weld.reshape(-1)[um.triangles[sel]]
    n = int(weld.max()) + 1
    rows = np.concatenate((W[:, 0], W[:, 1], W[:, 2]))
    cols = np.concatenate((W[:, 1], W[:, 2], W[:, 0]))
    _n, label = connected_components(coo_matrix((np.ones(len(rows)), (rows, cols)), shape=(n, n)), directed=False)
    out = np.full(len(um.triangles), -1, dtype=np.int64)
    out[sel] = label[W[:, 0]]
    return out


def axles(um: xm.UnitModel, hull: np.ndarray, sign: float, band: tuple[float, float]) -> list[dict]:
    """The hull's own wheels on one side (X-Morph bakes its road wheels, idlers and sprockets into the hull mesh, each a
    closed piece of its own): the pieces round across the vehicle (y and z extents within WHEEL_ROUND), their axle
    in the belt's lateral band; pieces on one axle (a wheel and its hub, a double wheel's two rows) together.
    [{'z', 'y', 'radius', 'tris' (triangle indices), 'ground' (its bottom within WHEEL_GROUND of the ground)}],
    front first."""
    P, T = um.positions, um.triangles
    side = hull & (P[T][:, :, 0].mean(axis=1) * sign > 0.2)
    label = components(um, side)
    pieces = []
    for k in np.unique(label[side]):
        tris = np.flatnonzero(label == k)
        p = P[np.unique(T[tris])]
        lo, hi = p.min(axis=0), p.max(axis=0)
        d = hi - lo
        x = sign * (lo[0] + hi[0]) / 2
        if d[1] < 2 * MIN_WHEEL or abs(d[1] - d[2]) > WHEEL_ROUND * max(d[1], d[2]) or \
                not band[0] - 0.3 <= x <= band[1] + 0.3:
            continue
        pieces.append({'z': float(lo[2] + hi[2]) / 2, 'y': float(lo[1] + hi[1]) / 2, 'radius': float(d[1]) / 2,
                       'tris': tris})
    out: list[dict] = []
    for pc in sorted(pieces, key=lambda q: -q['z']):
        same = next((a for a in out if abs(a['z'] - pc['z']) < 0.1 and abs(a['y'] - pc['y']) < 0.1), None)
        if same is None:
            out.append(dict(pc))
        else:
            same['radius'] = max(same['radius'], pc['radius'])
            same['tris'] = np.concatenate((same['tris'], pc['tris']))
    for a in out:
        a['ground'] = a['y'] - a['radius'] < WHEEL_GROUND
    return out


def stations(found: list[dict]) -> list[dict] | None:
    """The hull's axles (axles(), front first) on the V603's eight stations: B..G its road wheels (they carry it:
    tracked_collision gives them the wheel's radius as the contact's), A and H the idler / sprocket in front of and
    behind them (drawn turning only; a round piece higher than IDLER_LIFT is none). Six road wheels a side are taken as they are; more, A / H take the end ones where
    no idler stands beyond them and six are spread over the rest (the others stay on the hull, still); fewer, a station
    without an axle of its own shares one (a filler: running_gear hides it in that wheel). None: no wheel at all."""
    ground = [a for a in found if a['ground']]
    if not ground:
        return None
    big = 0.5 * float(np.median([a['radius'] for a in ground]))
    rest = [a for a in found if not a['ground'] and a['radius'] >= big and a['y'] - a['radius'] < IDLER_LIFT]
    front = [a for a in rest if a['z'] > ground[0]['z']]
    rear = [a for a in rest if a['z'] < ground[-1]['z']]
    a_st = front[-1] if front else (ground.pop(0) if len(ground) > 6 else None)
    h_st = rear[0] if rear else (ground.pop() if len(ground) > 6 else None)
    if len(ground) > 6:
        ground = [ground[int(round(i))] for i in np.linspace(0, len(ground) - 1, 6)]
    while len(ground) < 6:      # the longest gap's front end shares its axle with a filler
        i = max(range(1, len(ground)), key=lambda k: ground[k - 1]['z'] - ground[k]['z']) if len(ground) > 1 else 0
        ground.insert(i, {**ground[i], 'filler': True})
    out = [a_st or {**ground[0], 'filler': True}] + ground + [h_st or {**ground[-1], 'filler': True}]
    return [{**a, 'filler': bool(a.get('filler'))} for a in out]


def running_gear(um: xm.UnitModel, bone: dict[str, str], floor: float = 2 * GROUND) -> dict:
    """Per side ('l': +x, 'r': -x): the belt's ground run (lateral band, its runs along z), its top (its upward faces
    over `floor`: BELT_FLOOR), the eight stations' wheels (centre, radius, half width), which of them are the hull's own
    ('real': its triangles, None for a filler or a synthetic wheel) and the hull triangles that are the belt's running faces.

    The stations are the hull's own wheels where it has them (stations()): they leave the hull for their tire_move
    bones and turn. A station without one gets a filler: a cylinder inside the wheel it shares an axle with (FILLER of
    its radius and width: inside the wheel's polygon, out of sight). A hull without separate wheels (the advanced
    tank's track pods) gets synthetic wheels inside its belts instead."""
    P, T = um.positions, um.triangles
    hull = np.asarray([bone[b] == 'body' for b in um.tri_bone])
    tri = P[T]
    n = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-20)
    low = hull & (tri[:, :, 1].max(axis=1) < GROUND)
    out = {}
    for side, sign in (('l', 1.0), ('r', -1.0)):
        g = low & (tri[:, :, 0].mean(axis=1) * sign > 0.2)
        _req(bool(g.any()), f'{um.entity}: no ground run on the {side} side')
        lat = tri[g][:, :, 0].reshape(-1) * sign
        band = (float(lat.min()), float(lat.max()))
        # the belt: hull triangles inside the band's lateral slab
        slab = hull & (tri[:, :, 0] * sign >= band[0] - 0.05).all(axis=1) & (tri[:, :, 0] * sign <= band[1] + 0.05).all(axis=1)
        # its runs: the ground faces' stretches, joined where the slab's geometry stays low between them (a belt whose
        # running face lifts off the ground between two contact pads), split where it does not (separate track pods)
        runs = _merge([(float(t[:, 2].min()), float(t[:, 2].max())) for t in tri[g]], tol=0.0)
        lowz = tri[slab & (tri[:, :, 1].min(axis=1) < LOW_BELT)][:, :, 2]
        joined = [list(runs[0])]
        for a, b in runs[1:]:
            gap = np.arange(joined[-1][1], a, 0.1)
            covered = all(((lowz.min(axis=1) <= z + BELT_HOLE) & (lowz.max(axis=1) >= z - BELT_HOLE)).any() for z in gap)
            if covered:
                joined[-1][1] = b
            else:
                joined.append([a, b])
        runs = [(a, b) for a, b in joined]
        z0, z1 = runs[0][0], runs[-1][1]
        mid = slab & (tri[:, :, 2].min(axis=1) >= z0) & (tri[:, :, 2].max(axis=1) <= z1)
        # its top: the lowest upward face over the run (the belt's upper run; the hull over a belt as wide as it,
        # sponsons and skirts, is higher), the median over the run's length
        up = mid & (n[:, 1] > 0.7) & (tri[:, :, 1].min(axis=1) > floor)
        bins = np.linspace(z0, z1, 9)
        tops = []
        for a, b in zip(bins[:-1], bins[1:]):
            s = up & (tri[:, :, 2].mean(axis=1) >= a) & (tri[:, :, 2].mean(axis=1) < b)
            if s.any():
                tops.append(float(tri[s][:, :, 1].mean(axis=1).min()))
        _req(bool(tops), f'{um.entity}: no belt over the {side} run')
        top = float(np.median(tops))
        found = axles(um, hull, sign, band)
        chosen = stations(found)
        wheel_tris = np.zeros(len(T), dtype=bool)
        for a in found:
            wheel_tris[a['tris']] = True
        if chosen is not None:
            wheels, real = [], []
            for a in chosen:
                p = P[np.unique(T[a['tris']])]
                lo, hi = p.min(axis=0), p.max(axis=0)
                centre = (float(lo[0] + hi[0]) / 2, a['y'], a['z'])
                if a['filler']:
                    wheels.append((centre, FILLER * a['radius'], FILLER * float(hi[0] - lo[0]) / 2))
                    real.append(None)
                else:
                    wheels.append((centre, a['radius'], float(hi[0] - lo[0]) / 2))
                    real.append(a['tris'])
            z0, z1 = min(z0, chosen[-1]['z']), max(z1, chosen[0]['z'])
        else:
            length = sum(b - a for a, b in runs)
            radius = min(0.42 * length / len(WHEEL_STATIONS), 0.4 * top)
            # stations front (A) to rear (H), evenly along the ground runs' length
            zs = []
            for k in range(len(WHEEL_STATIONS)):
                s = (k + 0.5) / len(WHEEL_STATIONS) * length
                for a, b in sorted(runs, key=lambda r: -r[1]):
                    if s <= b - a:
                        zs.append(b - s)
                        break
                    s -= b - a
            centre_x = sign * (band[0] + band[1]) / 2
            half = 0.3 * (band[1] - band[0])
            wheels = [((centre_x, radius, z), radius, half) for z in zs]
            real = [None] * len(WHEEL_STATIONS)
        # the running faces: the slab's faces not facing sideways, from the run's front slope to its rear one (not the
        # wheels: they turn on their stations or stay on the hull)
        reach = 1.5 * top
        belt = slab & ~wheel_tris & (tri[:, :, 1].max(axis=1) <= top + 0.05) & (np.abs(n[:, 0]) < 0.5) & \
            (tri[:, :, 2].min(axis=1) >= z0 - reach) & (tri[:, :, 2].max(axis=1) <= z1 + reach)
        out[side] = {'band': band, 'runs': runs, 'top': top, 'wheels': wheels, 'real': real, 'axles': len(found),
                     'belt': belt, 'ground_uv': um.uvs[T[np.flatnonzero(g)[0], 0]]}
    return out


def wheel_mesh(centre, radius: float, half: float) -> tuple[np.ndarray, np.ndarray]:  # noqa: ANN001
    """A closed cylinder across the vehicle (axis x): (positions, triangles), wound outward."""
    import procmesh
    part = procmesh.Part(0)
    x, y, z = centre
    procmesh.hard_cylinder(part, (x - half, y, z), (x + half, y, z), radius, [(0, 1.0)], WHEEL_SEGMENTS)
    return np.asarray(part.pos), np.asarray(part.tris, dtype=np.int64)


def pieces(um: xm.UnitModel) -> np.ndarray:
    """(t,) each triangle's connected piece (corners welded at 1 mm: the mesh splits its vertices at UV seams)."""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    _, vid = np.unique(np.round(um.positions / 1e-3).astype(np.int64), axis=0, return_inverse=True)
    t = vid.reshape(-1)[um.triangles]
    n = int(t.max()) + 1
    rows, cols = np.concatenate([t[:, 0], t[:, 1]]), np.concatenate([t[:, 1], t[:, 2]])
    _, label = connected_components(coo_matrix((np.ones(len(rows)), (rows, cols)), shape=(n, n)), directed=False)
    return label[t[:, 0]]


def wheels(um: xm.UnitModel, bone: dict[str, str]) -> dict:
    """Per side ('l': +x, 'r': -x), front to rear: the hull's wheels (module doc), each {'tris': its triangles,
    'centre', 'radius', 'half' (width / 2)}; and the stations A..H each on its wheel ('stations': letter -> index)."""
    piece = pieces(um)
    hull = np.asarray([bone[b] == 'body' for b in um.tri_bone])
    out = {side: [] for side in 'lr'}
    for c in np.unique(piece[hull]):
        sel = hull & (piece == c)
        pts = um.positions[np.unique(um.triangles[sel])]
        lo, hi = pts.min(0), pts.max(0)
        tall, long_, wide = hi[1] - lo[1], hi[2] - lo[2], hi[0] - lo[0]
        x = (lo[0] + hi[0]) / 2
        if lo[1] < WHEEL_GROUND and tall >= TIRE_MIN and abs(tall - long_) <= TIRE_ROUND * max(tall, long_) \
                and wide < TIRE_WIDE and abs(x) > wide / 2:
            radius = float(min(tall, long_)) / 2
            centre = (float(x), float(lo[1] + hi[1]) / 2, float(lo[2] + hi[2]) / 2)
            out['l' if x > 0 else 'r'].append({'tris': sel, 'centre': centre, 'radius': radius,
                                               'half': float(wide) / 2})
    for side in 'lr':
        _req(len(out[side]) >= 2, f'{um.entity}: {len(out[side])} wheels on the {side} side')
        out[side].sort(key=lambda w: -w['centre'][2])
    _req(len(out['l']) == len(out['r']), f'{um.entity}: {len(out["l"])} wheels left, {len(out["r"])} right')
    n = len(out['l'])
    stations = {'A': 0, 'H': n - 1}
    stations.update({s: int(round(k * (n - 1) / (len(SPRUNG) - 1))) for k, s in enumerate(SPRUNG)})
    return {'sides': out, 'stations': dict(sorted(stations.items()))}


# ------------------------------------------------------------------------------------------ the running gear's objects

def tracked_gear(um: xm.UnitModel, bone: dict[str, str], key: str) -> tuple[list, list, dict]:
    """A tracked hull's (objects, meshes, report): the belts' running faces and the hull's own wheels (their hull
    triangles' nodes) and the stations' other wheels, fillers or synthetic (running_gear)."""
    gear = running_gear(um, bone, BELT_FLOOR.get(key, 2 * GROUND))
    objects = [(f'track_{side}', gear[side]['belt']) for side in 'lr']
    meshes = []
    for side in 'lr':
        for letter, (centre, radius, half), real in zip(WHEEL_STATIONS, gear[side]['wheels'], gear[side]['real']):
            if real is not None:        # the hull's own wheel: off the hull onto its station
                objects.append((f'wheel_{side}_{letter}', real))
            else:                       # hidden: one texel of the belt's
                meshes.append((f'wheel_{side}_{letter}', *wheel_mesh(centre, radius, half), gear[side]['ground_uv']))
    report = {s: {'band_x': gear[s]['band'], 'runs_z': gear[s]['runs'], 'belt_top': gear[s]['top'],
                  'wheel_radius': gear[s]['wheels'][1][1], 'belt_faces': int(gear[s]['belt'].sum()),
                  'axles': gear[s]['axles'],
                  'stations': ''.join(k if r is not None else k.lower() for k, r in zip(WHEEL_STATIONS, gear[s]['real']))}
              for s in 'lr'}
    return objects, meshes, {'running_gear': report}


def wheeled_gear(um: xm.UnitModel, bone: dict[str, str], _key: str) -> tuple[list, list, dict]:
    """A wheeled hull's (objects, meshes, report): each wheel's own triangles on its first sprung station (SPRUNG: A
    and H are drawn only, a wheel there would stand still while the suspension moves the others), a hidden cylinder on
    each of its other stations, a hidden belt sliver in each side's front hub (module doc)."""
    w = wheels(um, bone)
    own = {}                    # wheel index -> the station its triangles ride
    for letter in SPRUNG:
        own.setdefault(w['stations'][letter], letter)
    objects, meshes = [], []
    for side in 'lr':
        for letter, i in w['stations'].items():
            wheel = w['sides'][side][i]
            uv = um.uvs[um.triangles[np.flatnonzero(wheel['tris'])[0], 0]]
            if own.get(i) == letter:
                objects.append((f'wheel_{side}_{letter}', wheel['tris']))
            else:
                meshes.append((f'wheel_{side}_{letter}',
                               *wheel_mesh(wheel['centre'], WHEEL_HIDDEN * wheel['radius'], 0.6 * wheel['half']), uv))
        hub = w['sides'][side][0]
        uv = um.uvs[um.triangles[np.flatnonzero(hub['tris'])[0], 0]]
        meshes.append((f'track_{side}', *wheel_mesh(hub['centre'], SLIVER, SLIVER), uv))
    report = {'wheels': {s: [{'centre': list(x['centre']), 'radius': x['radius'], 'width': 2 * x['half'],
                              'triangles': int(x['tris'].sum())} for x in w['sides'][s]] for s in 'lr'},
              'stations': w['stations']}
    return objects, meshes, report


def turntable_mesh(t: dict) -> tuple[np.ndarray, np.ndarray]:
    """A one-bone turret's turntable (rig()): an upright cylinder under the pivot, wound outward."""
    import procmesh
    part = procmesh.Part(0)
    x, z = t['centre']
    procmesh.hard_cylinder(part, (x, t['y'][0], z), (x, t['y'][1], z), t['radius'], [(0, 1.0)], WHEEL_SEGMENTS)
    return np.asarray(part.pos), np.asarray(part.tris, dtype=np.int64)


GEAR = {'tracked': tracked_gear, 'wheeled': wheeled_gear}


# ------------------------------------------------------------------------------------------ the Source

def tracked(packs: xp.Packs, unit: xm_units.Unit, staging: str) -> tuple[prep.Vehicle, prep.Source, dict]:
    """The unit (a tracked or a wheeled hull: GEAR) as prep_wt_tracked's Vehicle and Source (its textures written as
    PNGs into `staging`)."""
    um = model(packs, unit)
    key = unit.key
    r = rig(um, key, unit)
    bone = r['bone']
    objects, meshes, gear_report = GEAR[unit.family](um, bone, key)
    if r['turntable']:
        p, t = turntable_mesh(r['turntable'])
        meshes.append(('turntable', p, t, um.uvs[um.triangles[np.flatnonzero(um.tri_bone == r['yaw'])[0], 0]]))
    # objects: one per X-Morph bone, the running gear's (hull triangles of their own node, synthetic meshes); named
    # as Source names them (its OBJ objects: '<node>_<object number>', prep_wt_tracked.node() drops the number)
    nodes = list(um.bones)
    tri_obj = np.asarray([nodes.index(b) for b in um.tri_bone], dtype=np.int64)
    for name, sel in objects:
        nodes.append(name)
        tri_obj[sel] = len(nodes) - 1
    normals = um.normals if um.normals is not None else np.zeros_like(um.positions)
    positions = [um.positions * SCALE]
    uvs = [um.uvs]
    nrm = [normals]
    tri_v = [um.triangles]
    tri_m = [um.tri_material]
    base = len(um.positions)
    hull_mat = int(um.tri_material[np.flatnonzero(um.tri_bone == hull_bone(um))[0]])
    obj = [tri_obj]
    synthetic = {}
    for name, p, t, uv in meshes:
        nodes.append(name)
        positions.append(p * SCALE)
        uvs.append(np.tile(uv, (len(p), 1)))
        fn = np.zeros_like(p)
        face = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]])
        for c in range(3):
            np.add.at(fn, t[:, c], face)
        nrm.append(fn / np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-12))
        tri_v.append(t + base)
        tri_m.append(np.full(len(t), hull_mat))
        obj.append(np.full(len(t), len(nodes) - 1))
        synthetic[name] = p * SCALE
        base += len(p)
    uv = np.vstack(uvs)
    src_uv = np.column_stack((uv[:, 0], -uv[:, 1]))   # prepare() writes (u, -v): its OBJ sources' v is negated
    tv = np.vstack(tri_v)
    # textures: each material's diffuse (and normal) as PNGs where prepare() reads its MTL's files
    mtl = {}
    for m in um.materials:
        stem = m.split('/')[-1]
        imgs = xm.texture_images(packs, m)
        imgs['diffuse'].save(os.path.join(staging, f'{stem}.png'), optimize=True)
        mtl[m] = {'map_Kd': f'{stem}.png'}
        if 'normal' in imgs:
            imgs['normal'].save(os.path.join(staging, f'{stem}_normal.png'), optimize=True)
            mtl[m]['map_normal'] = f'{stem}_normal.png'
        for kind in ('specular', 'emissive'):
            if kind in imgs:
                imgs[kind].save(os.path.join(staging, f'{stem}_{kind}.png'), optimize=True)
    src = prep.Source(os.path.join(staging, os.path.basename(um.mesh_path)), np.vstack(positions), src_uv, tv,
                      tv.copy(), np.concatenate(obj), np.concatenate(tri_m), [f'{n}_{k}' for k, n in enumerate(nodes)],
                      list(um.materials), mtl, np.vstack(nrm) if um.normals is not None else None)

    # bones: by node name (exact)
    rules = [(r'^wheel_([lr])_([A-H])$', 'tire_move{1}_{0}'), (r'^track_([lr])$', 'catapi_body'),
             (r'^turntable$', 'cannon_main')]
    rules += [('^' + re.escape(b) + '$', v) for b, v in bone.items() if v != 'body']
    yaw, pitch = r['yaw'], r['pitch']
    turret_nodes = meshed(um, [b for b, v in bone.items() if v == 'cannon_main']) + \
        (['turntable'] if r['turntable'] else [])
    gun_nodes = meshed(um, [b for b, v in bone.items() if v in ('cannon_l', 'cannon_slide_l', 'cannon_slide_r')])
    rx = lambda nodes: '^(' + '|'.join(re.escape(n) for n in nodes) + ')$'   # noqa: E731

    # collision: the gun split in two siblings (sideways between two mouths apart, else along the bore), the turret's
    # top slice the radars' (left / right halves), the rest of the turret cannon_main's
    left, right = r['mouths']['left'], r['mouths']['right']
    clip: dict = {}
    gun_pts = um.bone_points(gun_nodes) * SCALE
    if abs(left[0] - right[0]) * SCALE > 0.5:
        mid = (left[0] + right[0]) / 2 * SCALE
        clip['cannon_l'] = (0, 'min', mid + GAP / 2)
        clip['cannon_r'] = (0, 'max', mid - GAP / 2)
        split = ('sideways', mid)
    else:
        slides = meshed(um, r['recoils'])
        cradle = meshed(um, [b for b in gun_nodes if bone[b] == 'cannon_l'])
        if slides and cradle:
            s = float(um.bone_points(slides)[:, 2].min()) * SCALE
        else:
            s = float(gun_pts[:, 2].min() + gun_pts[:, 2].max()) / 2
        clip['cannon_l'] = (2, 'min', s + GAP / 2)        # the barrel's front
        clip['cannon_r'] = (2, 'max', s - GAP / 2)        # the cradle behind it
        split = ('along the bore', s)
    tur = np.vstack([um.bone_points(turret_nodes) * SCALE, synthetic.get('turntable', np.zeros((0, 3)))])
    cut = float(tur[:, 1].max() - TOP_SLICE * (tur[:, 1].max() - tur[:, 1].min()))
    x0 = float(um.bind[yaw][0]) * SCALE
    clip['cannon_main'] = (1, 'max', cut - GAP / 2)
    clip['doppler_radar'] = [(1, 'min', cut + GAP / 2), (0, 'min', x0 + GAP / 2)]
    clip['tracking_radar'] = [(1, 'min', cut + GAP / 2), (0, 'max', x0 - GAP / 2)]
    collision = {'cannon_main': [rx(turret_nodes)], 'cannon_l': [rx(gun_nodes)], 'cannon_r': [rx(gun_nodes)],
                 'doppler_radar': [rx(turret_nodes)], 'tracking_radar': [rx(turret_nodes)]}

    p = um.bind[pitch] * SCALE
    v = prep.Vehicle(
        kind=key, folder=xm_units.folder(key), title=f'{unit.title_en or key} (X-Morph: Defense)',
        source_url=f'X-Morph: Defense (EXOR Studios), entities/units/{unit.entity}.ent',
        rules=rules, turret=tuple(float(c) for c in um.bind[yaw] * SCALE),
        trunnion={'cannon_l': (float(p[1]), float(p[2])), 'cannon_r': (float(p[1]), float(p[2]))},
        barrels={'left': r['barrel']['left'], 'right': r['barrel']['right']},
        collision=collision, clip=clip, hull=hull_bone(um),
        mouths={s: tuple(float(c) for c in r['mouths'][s] * SCALE) for s in ('left', 'right')})
    report = {'entity': unit.entity, 'mesh': um.mesh_path, 'weapon': r['weapon'], 'yaw': yaw, 'pitch': pitch,
              'turrets': r['turrets'],
              'muzzles': r['muzzle_names'], 'recoils': r['recoils'],
              'bones': {b: bone[b] for b in um.bones}, 'gun_split': split, 'radar_slice_y': cut,
              'turntable': r['turntable'], **gear_report}
    return v, src, report


def arm_muzzles(packs: xp.Packs, unit: xm_units.Unit) -> dict[str, list[dict]]:
    """The unit's other weapons' muzzles (xm_units.Arm: muzzle slot xm_<key>), model space, on the arm's holder bone:
    each of its game weapons' Muzzle attachments (or bones), in the blueprint's order."""
    um = model(packs, unit)
    weapons = {w.name: w for w in um.weapons()}
    out = {}
    for arm in unit.arms:
        missing = [w for w in arm.weapons if w not in weapons]
        _req(not missing, f'{unit.key}: arm {arm.key}: no weapon {missing} in its blueprint')
        points = [um.point(m) * SCALE for w in arm.weapons for m, _r in weapons[w].muzzles]
        _req(bool(points), f'{unit.key}: arm {arm.key} has no muzzle')
        out[f'xm_{arm.key}'] = [{'bone': arm.holder_bone, 'point': [float(c) for c in p]} for p in points]
    return out


def material_maps(m: dict, stem: str, folder: str, imgs: dict) -> None:
    """A folder material `m` told of its source's specular and emissive maps (written as textures/<stem>_<kind>.png
    under `folder` where not there yet) and the resampling its maps want (MIN_SIDE): the specular map its roughness
    and metalness, a lit emissive map (a texel over LIT) its light mask, on the light template (wt_tracked LIGHT)."""
    import numpy as np
    for kind in ('specular', 'emissive'):
        if kind not in imgs or (kind == 'emissive' and int(np.asarray(imgs[kind]).max()) <= LIT):
            continue
        rel = f'textures/{stem}_{kind}.png'
        if not os.path.isfile(os.path.join(folder, rel)):
            imgs[kind].save(os.path.join(folder, rel), optimize=True)
        m[kind] = rel
    if m.get('emissive'):
        m['template'] = 'light'
    m['min_side'] = MIN_SIDE


def finish_materials(materials: list[dict], staging: str, out: str) -> None:
    """prepare()'s materials (the body's and the two track ones, each on its source's diffuse) given the source's
    other maps (material_maps): a track keeps its native template (it is the belt's scrolled material) and only takes
    the resampling."""
    from PIL import Image
    for m in materials:
        stem = os.path.basename(m['albedo']).rsplit('.', 1)[0]
        if m['template'].startswith('v603_kyata'):
            m['min_side'] = MIN_SIDE
            continue
        imgs = {}
        for kind in ('specular', 'emissive'):
            p = os.path.join(staging, f'{stem}_{kind}.png')
            if os.path.isfile(p):
                with Image.open(p) as im:
                    imgs[kind] = im.convert('L')
        material_maps(m, stem, out, imgs)


def unit_material(packs: xp.Packs, source: str, stem: str, out: str, entry: dict) -> dict:
    """`entry` (a folder material: its name, its template where the family's builder takes one) given its source
    material's maps as textures/<stem>.png (the diffuse map: 'albedo'), textures/<stem>_normal.png (DirectX green
    already, xm_model.normal_rgb: 'normal', where the material script declares one) and its specular / emissive maps
    (material_maps): every family's material, as the tracked ones' (finish_materials)."""
    imgs = xm.texture_images(packs, source)
    entry['albedo'] = f'textures/{stem}.png'
    imgs['diffuse'].save(os.path.join(out, entry['albedo']), optimize=True)
    if 'normal' in imgs:
        entry['normal'] = f'textures/{stem}_normal.png'
        imgs['normal'].save(os.path.join(out, entry['normal']), optimize=True)
    material_maps(entry, stem, out, imgs)
    return entry


def part_arrays(um: xm.UnitModel, P: np.ndarray, sel: np.ndarray) -> tuple[np.ndarray, ...]:
    """(positions, normals, uvs, triangles) of the triangles `sel` of `um` (P: its positions as placed), one vertex a
    mesh vertex they use, with the mesh's own normals (its normal maps were baked on them, as the tracked folders'
    prep_wt_tracked.Source.normals; xm_model.load refuses a submesh without)."""
    _req(um.normals is not None, f'{um.entity}: no mesh normals')
    idx, inv = np.unique(um.triangles[sel], return_inverse=True)
    return P[idx], um.normals[idx], um.uvs[idx], inv.reshape(-1, 3)


def prepare_tracked(packs: xp.Packs, unit: xm_units.Unit, out_root: str) -> dict:
    out = os.path.join(out_root, xm_units.folder(unit.key))
    with tempfile.TemporaryDirectory(prefix='prep_xmorph_') as staging:
        v, src, report = tracked(packs, unit, staging)
        if os.path.isdir(out):
            shutil.rmtree(out)
        os.makedirs(out)
        info = prep.prepare(v, src, out)
        finish_materials(info['materials'], staging, out)
    _req(not info['winding_flipped'], f'{unit.key}: the hull winds clockwise (the frame change is a rotation)')
    info['muzzles'].update(arm_muzzles(packs, unit))
    # the arms' own turrets: two visual leaves of the hull each, at the blueprint's yaw and pitch bones' binds
    um = model(packs, unit)
    for k, (ty, tp) in report['turrets'].items():
        for name, src in zip(xm_units.turret_bones(k), (ty, tp)):
            info['visual_bones'].append({'name': name, 'parent': 'body', 'origin': [float(c) for c in um.bind[src] * SCALE]})
    # the conversion's record (wt_tracked reads neither key)
    info['xmorph'] = {**report, 'scale': SCALE}
    with open(os.path.join(out, 'model.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(info, f, indent=1, sort_keys=False)
        f.write('\n')
    with open(os.path.join(out, 'LICENSE.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(LICENSE.format(title=v.title, entity=f'entities/units/{unit.entity}.ent', mesh=report['mesh']))
    return info


# ------------------------------------------------------------------------------------------ cars

CAR_FORMAT = 1           # model.json 'format' of a car folder: pylib/car_model.py refuses another


def axle_bones(n: int) -> list[str]:
    """The V512's wheel bones of n axles a side, front to rear (without the side): the front axle its steered pair
    (tireF), the rear one its driven pair (tireB), the axles between them drawn only (tireM1.., car_model's visual
    bones: they turn at their own radius, car_base_draw_wheel_info)."""
    _req(n >= 2, f'{n} axles')
    return ['tireF', *(f'tireM{k}' for k in range(1, n - 1)), 'tireB']


def prepare_car(packs: xp.Packs, unit: xm_units.Unit, out_root: str) -> dict:
    """An unarmed vehicle (the 'car' family: pylib/car_model.py builds it on the V512's chassis) as a car folder:
    <out>/xm_<name>/ model.json (CAR_FORMAT), model.npz (p<k>_pos / _nrm / _uv / _tri a part, as the tracked folders'),
    textures/, LICENSE.txt. Its parts: each wheel (wheels(): the hull's round pieces on the ground) on its axle's bone
    (axle_bones), the rest on 'body'. Every bone of the unit's skeleton is the hull's (a car has no turret)."""
    um = xm.load(packs, unit.entity)
    bone = {b: 'body' for b in um.bones}
    w = wheels(um, bone)
    n = len(w['sides']['l'])
    tri_bone = np.full(len(um.triangles), 'body', dtype=object)
    gear = {}
    for side in 'lr':
        for name, wheel in zip(axle_bones(n), w['sides'][side]):
            tri_bone[wheel['tris']] = f'{name}_{side}'
            gear[f'{name}_{side}'] = {'centre': [float(c) * SCALE for c in wheel['centre']],
                                      'radius': wheel['radius'] * SCALE, 'half': wheel['half'] * SCALE}
    P = um.positions.astype(np.float64) * SCALE
    out = os.path.join(out_root, xm_units.folder(unit.key))
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, 'textures'))
    materials = []
    for m in um.materials:
        stem = m.split('/')[-1]
        materials.append(unit_material(packs, m, stem, out, {'name': f'xm_{stem}'}))
    arrays: dict[str, np.ndarray] = {}
    parts = []
    for b, mat in sorted({(b, int(m)) for b, m in zip(tri_bone, um.tri_material)}):
        sel = np.flatnonzero((tri_bone == b) & (um.tri_material == mat))
        pos, nrm, uv, tri = part_arrays(um, P, sel)
        k = len(parts)
        arrays[f'p{k}_pos'] = pos.astype(np.float32)
        arrays[f'p{k}_nrm'] = nrm.astype(np.float32)
        arrays[f'p{k}_uv'] = uv.astype(np.float32)
        arrays[f'p{k}_tri'] = tri.astype(np.uint32)
        parts.append({'name': f'{b}.{materials[mat]["name"]}', 'bone': b, 'material': mat, 'triangles': int(len(sel)),
                      'vertices': int(len(pos))})
    np.savez_compressed(os.path.join(out, 'model.npz'), **arrays)
    title = f'{unit.title_en or unit.key} (X-Morph: Defense)'
    info = {'format': CAR_FORMAT, 'kind': unit.key, 'title': title,
            'source': f'X-Morph: Defense (EXOR Studios), entities/units/{unit.entity}.ent',
            'prepared_from': os.path.basename(um.mesh_path), 'materials': materials, 'parts': parts,
            'wheels': gear, 'bounds': [P.min(0).tolist(), P.max(0).tolist()], 'triangles': int(len(um.triangles)),
            'xmorph': {'entity': unit.entity, 'mesh': um.mesh_path, 'axles': n, 'scale': SCALE}}
    with open(os.path.join(out, 'model.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(info, f, indent=1)
        f.write('\n')
    with open(os.path.join(out, 'LICENSE.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(LICENSE.format(title=title, entity=f'entities/units/{unit.entity}.ent', mesh=um.mesh_path))
    return info


# ------------------------------------------------------------------------------------------ emplacements

ROLES = {'body': 'base', 'cannon_main': 'turret', 'cannon_l': 'gun', 'cannon_slide_l': 'gun', 'cannon_slide_r': 'gun'}


def prepare_emplacement(packs: xp.Packs, unit: xm_units.Unit, out_root: str) -> dict:
    """An emplacement (a fort's gun) into tools/prep_glb_model.py's folder format, which pylib/emplacement_model.py
    puts on its fortified base: the rig's bones (rig()) as roles (the hull's: base, the turret's: turret, the gun's:
    gun), one part a role and material; the pivots off the skeleton (the turret's yaw bone its ring, the gun's pitch
    bone its trunnion) and the main weapon's mouths."""
    import prep_glb_model as glb
    um = xm.load(packs, unit.entity)
    r = rig(um, unit.key)
    out = os.path.join(out_root, xm_units.folder(unit.key))
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, 'textures'))
    glb.plating(out)
    role = np.asarray([ROLES[r['bone'][b]] for b in um.tri_bone], dtype=object)
    P = um.positions * SCALE
    materials, arrays, parts = [], {}, []
    for mi, m in enumerate(um.materials):
        stem = f'{unit.key}_{mi}'
        materials.append(unit_material(packs, m, stem, out, {'name': f'edf6vc_{stem}', 'template': 'v603_body',
                                                              'source': m}))
    for rl in glb.ROLES:
        for mi in range(len(um.materials)):
            sel = np.flatnonzero((role == rl) & (um.tri_material == mi))
            if not len(sel):
                continue
            pos, nrm, uv, t = part_arrays(um, P, sel)
            k = len(parts)
            arrays[f'p{k}_pos'] = pos.astype(np.float32)
            arrays[f'p{k}_nrm'] = nrm.astype(np.float32)
            arrays[f'p{k}_uv'] = uv.astype(np.float32)   # Ogre's top-left origin, as the folders keep them
            arrays[f'p{k}_tri'] = t.astype(np.uint32)
            parts.append({'name': f'{rl}.{materials[mi]["name"]}', 'role': rl, 'material': mi,
                          'triangles': int(len(sel)), 'vertices': int(len(pos))})
    _req({p['role'] for p in parts} >= {'base', 'turret', 'gun'}, f'{unit.key}: a role without mesh {parts}')
    yaw, pitch = um.bind[r['yaw']] * SCALE, um.bind[r['pitch']] * SCALE
    mouths = {s: [float(c) for c in r['mouths'][s] * SCALE] for s in ('left', 'right')}
    pivots = {'ring': [float(yaw[0]), float(yaw[2])], 'trunnion': [float(pitch[1]), float(pitch[2])], 'muzzles': mouths}
    np.savez_compressed(os.path.join(out, 'model.npz'), **arrays)
    used = np.unique(um.triangles)
    info = {'format': glb.FORMAT, 'kind': unit.key, 'title': f'{unit.title_en or unit.key} (X-Morph: Defense)',
            'prepared_from': um.mesh_path, 'scale': SCALE, 'yaw': 0.0, 'materials': materials, 'parts': parts,
            'pivots': pivots, 'triangles': int(sum(p['triangles'] for p in parts)),
            'size': (P[used].max(0) - P[used].min(0)).tolist(),
            'xmorph': {'entity': unit.entity, 'weapon': r['weapon'], 'yaw': r['yaw'], 'pitch': r['pitch'],
                       'muzzles': r['muzzle_names'], 'bones': {b: r['bone'][b] for b in um.bones}}}
    with open(os.path.join(out, 'model.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(info, f, indent=1)
        f.write('\n')
    with open(os.path.join(out, 'LICENSE.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(LICENSE.format(title=info['title'], entity=f'entities/units/{unit.entity}.ent', mesh=um.mesh_path))
    return info


# ------------------------------------------------------------------------------------------ aircraft

ROTOR = re.compile(r'(^|_)rotor')
COAXIAL = 0.3        # m: two rotors' axes this close (and parallel) are one rotor (the medium heli's coaxial pair)
MIRROR = 0.3         # m: a rotor's centre this close to another's mirrored in x is its partner across the airframe
MAIN, TAIL = 'rotor', 'tailRotor'   # the V506's spun bones (its CAS: rotor about its local y, tailRotor about its x)


def rotor_groups(um: xm.UnitModel, scale: float) -> list[dict]:
    """The airframe's rotors: every rotor bone with mesh and the bones under it (a hub's blades), coaxial ones merged;
    each {'bones', 'centre' (EDF, metres at `scale`), 'axis' (unit, EDF: the disc's normal, the least spread of its
    vertices), 'radius'}, in skeleton order."""
    have = set(um.tri_bone)
    tops = [b for b in um.bones if ROTOR.search(b) and not any(ROTOR.search(a) for a in _ancestors(um, b))]
    groups = []
    for b in tops:
        bones = [x for x in um.subtree(b) if x in have]
        p = um.bone_points(bones) * scale
        if len(p) < 3:
            continue
        c = p.mean(0)
        _w, v = np.linalg.eigh(np.cov((p - c).T))
        axis = v[:, 0] / np.linalg.norm(v[:, 0])
        groups.append({'bones': bones, 'centre': c, 'axis': axis, 'points': p})
    merged: list[dict] = []
    for g in groups:
        for m in merged:
            d = g['centre'] - m['centre']
            if abs(float(g['axis'] @ m['axis'])) > 0.95 and np.linalg.norm(d - (d @ m['axis']) * m['axis']) < COAXIAL:
                m['bones'] += g['bones']
                m['points'] = np.vstack([m['points'], g['points']])
                break
        else:
            merged.append(dict(g))
    for m in merged:
        p, a = m.pop('points'), m['axis']
        m['centre'] = p.mean(0)
        r = (p - m['centre']) - np.outer((p - m['centre']) @ a, a)
        m['radius'] = float(np.linalg.norm(r, axis=1).max())
    return merged


def spun_rotors(groups: list[dict]) -> tuple[dict | None, dict | None]:
    """(main, tail): the two rotors the V506's animation spins. The main rotor is the biggest; the tail its partner across
    the airframe where it has one (the gunship's rotor pairs: both sides turn), else the biggest rotor without a partner
    (the heavy heli's tail propeller, the transport's rear rotor). The rest stay still (the V506 animates its own two)."""
    if not groups:
        return None, None
    def partner(g: dict) -> dict | None:  # noqa: E306
        m = g['centre'] * np.array([-1.0, 1.0, 1.0])
        return next((h for h in groups if h is not g and np.linalg.norm(h['centre'] - m) < MIRROR), None)
    main = max(groups, key=lambda g: g['radius'])
    tail = partner(main)
    if tail is None:
        rest = [g for g in groups if g is not main and partner(g) is None]
        tail = max(rest, key=lambda g: g['radius']) if rest else None
    return main, tail


def _frame(axis, slot: int) -> list[list[float]]:  # noqa: ANN001
    """Rows (left, up, ahead) of a rotor bone's frame whose row `slot` is `axis` (the V506 spins rotor about its y,
    tailRotor about its x): the frame nearest the airframe's, right-handed."""
    a = np.asarray(axis, dtype=np.float64)
    a = a / np.linalg.norm(a)
    rows = np.eye(3)
    if rows[slot] @ a < 0:
        a = -a
    rows[slot] = a
    # the airframe axis least along `axis` keeps its direction (less its part along it), the third completes the frame
    k0, k1 = sorted((k for k in range(3) if k != slot), key=lambda k: abs(np.eye(3)[k] @ a))
    rows[k0] = rows[k0] - (rows[k0] @ a) * a
    rows[k0] /= np.linalg.norm(rows[k0])
    rows[k1] = np.cross(rows[(k1 + 1) % 3], rows[(k1 + 2) % 3])
    _req(abs(np.linalg.det(rows) - 1.0) < 1e-6, f'rotor frame {rows.tolist()} is no rotation')
    return rows.tolist()


def blur_average(frames: list) -> np.ndarray:
    """The time average of an alpha-blended animated texture's RGBA frames (uint8 h x w x 4): what its loop leaves on
    whatever is behind it, averaged over the loop, is one alpha-blended texture's. Over a frame k (colour c_k, alpha
    a_k) the result is a_k c_k + (1 - a_k) dst, so over the loop mean(a) x (sum a_k c_k / sum a_k) + (1 - mean(a))
    dst: A = mean(a), RGB = the alpha-weighted mean colour (the plain mean where no frame covers the texel)."""
    stack = np.stack([np.asarray(im.convert('RGBA'), dtype=np.float64) for im in frames])
    _req(stack.ndim == 4 and stack.shape[0] >= 1, 'no frames')
    a = stack[..., 3:4] / 255.0
    w = a.sum(0)
    rgb = np.where(w > 0, (stack[..., :3] * a).sum(0) / np.maximum(w, 1e-12), stack[..., :3].mean(0))
    out = np.concatenate([rgb, a.mean(0) * 255.0], axis=-1)
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def rotor_blur(packs: xp.Packs, source: str, stem: str, out: str, entry: dict) -> dict:
    """`entry` (a see-through material: a heli rotor's blur, alpha blended and unlit in X-Morph,
    base/unlit_transparent_skinned) drawn as a translucent body material (model.json 'alpha', pylib/alpha_maps.py;
    wt_tracked ALPHA: snd_BRDF_Common_Alpha): its albedo textures/<stem>.png the time average of its animated texture's
    frames (blur_average: EDF6's materials show one texture, and the average is what the loop blends), its 'alpha' read
    off that average (alpha_maps.classify: a blend, the source's coverage in A). The frames themselves are kept, as
    textures/<stem>_frame<k>.png (RGBA, xm_model.anim_frames), under 'transparent' {'blend': 'alpha', 'frames': [...],
    'frame_time': s}: the record of what the average is of."""
    import alpha_maps
    from PIL import Image
    frames, period = xm.anim_frames(packs, source)
    rels = []
    for k, im in enumerate(frames):
        rels.append(f'textures/{stem}_frame{k}.png')
        im.save(os.path.join(out, rels[-1]), optimize=True)
    entry['transparent'] = {'blend': 'alpha', 'frames': rels, 'frame_time': period}
    avg = blur_average(frames)
    alpha = alpha_maps.classify(avg[..., 3])
    _req(alpha is not None and alpha['mode'] == alpha_maps.BLEND,
         f'{source}: its frames\' average is not translucent ({alpha}): not a rotor blur')
    entry['albedo'] = f'textures/{stem}.png'
    Image.fromarray(avg, 'RGBA').save(os.path.join(out, entry['albedo']), optimize=True)
    entry['alpha'] = alpha
    entry['min_side'] = MIN_SIDE
    return entry


def two_sided(pos: np.ndarray, nrm: np.ndarray, uv: np.ndarray, tri: np.ndarray) -> tuple[np.ndarray, ...]:
    """A see-through part seen from both sides: X-Morph's camera looks down on its units and Ogre culls back faces
    (base/unlit declares no cull_hardware), so a blur may be one quad facing up (the medium heli's), which EDF6's camera
    sees from under too. A part all of whose faces point one way (no face against another) gets each face again, wound
    the other way, on vertices of its own with the normals turned; one with faces both ways (the small heli's two quads
    back to back) is left as it is."""
    f = np.cross(pos[tri[:, 1]] - pos[tri[:, 0]], pos[tri[:, 2]] - pos[tri[:, 0]])
    f = f / np.maximum(np.linalg.norm(f, axis=1, keepdims=True), 1e-12)
    if len(f) and float((f @ f.T).min()) < -0.5:
        return pos, nrm, uv, tri
    n = len(pos)
    return (np.vstack([pos, pos]), np.vstack([nrm, -nrm]), np.vstack([uv, uv]),
            np.vstack([tri, tri[:, ::-1] + n]))


def prepare_air(packs: xp.Packs, unit: xm_units.Unit, out_root: str) -> dict:
    """An aircraft (a heli or a jet) into the folder pylib/xm_air_model.py builds its V506 model from: one part a bone
    and material (xm_hull: the airframe; rotor / tailRotor: the two rotors the V506 animation spins, spun_rotors), with
    the mesh's own normals (part_arrays), each spun rotor's centre and frame, every attachment's point (the weapons'
    muzzles, the exits, the engines), the blueprint's weapons and the materials' maps (unit_material: the diffuse, normal,
    specular and emissive maps; a rotor blur's frames, rotor_blur)."""
    um = xm.load(packs, unit.entity)
    # stood on its lowest point (the game's origin is on the ground where it makes a vehicle: vcobjects.on_origin); the
    # small heli hangs 0.72 m under X-Morph's ground
    scale = xm_units.AIR_SCALE
    lift = -float(um.positions[np.unique(um.triangles)][:, 1].min()) * scale
    um.positions = um.positions + np.array([0.0, lift / scale, 0.0])
    out = os.path.join(out_root, xm_units.folder(unit.key))
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, 'textures'))
    groups = rotor_groups(um, scale) if unit.family == 'heli' else []
    main, tail = spun_rotors(groups)
    bone_of = {b: 'xm_hull' for b in um.bones}
    rotors = {}
    for name, g, slot in ((MAIN, main, 1), (TAIL, tail, 0)):
        if g is None:
            continue
        for b in g['bones']:
            bone_of[b] = name
        rotors[name] = {'centre': [float(c) for c in g['centre']], 'frame': _frame(g['axis'], slot),
                        'radius': round(g['radius'], 3), 'from': g['bones']}
    still = [{'from': g['bones'], 'centre': [round(float(c), 3) for c in g['centre']], 'radius': round(g['radius'], 3)}
             for g in groups if g is not main and g is not tail]
    P = um.positions * scale
    materials, arrays, parts, see_through = [], {}, [], []
    for mi, m in enumerate(um.materials):
        stem = f'{unit.key}_{mi}'
        if 'transparent' in (xm.material_node(packs, m).get('type') or ''):
            # a rotor's blur (a quad or two in an animated see-through texture, base/unlit_transparent_skinned): a
            # translucent material (rotor_blur), its mesh seen from both sides (two_sided)
            see_through.append(m)
            materials.append(rotor_blur(packs, m, stem, out, {'name': f'xm_{mi}', 'source': m}))
            continue
        materials.append(unit_material(packs, m, stem, out, {'name': f'xm_{mi}', 'source': m}))
    tri_bone = np.asarray([bone_of[b] for b in um.tri_bone], dtype=object)
    for bone in ('xm_hull', MAIN, TAIL):
        for mi in range(len(um.materials)):
            sel = np.flatnonzero((tri_bone == bone) & (um.tri_material == mi))
            if not len(sel):
                continue
            pos, nrm, uv, t = part_arrays(um, P, sel)
            if materials[mi].get('transparent'):
                pos, nrm, uv, t = two_sided(pos, nrm, uv, t)
            k = len(parts)
            arrays[f'p{k}_pos'] = pos.astype(np.float32)
            arrays[f'p{k}_nrm'] = nrm.astype(np.float32)
            arrays[f'p{k}_uv'] = uv.astype(np.float32)   # Ogre's top-left origin
            arrays[f'p{k}_tri'] = t.astype(np.uint32)
            parts.append({'bone': bone, 'material': mi, 'triangles': int(len(t)), 'vertices': int(len(pos))})
    _req(any(p['bone'] == 'xm_hull' and not materials[p['material']].get('transparent') for p in parts),
         f'{unit.key}: no airframe mesh')
    points = {a: [round(float(c), 4) for c in um.point(a) * scale + np.array([0.0, lift, 0.0])] for a in sorted(um.attachments)}
    weapons = [{'name': w.name, 'turret': w.turret, 'muzzles': [m for m, _r in w.muzzles]} for w in um.weapons()]
    np.savez_compressed(os.path.join(out, 'model.npz'), **arrays)
    used = np.unique(um.triangles)
    lo, hi = P[used].min(0), P[used].max(0)
    info = {'format': 1, 'kind': unit.key, 'family': unit.family, 'title': f'{unit.title_en or unit.key} (X-Morph: Defense)',
            'prepared_from': um.mesh_path, 'scale': scale, 'lift': round(lift, 4), 'materials': materials, 'parts': parts, 'rotors': rotors,
            'still_rotors': still, 'transparent_materials': see_through, 'attachments': points, 'weapons': weapons,
            'triangles': int(sum(p['triangles'] for p in parts)),
            'bounds': [lo.tolist(), hi.tolist()], 'normals': 'source',
            'size': (hi - lo).tolist(), 'xmorph': {'entity': unit.entity, 'bones': {b: bone_of[b] for b in um.bones}}}
    with open(os.path.join(out, 'model.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(info, f, indent=1)
        f.write('\n')
    with open(os.path.join(out, 'LICENSE.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(LICENSE.format(title=info['title'], entity=f'entities/units/{unit.entity}.ent', mesh=um.mesh_path))
    return info


# ------------------------------------------------------------------------------------------ walkers

WALKER_FORMAT = 1    # pylib/xm_rig.py FORMAT


def prepare_walker(packs: xp.Packs, unit: xm_units.Unit, out_root: str) -> dict:
    """A walker (a mech, the infantry's powered suit) into the folder pylib/xm_rig.py puts on its EDF host's skeleton:
    the model as the game has it (its frame turned to EDF's, metres), one part a bone and material (X-Morph's units are
    rigid pieces), the skeleton's bind points and parents, the attachments (every muzzle among them) and the weapons'
    muzzle lists. Nothing here knows the host: which X-Morph bone rides which host bone is xm_rig.RIGS'."""
    um = xm.load(packs, unit.entity)
    out = os.path.join(out_root, xm_units.folder(unit.key))
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, 'textures'))
    P = um.positions * SCALE
    materials, arrays, parts = [], {}, []
    for mi, m in enumerate(um.materials):
        stem = f'{unit.key}_{mi}'
        materials.append(unit_material(packs, m, stem, out, {'name': f'edf6vc_{stem}', 'source': m}))
    for b in um.bones:
        for mi in range(len(um.materials)):
            sel = np.flatnonzero((um.tri_bone == b) & (um.tri_material == mi))
            if not len(sel):
                continue
            pos, nrm, uv, t = part_arrays(um, P, sel)
            k = len(parts)
            arrays[f'p{k}_pos'] = pos.astype(np.float32)
            arrays[f'p{k}_nrm'] = nrm.astype(np.float32)
            arrays[f'p{k}_uv'] = uv.astype(np.float32)   # Ogre's top-left origin, as the folders keep them
            arrays[f'p{k}_tri'] = t.astype(np.uint32)
            parts.append({'name': f'{b}.{materials[mi]["name"]}', 'bone': b, 'material': mi,
                          'triangles': int(len(sel)), 'vertices': int(len(pos))})
    _req(bool(parts), f'{unit.key}: no mesh')
    np.savez_compressed(os.path.join(out, 'model.npz'), **arrays)
    used = np.unique(um.triangles)
    info = {'format': WALKER_FORMAT, 'kind': unit.key, 'family': unit.family,
            'title': f'{unit.title_en or unit.key} (X-Morph: Defense)', 'prepared_from': um.mesh_path, 'scale': SCALE,
            'materials': materials, 'parts': parts,
            'bones': [{'name': b, 'parent': um.parent[b], 'point': [float(c) for c in um.bind[b] * SCALE]}
                      for b in um.bones],
            'attachments': {n: {'bone': parent, 'point': [float(c) for c in um.point(n) * SCALE]}
                            for n, (parent, _o) in sorted(um.attachments.items())},
            'weapons': [{'name': w.name, 'turret': w.turret, 'muzzles': [m for m, _r in w.muzzles]} for w in um.weapons()],
            'triangles': int(sum(p['triangles'] for p in parts)),
            'size': (P[used].max(0) - P[used].min(0)).tolist(), 'entity': unit.entity}
    with open(os.path.join(out, 'model.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(info, f, indent=1)
        f.write('\n')
    with open(os.path.join(out, 'LICENSE.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(LICENSE.format(title=info['title'], entity=f'entities/units/{unit.entity}.ent', mesh=um.mesh_path))
    return info


PREPARERS = {'tracked': prepare_tracked, 'wheeled': prepare_tracked, 'emplacement': prepare_emplacement, 'heli': prepare_air,
             'jet': prepare_air, 'car': prepare_car, 'mech': prepare_walker, 'infantry': prepare_walker}


def select(family: str, names: list[str]) -> list[xm_units.Unit]:
    # the family's rows that name a `like` (a V603 unit's EDF counterpart: one that has none is not ported yet); the
    # other families' rows need none (xm_units' registry check), their ported ones
    units = [u for u in xm_units.UNITS.values() if u.family == family and
             (u.like if u.family in xm_units.V603 else u.status == 'ported')]
    if not names:
        return units
    want = {n if n.startswith('xm_') else 'xm_' + n for n in names}
    unknown = want - {u.key for u in units}
    _req(not unknown, f'not {family} units: {sorted(unknown)}')
    return [u for u in units if u.key in want]


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('family', choices=sorted(PREPARERS))
    ap.add_argument('units', nargs='*', help='unit keys (default: the whole family)')
    ap.add_argument('--out', default=om.DEV_MODELS, help=f'the models root (default {om.DEV_MODELS})')
    ap.add_argument('--game', default=xp.STEAM_DIR, help='the X-Morph: Defense folder')
    a = ap.parse_args(argv)
    packs = xp.Packs(a.game)
    try:
        for u in select(a.family, a.units):
            info = PREPARERS[a.family](packs, u, a.out)
            print(json.dumps({k: info[k] for k in ('kind', 'triangles', 'materials', 'origins', 'muzzles', 'pivots', 'wheels')
                              if k in info} | {'parts': len(info['parts'])}, indent=1, default=str))
    finally:
        packs.close()
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
