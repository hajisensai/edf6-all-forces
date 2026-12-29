"""Generate a private EDF6 MovingFortress from the supplied static land battleship GLB."""

from copy import deepcopy
from dataclasses import dataclass, replace
from io import BytesIO
import math

import numpy as np
from landship_motion import DECK_PORTS
from PIL import Image

import aircraft_collision
import c130_model
import cas_pose
import dsgo
import gltf
import hkfile
import hkshape
import landship_collision
import landship_layout
import landship_revision
import mab_legacy
import mdb
import model_lod
import model_pieces
import obj_model
import pbr_maps
import sgo
import texfile
import texfile_accel
import vcobjects


KEY = 'EDF6VC_LAND_BATTLESHIP'
STOCK_HULL = 'E510_FORTRESS'
STOCK_BATTERY = 'E510_FORTRESS_PARTS_SMALLCANNON1_AA'
# The bridge: metres above the keel, and its reach before and behind amidships.
CORE_BAND, CORE_REACH = (42.5, 51.0), 14.0
STOCK_MOUNT = 'E510_FORTRESS_PARTS_MEDIUMCANNON'  # the stock mount whose moving parts have bodies of their own
HULL_BONE = 'body'
BARREL_BONE = 'ls_barrel'
TRACK_HOST = 'Caterpi_l'  # c130_model's host: the stock tank's scrolling belt material
CORE_BONE = 'core'
LOC = mab_legacy.Locator
IDENTITY = (0.0, 0.0, 0.0, 1.0)
# The eight native parts only acquire targets and dispatch shots. The
# actual independent cells are measured from UV3 and checked at export.
LAUNCHERS = tuple((x, y+.10, z) for _, x, y, z in DECK_PORTS)
CONTROLLERS = tuple(LAUNCHERS[i] for i in (0, 61, 125, 186, 32, 93, 155, 216))
ROUNDS_PER_LAUNCHER = 1
MISSILE_INTERVAL = 1  # single dispatch, cooldown is per cell in landship_flight.h

# Mission part lookup takes a mask, 1 << group: the main turrets, the vertical launchers and the secondary guns.
MAIN_GROUP, LAUNCH_GROUP, SECONDARY_GROUP = 0, 1, 2
MAIN_GUNS, SECONDARY_GUNS = 3, 10


def _object(name, suffix='SGO'):
    return f'OBJECT/{name}.{suffix}'


def _app(name, suffix='SGO'):
    return f'app:/Object/{name.lower()}.{suffix.lower()}'


def _read_object(game, name, suffix='SGO'):
    return game.read('OBJECT', f'{name}.{suffix}')


def _open_model(game, animation):
    path, name, *_ = animation[0][0]
    archive = mdb.rab_read(game.read('OBJECT', path.rsplit('/', 1)[1]))
    model = mdb.mdb_read(next(member.data for member in archive.files if member.name.lower() == name.lower()))
    return archive.version, model


@dataclass
class Section:
    """Triangles of one source material on one skeleton. `ids`: the GLB vertex behind each vertex."""
    material: int
    part: obj_model.Part
    ids: np.ndarray
    belt: int = -1
    raised: bool = False


def _section(scene, material, selected, shift, pivot=(0., 0., 0.), facing=1, **kind):
    faces = scene.triangles[selected]
    ids, indices = np.unique(faces.reshape(-1), return_inverse=True)
    turn = np.array((facing, 1., facing))
    pos = (scene.positions[ids] - pivot) * turn + shift
    verts = [obj_model.Vertex(tuple(p), tuple(n), tuple(uv))
             for p, n, uv in zip(pos, scene.normals[ids] * turn, scene.uvs[ids])]
    part = obj_model.Part(str(material), str(material), verts, list(map(tuple, indices.reshape(-1, 3).tolist())))
    return Section(int(material), part, ids, **kind)


def _hull_sections(scene, layout):
    belt = np.full(len(scene.triangles), -1)
    for i, belts in enumerate(layout.belts):
        belt[belts.faces] = i
    result = []
    for material in np.unique(scene.material[layout.owner == 0]):
        fixed = (layout.owner == 0) & (scene.material == material)
        result += [_section(scene, material, chosen, layout.shift, belt=i)
                   for i in range(-1, len(layout.belts)) if (chosen := fixed & (belt == i)).any()]
    return result


def _gun_sections(scene, layout, index):
    gun = layout.guns[index]
    mine = layout.owner == index + 1
    return [_section(scene, material, chosen, 0., gun.pivot, gun.facing, raised=raised)
            for material in np.unique(scene.material[mine]) for raised in (False, True)
            if (chosen := mine & (scene.material == material) & (layout.elevates == raised)).any()]


def _box(sections):
    bounds = np.asarray([s.part.box() for s in sections])
    return bounds[:, 0].min(axis=0), bounds[:, 1].max(axis=0)


def _encoded_albedo(material):
    source = material.texture
    with Image.open(BytesIO(source)) as image:
        rgba = image.convert('RGBA')
        return texfile_accel.dxt1_dds(texfile.Image(*rgba.size, bytearray(rgba.tobytes())))


MAPS = ('_df.dds', '_nm.dds', '_rm.dds')


