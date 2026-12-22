"""The district's giant mushroom: the authored GLB on the ant's skeleton, played by the Berserker's clips.

Everything is fitted at the ant's size, where its feet, leg pivots and physics proxies are measured, and enlarged by
GIANT as the last step (the model and its debris here, the physics in mushroom_hitbox.enlarge)."""
from __future__ import annotations

from dataclasses import replace
from pathlib import Path
import math

import numpy as np

import gltf
import graft_pure
import jet_models
import mdb
import obj_model
import texfile
import texfile_accel

ARCHIVE = 'EDF6VC_MUSHROOM.MRAB'
MODEL = 'mushroom.mdb'
SCALE = 1.8
GIANT = 1.5     # the finished creature against the ant-sized fit: about 24 m tall
SOURCE_DIR = 'mushroom_giant'   # its model pack folder (obj_model.model_dir)
# Original GLB coordinates are in metres, +Y up, +Z towards the eyes.
HEAD = (0., 8.05, 0.)
EYE_Y = 8.03
STEM_JOINTS = (('ms_stem_low', 3.25), ('ms_stem_high', 5.85))
LEG_PAIRS = (('nakaasi', 'l'), ('usiroasi', 'l'), ('usiroasi', 'r'),
             ('nakaasi', 'r'), ('maeasi', 'r'), ('maeasi', 'l'))


def _source_path() -> Path:
    if folder := obj_model.model_dir(SOURCE_DIR):
        path = Path(folder) / 'mushroom.glb'
        if path.is_file():
            return path
    raise FileNotFoundError(f'models/{SOURCE_DIR}/mushroom.glb')


def _geometry(path):
    """Associate scene triangles with the named mesh nodes in the GLB traversal."""
    scene = gltf.read(str(path))
    doc, _ = gltf._container(str(path))
    nodes = doc['nodes']
    names = []

    def visit(i):
        node = nodes[i]
        if 'mesh' in node:
            names.append(node['name'])
        for child in node.get('children', ()):
            visit(child)

    for root in doc['scenes'][doc.get('scene', 0)]['nodes']:
        visit(root)
    if len(set(names)) != len(names) or scene.mesh is None or scene.uvs is None:
        raise ValueError('mushroom source requires uniquely named textured mesh nodes')
    return scene, names


def _custom_bones(md, body):
    def append(name, parent, point):
        index = mdb.insert_bone(md, name, parent)
        bone = md.bones[index]
        world = mdb.ident()
        world[12:15] = (np.array(point) * SCALE).tolist()
        bone.local = mdb.mmul(world, md.bones[bone.parent].inv_bind)
        bone.inv_bind = mdb.inverse_affine(world)
        bone.kind = 3
        bone.bounded = 1

    append('ms_head', body, HEAD)
    parent = body
    for name, height in STEM_JOINTS:
        append(name, parent, (0., height, 0.))
        parent = name
    for side, sign in [('l', -1), ('r', 1)]:
        append(f'ms_eye_{side}', 'ms_head', (sign * .50, EYE_Y, 1.16))
        append(f'ms_jaw_{side}', 'ms_head', (sign * .38, 7.81, 1.02))
        append(f'ms_arm_{side}', 'ms_head', (sign * .94, 8.03, 0.))
        append(f'ms_cap_{side}', f'ms_arm_{side}', (sign * 1.36, 8., 0.))
    for i, (family, side) in enumerate(LEG_PAIRS):
        foot = md.bones[mdb.insert_bone(md, f'ms_sole_{i}', f'{family}3_{side}')]
        foot.kind, foot.bounded = 3, 1
    _fold_controls(md)


