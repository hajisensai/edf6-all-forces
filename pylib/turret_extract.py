"""Install-time static turret extraction for custom ground vehicles.

Stock EDF6 tank weapon SGOs all use the empty placeholder `v_null.mdb` because each tank's
turret and barrel are skinned directly into the hull MDB under `cannon_main` (or
`Rocketcannon_base` on the Naegling), with zero straddling triangles between turret and hull.

Extracting the 7 stock turret subtrees once at install time into static
`OBJECT/EDF6VC_TURRET_<KEY>.MRAB` + `.SHKT` (the hull ragdoll's turret proxies) + `.SGO` files lets both
the Armory 3D preview (multi-view bone compositing) and in-game battle (EventAnimationObject
attachment) swap turrets dynamically at runtime with zero per-loadout model regeneration.

Vertex buffers keep their exact original positions, normals, tangents and UVs: because
skinned vertices are transformed by `v * bone.inv_bind * bone.world`, setting the extracted
turret root bone's `local` to identity while keeping every turret bone's original `inv_bind`
places the turret's ring at local origin (0, 0, 0) with bit-for-bit original geometry.
"""
from __future__ import annotations

import struct
from copy import deepcopy
from typing import Callable

import dsgo
import hkfile
import mdb
import menu_model
import ragdoll_fit
import sgo

# (turret key, source hull SGO in Root.cpk, turret root bone name)
TURRET_SOURCES: tuple[tuple[str, str, str], ...] = (
    ('BLACKER', 'V505_TANK.SGO', 'cannon_main'),
    ('VARIUS', 'V601_TANK.SGO', 'cannon_main'),
    ('EPSILON', 'VEHICLE403_TANK.SGO', 'cannon_main'),
    ('TITAN', 'VEHICLE404_BIGTANK.SGO', 'cannon_main'),
    ('NAEGLING', 'VEHICLE402_ROCKET.SGO', 'Rocketcannon_base'),
    ('EMC', 'V510_MASER.SGO', 'cannon_main'),
    ('KEPLER', 'V603_FLAK.SGO', 'cannon_main'),
)

# Maps ground_parts.Hull.token -> turret key (for knowing when a hull already has that turret)
HULL_TURRET: dict[str, str] = {
    'BLACKER': 'BLACKER',
    'BLACKER_NO6': 'BLACKER',
    'BLACKER_E11': 'BLACKER',
    'VARIUS': 'VARIUS',
    'EPSILON': 'EPSILON',
    'TITAN': 'TITAN',
    'NAEGLING': 'NAEGLING',
    'NAEGLING_NO6': 'NAEGLING',
    'EMC': 'EMC',
    'KEPLER': 'KEPLER',
}

# Maps weapon stem prefix -> turret key
STEM_TURRET: tuple[tuple[str, str], ...] = (
    ('v_505tank_', 'BLACKER'),
    ('v601_tank_', 'VARIUS'),
    ('v_403tank_', 'EPSILON'),
    ('v_404bigtank_', 'TITAN'),
    ('v_402rocket_', 'NAEGLING'),
    ('v_510_maser_', 'EMC'),
    ('v603_flak_', 'KEPLER'),
)

_ID4 = [1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0]

_FMTS = {1: '<4f', 4: '<3f', 7: '<4e', 12: '<2f', 21: '<4B'}


def turret_for_stem(stem: str) -> str | None:
    low = stem.lower()
    for prefix, key in STEM_TURRET:
        if low.startswith(prefix):
            return key
    return None


def turret_mrab_rel(key: str) -> str:
    return f'OBJECT/EDF6VC_TURRET_{key.upper()}.MRAB'


def turret_sgo_rel(key: str) -> str:
    return f'OBJECT/EDF6VC_TURRET_{key.upper()}.SGO'


def _anim_model(raw: bytes) -> tuple[str, str]:
    doc = dsgo.to_py(dsgo.parse(raw).root) if raw[:4] == b'DSGO' else sgo.load(data=raw)
    am = doc['animation_model'][0]
    return str(am[0]), str(am[1])