def _slots(count):
    return {i: dict(zip(c130_model.BODY_SLOTS, (f'edf6vc_landship_{i:02d}{suffix}' for suffix in MAPS)))
            for i in range(count)}


def packed_maps(bundle, count):
    """The finished surface maps of an earlier build of the same model. The archives keep each file whole."""
    wanted = {name for slots in _slots(count).values() for name in slots.values()}
    found = {}
    for archive in sorted((bundle / 'OBJECT').glob(f'{KEY}*.MRAB')):
        for member in mdb.rab_read(archive.read_bytes()).files:
            name = member.name.lower()
            if name in wanted and found.setdefault(name, member.data) != member.data:
                raise ValueError(f'{archive.name}: a second, different {name}')
    if found.keys() != wanted:
        raise ValueError(f'{bundle}: missing surface maps {sorted(wanted - found.keys())}')
    return found


def _surface_maps(scene, folder):
    path = folder / 'static/Live/Content/Vehicles/Ground/GR036_ldbs1/Model/SM_GR036_ldb1_Body_All.glb'
    source = {mat.name: mat for mat in gltf.read(str(path)).materials}
    textures = {}
    for material, slots in zip(scene.materials, _slots(len(scene.materials)).values()):
        mat = source[material.name]
        names = list(slots.values())
        textures[names[0]] = _encoded_albedo(mat)
        with Image.open(BytesIO(mat.normal)) as normal:
            normal = normal.convert('RGBA')
            # Embedded glTF normals are Y-up. EDF samples the DirectX green channel.
            pixels = bytearray(normal.tobytes())
            pixels[1::4] = pixels[1::4].translate(bytes(range(255, -1, -1)))
            textures[names[1]] = texfile_accel.bc5_normal_dds(texfile.Image(*normal.size, pixels))
        with Image.open(BytesIO(mat.metal_rough)) as orm:
            orm = orm.convert('RGB')
            occlusion, roughness, metallic = orm.split()
            occlusion = Image.fromarray(pbr_maps.occlusion_floor(np.asarray(occlusion)))
            rgba = Image.merge('RGB', (roughness, metallic, occlusion)).convert('RGBA')
            textures[names[2]] = texfile_accel.dxt1_dds(texfile.Image(*rgba.size, bytearray(rgba.tobytes())))
    return textures


def _belt_material(material, slots, textures):
    """The stock belt shader reads its colour as .xzy, so it gets a copy with green and blue exchanged."""
    colour, normal, rough = slots[material].values()
    swapped, open_air = colour.replace('_df', '_belt'), 'edf6vc_landship_belt_occ.dds'
    if swapped not in textures:
        with Image.open(BytesIO(textures[colour])) as image:
            red, green, blue = image.convert('RGB').split()
            rgba = Image.merge('RGB', (red, blue, green)).convert('RGBA')
        textures[swapped] = texfile_accel.dxt1_dds(texfile.Image(*rgba.size, bytearray(rgba.tobytes())))
        textures[open_air] = texfile.solid_dxt1((255, 255, 255))
    return {'albedo': swapped, 'normal': normal, 'param_r_m_xxx': rough, 'param_occ': open_air}


def _finish(skeleton, md, meshes):
    return replace(md, objects=[replace(skeleton.objects[0], meshes=[
        replace(mesh, mesh_index=i) for i, mesh in enumerate(meshes)
    ])])


def _bare(skeleton):
    return replace(deepcopy(skeleton), objects=[], materials=[], textures=[], buffer_order=None)


def _hull_model(skeleton, host, host_mesh, sections, slots, textures, rig, layout, names):
    md = _bare(skeleton)
    rig.bind(md, HULL_BONE, layout)
    meshes = []
    bone_index = mdb.bone_named(md, HULL_BONE)
    extent = obj_model.reach(s.part for s in sections)
    track_mesh = next(m for o in host.objects for m in o.meshes
                      if host.name_of(host.materials[m.material].name) == TRACK_HOST)
    for section in sections:
        belt = section.belt >= 0
        if belt:
            md, index = obj_model.add_material(md, host, TRACK_HOST, f'ls_belt_{section.belt}',
                                               _belt_material(section.material, slots, textures))
        else:
            md, index = obj_model.add_material(md, host, c130_model.BODY_HOST[2],
                                               f'edf6vc_landship_m{section.material:02d}', slots[section.material])
        skins = rig.skin(section.part, names[section.material].rsplit('_UV', 1)[1],
                         obj_model.rigid(section.part, bone_index), section.ids, belt)
        meshes.extend(obj_model.build_meshes(track_mesh if belt else host_mesh, [(section.part, skins)], index,
                                             extent=extent))
    return _finish(skeleton, md, meshes)