def _fold_controls(md):
    """Identity parent transforms layer the dormant pose over the live native gait."""
    from mdb_jet import link

    targets = {'kosi'}
    for i, (family, side) in enumerate(LEG_PAIRS):
        targets.update((f'{family}1_{side}', f'{family}2_{side}', f'ms_sole_{i}'))
    # The donor's render meshes have already been stripped. Reindex the preorder
    # skeleton before binding the mushroom geometry or its physics proxies by name.
    bones, indices = [], {}
    for old in md.bones:
        parent = indices.get(old.parent, -1)
        name = md.name_of(old.name)
        if name in targets:
            inv_bind = bones[parent].inv_bind
            bones.append(replace(old, index=len(bones), parent=parent, name=len(md.names),
                                 kind=3, bounded=0, local=mdb.ident(), inv_bind=list(inv_bind)))
            md.names.append('ms_fold_' + name)
            parent = len(bones) - 1
        indices[old.index] = len(bones)
        bones.append(replace(old, index=len(bones), parent=parent))
    md.bones = bones
    link(md.bones)


def _leg_frame(i):
    angle = i * math.tau / 6 + .17 + .047 * math.sin(2 * i)
    radial = np.array([math.cos(angle), 0., -math.sin(angle)])
    cross = np.array([-math.sin(angle), 0., -math.cos(angle)])
    return radial, cross


def _move_segment(points, start, end, new_start, new_end):
    """Move both ends of a tapered link onto the actual CAS-driven pivots."""
    axis, target = end - start, new_end - new_start
    a, b = axis / gltf.norm(axis), target / gltf.norm(target)
    cross = np.cross(a, b)
    skew = np.array([[0, -cross[2], cross[1]], [cross[2], 0, -cross[0]], [-cross[1], cross[0], 0]])
    rotation = np.eye(3) + skew + gltf.mul(skew, skew) / (1 + gltf.dot(a, b))
    t = gltf.dot(points - start, a)
    radial = points - start - t[:, None] * a
    return new_start + gltf.mul(radial, rotation.T) * SCALE + t[:, None] * target / gltf.norm(axis)


def _foot_placements(scene, names, donor, world):
    """Align the authored claw tips to each native foot's sole and outward direction."""
    donor_points = graft_pure.skinned_points(donor)
    placements = []
    for i, (family, side) in enumerate(LEG_PAIRS):
        claw_meshes = [j for j,n in enumerate(names) if n.startswith(f'Claw {i} ')]
        claw = scene.positions[np.unique(scene.triangles[np.isin(scene.mesh, claw_meshes)])]
        distal = mdb.bone_named(donor, f'{family}3_{side}')
        stock = np.unique(donor_points[distal], axis=0)
        def sole(points, band):
            low = points[:, 1].min()
            bottom = points[points[:, 1] < low + band].mean(axis=0)
            bottom[1] = low
            return bottom
        origin, target = sole(claw, .025), sole(stock, .045)
        radial, _ = _leg_frame(i)
        direction = target - world[distal][12:15]
        angle = math.atan2(direction[2], direction[0]) - math.atan2(radial[2], radial[0])
        c, s = math.cos(angle), math.sin(angle)
        rotation = np.array([[c, 0., s], [0., 1., 0.], [-s, 0., c]])
        placements.append((origin, target, rotation))
    return placements


def _leg(name, points, md, world, feet):
    kind, *parts = name.split()
    i = int(parts[1] if kind == 'Leaf' else parts[0])
    family, side = LEG_PAIRS[i]
    radial, cross = _leg_frame(i)
    def local(r, x, y):
        return r * radial + x * cross + np.array([0., y, 0.])
    hip, elbow, ankle = local(.44, 0, 1.66), local(1.03, .09, 1.12), local(1.48, .17, 1.43)
    bones = [mdb.bone_named(md, f'{family}{j}_{side}') for j in [1, 2, 3]]
    sole = mdb.bone_named(md, f'ms_sole_{i}')
    p1 = np.array(world[bones[1]][12:15])
    origin, target, rotation = feet[i]
    leaf_base = gltf.mul(ankle - origin, rotation) * SCALE + target
    if kind not in ('Coxa', 'Tibia'):
        return gltf.mul(points - origin, rotation) * SCALE + target, [[(sole, 1.)] for _ in points]

    if kind == 'Coxa':
        body_attach = hip * SCALE
        pos = _move_segment(points, hip, elbow, body_attach, p1)
        weight = np.clip(gltf.dot(points - hip, elbow - hip) / gltf.dot(elbow - hip, elbow - hip), 0, 1)
        near, far = mdb.bone_named(md, 'kosi'), bones[0]
        # At the donor knee either parent or child has the same position.
    else:
        pos = _move_segment(points, elbow, ankle, p1, leaf_base)
        weight = np.clip(gltf.dot(points - elbow, ankle - elbow) / gltf.dot(ankle - elbow, ankle - elbow), 0, 1)
        near, far = bones[1], sole
    weight = weight * weight * (3 - 2 * weight)
    skins = [[(bone, float(w)) for bone, w in ((near, 1-t), (far, t)) if w > 0] for t in weight]
    return pos, skins