def _app_path(path: str) -> tuple[str, str]:
    tail = path.split(':/', 1)[1]
    folder, fname = tail.split('/', 1)
    return folder.upper(), fname.upper()


def _bone_name(md: mdb.Mdb, idx: int) -> str:
    return md.names[idx] if isinstance(idx, int) and 0 <= idx < len(md.names) and md.names[idx] else ''


def _subtree_dfs(md: mdb.Mdb, root_bone: str) -> list[int]:
    root = next((i for i, b in enumerate(md.bones) if _bone_name(md, b.name).lower() == root_bone.lower()), -1)
    if root < 0:
        raise ValueError(f'turret bone {root_bone!r} not found')
    children: dict[int, list[int]] = {}
    for i, b in enumerate(md.bones):
        children.setdefault(b.parent, []).append(i)
    order: list[int] = []
    def walk(i: int) -> None:
        order.append(i)
        for c in children.get(i, ()):
            walk(c)
    walk(root)
    return order


def _relink_bones(bones: list[mdb.Bone]) -> None:
    children: dict[int, list[int]] = {}
    depths = [0] * len(bones)
    for i, b in enumerate(bones):
        b.index = i
        if b.parent >= 0:
            children.setdefault(b.parent, []).append(i)
            depths[i] = depths[b.parent] + 1
    for i, b in enumerate(bones):
        ch = children.get(i, ())
        b.child = ch[0] if ch else -1
        b.child_count = len(ch)
        b.sibling = -1
        for a, nxt in zip(ch, ch[1:]):
            bones[a].sibling = nxt
        b.depth_delta = depths[i] - depths[i - 1] if i > 0 else 0