def _gun_model(skeleton, bone, trunnion, host, host_mesh, sections, slots):
    """The stock mount's bone turns the house. A joint on the trunnions, under it, raises the barrels alone."""
    md = _bare(skeleton)
    joint = md.bones[mdb.insert_bone(md, BARREL_BONE, bone)]
    joint.local[12:15] = [float(v) for v in trunnion]
    joint.inv_bind = mdb.inverse_affine(mdb.bind_world(md)[joint.index])
    joint.kind, joint.bounded = 3, 1
    meshes = []
    extent = obj_model.reach(s.part for s in sections)
    for index in {mdb.bone_named(md, bone), joint.index}:
        points = np.concatenate([s.part.positions() for s in sections if s.raised == (index == joint.index)])
        local = points - np.array(mdb.bind_world(md)[index][12:15])
        md.bones[index].centre = [*((local.min(0) + local.max(0)) / 2), 1.]
        md.bones[index].half = [*(np.ptp(local, axis=0) / 2), 1.]
    for material in sorted({s.material for s in sections}):
        md, index = obj_model.add_material(md, host, c130_model.BODY_HOST[2],
                                           f'edf6vc_landship_m{material:02d}', slots[material])
        group = [(s.part, obj_model.rigid(s.part, joint.index if s.raised else mdb.bone_named(md, bone)))
                 for s in sections if s.material == material]
        meshes.extend(obj_model.build_meshes(host_mesh, group, index, extent=extent))
    return _finish(skeleton, md, meshes)


def _packed_model(rab, name, md):
    data = mdb.mdb_write(md)
    if mdb.mdb_write(mdb.mdb_read(data)) != data:
        raise ValueError(f'{name}: generated MDB failed a round trip')
    mdb.insert_member(rab, mdb.RabFile(name, rab.folders.index('MODEL'), 0, mdb.cmpl_compress(data)))


def _archive(version, models, textures):
    rab = mdb.Rab(version, ['TEXTURE', 'MODEL', 'HD-TEXTURE'], [])
    keys = {t.filename for _, md in models for t in md.textures}
    for key in sorted(keys):
        obj_model.add_texture(rab, key, textures[key])
    for name, md in models:
        _packed_model(rab, name, md)
    return mdb.rab_write(rab)


def _bind_position(md, name):
    return np.array(mdb.bind_world(md)[mdb.bone_named(md, name)][12:15])


def _locator(name, node, point, yaw=0.0, pitch=0.0):
    return LOC(name, node, 2, (*map(float, point), 1.0), (1.0, 1.0, 1.0, 1.0),
               (pitch, yaw, 0.0, 1.0))


def _physics(game, stock, shapes):
    """The stock ragdoll with fitted shapes: {body name: (its place, or None to keep the stock one, [point sets])}.
    A body without points shrinks to a speck. A hinge follows the bodies it joins."""
    stock_name = stock[0].rsplit('/', 1)[1]
    physical = hkfile.Physics.read(game.read('OBJECT', stock_name))
    tiny = hkshape.write_convex(physical.tf, hkshape.convex_data(
        [(x, y, z) for x in (-0.01, 0.01) for y in (-0.01, 0.01) for z in (-0.01, 0.01)]))
    bodies = list(physical.bodies())
    if not shapes.keys() <= {body.name for body in bodies}:
        raise ValueError(f'{stock_name}: missing bodies {sorted(shapes.keys() - {b.name for b in bodies})}')
    for body in bodies:
        if body.name not in shapes:
            body.set_shape(tiny)
            continue
        position, pieces = shapes[body.name]
        if position is not None:
            body.set_position(position)
        if not pieces:
            body.set_shape(tiny)
            continue
        local = [np.asarray(points) - body.position for points in pieces]
        body.set_shape(landship_collision.convex(physical.tf, [list(map(tuple, p.tolist())) for p in local]))
        body.value['massDistribution'].set_target(None)
    moved = {name for name, (position, _) in shapes.items() if position is not None}
    for system in physical.systems:
        for joint in system.joints:
            child, parent = system.bodies[joint.body_a], system.bodies[joint.body_b]
            if {child.name, parent.name} & moved:
                if joint.pivot('A') != (0., 0., 0.):
                    raise ValueError(f'{stock_name}: {child.name} no longer hinges on its own origin')
                joint.set_pivot('B', np.subtract(child.position, parent.position).tolist())
    result = physical.write()
    if len(list(hkfile.Physics.read(result).bodies())) != len(bodies):
        raise ValueError(f'{stock_name}: fitted SHKT failed its body-count round trip')
    return result


def _corners(box):
    return [(x, y, z) for x in (box[0][0], box[1][0]) for y in (box[0][1], box[1][1]) for z in (box[0][2], box[1][2])]


def _hull_collision(scene, layout):
    """(hull solids, bridge solids, their error against the mesh). The game takes a fortress's damage on its core. On this ship that is the bridge, so
    those solids belong to the core body and the hull leaves the place free."""
    points = landship_collision.surface(scene.positions + layout.shift, scene.triangles[layout.owner == 0])
    pieces = landship_collision.solids(points)

    def on_bridge(piece):
        centre = (piece.min(axis=0) + piece.max(axis=0)) / 2
        return CORE_BAND[0] <= centre[1] < CORE_BAND[1] and abs(centre[2] - layout.shift[2]) < CORE_REACH
    bridge = [piece for piece in pieces if on_bridge(piece)]
    if not bridge:
        raise ValueError('No bridge above the deck house')
    return [piece for piece in pieces if not on_bridge(piece)], bridge, landship_collision.error(points, pieces)