def _each(function, *arrays):
    """math's own function over arrays. numpy's sin / arctan2 pick a kernel by CPU, and the last bits with it."""
    return np.fromiter(map(function, *(np.ravel(a).tolist() for a in arrays)), float).reshape(np.shape(arrays[0]))


def _normals(points, tris):
    face = np.cross(points[tris[:,1]] - points[tris[:,0]], points[tris[:,2]] - points[tris[:,0]])
    norms = np.zeros_like(points)
    for k in range(3):
        np.add.at(norms, tris[:,k], face)
    return norms / np.maximum(np.sqrt((norms*norms).sum(axis=1))[:,None], 1e-12)


def _ribbed_interior(points, uvs, tris, plate, side):
    """The inside of a cap arm as folded gills. The authored sheet is the plate's grid again, wound the wrong way and
    lying a hair off the plate, so the open arm shows it as a flat dark film: turn it to face inwards, raise the
    folds off the plate and close both ends of the shell. Returns (points, normals, uvs, triangles)."""
    tris = tris[:, ::-1]
    u, v = uvs.T
    belly = _each(lambda x: math.sin(math.pi*x), v)
    folds = _each(lambda x, b: math.cos(math.tau*(19*x + .21*b)), u, belly)
    height = _each(lambda x: math.sin(math.pi*x), u) * belly * (.048 + .042*folds)
    inwards = points - plate
    inwards = inwards / np.maximum(np.sqrt((inwards*inwards).sum(axis=1))[:,None], 1e-10)
    raised = points + inwards * height[:,None]
    norms = _normals(raised, tris)
    if (norms * inwards).sum() < 0.:
        raise ValueError('the ribbed arm interior does not face inwards')
    out_points, out_norms, out_uvs, out_tris = [raised], [norms], [uvs], [tris]
    count = len(points)
    for column in (0., 1.):
        ring = np.flatnonzero(u == column)
        ring = ring[np.argsort(v[ring], kind='stable')]
        facing = np.array([-side, 0., math.copysign(.23, raised[ring,2].mean())])
        facing = facing / gltf.norm(facing)
        out_points.append(np.stack((plate[ring], raised[ring]), axis=1).reshape(-1, 3))
        out_norms.append(np.repeat(facing[None], 2*len(ring), axis=0))
        out_uvs.append(np.column_stack((np.tile((0., 1.), len(ring)), np.repeat(v[ring], 2))))
        corners = out_points[-1]
        for i in range(0, 2*len(ring)-2, 2):
            for tri in ((i, i+1, i+2), (i+2, i+1, i+3)):
                p, q, r = corners[list(tri)]
                if gltf.dot(np.cross(q-p, r-p), facing) < 0.:
                    tri = tri[::-1]
                out_tris.append(np.array([tri]) + count)
        count += 2*len(ring)
    return np.vstack(out_points), np.vstack(out_norms), np.vstack(out_uvs), np.vstack(out_tris)