def extract_turret_mdb(src: mdb.Mdb, root_bone: str) -> mdb.Mdb:
    """Extract only the turret bone subtree and its triangles from `src`."""
    sub_list = _subtree_dfs(src, root_bone)
    sub_set = set(sub_list)
    root_old = sub_list[0]

    # New skeleton: bone 0 = synthetic `mdl` root, bone 1 = turret root (local = I4),
    # bones 2.. = turret descendants keeping their original local & inv_bind matrices.
    new_names: list[str | None] = ['mdl']
    name_index: dict[str, int] = {'mdl': 0}

    def intern(name: str | None) -> int:
        if not name:
            return 0
        if name not in name_index:
            name_index[name] = len(new_names)
            new_names.append(name)
        return name_index[name]

    old_to_new: dict[int, int] = {}
    new_bones: list[mdb.Bone] = [
        mdb.Bone(
            index=0, name=0, parent=-1, sibling=-1, child=-1, child_count=0,
            kind=0, depth_delta=0, pad=0, bounded=0, unk1c=0,
            local=list(_ID4), inv_bind=list(_ID4),
            half=[0.0, 0.0, 0.0, 0.0], centre=[0.0, 0.0, 0.0, 0.0],
        )
    ]
    for old_i in sub_list:
        ob = src.bones[old_i]
        new_i = len(new_bones)
        old_to_new[old_i] = new_i
        parent = 0 if old_i == root_old else old_to_new[ob.parent]
        local = list(_ID4) if old_i == root_old else list(ob.local)
        new_bones.append(mdb.Bone(
            index=new_i,
            name=intern(_bone_name(src, ob.name)),
            parent=parent,
            sibling=-1,
            child=-1,
            child_count=0,
            kind=ob.kind,
            depth_delta=0,
            pad=ob.pad,
            bounded=ob.bounded,
            unk1c=ob.unk1c,
            local=local,
            inv_bind=list(ob.inv_bind),
            half=list(ob.half),
            centre=list(ob.centre),
        ))
    _relink_bones(new_bones)

    # Filter meshes to turret triangles, compact vertex buffers, remap BLENDINDICES and materials.
    used_mats: dict[int, int] = {}
    new_materials: list[mdb.Material] = []
    new_objects: list[mdb.Object] = []

    def map_material(old_mat: int) -> int:
        if old_mat not in used_mats:
            new_idx = len(new_materials)
            used_mats[old_mat] = new_idx
            mat = deepcopy(src.materials[old_mat])
            mat.index = new_idx
            if isinstance(mat.name, int) and 0 <= mat.name < len(src.names):
                mat.name = intern(src.names[mat.name])
            new_materials.append(mat)
        return used_mats[old_mat]

    for obj in src.objects:
        kept_meshes: list[mdb.Mesh] = []
        for mesh in obj.meshes:
            tris = struct.unpack(f'<{len(mesh.indices) // 2}H', mesh.indices)
            idx_el = next((e for e in mesh.elems if e.name.lower() in ('blendindices', 'blend_indices')), None)
            w_el = next((e for e in mesh.elems if e.name.lower() in ('blendweight', 'blend_weight')), None)

            if idx_el is None:
                if obj.bone not in sub_set:
                    continue
                nm = deepcopy(mesh)
                nm.material = map_material(mesh.material)
                kept_meshes.append(nm)
                continue

            ifmt = _FMTS[idx_el.fmt]
            wfmt = _FMTS[w_el.fmt] if w_el else None
            v_in: list[bool] = []
            for vi in range(mesh.nverts):
                base = vi * mesh.vsize
                bs = struct.unpack_from(ifmt, mesh.vdata, base + idx_el.offset)
                ws = struct.unpack_from(wfmt, mesh.vdata, base + w_el.offset) if w_el else (1.0, 0.0, 0.0, 0.0)
                t_w = sum(w for b, w in zip(bs, ws) if w > 0 and int(b) in sub_set)
                v_in.append(t_w > 0.5)

            kept_tris: list[int] = []
            for k in range(0, len(tris), 3):
                a, b, c = tris[k], tris[k + 1], tris[k + 2]
                if v_in[a] and v_in[b] and v_in[c]:
                    kept_tris.extend((a, b, c))
            if not kept_tris:
                continue

            # Compact referenced vertices and remap BLENDINDICES in place.
            remap: dict[int, int] = {}
            out_vdata = bytearray()
            out_indices: list[int] = []
            for old_v in kept_tris:
                nv = remap.get(old_v)
                if nv is None:
                    nv = len(remap)
                    remap[old_v] = nv
                    base = old_v * mesh.vsize
                    chunk = bytearray(mesh.vdata[base:base + mesh.vsize])
                    bs = struct.unpack_from(ifmt, chunk, idx_el.offset)
                    remapped = tuple(old_to_new.get(int(b), 1) for b in bs)
                    struct.pack_into(ifmt, chunk, idx_el.offset, *remapped)
                    out_vdata.extend(chunk)
                out_indices.append(nv)

            kept_meshes.append(mdb.Mesh(
                flags=mesh.flags,
                material=map_material(mesh.material),
                unk08=mesh.unk08,
                vsize=mesh.vsize,
                elems=deepcopy(mesh.elems),
                mesh_index=len(kept_meshes),
                vdata=bytes(out_vdata),
                indices=struct.pack(f'<{len(out_indices)}H', *out_indices),
            ))

        if kept_meshes:
            obj_bone = old_to_new.get(obj.bone, 1)
            new_objects.append(mdb.Object(
                name=intern(_bone_name(src, obj.name)),
                bone=obj_bone,
                meshes=kept_meshes,
            ))

    if not new_objects:
        raise ValueError(f'no turret geometry extracted under {root_bone!r}')

    # Keep only textures referenced by kept materials and renumber material texture slots.
    used_tex: dict[int, int] = {}
    new_textures: list[mdb.Texture] = []
    for mat in new_materials:
        for slot in mat.textures:
            if 0 <= slot.texture < len(src.textures):
                if slot.texture not in used_tex:
                    ti = len(new_textures)
                    used_tex[slot.texture] = ti
                    tx = deepcopy(src.textures[slot.texture])
                    tx.index = ti
                    new_textures.append(tx)
                slot.texture = used_tex[slot.texture]

    out = deepcopy(src)
    out.names = new_names
    out.bones = new_bones
    out.objects = new_objects
    out.materials = new_materials
    out.textures = new_textures
    return out