def _animation(game, animation):
    source = game.read('OBJECT', animation[1].rsplit('/', 1)[1])
    pose = cas_pose.CasPose(source)
    # Keep globalSRT, including its native root motion and steering. Keep the
    # stock death clip, but remove the walking fortress's standing/rising motion.
    stay_level = {clip.name for clip in pose.clips if clip.name != 'destroy'}
    return cas_pose.strip_bone(source, stay_level, HULL_BONE)


def _animation_ref(archive, member, animation, mab, bounds, lod=(), cas=0):
    lo, hi = bounds
    model = [_app(archive, 'MRAB'), member]
    if lod:
        model.append([[name, float(distance)] for name, distance in lod])
    return [[model], cas, mab, [list(animation[3][0]), list(map(float, lo)), list(map(float, hi))]]


def _battery(game):
    version, stock = sgo.read(_read_object(game, STOCK_BATTERY))
    for key in ('subparts', 'initial_local_angle', 'custom_bullet', 'bullet_custom_param',
                'bullet_medium_entity', 'payload_effect_std'):
        stock.pop(key, None)
    return version, stock


def _edf_salvo(game):
    """Carry the EDF guided salvo on a native entity so each shot inherits a target."""
    def values(node):
        if isinstance(node, dsgo.Node):
            if node.names:
                raise ValueError('Expected positional salvo parameters')
            return [values(item) for item in node.items]
        if isinstance(node, dsgo.Blob):
            return node.data
        return node

    name = vcobjects.store_file('SALVO', vcobjects.SALVO_ROUNDS)
    weapon = dsgo.parse(vcobjects.store_sgo(game, name)).root
    cp = values(weapon.get('Ammo_CustomParameter'))
    if weapon.get('AmmoClass') != 'MissileBullet02' or cp[15][4] != 'MissileBullet01':
        raise ValueError('EDF split salvo contract changed')
    # Battery's TypeBullet has no weapon holder to supply an AmmoModel pose.
    # The splitter dereferences that pose on its first draw. Fire the actual
    # guided daughter rounds directly, with the store's vertical launch phase.
    child = cp[15]
    guidance = child[13]
    guidance[7] = cp[7]
    guidance[8] = cp[8]
    fields = [0, weapon.get('AmmoSpeed'), 1, int(child[10]), 2, child[9], 5, 1,
              8, child[7], 9, child[8], 12, child[12], 13, weapon.get('AmmoGravityFactor'),
              14, child[18][1]]
    # A bare TypeBullet does not copy the lock point from its parent. The native
    # entity carrier does. Use its locator schema with the EDF model and bindings.
    template = sgo.read(_read_object(game, STOCK_BATTERY))[1]['bullet_medium_entity']
    visual, collision = template[1][2][0]
    model_path = child[14]
    model_name = model_path.rsplit('/', 1)[1].rsplit('.', 1)[0]
    member = model_name + '.mdb'
    rab = mdb.rab_read(game.read('WEAPON', model_name + '.rab'))
    model = mdb.mdb_read(next(f.data for f in rab.files if f.name.lower() == member))
    bone = model.bones[mdb.bone_named(model, model_name)]
    visual[0] = [model_path, member]
    visual[2] = mab_legacy.mab_retarget(visual[2], 'ターゲット', model_name, list_index=1)
    version, bindings = sgo.read(collision[1])
    target = bindings['ragdoll_from_animation'][0][0][1]
    bindings['ragdoll_from_animation'][0][0][0] = model_name
    bindings['animation_from_ragdoll'][0][0][1] = model_name
    centre, half = np.array(bone.centre[:3]), np.array(bone.half[:3])
    corners = _corners((centre - half, centre + half))
    fitted = _physics(game, collision, {target: (None, [corners])})
    collision[:] = [_app(KEY + '_EDF_ROUND', 'SHKT'), sgo.write_depth_first(version, bindings)]
    payload = ['EntityMissileBody', [1, fields, [[visual, collision], [child[4], guidance]]], template[2]]
    return {'bullet_edf_salvo': payload, 'resource': [model_path]}, fitted


def deck_cadence(index):
    """Controller timing in simulation steps. The deck plugin times each cell."""
    return [[108 + index, 130 + index]], 16 + index * 3


@dataclass(frozen=True)
class Battery:
    """What one class of guns fires. `burst`: rounds one after the other, `interval` steps apart."""
    durability: float
    reach: tuple     # least and greatest target distance
    pause: tuple     # steps between attacks
    charge: int      # steps from the order to the first round
    burst: int
    interval: int
    together: int    # projectiles in one round
    spread: float
    damage: float


# The secondary guns are for what gets past the main turrets, so they are quick, short and light. In the
# balance simulation (docs/notes/steel-tide.md) they do not decide the battle.
BATTERIES = {
    'main': Battery(1400., (35, 1850), (20, 90), 120, 1, 4, 3, .004, 60.),
    'twin': Battery(700., (22, 1100), (70, 160), 60, 2, 20, 1, .003, 7.),
    'ciws': Battery(350., (6, 420), (50, 120), 20, 8, 4, 1, .012, .8),
}