def _part(scene, i, name, md, world, feet, names):
    mask = scene.mesh == i
    triangles = scene.triangles[mask]
    verts, remap = np.unique(triangles, return_inverse=True)
    tris = remap.reshape(-1, 3)
    points, uvs = scene.positions[verts], scene.uvs[verts]
    norms = skin = None
    if name.startswith(('Coxa ', 'Tibia ', 'Leaf greave ', 'Claw ')):
        pos, skin = _leg(name, points, md, world, feet)
    else:
        pos = points * SCALE
        bone = mdb.bone_named(md, 'ms_head')
        if name in ('Bulb and fluted stalk', 'Rounded underside of bulb', 'Pleated mantle'):
            joints = [('kosi', 1.45), *STEM_JOINTS, ('ms_head', HEAD[1])]
            bones = [mdb.bone_named(md, n) for n, _ in joints]
            band = np.interp(points[:, 1], [y for _, y in joints], np.arange(len(joints)))
            skin = [[(b, float(1-abs(t-j))) for j,b in enumerate(bones) if abs(t-j) < 1] for t in band]
        elif name.startswith(('Eye socket ', 'Eyestalk ', 'Red eye ')):
            side = 'l' if name.endswith(' -1') else 'r'
            bone = mdb.bone_named(md, 'ms_eye_' + side)
        elif name.startswith('Mandible '):
            bone = mdb.bone_named(md, 'ms_jaw_' + name.split()[1])
        elif name.startswith(('L ', 'R ')):
            bone = mdb.bone_named(md, 'ms_cap_' + name[0].lower())
        elif name.startswith('Hinge '):
            _, side, segment = name.split()
            suffix = 'l' if side == '-1' else 'r'
            bone = mdb.bone_named(md, 'ms_arm_' + suffix)
            if segment == '1':
                # Its inner end meets the arm's first rod; its outer end travels with the plate.
                cap = mdb.bone_named(md, 'ms_cap_' + suffix)
                t = np.clip((np.abs(points[:, 0]) - 1.34) / .28, 0., 1.)
                skin = [[(b, float(w)) for b,w in ((bone,1-v),(cap,v)) if w > 0] for v in t]
        if name.endswith(' ribbed jaw interior'):
            outer = np.unique(scene.triangles[scene.mesh == names.index(name[0] + ' marked jaw plate')])
            if not np.allclose(scene.uvs[outer], uvs):
                raise ValueError(f'{name}: not the grid of its plate')
            pos, norms, uvs, tris = _ribbed_interior(pos, uvs, tris, scene.positions[outer] * SCALE,
                                                     -1. if name[0] == 'L' else 1.)
        elif name == 'Rim bridge 1':
            tris = tris[:, ::-1]    # authored facing into the head
    # The source has no vertex normals. Recompute after fitting its legs to the native joints.
    if norms is None:
        norms = _normals(pos, tris)
    mat, = np.unique(scene.material[mask])
    part = obj_model.Part(name, scene.materials[mat].name, [
        obj_model.Vertex(tuple(p), tuple(n), tuple(uv)) for p,n,uv in zip(pos, norms, uvs)],
        list(map(tuple, tris.tolist())))
    return part, skin if skin is not None else obj_model.rigid(part,bone)


