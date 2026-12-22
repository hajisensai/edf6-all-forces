"""Generate a private EDF6 MovingFortress from the supplied static land battleship GLB."""

from dataclasses import replace
from io import BytesIO
import math

import numpy as np
from landship_motion import DECK_PORTS
from PIL import Image
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components

import aircraft_collision
import c130_model
import cas_pose
import dsgo
import gltf
import hkfile
import hkshape
import mab_legacy
import mdb
import model_lod
import obj_model
import pbr_maps
import sgo
import texfile
import texfile_accel
import vcobjects


KEY = 'EDF6VC_LAND_BATTLESHIP'
STOCK_HULL = 'E510_FORTRESS'
STOCK_BATTERY = 'E510_FORTRESS_PARTS_SMALLCANNON1_AA'
HULL_BONE = 'body'
CORE_BONE = 'core'
LOC = mab_legacy.Locator
IDENTITY = (0.0, 0.0, 0.0, 1.0)
# The eight native parts only acquire targets and dispatch shots. The
# actual independent cells are measured from UV3 and checked at export.
LAUNCHERS = tuple((x, y+.10, z) for _, x, y, z in DECK_PORTS)
CONTROLLERS = tuple(LAUNCHERS[i] for i in (0, 61, 125, 186, 32, 93, 155, 216))
ROUNDS_PER_LAUNCHER = 1
MISSILE_INTERVAL = 1  # single dispatch, cooldown is per cell in landship_flight.h

# Measurements in the GLB's world coordinates. The two bow turrets share a
# material and overlap longitudinally, so select their connected shells as units.
TURRETS = (
    ((0.07, 29.12, 128.4), 0.0, 115.0, math.inf),
    ((0.00, 32.73, 88.5), 0.0, 0.0, 115.0),
    ((0.00, 28.92, -85.8), math.pi, -math.inf, 0.0),
)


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


def _owners(scene, gun_material):
    """Assign all three authored gun assemblies by their connected piece bounds."""
    selected = scene.material == gun_material
    faces = scene.triangles[selected]
    _, inverse = np.unique(np.rint(scene.positions[faces.ravel()] * 200).astype(np.int32),
                           axis=0, return_inverse=True)
    corners = inverse.reshape((-1, 3))
    vertex_count = int(corners.max()) + 1
    edges = coo_matrix((np.ones(corners.size, dtype=bool),
                        (corners.ravel(), corners[:, (1, 2, 0)].ravel())),
                       shape=(vertex_count, vertex_count))
    count, labels = connected_components(edges, directed=False)
    island = labels[corners[:, 0]]
    z = scene.positions[faces, 2]
    minimum, maximum = np.full(count, np.inf), np.full(count, -np.inf)
    np.minimum.at(minimum, island, z.min(axis=1))
    np.maximum.at(maximum, island, z.max(axis=1))
    centres = (minimum + maximum) / 2
    by_face = np.zeros(len(scene.triangles), dtype=np.int32)
    for index, (_, _, lo, hi) in enumerate(TURRETS, start=1):
        mask = np.logical_and(centres[island] >= lo, centres[island] < hi)
        by_face[np.flatnonzero(selected)[mask]] = index
    if not set(by_face[selected]) == {1, 2, 3}:
        raise ValueError('The main-gun texture does not contain all three turret assemblies')
    return by_face


def _sections(scene, owners, owner, shift, pivot=(0., 0., 0.), yaw=0.0):
    sin_y, cos_y = math.sin(yaw), math.cos(yaw)
    rotation = np.array(((cos_y, 0, -sin_y), (0, 1, 0), (sin_y, 0, cos_y)))
    result = []
    for material in np.unique(scene.material[owners == owner]):
        faces = scene.triangles[(owners == owner) & (scene.material == material)]
        ids, indices = np.unique(faces.reshape(-1), return_inverse=True)
        pos = (scene.positions[ids] - pivot) @ rotation + shift
        normals = scene.normals[ids] @ rotation
        verts = [obj_model.Vertex(tuple(p), tuple(n), tuple(uv))
                 for p, n, uv in zip(pos, normals, scene.uvs[ids])]
        result.append((int(material), obj_model.Part(str(owner), str(material), verts,
                                                     list(map(tuple, indices.reshape(-1, 3).tolist())))))
    return result


def _box(geometry):
    bounds = np.asarray([part.box() for _, part in geometry])
    return bounds[:, 0].min(axis=0), bounds[:, 1].max(axis=0)