def _gun_rounds(game, battery):
    """{class: (projectile, fire sound)}. Main and twin turrets fire EDF's Epsilon rail round, the close-in guns the
    stock small mount's laser in EDF colours. Both already work from this mount class."""
    rail = dsgo.parse(game.read('WEAPON', 'V_403TANK_CANNON02.SGO')).root
    if rail.get('AmmoClass') != 'SolidBullet01Rail' or rail.get('Ammo_CustomParameter').items:
        raise ValueError('Unexpected EDF Epsilon round')

    def epsilon(blast, size):
        fields = [0, rail.get('AmmoSpeed'), 1, int(rail.get('AmmoAlive')), 2, blast, 5, 1,
                  8, size, 9, rail.get('AmmoHitSizeAdjust'),
                  12, rail.get('AmmoColor').items, 13, rail.get('AmmoGravityFactor'),
                  14, rail.get('AmmoHitSe').items[1]]
        return [rail.get('AmmoClass'), [0, fields, []]]
    laser = battery['bullet_small_1']
    if laser[0] != 'LaserBullet02' or laser[1][1][-2] != 12:
        raise ValueError('The stock small mount no longer fires its laser round')
    sound = rail.get('FireSe').items[1]
    tracer = ['LaserBullet02', [0, [0, 40.0, 1, 12, 8, .45, 10, .001, 11, .5, 12, [2.6, 1.5, .5, 1.]], [0]]]
    return {'main': (epsilon(18., rail.get('AmmoSize')), sound), 'twin': (epsilon(5., .9), sound),
            'ciws': (tracer, battery['battery_config'][1][4])}


def _gun_pieces(scene, gun, faces, tolerance):
    local = (scene.positions[scene.triangles[faces]] - gun.pivot) * (gun.facing, 1., gun.facing)
    return model_pieces.fit([tuple(map(tuple, t)) for t in local.tolist()], tolerance=tolerance, max_vertices=32,
                            max_pieces=24, min_size=.12, thickness=.08)


def _mount_ragdoll(game, bone):
    """The medium mount's ragdoll, whose bodies follow two bones, bound to ours: `body` turns, `missile_l` elevates.

    The native update places every keyframed body from its own bone each step (0x6ED800), whatever the class."""
    ref = sgo.read(_read_object(game, STOCK_MOUNT))[1]['ragdoll']
    version, bindings = sgo.read(ref[1])
    joints = {'RagDollProxys.body': bone, 'RagDollProxys.missile_l': BARREL_BONE,
              'RagDollProxys.missile_r': BARREL_BONE}
    for key, body_at in (('animation_from_ragdoll', 0), ('ragdoll_from_animation', 1)):
        rows = [row for row in bindings[key] if 'globalSRT' not in row[0]]
        if sorted(row[0][body_at] for row in rows) != sorted(joints):
            raise ValueError('The stock medium mount has other bodies')
        for row in rows:
            row[0][1 - body_at] = joints[row[0][body_at]]
        bindings[key] = rows
    return [ref[0], sgo.write_depth_first(version, bindings)]


def _guns(game, scene, layout, version, battery, archive_version, skeleton, bone, host, host_mesh, slots, textures, body_offset):
    """Three main turrets, four twin turrets and six close-in mounts, each a native battery of its own."""
    rounds = _gun_rounds(game, battery)
    ragdoll = _mount_ragdoll(game, bone)
    files, settings, locations = {}, [], []
    kinds = {'main': 'GUN', 'twin': 'TWIN', 'ciws': 'CIWS'}
    count = dict.fromkeys(kinds, 0)
    for index, gun in enumerate(layout.guns):
        count[gun.kind] += 1
        number, spec = count[gun.kind], BATTERIES[gun.kind]
        name = f'{KEY}_{gun.name}'
        if gun.name != f'{kinds[gun.kind]}_{number}':
            raise ValueError(f'{gun.name}: guns are not in order')
        sections = _gun_sections(scene, layout, index)
        bounds = _box(sections)
        model = _gun_model(skeleton, bone, gun.trunnion, host, host_mesh, sections, slots)
        member = name.lower() + '.mdb'
        files[_object(name, 'MRAB')] = _archive(archive_version, [(member, model)], textures)
        files[_object(name, 'SHKT')] = _physics(game, ragdoll, {
            'RagDollProxys.body': ((0., 0., 0.), _gun_pieces(scene, gun, gun.house, .25)),
            'RagDollProxys.missile_l': (tuple(gun.trunnion), _gun_pieces(scene, gun, gun.barrels, .12)),
            'RagDollProxys.missile_r': (tuple(gun.trunnion), []),
        })
        # The barrels climb about their trunnions, not about the turret's floor, and the muzzle climbs with them.
        mab = battery['animation_model'][2]
        for locator in ('AIM_TARGET', 'AIM', 'AIM_AXIS'):
            mab = mab_legacy.mab_retarget(mab, locator, BARREL_BONE)
        # One centre muzzle. A twin's rounds leave its two bores in turn (native/land_battleship.cpp).
        mab = mab_legacy.mab_add_locators(mab, [_locator('landship_muzzle', BARREL_BONE, (0., 0., gun.bores[0][1]))])
        projectile, sound = rounds[gun.kind]
        config = dict(battery, animation_model=_animation_ref(name, member, battery['animation_model'], mab, bounds),
                      ragdoll=[_app(name, 'SHKT'), ragdoll[1]],
                      edf6vc_gun=index + 1,
                      aim_config=[[-math.radians(gun.hi), -math.pi, 0.0], [math.radians(-landship_layout.FLOOR), math.pi, 0.0],
                                  {'main': .009, 'twin': .02, 'ciws': .045}[gun.kind]],
                      attack=[list(spec.pause)], attack_target_range=list(spec.reach),
                      game_object_durability=spec.durability,
                      bullet_landship=projectile,
                      battery_config=['landship_muzzle',
                                      ['bullet_landship', spec.burst, 0.0, spec.damage, sound, 0, spec.interval,
                                       spec.together, spec.spread],
                                      'charge_effect_std', spec.charge + number * (24 if gun.kind == 'main' else 7)])
        files[_object(name)] = sgo.write_depth_first(version, dict(sorted(config.items())))
        locator = f'landship_{gun.name.lower()}'
        locations.append(_locator(locator, HULL_BONE, gun.pivot + layout.shift - body_offset,
                                  yaw=0. if gun.facing > 0 else math.pi))
        settings.append([3, 0, MAIN_GROUP if gun.kind == 'main' else SECONDARY_GROUP, locator, _app(name)])
    return files, settings, locations


