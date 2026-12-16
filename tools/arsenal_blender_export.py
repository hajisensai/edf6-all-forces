"""Read the Arsenal Bird Blender scenes in a separate Blender process."""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

import bpy


MATERIALS = {
    'aias_Tiled_Inst - AC7': ('arsb_tiled', 'p_aias_tiled_body'),
    'aias_Blend_Inst - AC7': ('arsb_unique', 'p_aias_unique_body'),
    'm101_00_Inst - AC7': ('m101', 'm101_00'),
}


def game_axes(v):
    return (float(v.y), float(v.z), float(v.x))


def require_mesh(scene, name):
    obj = scene.objects.get(name)
    if obj is None or obj.type != 'MESH' or obj.data.uv_layers.active is None:
        raise ValueError(f'{scene.name}: expected a UV-mapped mesh named {name}')
    return obj


def propeller_parts(objects):
    """Order the two blade groups at each mount by game-space x, then front to back."""
    for engine, obj in enumerate(sorted(objects, key=lambda o: o.matrix_world.translation.y)):
        modifier = next((m for m in obj.modifiers if m.type == 'ARMATURE'), None)
        if modifier is None or modifier.object is None:
            raise ValueError(f'{obj.name}: no propeller armature')
        rig = modifier.object
        pivots = []
        for source in ('AutoRotation01', 'AutoRotation02'):
            bone = rig.data.bones.get(source)
            if bone is None or obj.vertex_groups.get(source) is None:
                raise ValueError(f'{obj.name}: missing propeller bone or vertex group {source}')
            pivots.append((source, game_axes(rig.matrix_world @ bone.head_local)))
        entries = {source: (f'ab_prop{2 * engine + i:02}', p)
                   for i, (source, p) in enumerate(sorted(pivots, key=lambda item: -item[1][2]))}
        yield obj, entries


def model(out, name, parts, articulated=()):
    meshes = [(obj, {}) for obj in parts] + list(articulated)
    world = [[game_axes(obj.matrix_world @ v.co) for v in obj.data.vertices] for obj, _ in meshes]
    low = [min(v[i] for vertices in world for v in vertices) for i in range(3)]
    high = [max(v[i] for vertices in world for v in vertices) for i in range(3)]
    size = [hi - lo for lo, hi in zip(low, high)]
    axis, extent = (0, 106.56) if name == 'arsenal_bird' else (2, 5.7)
    if size[axis] <= 0 or not all(math.isfinite(x) and x > 0.0 for x in size):
        raise ValueError(f'{name}: invalid model bounds {size}')
    scale = extent / size[axis]
    origin = ((low[0] + high[0]) * 0.5, low[1], (low[2] + high[2]) * 0.5)

    def position(p):
        return tuple((coordinate - offset) * scale for coordinate, offset in zip(p, origin))

    entries = {}
    materials = {}
    vertex_offset = corner_offset = triangles = 0
    with (out / f'{name}.obj').open('w', encoding='utf-8', newline='\n') as output:
        for (obj, prop), vertices in zip(meshes, world):
            mesh = obj.data
            mesh.calc_loop_triangles()
            transform = obj.matrix_world.to_3x3()
            mirror = transform.determinant() < 0
            normal_matrix = transform.inverted().transposed()
            normals = mesh.corner_normals
            uv = mesh.uv_layers.active.data
            output.writelines('v %.8f %.8f %.8f\n' % position(v) for v in vertices)
            groups = {g.index: prop[g.name][0] for g in obj.vertex_groups if g.name in prop}
            vertex_bones = []
            if groups:
                for v in mesh.vertices:
                    weights = [g for g in v.groups if g.group in groups and g.weight > 0.0]
                    vertex_bones.append(groups[max(weights, key=lambda g: g.weight).group] if weights else name)
            sections = {}
            for tr in mesh.loop_triangles:
                material = mesh.materials[tr.material_index].name
                target, image_stem = MATERIALS[material]
                materials[target] = image_stem
                bone = 'ab_dock' if obj.name == 'Docking module' else name
                if vertex_bones:
                    owners = [vertex_bones[i] for i in tr.vertices]
                    if name == 'arsenal_bird' and len(set(owners)) != 1:
                        raise ValueError(f'{obj.name}: a triangle crosses two propeller groups')
                    bone = max(owners, key=owners.count)
                sections.setdefault((bone, target), []).append(tr)
            for (bone, material), faces in sections.items():
                print(f'o {bone}\nusemtl {material}', file=output)
                for tr in faces:
                    corners = []
                    order = (0, 2, 1) if mirror else (0, 1, 2)
                    loops = [tr.loops[i] for i in order]
                    tile_u = math.floor(min(uv[i].uv.x for i in loops) + 1e-6)
                    tile_v = math.floor(min(uv[i].uv.y for i in loops) + 1e-6)
                    for i, loop in zip(order, loops):
                        u, v = uv[loop].uv
                        print('vt %.8f %.8f' % (u - tile_u, v - tile_v), file=output)
                        print('vn %.8f %.8f %.8f' % game_axes((normal_matrix @ normals[loop].vector).normalized()), file=output)
                        corner_offset += 1
                        corners.append(f'{vertex_offset + tr.vertices[i] + 1}/{corner_offset}/{corner_offset}')
                    print('f ' + ' '.join(corners), file=output)
                triangles += len(faces)
            vertex_offset += len(vertices)
            entries.update({bone: position(p) for bone, p in prop.values()})

    for material, stem in materials.items():
        for channel in ('d', 'n', 'mrec'):
            image = bpy.data.images.get(f'{stem}_{channel}') or bpy.data.images.get(f'{stem}_{channel.upper()}')
            if image is None or image.packed_file is None:
                raise ValueError(f'{name}: missing packed image {stem}_{channel}')
            (out / f'{material}_{channel}.raw').write_bytes(image.packed_file.data)
    record = {'bones': {name: {'parent': None, 'pivot': [0, 0, 0]}}, 'materials': sorted(materials),
              'size': [x * scale for x in size], 'polygons': triangles}
    if name == 'arsenal_bird':
        record.update(prop_pivots=entries, moving_dock=True)
    else:
        record['wing_pivots'] = {bone: (*p, math.copysign(math.radians(115), p[0])) for bone, p in entries.items()}
    return record