def _encoded_albedo(material, source_dds):
    if source_dds is not None:
        uv = material.name.rsplit('_UV', 1)[1].upper()
        stem = f'T_GR037_ldbs2_UV{uv}' if uv == '10' else f'T_GR036_ldbs1_UV{uv}'
        if uv == '5':
            stem += 'L'
        source = (source_dds / f'{stem}_D.dds').read_bytes()
    else:
        source = material.texture
    with Image.open(BytesIO(source)) as image:
        image = image.convert('RGB')
        # Preserve an authored BC1 base level byte for byte. Only generate
        # the smaller mip levels required by the game's texture streamer.
        if source[:4] == b'DDS ' and source[84:88] == b'DXT1':
            w, h = image.size
            top = texfile.level_size(texfile.dds_info(source), w, h)
            if w >= 8 and h >= 8 and not (w % 2 or h % 2) and len(source) >= 128 + top:
                half = image.reduce(2).convert('RGBA')
                tail = texfile_accel.dxt1_dds(texfile.Image(*half.size, bytearray(half.tobytes())))
                header = texfile._header(w, h, texfile.dds_info(tail).mips + 1, b'DXT1', 0, (0, 0, 0, 0), top)
                return header + source[128:128+top] + tail[128:]
        rgba = image.convert('RGBA')
        return texfile_accel.dxt1_dds(texfile.Image(*rgba.size, bytearray(rgba.tobytes())))


def _flat(red, green, blue):
    return texfile.Image(16, 16, bytearray(bytes((red, green, blue, 255)) * 256))


def _surface_maps(scene, folder, source_dds=None):
    path = folder / 'static/Live/Content/Vehicles/Ground/GR036_ldbs1/Model/SM_GR036_ldb1_Body_All.glb'
    source = {mat.name: mat for mat in gltf.read(str(path)).materials}
    textures, slots = {}, {}
    for i, material in enumerate(scene.materials):
        mat = source[material.name]
        stem = f'edf6vc_landship_{i:02d}'
        names = [stem + suffix for suffix in ('_df.dds', '_nm.dds', '_rm.dds')]
        slots[i] = dict(zip(c130_model.BODY_SLOTS, names))
        textures[names[0]] = _encoded_albedo(mat, source_dds)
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
    return textures, slots


def _textures(scene, source_dds):
    def diffuse_name(index):
        return f'edf6vc_landship_{index:02d}_df.dds'

    shared = {
        'edf6vc_landship_nm.dds': texfile_accel.bc5_normal_dds(_flat(128, 128, 255)),
        'edf6vc_landship_rm.dds': texfile_accel.dxt1_dds(_flat(190, 35, 255)),
    }
    albedo = {diffuse_name(index): _encoded_albedo(material, source_dds)
              for index, material in enumerate(scene.materials)}
    return {**albedo, **shared}, {
        index: dict(zip(c130_model.BODY_SLOTS, (diffuse_name(index), *shared)))
        for index, _ in enumerate(scene.materials)
    }


def _mesh(skeleton, bone, host, host_mesh, parts, slots, rig=None, materials=None):
    md = replace(skeleton, objects=[], materials=[], textures=[], buffer_order=None)
    if rig:
        rig.bind(md, bone)
    meshes = []
    bone_index = mdb.bone_named(md, bone)
    extent = obj_model.reach(part for _, part in parts)
    for material, part in parts:
        md, index = obj_model.add_material(md, host, c130_model.BODY_HOST[2],
                                           f'edf6vc_landship_m{material:02d}', slots[material])
        skins = obj_model.rigid(part, bone_index)
        if rig:
            skins = rig.skin(part, materials[material].rsplit('_UV', 1)[1], skins)
        meshes.extend(obj_model.build_meshes(host_mesh, [(part, skins)], index, extent=extent))
    return replace(md, objects=[replace(skeleton.objects[0], meshes=[
        replace(mesh, mesh_index=i) for i, mesh in enumerate(meshes)
    ])])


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