def _hull(read: Callable[[str, str], bytes | None], hull_sgo: str) -> tuple[bytes, mdb.Rab, mdb.RabFile, mdb.Mdb]:
    """(hull SGO bytes, its model archive, the hull .mdb's entry in it, the hull model)."""
    raw = read('OBJECT', hull_sgo)
    if raw is None:
        raise ValueError(f'missing source hull {hull_sgo}')
    arc_path, mdb_name = _anim_model(raw)
    folder, fname = _app_path(arc_path)
    arc_bytes = read(folder, fname)
    if arc_bytes is None:
        raise ValueError(f'missing source archive {folder}/{fname}')
    src_rab = mdb.rab_read(arc_bytes)
    src_mdb_file = next((f for f in src_rab.files if f.name.lower() == mdb_name.lower()), None)
    if src_mdb_file is None:
        raise ValueError(f'{mdb_name} missing in {fname}')
    return raw, src_rab, src_mdb_file, mdb.mdb_read(src_mdb_file.data)


def _turret_mrab(key: str, src_rab: mdb.Rab, src_mdb_file: mdb.RabFile, turret_mdb: mdb.Mdb) -> tuple[bytes, str]:
    out_mdb_name = f'edf6vc_turret_{key.lower()}.mdb'
    # Keep only texture files referenced by turret_mdb (plus the extracted .mdb), preserving folder order.
    needed_tex = {t.filename.lower() for t in turret_mdb.textures if t.filename}
    files: list[mdb.RabFile] = []
    for rf in src_rab.files:
        low = rf.name.lower()
        if low.endswith('.mdb') or low.endswith('.cas') or low.endswith('.mab'):
            continue
        if low in needed_tex:
            files.append(rf)
    files.append(mdb.RabFile(
        name=out_mdb_name,
        folder=src_mdb_file.folder,
        flag=src_mdb_file.flag,
        stored=mdb.cmpl_compress(mdb.mdb_write(turret_mdb)),
    ))
    out_rab = deepcopy(src_rab)
    out_rab.files = files
    return mdb.rab_write(out_rab), out_mdb_name


def build_turret_mrab(read: Callable[[str, str], bytes | None], key: str, hull_sgo: str, root_bone: str) -> tuple[bytes, str]:
    """Build the static turret .MRAB bytes and its internal .mdb filename."""
    _raw, src_rab, src_mdb_file, src_mdb = _hull(read, hull_sgo)
    return _turret_mrab(key, src_rab, src_mdb_file, extract_turret_mdb(src_mdb, root_bone))


# ------------------------------------------------------------------------------------------ battle members

def _hull_members(raw: bytes) -> tuple[list, list]:
    """The hull SGO's game_object_camera_setting and its ragdoll [shkt app path, binding blob bytes]."""
    if raw[:4] == b'DSGO':
        root = dsgo.parse(raw).root
        rag = root.get('ragdoll')
        camera = dsgo.to_py(root.get('game_object_camera_setting'))
        return camera, [str(rag.items[0]), bytes(rag.items[1].data)]
    _v, members = sgo.read(raw)
    return members['game_object_camera_setting'], [str(members['ragdoll'][0]), bytes(members['ragdoll'][1])]


def _subset(block: hkfile.Block, keep: list[int]) -> hkfile.Block:
    out = hkfile.Block(block.type, len(keep))
    for new, old in enumerate(keep):
        block.copy_element(old, out, new)
    return out