def _pixels(png, name):
    if not png:
        raise ValueError(f'missing embedded PNG on {name}')
    image = texfile.decode_png(png)
    if image.width == image.height == 512:
        return np.frombuffer(image.rgba, np.uint8).reshape(512,512,4).copy()
    # Area average the authored 768x768 maps to power-of-two maps for the native streaming LODs.
    if image.width != 768 or image.height != 768:
        raise ValueError(f'{name}: unexpected authored texture size {image.width}x{image.height}')
    src = np.frombuffer(image.rgba, np.uint8).reshape(768,768,4).astype(np.uint16)
    # Each three texels becomes two samples over 1.5-texel intervals.
    def half_three(x):
        a,b,c = x[0::3],x[1::3],x[2::3]
        return np.stack(((2*a+b+1)//3, (b+2*c+1)//3),axis=1).reshape(512,*a.shape[1:])
    return half_three(half_three(src).swapaxes(0,1)).swapaxes(0,1).astype(np.uint8)


def _texture(pixels):
    return texfile_accel.dxt1_dds(texfile.Image(512,512,bytearray(pixels.tobytes())))


def _eye_material(game, md, mat, textures, albedo):
    """Use the stock skinned light shader. Eye.emissiveTexture is a greyscale sRGB mask."""
    import dreadnought_model as light

    host, layout = light._host(game, light.LIGHT_HOST)
    mask = _pixels(mat.emissive_texture, 'Eye.emissiveTexture')
    # Convert the authored mask to linear light for the native roughness/metal/light map.
    linear = [x/12.92 if x <= .04045 else ((x+.055)/1.055)**2.4 for x in (i/255. for i in range(256))]
    mask[:,:,2] = np.array([round(255*x) for x in linear], np.uint8)[mask[:,:,0]]
    mask[:,:,[0,1,3]] = (112, 0, 255)
    textures['ms_eye_rml.dds'] = _texture(mask)
    md, index = obj_model.add_material(md, host, light.LIGHT_HOST[2], 'ms_Eye',
        {'albedo': albedo, 'normal': 'ms_flat.dds', 'param_r_m_light_hr': 'ms_eye_rml.dds'})
    material = md.materials[index]
    # The shader multiplies light_color by albedo. Keep the author's RGB tint and strength.
    md.materials[index] = replace(material, params=[
        replace(p, value=[*mat.emissive, 0.]) if p.name == 'light_color' else p for p in material.params])
    return md, index, layout


# Native enemy damage entries request the donor debris names from this same archive.
# Give them actual pieces of the authored creature, centered on the rigid object's pivot.
DEBRIS = ('Marked dorsal carapace', 'L marked jaw plate', 'R marked jaw plate',
          'Leaf greave 1 False', 'Tibia 3')


def _debris(piece, donor, mushroom, prefix='ms_'):
    from mdb_jet import pack_vertex

    host = donor.objects[0]
    layout = host.meshes[0]
    pos = np.asarray(piece.positions())
    origin = (pos.max(axis=0) + pos.min(axis=0)) / 2
    vertices = [replace(vertex, pos=tuple(point - origin)) for vertex, point in zip(piece.verts, pos)]
    part = replace(piece, verts=vertices)
    copy = mdb.Mdb(donor.version, list(donor.names), [replace(b) for b in donor.bones], [], [], [])
    material = prefix + piece.material
    # ModelDebrisManager draws instanced batches. The live body's damage shader
    # has skinning techniques but no instancing technique for any draw pass.
    fragment_material = donor.materials[layout.material]
    body_material = next(m for m in mushroom.materials if mushroom.name_of(m.name) == material)
    body_textures = {t.kind: mushroom.textures[t.texture].filename for t in body_material.textures}
    textures = {t.kind: body_textures[t.kind] for t in fragment_material.textures}
    copy, index = obj_model.add_material(copy, donor, donor.name_of(fragment_material.name), material, textures)
    tangent = obj_model.tangent_frames(part)
    data = b''.join(pack_vertex(layout.elems, layout.vsize, obj_model._row(layout.elems, v, tb, []))
                    for v, tb in zip(vertices, tangent))
    indices = np.asarray(part.tris, dtype='<u2').tobytes()
    mesh = replace(layout, vdata=data, indices=indices, material=index, mesh_index=0)
    copy.objects = [replace(host, meshes=[mesh])]
    return mdb.mdb_write(graft_pure.recompute_bounds(copy))


def _prepare(game):
    donor = mdb.rab_read(game.read('OBJECT', 'GIANTANT.MRAB'))
    original = mdb.mdb_read(next(f.data for f in donor.files if f.name == 'ari.mdb'))
    md = mdb.Mdb(original.version,list(original.names),[replace(b) for b in original.bones],[],[],[])
    _custom_bones(md, 'kosi')
    world = mdb.bind_world(md)
    scene, names = _geometry(_source_path())
    feet = _foot_placements(scene, names, original, mdb.bind_world(original))
    pieces = [_part(scene, i, name, md, world, feet, names) for i,name in enumerate(names)]
    return donor, original, md, scene, pieces


def _archive(game, donor, original, md, scene, pieces):
    host = original.objects[0]
    extent = obj_model.reach(p for p,_ in pieces)
    meshes = []
    textures = {'ms_flat.dds':texfile.solid_bc5(), 'ms_rough.dds':texfile.solid_dxt1((206,0,255))}
    for mat in scene.materials:
        albedo = 'ms_' + mat.name.lower() + '.dds'
        textures[albedo] = _texture(_pixels(mat.texture, mat.name))
        if mat.name == 'Eye':
            md, mi, layout = _eye_material(game, md, mat, textures, albedo)
        else:
            layout = host.meshes[0]
            md, mi = obj_model.add_material(md, original, 'ari1', 'ms_' + mat.name,
                {'albedo':albedo, 'normal':'ms_flat.dds', 'param_r_m_occ_hr':'ms_rough.dds'})
        meshes.extend(obj_model.build_meshes(layout,[(p,w) for p,w in pieces if p.material == mat.name],mi,extent=extent))
    md.objects = [mdb.Object(host.name, mdb.bone_named(md, 'ari'), [replace(m,mesh_index=i) for i,m in enumerate(meshes)])]
    md = graft_pure.recompute_bounds(md)
    rab = mdb.Rab(donor.version,list(donor.folders),[])
    mdb.insert_member(rab,mdb.RabFile(MODEL,rab.folders.index('MODEL'),0,mdb.cmpl_compress(mdb.mdb_write(jet_models.scale_mdb(md, GIANT)))))
    by_name = {part.name: part for part, _ in pieces}
    for i, name in enumerate(DEBRIS, 1):
        filename = f'ant_debris{i:02d}.mdb'
        template = next(f for f in donor.files if f.name.lower() == filename)
        fragment = _debris(by_name[name], mdb.mdb_read(template.data), md)
        mdb.insert_member(rab, mdb.RabFile(template.name, rab.folders.index('MODEL'), 0,
                                           mdb.cmpl_compress(mdb.mdb_write(jet_models.scale_mdb(
                                               mdb.mdb_read(fragment), GIANT)))))
    graft_pure.copy_texture_members(rab, donor, [t.filename for t in md.textures if t.filename not in textures])
    for name,dds in textures.items():
        obj_model.add_texture(rab,name,dds)
    problems = obj_model.texture_problems(rab,md,MODEL)
    if problems:
        raise ValueError('; '.join(problems))
    return mdb.rab_write(rab)


def build_archive(game):
    return _archive(game, *_prepare(game))


def _sole_tracks(template, original, md, pieces):
    """Keep the actor's native stride and plant its visual claw tips on the local surface."""
    import cas_pose
    import ragdoll_fit

    original_points = graft_pure.skinned_points(original)
    feet = []
    for i, (family, side) in enumerate(LEG_PAIRS):
        name = f'{family}3_{side}'
        parent = mdb.bone_named(md, name)
        matrix = np.asarray(md.bones[parent].inv_bind).reshape(4, 4)
        tips = np.vstack([part.positions() for part, _ in pieces if part.name.startswith(f'Claw {i} ')])
        def local(points):
            points = np.unique(points, axis=0)
            return gltf.mul(np.column_stack((points, np.ones(len(points)))), matrix)
        donor = local(original_points[mdb.bone_named(original, name)])
        feet.append((parent, local(tips), donor))

    pose = cas_pose.CasPose(template)
    bind = np.asarray(mdb.bind_world(md)).reshape(-1, 4, 4)
    pelvis = mdb.bone_named(md, 'kosi')
    states = {'stand', 'turn_L', 'turn_R', 'walk_F', 'walk_B', 'walk_L', 'walk_R'}
    result = {}
    for clip in pose.clips:
        if clip.name not in states:
            continue
        frames = cas_pose.clip_info(pose, clip)[2]
        world = np.array([cas_pose.pose_world(pose, clip, md, i) for i in range(frames)]).reshape(frames,-1,4,4)
        channels = {}
        for i,(parent, tips, stock) in enumerate(feet):
            up = world[:,parent,:,1]
            donor = gltf.mul(up, stock.T).min(axis=1)
            if clip.name == 'stand':
                clearance = np.zeros(frames)
            else:
                # Source contact frames cluster at the bottom of the ankle cycle.
                # Keep its swing height and phase above the planted section.
                floor = np.percentile(donor, 15)
                clearance = np.maximum(0., donor - floor)
            # Native distal joints roll their narrow ant toes almost horizontal.
            # Keep the tall leaf greave upright in surface space while following
            # each ankle's azimuth, including turning and backing up a wall.
            rest = bind[parent,3,:3] - bind[pelvis,3,:3]
            radial = world[:,parent,3,:3] - world[:,pelvis,3,:3]
            yaw = _each(math.atan2, radial[:,2], radial[:,0]) - math.atan2(rest[2], rest[0])
            quaternions = []
            for frame, angle in enumerate(yaw):
                c, s = math.cos(angle), math.sin(angle)
                yaw_matrix = np.array([[c,0.,s],[0.,1.,0.],[-s,0.,c]])
                rotation = gltf.mul(gltf.mul(bind[parent,:3,:3], yaw_matrix), world[frame,parent,:3,:3].T)
                quat = ragdoll_fit._bone_q(rotation)
                if quaternions and sum(a * b for a, b in zip(quaternions[-1], quat)) < 0.:
                    quat = tuple(-v for v in quat)
                quaternions.append(quat)
            shown = gltf.dot(tips[:,:3], bind[parent,:3,1]).min() + world[:,parent,3,1]
            correction = (clearance - shown)[:,None] * up[:,:3]
            channels[f'ms_sole_{i}'] = quaternions
            channels[f'ms_sole_{i}_translation'] = [tuple(row) for row in correction]
        result[clip.name] = channels
    return result


def _fold_tracks(template, md, pieces):
    """Fold both native leg segments up alongside the bulb, retaining their lengths."""
    import cas_pose
    import ragdoll_fit

    pose = cas_pose.CasPose(template)
    stand = next(c for c in pose.clips if c.name == 'stand')
    opened = np.asarray(cas_pose.pose_world(pose, stand, md)).reshape(-1, 4, 4)
    pelvis = mdb.bone_named(md, 'kosi')
    bulb = next(part for part,_ in pieces if part.name == 'Rounded underside of bulb')
    underside = np.asarray(bulb.positions())
    skin = gltf.mul(np.asarray(md.bones[pelvis].inv_bind).reshape(4,4), opened[pelvis])
    settle = (gltf.dot(underside, skin[:3,1]) + skin[3,1]).min() - .08
    legs = [[mdb.bone_named(md, f'{family}{j}_{side}') for j in (1,2,3)]
            for family, side in LEG_PAIRS]

    def align(source, target):
        # Row-vector rotation taking one unit direction into the other.
        axis = np.cross(source, target)
        x,y,z = axis
        skew = np.array([[0.,-z,y],[z,0.,-x],[-y,x,0.]])
        return (np.eye(3) + skew + gltf.mul(skew, skew) / (1.+gltf.dot(source, target))).T

    def smooth(t):
        t = np.clip(t, 0., 1.)
        return t*t*(3.-2.*t)

    channels = {}
    for tick in range(0, 97, 2):
        amount = smooth((tick-12.)/62.)
        body = opened[pelvis].copy()
        body[3,1] -= settle*(1.-amount)

        def emit(name, matrix):
            rotation = ragdoll_fit._bone_q(matrix[:3,:3])
            keys = channels.setdefault(name, [])
            if keys and sum(a * b for a, b in zip(keys[-1], rotation)) < 0.:
                rotation = tuple(-v for v in rotation)
            keys.append(rotation)
            channels.setdefault(name+'_translation', []).append(tuple(matrix[3,:3]))

        # In EDF's row-vector convention, nativeLocal @ control @ desiredParent
        # yields desiredWorld. A unit control therefore restores any running main clip.
        def control(child, desired, parent, desired_parent):
            native_local = gltf.mul(opened[child], gltf.inverse(opened[parent]))
            delta = gltf.mul(gltf.mul(gltf.inverse(native_local), desired), gltf.inverse(desired_parent))
            emit('ms_fold_'+md.name_of(md.bones[child].name), delta)

        body_parent = md.bones[md.bones[pelvis].parent].parent
        control(pelvis, body, body_parent, opened[body_parent])
        for i,(hip, knee, ankle) in enumerate(legs):
            # Alternate the tripod groups; all selectors reach exact identity
            # eight ticks before wake ends (including when the main player is walking).
            t = smooth((tick-12.-38.*(i%2))/38.)
            H, K, A = (opened[j,3,:3] for j in (hip, knee, ankle))
            radial = A.copy()
            radial[1] = 0.
            radial /= gltf.norm(radial)
            tangent = np.array([-radial[2], 0., radial[0]])
            foot = A*t + (radial*1.25 + np.array([0., A[1], 0.]))*(1.-t)
            foot[1] += .22*math.sin(math.pi*t)**2
            updated = []
            for segment, horizontal in ((K-H, .50*radial+.22*tangent), (K-A, .20*radial+.38*tangent)):
                length = gltf.norm(segment)
                folded = horizontal.copy()
                folded[1] = math.sqrt(length*length - gltf.dot(horizontal,horizontal))
                direction = folded*(1.-t) + segment*t
                direction /= gltf.norm(direction)
                updated.append((direction*length, align(segment/length, direction)))
            thigh, shin = updated
            middle = foot + shin[0]
            root = middle - thigh[0]
            def placed(j, point, rotation):
                out = opened[j].copy()
                out[:3,:3] = gltf.mul(opened[j,:3,:3], rotation)
                out[3,:3] = point
                return out
            first = placed(hip,root,thigh[1])
            second = placed(knee,middle,shin[1])
            control(hip,first,pelvis,body)
            control(knee,second,hip,first)
            # Keep the native ankle rigidly with the shin for its damage proxy.
            # Only the leaf/claws counter-rotate to stay upright on the attachment surface.
            ankle_pose = placed(ankle,foot,shin[1])
            foot_pose = placed(ankle,foot,np.eye(3))
            emit(f'ms_fold_ms_sole_{i}', gltf.mul(foot_pose, gltf.inverse(ankle_pose)))
    return {'ground_out': channels}


def skeleton(game):
    """The mushroom's skeleton without its geometry, at the ant's size (mushroom_hitbox fits the physics to it)."""
    donor = mdb.rab_read(game.read('OBJECT', 'GIANTANT.MRAB'))
    md = mdb.mdb_read(next(f.data for f in donor.files if f.name == 'ari.mdb'))
    md.objects = []
    _custom_bones(md, 'kosi')
    return md


def build(root: str) -> dict[str, bytes]:
    import mushroom_animation
    import rootcpk
    game = rootcpk.Game(root)
    template = game.read('OBJECT', 'GIANTANT01.CAS')
    assets = _prepare(game)
    _, original, md, _, pieces = assets
    motion = _sole_tracks(template, original, md, pieces) | _fold_tracks(template, md, pieces)
    gait = mushroom_animation.Gait(template, motion, (md.name_of(b.name) for b in md.bones))
    return {
        'OBJECT/' + ARCHIVE: _archive(game, *assets),
        'OBJECT/EDF6VC_MUSHROOM.CAS': mushroom_animation.berserker(
            game.read('OBJECT', 'E602_BERSERKER_MIDDLE.CAS'), gait, GIANT),
    }