def _weapons(game, scene, layout, host, host_mesh, slots, textures, body_offset):
    version, battery = _battery(game)
    ship_version, skeleton = _open_model(game, battery['animation_model'])
    bone = skeleton.name_of(skeleton.objects[0].name)
    source_physics = battery['ragdoll']
    proxy_name = f'{bone}.{bone}'
    # Preserve the native effect record, but remove its off-model particle
    # and point-light emitters. The rounds retain their own trails.
    battery['charge_effect_std'] = [[]]
    shift = layout.shift
    files, slots_used, locations = _guns(game, scene, layout, version, battery, ship_version, skeleton, bone, host,
                                         host_mesh, slots, textures, body_offset)

    launcher = KEY + '_VLS'
    bounds = ((-0.8, -0.4, -0.8), (0.8, 0.05, 0.8))
    hidden = replace(skeleton, materials=[], textures=[], buffer_order=None,
                     objects=[replace(o, meshes=[]) for o in skeleton.objects])
    member = launcher.lower() + '.mdb'
    files[_object(launcher, 'MRAB')] = _archive(ship_version, [(member, hidden)], textures)
    files[_object(launcher, 'SHKT')] = _physics(game, source_physics, {proxy_name: (None, [_corners(bounds)])})
    # Keep the standard battery's look-at contract and use a perpendicular
    # authored muzzle on its model bone, so every missile starts upwards.
    mab = mab_legacy.mab_add_locators(battery['animation_model'][2], [
        _locator('landship_vertical_muzzle', bone, (0, 0.22, 0), pitch=-math.pi / 2)
    ])
    salvo, files[_object(KEY + '_EDF_ROUND', 'SHKT')] = _edf_salvo(game)
    for num, point in enumerate(CONTROLLERS):
        name = f'{launcher}_{num + 1}'
        attack, charge = deck_cadence(num)
        config = dict(battery, **salvo, animation_model=_animation_ref(launcher, member, battery['animation_model'], mab, bounds),
                      ragdoll=[_app(launcher, 'SHKT'), *source_physics[1:]],
                      aim_config=[[0.0, 0.0, 0.0], [0.0, 0.0, 0.0], 0.0],
                      edf6vc_deck_dispatch=1, attack=attack, attack_target_range=[0, 1750], game_object_durability=240.0,
                      battery_config=['landship_vertical_muzzle',
                                      ['bullet_edf_salvo', ROUNDS_PER_LAUNCHER, 0.0, vcobjects.STORES['SALVO'].weapon.damage,
                                       'weapon_KUBAKUBallisticMissle01_go', 0, MISSILE_INTERVAL, 1, vcobjects.SALVO_FAN],
                                      'charge_effect_std', charge])
        files[_object(name)] = sgo.write_depth_first(version, dict(sorted(config.items())))
        locator = f'landship_vls_{num + 1}'
        locations.append(_locator(locator, HULL_BONE, np.asarray(point) + shift - body_offset))
        slots_used.append([3, 0, LAUNCH_GROUP, locator, _app(name)])
    for i, point in enumerate(LAUNCHERS):
        locations.append(_locator(f'ls_port_{i}', HULL_BONE, np.asarray(point) + shift - body_offset))
    return files, slots_used, locations