def _turret_physics(shkt: bytes, proxies: set[str]) -> bytes:
    """The hull ragdoll cut down to the bodies named `proxies` (one tree: the joints between two kept bodies, ids
    renumbered; each kept body's material and motion properties; a hknpRagdollData's skeleton cut to the kept bodies'
    bones, the bone whose parent went becoming the root, posed where its body is)."""
    phys = hkfile.Physics.read(shkt)
    if len(phys.systems) != 1:
        raise ValueError(f'{len(phys.systems)} physics systems, a vehicle ragdoll has one')
    system = phys.systems[0]
    v = system.block.value
    keep = [b.index for b in system.bodies if b.name in proxies]
    if {system.bodies[k].name for k in keep} != proxies:
        raise ValueError(f'ragdoll has no body {sorted(proxies - {system.bodies[k].name for k in keep})}')
    body_new = {old: new for new, old in enumerate(keep)}
    joints = [j.index for j in system.joints if j.body_a in body_new and j.body_b in body_new]
    roots = [k for k in keep if not any(system.joints[j].body_a == k for j in joints)]
    if len(roots) != 1:
        raise ValueError(f'the turret bodies make {len(roots)} trees, not one: roots '
                         f'{[system.bodies[k].name for k in roots]}')
    bodies = _subset(v['bodyCinfos'].target, keep)
    for key, member in (('materials', 'materialId'), ('motionProperties', 'motionPropertiesId')):
        used = sorted({bodies[e][member].int() for e in range(bodies.count)})
        new_id = {old: new for new, old in enumerate(used)}
        v[key].set_target(_subset(v[key].target, used))
        for e in range(bodies.count):
            bodies[e][member].set_int(new_id[bodies[e][member].int()])
    v['bodyCinfos'].set_target(bodies)
    cons = _subset(v['constraintCinfos'].target, joints)
    for e in range(cons.count):
        for side in ('bodyA', 'bodyB'):
            cons[e][side].set_int(body_new[cons[e][side].int()])
    v['constraintCinfos'].set_target(cons)
    if system.kind == 'hknpRagdollData':
        if v['bodyTags'].target is not None:
            raise ValueError('ragdoll has body tags: not what this was written for')
        skel = system.skeleton.value     # type: ignore[union-attr]
        parents, bone_body = system.parents(), system.bone_bodies()
        bones = [k for k, b in enumerate(bone_body) if b in body_new]
        if sorted(bone_body[k] for k in bones) != sorted(keep):
            raise ValueError('ragdoll skeleton does not have one bone per kept body')
        bone_new = {old: new for new, old in enumerate(bones)}
        for name in ('referenceFloats', 'floatSlots', 'localFrames', 'partitions'):
            if skel[name].count:
                raise ValueError(f'ragdoll skeleton has {name}: not what this was written for')
        for name in ('parentIndices', 'bones', 'referencePose'):
            skel[name].set_target(_subset(skel[name].target, bones))
        pose = skel['referencePose'].target
        par = skel['parentIndices'].target
        for e, old in enumerate(bones):
            p = parents[old]
            par[e].set_int(bone_new[p] if p in bone_new else -1)
            if p not in bone_new:       # the new root: posed in model space, where its body is
                body = system.bodies[bone_body[old]]
                pose[e]['translation'].set_vec(body.position + (0.0,))
                pose[e]['rotation'].set_vec(body.orientation)
        b2b = _subset(v['boneToBodyMap'].target, bones)
        for e in range(b2b.count):
            b2b[e].set_int(body_new[b2b[e].int()])
        v['boneToBodyMap'].set_target(b2b)
    return phys.write()


def turret_ragdoll(hull_shkt: bytes, blob: bytes, hull_mdb: mdb.Mdb, turret_mdb: mdb.Mdb) -> tuple[bytes, bytes]:
    """(SHKT, binding blob) of the turret object: the hull ragdoll's proxies that the turret's bones pose and draw,
    refitted to the turret model (its root bone at the origin: ragdoll_fit.fit). EventAnimationObject's constructor
    reads `ragdoll` with no fallback (0x5B61ED -> 0x5B647E throws) and binds every bone the blob names
    (docs/jet-model-re.md: a bone the model lacks is a null dereference), so the blob may name only turret bones."""
    bones = {turret_mdb.name_of(b.name) for b in turret_mdb.bones}
    version, inner = sgo.read(blob)
    draw = [e for e in inner['animation_from_ragdoll'] if str(e[0][1]) in bones]
    proxies = {str(e[0][0]) for e in draw}
    pose = [e for e in inner['ragdoll_from_animation'] if str(e[0][1]) in proxies or str(e[0][0]) in bones]
    stray = [e[0] for e in pose if str(e[0][0]) not in bones or str(e[0][1]) not in proxies]
    if stray or not proxies or not pose:
        raise ValueError(f'turret proxies {sorted(proxies)} are not the turret bones\' own: {stray}')
    for e in pose:
        proxies.add(str(e[0][1]))
    inner['animation_from_ragdoll'], inner['ragdoll_from_animation'] = draw, pose
    if set(inner) != {'animation_from_ragdoll', 'ragdoll_from_animation'}:
        raise ValueError(f'ragdoll binding keys {sorted(inner)}')
    cut = _turret_physics(hull_shkt, proxies), sgo.write_depth_first(version, inner)
    return ragdoll_fit.fit(turret_mdb, cut[0], cut[1], hull_mdb)


