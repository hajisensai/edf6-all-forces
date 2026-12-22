"""Measure a built land battleship pack against its model, and an earlier pack for comparison.

    python tools/landship_report.py <land-battleship.glb> <bundle> [--old <earlier bundle>]

Independent of the fitting code where it matters: barrels are swept against the raw hull surface, and bones, clips and
muzzles are read back from the packed files.
"""
from __future__ import annotations

import argparse
import json
import re
from pathlib import Path

import _paths  # noqa: F401
import gltf
import land_battleship  # noqa: F401
import landship_airlift
import landship_layout
import landship_motion
import mdb
import numpy as np

OBJECT = 'OBJECT/EDF6VC_LAND_BATTLESHIP'
OLD_PITCH = 8.1  # the packs before revision 1222 tilted house and barrels together by up to this


def hull_model(bundle):
    archive = mdb.rab_read((bundle / f'{OBJECT}.MRAB').read_bytes())
    return mdb.mdb_read(next(f.data for f in archive.files if f.name.lower() == 'edf6vc_land_battleship.mdb'))


def lowest_table():
    text = landship_layout.HEADER.read_text(encoding='utf-8')
    body = text.split('lowest[gunCount][bearings]={')[1].split('};')[0]
    return np.array([[int(v) for v in row.split(',') if v.strip()] for row in re.findall(r'\{([^{}]+)\}', body)])


def floors(row):
    """landship_guns.h floorAt at the measured bearings."""
    return np.max([np.roll(row, 1), row, np.roll(row, -1)], axis=0)


def penetration(gun, hull, yaw, pitch, whole=False):
    """How deep (m) the hull's surface reaches into the gun's barrels in this pose."""
    station, wide, low, high = gun.shape
    y, p = np.radians(yaw), np.radians(pitch)
    ahead, right = np.array((np.sin(y), 0., np.cos(y))), np.array((np.cos(y), 0., -np.sin(y)))
    aim = ahead * np.cos(p) + (0., np.sin(p), 0.)
    up = np.cross(aim, right)
    start = np.array((0., gun.trunnion[1], 0.)) + ahead * gun.trunnion[2]
    if whole:  # about the turret's floor instead of the trunnions
        start = up * gun.trunnion[1] + aim * gun.trunnion[2]
    local = hull - start
    along, height, side = local @ aim, local @ up, local @ right
    index = np.floor(along / station).astype(int)
    inside = (index >= 0) & (index < len(wide))
    index, height, side = index[inside], height[inside], side[inside]
    if not len(index):
        return 0.
    across = np.abs(side[:, None] - [b[0] for b in gun.bores]).min(axis=1)
    depth = np.minimum(wide[index] - across, np.minimum(high[index] - height, height - low[index]))
    return max(0., float(depth.max()))


def guns(scene, layout):
    hull = landship_layout.sample(scene.positions, scene.triangles[layout.owner == 0], .35)
    table = lowest_table()
    out = {}
    for i, gun in enumerate(layout.guns):
        gun.shape = landship_layout.profile(scene.positions[np.unique(scene.triangles[gun.barrels])], gun)
        near = landship_layout._frame(hull, gun)
        near = near[np.hypot(near[:, 0], near[:, 2]) < gun.trunnion[2] + gun.bores[0][1] + 1.]
        near = near[~((np.hypot(near[:, 0], near[:, 2]) < gun.ring[0]) & (near[:, 1] < gun.ring[1]))]
        low = floors(table[i])
        yaws = np.arange(landship_layout.YAW_BINS) * landship_layout.YAW_STEP
        now = [penetration(gun, near, y, e) for y, e in zip(yaws, low)]
        row = {'stowed_elevation': float(max(0., low[0])), 'floor_min_max': [int(low.min()), int(low.max())],
               'high': gun.hi, 'deepest_m': round(max(now), 3)}
        if gun.kind == 'main':
            level = [penetration(gun, near, y, 0., True) for y in yaws]
            down = [penetration(gun, near, y, -OLD_PITCH, True) for y in yaws]
            row['old_rule'] = {'level_m': round(max(level), 3), 'lowest_m': round(max(down), 3),
                               'bearings_inside_at_lowest': f'{sum(d > .02 for d in down)}/{len(yaws)}'}
        out[gun.name] = row
    return out