def build(game, path, ac8, maps=None):
    """Return the private Mods paths and a build report. The game is read-only. `ac8`: the extracted animation pack.
    `maps`: an earlier bundle whose finished surface maps to take instead of making them from the pack's body model."""
    scene = gltf.read(str(path))
    material_names = [m.name for m in scene.materials]
    required = {f'MI_GR036_ldbs1_UV{uv}' for uv in (*range(1, 7), '7a', '7B', *range(8, 13))}
    if set(material_names) != required or scene.uvs is None or scene.normals is None:
        raise ValueError('Expected the textured land battleship GLB with its 13 original UV materials')
    print('Measuring the model', flush=True)
    layout = landship_layout.measure(scene)
    landship_layout.require_header(layout)
    lo, hi = scene.positions.min(axis=0), scene.positions.max(axis=0)
    shift = layout.shift
    version, stock = sgo.read(_read_object(game, STOCK_HULL))
    archive_version, skeleton = _open_model(game, stock['animation_model'])
    host, host_mesh = c130_model._host(game)
    from landship_motion import Rig
    import landship_airlift
    rig = Rig(ac8, shift)
    slots = _slots(len(scene.materials))
    textures = packed_maps(maps, len(scene.materials)) if maps else _surface_maps(scene, ac8)
    print('Packing hull meshes', flush=True)
    hull = _hull_model(skeleton, host, host_mesh, _hull_sections(scene, layout), slots, textures, rig, layout,
                       material_names)
    hull = landship_airlift.transports(game, hull, host, host_mesh, textures, layout)
    stats = []
    models = model_lod.lods(hull, (model_lod.Level(0.47, 2.0), model_lod.Level(0.16, 5.0)), stats=stats)
    issues = model_lod.check_lods(hull, models)
    if issues or len(models) != 2:
        raise ValueError(f'Hull LODs: {issues or stats}')
    member = KEY.lower() + '.mdb'
    lod_names = [(model_lod.lod_name(member, i), distance) for i, (_, distance) in enumerate(models, start=1)]
    print('Packing fitted physics and battery assets', flush=True)
    body_offset = _bind_position(hull, HULL_BONE)
    if not np.allclose(body_offset, (0., landship_layout.BODY_PIVOT, 0.), atol=.001):
        raise ValueError(f'The stock hull bone moved to {body_offset}')
    files, settings, locators = _weapons(game, scene, layout, host, host_mesh, slots, textures, body_offset)
    solids, bridge, fit = _hull_collision(scene, layout)
    animation = _animation(game, stock['animation_model'])
    proxy = f'{STOCK_HULL.lower()}.'
    files.update({
        _object(KEY, 'MRAB'): _archive(archive_version, [(member, hull), *[
            (name, md) for (name, _), (md, _) in zip(lod_names, models)
        ]], textures),
        _object(KEY, 'CAS'): rig.bake(animation),
        _object(KEY, 'SHKT'): _physics(game, stock['ragdoll'], {
            proxy + HULL_BONE: (None, solids),
            proxy + CORE_BONE: (None, bridge)}),
    })
    for i, z in enumerate((-185.0, -115.0, -45.0, 30.0, 105.0, 185.0), start=1):
        point = np.array((0.0, 15.0, z)) - body_offset
        locators.append(LOC(f'landship_contact_{i}', HULL_BONE, 0, (*map(float, point), 1.0), 22.0))
    old = stock['animation_model']
    mab = mab_legacy.mab_add_locators(old[2], locators)
    stock.update(
        edf6vc_land_battleship=landship_revision.REVISION,
        edf6vc_airlift=3,
        animation_model=_animation_ref(KEY, member, old, mab, (lo + shift, hi + shift),
                                       lod_names, _app(KEY, 'CAS')),
        parts_setting=settings,
        ragdoll=[_app(KEY, 'SHKT'), *stock['ragdoll'][1:]],
        collision_patches=[], moving_collision_setting=[], orthotic=[],
        moving_collision_setting_sp=[[f'landship_contact_{i}'] for i in range(1, 7)],
        ai_move_limit=[325.0, 325.0], ai_move_random_route=0,
        ai_battle_config=[[1800, 3600], [[960, 300], [1800, 600]], [[0, 1.0], [1, 1.0]]],
        game_object_durability=6500.0,
        game_object_camera_setting=[[0.0, 120.0, -175.0], [0.0, 280.0, -430.0]],
    )
    files[_object(KEY)] = sgo.write_depth_first(version, dict(sorted(stock.items())))
    audit(files)
    return files, {'revision': landship_revision.REVISION,
                   'triangles': int(len(scene.triangles)), 'size_m': (hi - lo).tolist(),
                   'animated_hatches': len(rig.hatches),
                   'suspension_groups': sum(n.startswith('BN_SubCat_') for n in rig.pivots),
                   'main_axles': sum(n.startswith('ls_axle_') for n in rig.pivots),
                   'hull_lods': stats, 'hull_collision': fit,
                   'main_turrets': MAIN_GUNS, 'secondary_guns': SECONDARY_GUNS,
                   'vls_launchers': len(LAUNCHERS), 'rounds_per_launcher': ROUNDS_PER_LAUNCHER}


def require_revision(hull):
    landship_revision.require(hull.get('edf6vc_land_battleship'), KEY)