def turret_shkt_rel(key: str) -> str:
    return f'OBJECT/EDF6VC_TURRET_{key.upper()}.SHKT'


def build_part_sgo(arc_app: str, mdb_name: str, menu_cas_app: str, stock_menu: dict,
                   battle: dict | None = None) -> bytes:
    """Build the SGO of a static part (turret, crawler arm, mech weapon, jet store): menu-safe always; `battle` adds the
    members a spawned object needs (only the turrets are spawned: src/ground_drive.cpp)."""
    battle_model = [[arc_app, mdb_name], menu_cas_app, 0]
    doc: dict = {
        'xgs_scene_object_class': 'EventAnimationObject',
        'animation_model': battle_model,
        'resource': [arc_app, menu_cas_app],
    }
    doc.update(menu_model.vehicle_menu_keys(stock_menu, battle_model, menu_cas_app))
    if battle:
        doc.update(battle)
        doc['resource'].append(battle['ragdoll'][0])      # the object loads it (as tools/make_edf41_objects.py lists it)
    return sgo.write_depth_first(0x102, doc)


def build_turret(read: Callable[[str, str], bytes | None], key: str, hull_sgo: str, root_bone: str,
                 menu_cas_app: str, stock_menu: dict) -> dict[str, bytes]:
    """The turret's MRAB, SHKT and SGO. The plugin spawns the SGO in battle (src/ground_drive.cpp UpdateTurret,
    edf41c::CreateFromPath) as an EventAnimationObject, so it carries what that class's constructors read with no
    fallback: GameObjectBase (0x545670 -> 0x54DDF0) `game_object_camera_setting` (missing: 0x54DEF1 -> 0x54E350 throws
    ut::sgs::InvalidVariantException, which the plugin's noexcept update turns into abort()), and EventAnimationObject
    (0x5B5FB0) `ragdoll`. Both from the hull the turret is cut from."""
    raw, src_rab, src_mdb_file, hull_mdb = _hull(read, hull_sgo)
    turret_mdb = extract_turret_mdb(hull_mdb, root_bone)
    mrab, mdb_name = _turret_mrab(key, src_rab, src_mdb_file, turret_mdb)
    camera, (shkt_app, blob) = _hull_members(raw)
    folder, fname = _app_path(shkt_app)
    hull_shkt = read(folder, fname)
    if hull_shkt is None:
        raise ValueError(f'missing source ragdoll {folder}/{fname}')
    shkt, blob = turret_ragdoll(hull_shkt, blob, hull_mdb, turret_mdb)
    mrab_app = f'app:/object/edf6vc_turret_{key.lower()}.mrab'
    shkt_app = f'app:/object/edf6vc_turret_{key.lower()}.shkt'
    battle = {'ragdoll': [shkt_app, blob], 'game_object_camera_setting': camera}
    sgo_bytes = build_part_sgo(mrab_app, mdb_name, menu_cas_app, stock_menu, battle)
    return {turret_mrab_rel(key): mrab, turret_shkt_rel(key): shkt, turret_sgo_rel(key): sgo_bytes}


def build_all(read: Callable[[str, str], bytes | None], menu_cas_app: str, stock_menu: dict) -> dict[str, bytes]:
    """Build all 7 static turret .MRAB, .SHKT and .SGO files (install-time only)."""
    out: dict[str, bytes] = {}
    for key, hull_sgo, root_bone in TURRET_SOURCES:
        out.update(build_turret(read, key, hull_sgo, root_bone, menu_cas_app, stock_menu))
    return out