def tracks(bundle):
    out = {}
    clip = (bundle / f'{OBJECT}.CAS').read_bytes()
    for name in ('walk_f', 'walk_l', 'walk_r', 'walk_f_turn_l', 'walk_f_turn_r'):
        out[f'slip_deg_{name}'] = round(landship_motion.slip(clip, name), 2)
    return out


def rolling(scene, layout):
    """Belt surface speed over ground speed: 1 rolls, 0 slides. From the texture's own scale on the ground run."""
    out = {}
    for belt in layout.belts:
        tri = scene.triangles[belt.faces]
        z, t = scene.positions[tri][:, :, 2], scene.uvs[tri][:, :, belt.axis]
        y = scene.positions[tri][:, :, 1]
        ground = y.max(axis=1) < y.min() + 1.
        dz, dt, dy = ((v[ground][:, 1:] - v[ground][:, :1]) for v in (z, t, y))
        along = (np.abs(dz) > .15) & (np.abs(dy) < .06 * np.abs(dz))
        # The cleat at z keeps its place on the ground while the hull moves ahead: u(z - ds) + scroll = u(z).
        per_metre = float((dz[along] * dt[along]).sum() / (dz[along] ** 2).sum())
        out[f'UV{belt.sheet} x={belt.across:+.1f}'] = round(belt.rate / per_metre, 3)
    return out


def thrusters(layout, md):
    """Distance from each part to the pin its housing carries in the model, in the pack's bones and in the plugin."""
    world = mdb.bind_world(md)
    text = landship_layout.HEADER.read_text(encoding='utf-8')
    out = {}
    for key, pin, _ in landship_airlift.sockets(layout):
        out[key] = round(float(np.linalg.norm(world[mdb.bone_named(md, 'ls_' + key)][12:15] - pin)), 3)
    plugin = [float(np.linalg.norm(np.add([float(v.rstrip('f')) for v in re.search(
        r'\{([^{}]+)\},  // ' + key + '\n', text)[1].split(',')[:3]], (0., landship_layout.BODY_PIVOT, 0.)) - pin))
        for key, pin, _ in landship_airlift.sockets(layout)]
    return {'bones_max_m': max(out.values()), 'plugin_max_m': round(max(plugin), 3)}


def strays(md):
    """Transport and lift bones that carry geometry from elsewhere."""
    world, faces, worst = mdb.bind_world(md), 0, 0.
    names = {b.index: md.name_of(b.name) for b in md.bones}
    limit = {i: v for i, n in names.items() for k, v in landship_airlift.REACH.items()
             if n.startswith(k) and k != 'ls_row_'}
    for obj in md.objects:
        for mesh in obj.meshes:
            joint = next(e for e in mesh.elems if e.name.lower() == 'blendindices')
            place = next(e for e in mesh.elems if e.name.lower() == 'position')
            bones = np.frombuffer(mesh.vdata, 'u1').reshape(-1, mesh.vsize)[:mesh.nverts, joint.offset]
            points = np.array(mdb.read_elem(mesh, place.name, place.channel))[:, :3]
            far = np.zeros(mesh.nverts, bool)
            for i in set(np.unique(bones)) & set(limit):
                on = bones == i
                away = np.linalg.norm(points[on] - world[i][12:15], axis=1)
                far[on] = away > limit[i]
                worst = max(worst, float(away.max())) if limit[i] < 100 else worst
            index = np.frombuffer(mesh.indices, '<u2').reshape(-1, 3)
            faces += int(far[index].any(axis=1).sum())
    return {'stray_triangles': faces, 'farthest_vertex_m': round(worst, 2)}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('glb', type=Path)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('--old', type=Path)
    args = parser.parse_args()
    scene = gltf.read(str(args.glb))
    layout = landship_layout.measure(scene, arcs=False)
    for gun in layout.guns:
        gun.hi = landship_layout.LIMITS[gun.kind]
    report = {'guns': guns(scene, layout), 'belt_roll_per_ground': rolling(scene, layout)}
    for name, bundle in (('old', args.old), ('new', args.bundle)):
        if bundle is None:
            continue
        md = hull_model(bundle)
        report[name] = {'tracks': tracks(bundle), 'thruster_to_pin': thrusters(layout, md),
                        'transports': strays(md),
                        'hull_collision': json.loads((bundle / 'land-battleship-build.json').read_bytes()).get('hull_collision')
                        if (bundle / 'land-battleship-build.json').is_file() else None}
    print(json.dumps(report, indent=1))


if __name__ == '__main__':
    main()