def main(source, output):
    bpy.ops.wm.open_mainfile(filepath=str(source), use_scripts=False, load_ui=False)
    carrier = bpy.data.scenes.get('Arsenal Bird')
    drone = bpy.data.scenes.get('MQ-101 - cinematic')
    if carrier is None or drone is None:
        raise ValueError('expected the Arsenal Bird and MQ-101 - cinematic scenes')
    bpy.context.window.scene = carrier
    carrier.frame_set(carrier.frame_start)
    hull = [require_mesh(carrier, name) for name in ('Airframe', 'Wing flaps', 'Docking module')]
    props = [require_mesh(carrier, f'Propeller {side}P{i}') for side in ('L', 'R') for i in range(1, 5)]
    carrier_entry = model(output, 'arsenal_bird', hull, propeller_parts(props))
    bpy.context.window.scene = drone
    drone.frame_set(drone.frame_start)
    aircraft = require_mesh(drone, 'MQ-101 - cinematic')
    rig = next(m.object for m in aircraft.modifiers if m.type == 'ARMATURE')
    wings = {}
    # The cinematic rig has a separate hinge, nested spar segments and
    # aileron on each side. Move the entire subtree with the in-game wing.
    for root in ('L_Wing_Fold', 'R_Wing_Fold'):
        hinge = rig.data.bones[root]
        pivot = game_axes(rig.matrix_world @ hinge.head_local)
        side = 'neg' if pivot[0] < 0 else 'pos'
        for bone in (hinge, *hinge.children_recursive):
            wings[bone.name] = (f'm101_wing_{side}', pivot)
    drone_entry = model(output, 'm101', [], [(aircraft, wings)])
    manifest = {'source': source.name, 'format': 'blender', 'models': {'arsenal_bird': carrier_entry, 'm101': drone_entry}}
    (output / 'arsenal_bird.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')


if __name__ == '__main__':
    args = sys.argv[sys.argv.index('--') + 1:]
    main(*(Path(arg).resolve() for arg in args))
