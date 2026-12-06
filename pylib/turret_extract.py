"""Install-time static turret extraction for custom ground vehicles.

Stock EDF6 tank weapon SGOs all use the empty placeholder `v_null.mdb` because each tank's
turret and barrel are skinned directly into the hull MDB under `cannon_main` (or
`Rocketcannon_base` on the Naegling), with zero straddling triangles between turret and hull.

Extracting the 7 stock turret subtrees once at install time into static
`OBJECT/EDF6VC_TURRET_<KEY>.MRAB` + menu-safe `OBJECT/EDF6VC_TURRET_<KEY>.SGO` files lets both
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
import mdb
import menu_model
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


def build_turret_mrab(read: Callable[[str, str], bytes | None], key: str, hull_sgo: str, root_bone: str) -> tuple[bytes, str]:
    """Build the static turret .MRAB bytes and its internal .mdb filename."""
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
    src_mdb = mdb.mdb_read(src_mdb_file.data)
    turret_mdb = extract_turret_mdb(src_mdb, root_bone)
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


def build_part_sgo(arc_app: str, mdb_name: str, menu_cas_app: str, stock_menu: dict) -> bytes:
    """Build a minimal menu-safe SGO for any static part (turret, crawler arm, mech weapon, jet store)."""
    battle_model = [[arc_app, mdb_name], menu_cas_app, 0]
    doc: dict = {
        'xgs_scene_object_class': 'EventAnimationObject',
        'animation_model': battle_model,
        'resource': [arc_app, menu_cas_app],
    }
    doc.update(menu_model.vehicle_menu_keys(stock_menu, battle_model, menu_cas_app))
    return sgo.write_depth_first(0x102, doc)


def build_turret_sgo(key: str, mdb_name: str, menu_cas_app: str, stock_menu: dict) -> bytes:
    """Build a minimal menu-safe SGO for UiHQ_3DModelView and EventAnimationObject."""
    mrab_app = f'app:/object/edf6vc_turret_{key.lower()}.mrab'
    return build_part_sgo(mrab_app, mdb_name, menu_cas_app, stock_menu)


def build_all(read: Callable[[str, str], bytes | None], menu_cas_app: str, stock_menu: dict) -> dict[str, bytes]:
    """Build all 7 static turret .MRAB and .SGO files (install-time only)."""
    out: dict[str, bytes] = {}
    for key, hull_sgo, root_bone in TURRET_SOURCES:
        mrab_bytes, mdb_name = build_turret_mrab(read, key, hull_sgo, root_bone)
        out[turret_mrab_rel(key)] = mrab_bytes
        out[turret_sgo_rel(key)] = build_turret_sgo(key, mdb_name, menu_cas_app, stock_menu)
    return out