def _relocated_physics(game, stock, body_name, boxes, core_position=None):
    stock_name = stock[0].rsplit('/', 1)[1]
    physical = hkfile.Physics.read(game.read('OBJECT', stock_name))
    tiny = hkshape.write_convex(physical.tf, hkshape.convex_data(
        [(x, y, z) for x in (-0.01, 0.01) for y in (-0.01, 0.01) for z in (-0.01, 0.01)]))
    body_found = False
    for body in physical.bodies():
        if body.name == body_name:
            position = body.position
            local = [(tuple(np.asarray(lo) - position), tuple(np.asarray(hi) - position)) for lo, hi in boxes]
            body.set_shape(aircraft_collision._compound(physical.tf, local))
            body.value['massDistribution'].set_target(None)
            body_found = True
        elif core_position is not None and body.name == f'{STOCK_HULL.lower()}.{CORE_BONE}':
            centre = np.asarray(core_position) - body.position
            radii = (5.0, 3.5, 6.0)
            body.set_shape(aircraft_collision._compound(physical.tf, [
                (tuple(centre - radii), tuple(centre + radii))
            ]))
            body.value['massDistribution'].set_target(None)
        else:
            body.set_shape(tiny)
    if not body_found:
        raise ValueError(f'{stock_name}: missing body {body_name!r}')
    result = physical.write()
    if len(list(hkfile.Physics.read(result).bodies())) != len(list(physical.bodies())):
        raise ValueError(f'{stock_name}: fitted SHKT failed its body-count round trip')
    return result


def _hull_collision(scene, owners, shift):
    """Fit the outlines of the walkable main deck and a separate raised superstructure."""
    hull = scene.positions[scene.triangles[owners == 0].ravel()] + shift
    keep = hull[(hull[:, 1] >= 23.0) & (hull[:, 1] <= 32.0)]
    minimum, maximum = hull.min(axis=0), hull.max(axis=0)
    boxes = []
    edges = np.linspace(minimum[2], maximum[2], 25)
    for fore, aft in zip(edges, edges[1:]):
        section = keep[(keep[:, 2] >= fore) & (keep[:, 2] < aft)]
        if not len(section):
            continue
        width = min(37.0, float(np.percentile(np.abs(section[:, 0]), 98)))
        top = float(np.percentile(section[:, 1], 76))
        boxes.append(((-width, 4.0, float(fore)), (width, top, float(aft))))
    for side in (-1, 1):
        for lo, hi in ((-152.0, -108.0), (-78.0, -33.0), (36.0, 80.0), (108.0, 153.0)):
            low, high = sorted((side * 3.0, side * 10.5))
            boxes.append(((low, 0.0, lo + shift[2]), (high, 6.0, hi + shift[2])))
    boxes.append(((-14.0, 28.0, -28.0 + shift[2]), (14.0, 42.5, 41.0 + shift[2])))
    if len(boxes) < 25:
        raise ValueError('Could not fit a collision outline over the full deck')
    return boxes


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
    fitted = _relocated_physics(game, collision, target, [(centre - half, centre + half)])
    collision[:] = [_app(KEY + '_EDF_ROUND', 'SHKT'), sgo.write_depth_first(version, bindings)]
    payload = ['EntityMissileBody', [1, fields, [[visual, collision], [child[4], guidance]]], template[2]]
    return {'bullet_edf_salvo': payload, 'resource': [model_path]}, fitted


def deck_cadence(index):
    """Controller timing in simulation steps. The deck plugin times each cell."""
    return [[108 + index, 130 + index]], 16 + index * 3