def audit(files):
    """Validate the private object graph and the native players/locators used at spawn and firing."""
    def read_members(rel):
        return sgo.read(files[rel])[1]

    def app_key(ref):
        if not ref.lower().startswith('app:/object/'):
            raise ValueError(f'Unexpected private asset reference: {ref}')
        return ref[5:].upper()

    def require(predicate, message):
        if not predicate:
            raise ValueError(message)

    parent = read_members(_object(KEY))
    require(parent.get('xgs_scene_object_class') == 'MovingFortress', 'Hull must use MovingFortress')
    require_revision(parent)
    parts = parent['parts_setting']
    require([p[2] for p in parts] == [MAIN_GROUP] * MAIN_GUNS + [SECONDARY_GROUP] * SECONDARY_GUNS
            + [LAUNCH_GROUP] * len(CONTROLLERS), 'Mission part lookup requires three main turrets, ten secondary guns '
                                                 'and eight launch controllers')
    parent_points = {loc.name for i, loc in mab_legacy.mab_locators(parent['animation_model'][2]) if i == 0}
    ports = [loc for i, loc in mab_legacy.mab_locators(parent['animation_model'][2])
             if i == 0 and loc.name.startswith('ls_port_')]
    require(len(ports) == len(LAUNCHERS) == 247 and len({p.a for p in ports}) == 247,
            'Each square cover requires its own marker')
    for i, port in enumerate(ports):
        require(port.name == f'ls_port_{i}' and np.allclose(np.subtract(port.a[:3], ports[0].a[:3]),
                np.subtract(LAUNCHERS[i], LAUNCHERS[0]), atol=.001), f'Port {i}: shifted deck marker')
    require(all(p[3] in parent_points for p in parts), 'Missing parent turret or VLS locator')
    require(len({p[3] for p in parts}) == len(parts), 'A fortress part locator is used more than once')
    settings = [(parent, _object(KEY)), *[(read_members(app_key(p[4])), app_key(p[4])) for p in parts]]
    archives = {}
    cell_delays = set()
    guns = 0
    for config, rel in settings:
        require(bool(config.get('material_animation')), f'{rel}: native material player is missing')
        am = config['animation_model']
        ref = am[0][0]
        archive_path = app_key(ref[0])
        if archive_path not in archives:
            archives[archive_path] = mdb.rab_read(files[archive_path])
        archive = archives[archive_path]
        members = {f.name.lower() for f in archive.files}
        models = (ref[1], *[lod[0] for lod in (ref[2] if len(ref) > 2 else ())])
        require(all(name.lower() in members for name in models), f'{rel}: missing MDB in {archive_path}')
        files[app_key(config['ragdoll'][0])]
        if am[1]:
            files[app_key(am[1])]
        if rel == _object(KEY):
            md = mdb.mdb_read(next(f.data for f in archive.files if f.name.lower() == ref[1].lower()))
            problems = obj_model.texture_problems(archive, md, ref[1])
            require(not problems, f'{rel}: {problems}')
            from landship_motion import validate
            import landship_airlift
            validate(files[app_key(am[1])], md)
            for lod in models:
                landship_airlift.validate(mdb.mdb_read(next(f.data for f in archive.files
                                                            if f.name.lower() == lod.lower())), True, lod == ref[1])
            continue
        muzzle, fire, effect, _ = config['battery_config']
        locators = {loc.name: loc for i, loc in mab_legacy.mab_locators(am[2]) if i == 0}
        require(muzzle in locators and {'AIM', 'AIM_TARGET', 'AIM_AXIS'} <= locators.keys(),
                f'{rel}: missing a native battery locator')
        require(fire[0] in config and effect in config, f'{rel}: missing native weapon or charge effect')
        if config.get('edf6vc_gun'):
            require(config['edf6vc_gun'] == guns + 1, f'{rel}: guns out of order')
            guns += 1
            require(config[fire[0]][0] == ('LaserBullet02' if '_CIWS_' in rel else 'SolidBullet01Rail'),
                    f'{rel}: wrong round')
            md = mdb.mdb_read(next(f.data for f in archive.files if f.name.lower() == ref[1].lower()))
            names = {md.name_of(b.name) for b in md.bones}
            require(all(locators[n].node == BARREL_BONE for n in (muzzle, 'AIM', 'AIM_TARGET')) and BARREL_BONE in names,
                    f'{rel}: the muzzle does not climb with the barrels')
            rows = sgo.read(config['ragdoll'][1])[1]['ragdoll_from_animation']
            require({row[0][0] for row in rows} <= names and BARREL_BONE in {row[0][0] for row in rows},
                    f'{rel}: a collision body follows no bone')
            solid = {b.name: b for b in hkfile.Physics.read(files[app_key(config['ragdoll'][0])]).bodies()}
            for body in ('RagDollProxys.body', 'RagDollProxys.missile_l'):
                require(len(hkshape.instances(solid[body].shape)) > 0, f'{rel}: {body} has no collision')
        if '_VLS_' in rel:
            require(fire[0] == 'bullet_edf_salvo' and 'bullet_medium_entity' not in config,
                    f'{rel}: expected the EDF guided salvo')
            visual, projectile = config[fire[0]][1][2]
            require(projectile[0] == 'MissileBullet01' and visual[0][0][0].lower() == 'app:/weapon/bullet_missile.rab'
                    and app_key(visual[1][0]) in files, f'{rel}: EDF model, guidance or collision missing')
            require(abs(locators[muzzle].c[0] + math.pi / 2) < 1e-5, f'{rel}: VLS muzzle does not point up')
            start = config['battery_config'][3]
            require(start not in cell_delays and config.get('edf6vc_deck_dispatch') == 1, f'{rel}: shared or short VLS cycle')
            cell_delays.add(start)
            require(fire[1] == ROUNDS_PER_LAUNCHER and fire[6:8] == [MISSILE_INTERVAL, 1],
                    f'{rel}: VLS cadence does not match the intended burst')