def _weapons(game, scene, owners, host, host_mesh, slots, textures, body_offset, shift):
    version, battery = _battery(game)
    ship_version, skeleton = _open_model(game, battery['animation_model'])
    bone = skeleton.name_of(skeleton.objects[0].name)
    source_physics = battery['ragdoll']
    proxy_name = f'{bone}.{bone}'
    # Translate the game's Epsilon round into MovingFortress TypeBullet fields.
    rail = dsgo.parse(game.read('WEAPON', 'V_403TANK_CANNON02.SGO')).root
    if rail.get('AmmoClass') != 'SolidBullet01Rail' or rail.get('Ammo_CustomParameter').items:
        raise ValueError('Unexpected EDF Epsilon round')
    fields = [0, rail.get('AmmoSpeed'), 1, int(rail.get('AmmoAlive')), 2, 18.0, 5, 1,
              8, rail.get('AmmoSize'), 9, rail.get('AmmoHitSizeAdjust'),
              12, rail.get('AmmoColor').items, 13, rail.get('AmmoGravityFactor'),
              14, rail.get('AmmoHitSe').items[1]]
    projectile = [rail.get('AmmoClass'), [0, fields, []]]
    # Preserve the native effect record, but remove its off-model particle
    # and point-light emitters. The rounds retain their own trails.
    battery['charge_effect_std'] = [[]]
    files, slots_used = {}, []
    locations = []
    for num, (point, yaw, _, _) in enumerate(TURRETS, start=1):
        name = f'{KEY}_GUN_{num}'
        parts = _sections(scene, owners, num, (0., 0., 0.), point, yaw)
        bounds = _box(parts)
        model = _mesh(skeleton, bone, host, host_mesh, parts, slots)
        member = name.lower() + '.mdb'
        files[_object(name, 'MRAB')] = _archive(ship_version, [(member, model)], textures)
        files[_object(name, 'SHKT')] = _relocated_physics(game, source_physics, proxy_name, [bounds])
        # The three main turrets have different trunnion heights. Derive
        # the centre bore from its end ring after rotating the stern assembly.
        pts = np.concatenate([np.asarray(part.positions()) for _, part in parts])
        tip = pts[(pts[:, 2] >= bounds[1][2] - .04) & (np.abs(pts[:, 0]) < 1.)]
        if len(tip) < 4 or np.ptp(tip[:, 1]) < .7:
            raise ValueError(f'{name}: missing centre muzzle ring')
        centre = (tip.min(0) + tip.max(0)) * .5
        muzzle = _locator('landship_muzzle', bone, centre)
        mab = mab_legacy.mab_add_locators(battery['animation_model'][2], [muzzle])
        config = dict(battery, animation_model=_animation_ref(name, member, battery['animation_model'], mab, bounds),
                      ragdoll=[_app(name, 'SHKT'), *source_physics[1:]],
                      aim_config=[[-0.045, -1.15, 0.0], [0.045, 1.15, 0.0], 0.009],
                      attack=[[20, 90]], attack_target_range=[35, 1850],
                      game_object_durability=1400.0,
                      bullet_landship=projectile,
                      battery_config=['landship_muzzle',
                                      ['bullet_landship', 1, 0.0, 60.0, rail.get('FireSe').items[1],
                                       0, 4, 3, 0.004], 'charge_effect_std', 120 + num * 24])
        files[_object(name)] = sgo.write_depth_first(version, dict(sorted(config.items())))
        locator = f'landship_gun_{num}'
        locations.append(_locator(locator, HULL_BONE, np.asarray(point) + shift - body_offset + (0, .68, 0), yaw=yaw))
        slots_used.append([3, 0, 0, locator, _app(name)])

    launcher = KEY + '_VLS'
    bounds = ((-0.8, -0.4, -0.8), (0.8, 0.05, 0.8))
    hidden = replace(skeleton, materials=[], textures=[], buffer_order=None,
                     objects=[replace(o, meshes=[]) for o in skeleton.objects])
    member = launcher.lower() + '.mdb'
    files[_object(launcher, 'MRAB')] = _archive(ship_version, [(member, hidden)], textures)
    files[_object(launcher, 'SHKT')] = _relocated_physics(game, source_physics, proxy_name, [bounds])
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
        slots_used.append([3, 0, 1, locator, _app(name)])
    for i, point in enumerate(LAUNCHERS):
        locations.append(_locator(f'ls_port_{i}', HULL_BONE, np.asarray(point) + shift - body_offset))
    return files, slots_used, locations


def build(game, path, source_dds=None, ac8=None):
    """Return the private Mods paths and a build report. The game is read-only."""
    scene = gltf.read(str(path))
    material_names = [m.name for m in scene.materials]
    required = {f'MI_GR036_ldbs1_UV{uv}' for uv in (*range(1, 7), '7a', '7B', *range(8, 13))}
    if set(material_names) != required or scene.uvs is None or scene.normals is None:
        raise ValueError('Expected the textured land battleship GLB with its 13 original UV materials')
    lo, hi = scene.positions.min(axis=0), scene.positions.max(axis=0)
    if not np.allclose(hi - lo, (76.6613, 63.9325, 467.7332), atol=0.03, rtol=0):
        raise ValueError(f'Unexpected land battleship size: {hi - lo} m')
    shift = np.asarray((0.0, -lo[1], -(lo[2] + hi[2]) / 2))
    owners = _owners(scene, material_names.index('MI_GR036_ldbs1_UV1'))
    geometry = _sections(scene, owners, 0, shift)
    version, stock = sgo.read(_read_object(game, STOCK_HULL))
    archive_version, skeleton = _open_model(game, stock['animation_model'])
    host, host_mesh = c130_model._host(game)
    rig = None
    if ac8:
        from landship_motion import Rig
        rig = Rig(ac8, shift)
        textures, slots = _surface_maps(scene, ac8, source_dds)
    else:
        textures, slots = _textures(scene, source_dds)
    print('Packing hull meshes', flush=True)
    hull = _mesh(skeleton, HULL_BONE, host, host_mesh, geometry, slots, rig, material_names)
    if rig:
        import landship_airlift
        hull = landship_airlift.transports(game, hull, host, host_mesh, textures, shift)
    stats = []
    models = model_lod.lods(hull, (model_lod.Level(0.47, 2.0), model_lod.Level(0.16, 5.0)), stats=stats)
    issues = model_lod.check_lods(hull, models)
    if issues or len(models) != 2:
        raise ValueError(f'Hull LODs: {issues or stats}')
    member = KEY.lower() + '.mdb'
    lod_names = [(model_lod.lod_name(member, i), distance) for i, (_, distance) in enumerate(models, start=1)]
    print('Packing fitted physics and battery assets', flush=True)
    body_offset = _bind_position(hull, HULL_BONE)
    files, settings, locators = _weapons(game, scene, owners, host, host_mesh, slots, textures, body_offset, shift)
    core = (0.0, 43.0, -0.5 + shift[2])
    boxes = _hull_collision(scene, owners, shift)
    animation = _animation(game, stock['animation_model'])
    files.update({
        _object(KEY, 'MRAB'): _archive(archive_version, [(member, hull), *[
            (name, md) for (name, _), (md, _) in zip(lod_names, models)
        ]], textures),
        _object(KEY, 'CAS'): rig.bake(animation) if rig else animation,
        _object(KEY, 'SHKT'): _relocated_physics(game, stock['ragdoll'],
                                               f'{STOCK_HULL.lower()}.{HULL_BONE}', boxes, core),
    })
    for i, z in enumerate((-185.0, -115.0, -45.0, 30.0, 105.0, 185.0), start=1):
        point = np.array((0.0, 15.0, z)) - body_offset
        locators.append(LOC(f'landship_contact_{i}', HULL_BONE, 0, (*map(float, point), 1.0), 22.0))
    old = stock['animation_model']
    mab = mab_legacy.mab_add_locators(old[2], locators)
    stock.update(
        edf6vc_land_battleship=1,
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
    if rig:
        stock['edf6vc_airlift'] = 3
    files[_object(KEY)] = sgo.write_depth_first(version, dict(sorted(stock.items())))
    audit(files)
    return files, {'triangles': int(len(scene.triangles)), 'size_m': (hi - lo).tolist(),
                   'animated_hatches': len(rig.hatches) if rig else 0,
                   'suspension_groups': sum(n.startswith('BN_SubCat_') for n in rig.pivots) if rig else 0,
                   'main_axles': sum(n.startswith('ls_axle_') for n in rig.pivots) if rig else 0,
                   'hull_lods': stats, 'collision_pieces': len(boxes), 'main_turrets': len(TURRETS),
                   'vls_launchers': len(LAUNCHERS), 'rounds_per_launcher': ROUNDS_PER_LAUNCHER}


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
    require(parent.get('edf6vc_land_battleship') == 1, 'Missing allied battery ownership marker')
    parts = parent['parts_setting']
    require(len(parts) == len(TURRETS) + len(CONTROLLERS), 'Unexpected number of fortress parts')
    require([p[2] for p in parts] == [0] * len(TURRETS) + [1] * len(CONTROLLERS),
            'Mission part lookup requires group masks 1 and 2')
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
            if any(md.name_of(b.name).startswith('BN_') for b in md.bones):
                from landship_motion import validate
                validate(files[app_key(am[1])], md)
            if parent.get('edf6vc_airlift', 0) >= 2:
                import landship_airlift
                lifts = parent['edf6vc_airlift'] >= 3
                landship_airlift.validate(md, lifts)
                for lod in models[1:]:
                    landship_airlift.validate(mdb.mdb_read(next(f.data for f in archive.files
                                                                if f.name.lower() == lod.lower())), lifts)
            continue
        muzzle, fire, effect, _ = config['battery_config']
        locators = {loc.name: loc for i, loc in mab_legacy.mab_locators(am[2]) if i == 0}
        require(muzzle in locators and {'AIM', 'AIM_TARGET', 'AIM_AXIS'} <= locators.keys(),
                f'{rel}: missing a native battery locator')
        require(fire[0] in config and effect in config, f'{rel}: missing native weapon or charge effect')
        if '_GUN_' in rel and parent.get('edf6vc_airlift', 0) >= 2:
            require(config[fire[0]][0] == 'SolidBullet01Rail', f'{rel}: missing Epsilon rail effect')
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
