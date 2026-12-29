"""EDF6VC_DRILL.MRAB: the drill tank (EDF: Iron Rain's Tank_C) on the Blacker's skeleton, built from the user's OBJ and
the player's own Root.cpk (pure Python: pylib/obj_model.py, graft_pure, mdb; no numpy / PIL).

The model: the stock Blacker archive (OBJECT/V505_TANK.MRAB, v505_tank.mdb, kept as the model file name: the stock
Vehicle505_Tank class and V505_TANK.SGO name it, with its ragdoll shapes, CAS clips and constraints, all by bone name)
with every stock mesh taken out and the OBJ in their place:
  - the OBJ (MODEL_SUBDIR/OBJ_FILE, one object, two materials) turned from its +X-forward axes into the game's +Z
    forward (AXES), scaled by SCALE and moved OFFSET_Z forward: 13.4 m long, 4.8 m wide and 5.7 m tall in Iron Rain,
    kept at that size (SCALE 1: the user, 2026-10-06, "把钻头车放大一点"; it was 0.8, 6.0 x 3.8 x 4.6 m, to match the
    Blacker's 6.8 x 3.2 m collision shapes): its hull 7.4 x 4.8 x 5.7 m over those shapes (the ragdoll's are the
    physics, kept the Blacker's: the hull's sides sink ~0.8 m into a wall before the shapes meet it, its nose ~0.3 m),
    the complete drill 6.55 m long, including the widest rear fluted section (docs/re/drill-re.md §9);
  - the hull rigidly on the Blacker's `body` bone, the drill (whole connected pieces reaching past DRILL_SPLIT_Z) rigidly on the stock
    bone SPIN_BONE (`catapi_body`, the track rig's root), moved to the drill's axis at its base with the model's axes
    and made a leaf of `body` (its track children handed to `body`, their binds unchanged), so the plugin
    (src/drill.cpp) spins it by turning its local matrix about Z. Why a stock bone: the drawn pose reaches only the
    bones the vehicle's CAS skeleton (v505_tank.cas) names; a bone of our own composes its world matrix all right
    (the 2026-10-05 19:56 play logged it turning) but is drawn at its bind pose, so the drill never turned on screen
    (docs/re/drill-re.md §5.4). `catapi_body` is in that skeleton, carries nothing of ours but the drill (the track
    object is left out), and no SGO entry, ragdoll shape or EDF.dll string names it but one row of the ragdoll's
    binding (the hull's proxy draws it), which the drill tank's SGO drops (tools/make_drill.py free_spin_bone).
    Its stock CAS also writes this bone's old translation in default/fire; animation() removes those tracks
    from a private CAS so the runtime spin remains at the new bind instead of dropping into the hull;
  - a marker bone DRILL_BONE (no geometry) inserted at the end of `body`'s subtree, at the drill's base: the plugin
    tells the drill tank from a stock Blacker by it (the object bones after it move one index on; no stock data
    refers to bones by index: the SGO, CAS, ragdoll and constraints name them);
  - two materials made from the Blacker's hull material (its shader and parameters): MI_Tank_C (the upper hull and
    the drill) and MI_Tank_B_CS (the lower hull, tracks and running gear), both on the OBJ's Tank_C_BC.png atlas
    (MATERIALS: the lower hull was a plain dark steel until 2026-10-09); their normal maps flat, their roughness /
    metal / occlusion maps one neutral value.
The track object (Caterpi) is left out; its materials stay (the SGO's tank_caterpillar_animation names them), as do
the Blacker's hull and light materials, but no mesh draws any of the five: their texture slots take the model's own
plain textures (blank_unused_materials) and the Blacker's textures (12 MB, 74% of the archive) are not written.

The OBJ is the user's (a ripped game asset, never in the repository): model_dir() finds it where obj_model.model_dir
looks ($EDF6VC_MODELS, `models` next to the installer, the developer's folder).
"""
from __future__ import annotations

import math
import os
import struct
from dataclasses import replace

import cockpits
import graft_pure as g
import cas_pose
import obj_model as om
import texfile
from mdb import Bone, Mdb, Texture, bind_world, cmpl_compress, cmpl_decompress, inverse_affine, mdb_read, mdb_write, mmul, rab_read, rab_write
from mdb_jet import link

HOST_ARC, HOST_MDB = 'V505_TANK.MRAB', 'v505_tank.mdb'
HOST_CAS, OUT_CAS = 'V505_TANK.CAS', 'EDF6VC_DRILL.CAS'
OUT_ARC = 'EDF6VC_DRILL.MRAB'
MODEL_SUBDIR, OBJ_FILE = 'drill_tank', 'drill_tank.obj'
# The OBJ's materials -> (the game material each becomes, its albedo: a texture file next to the OBJ; the MTL has no
# map_Kd). Iron Rain's Tank_C_BC.png is ONE atlas for both: MI_Tank_B_CS (the lower hull, running gear and tracks, y
# 0..1.85 m, 73k of the hull's 106k vertices) maps its road wheels, sprockets, track strips and lower plates onto the
# atlas islands MI_Tank_C never uses (bottom-left wheels / track rows, the left side plates; texture_coverage(): with
# it the two materials cover twice the atlas MI_Tank_C alone does). It used to be drawn a plain dark steel because
# no `Tank_B` texture came with the model: the 2026-10-09 report "钻头战车的车体少了贴图" (docs/re/drill-re.md §10).
MATERIALS = {'MI_Tank_C': ('edf6vc_drill_c', 'Tank_C_BC.png'), 'MI_Tank_B_CS': ('edf6vc_drill_b', 'Tank_C_BC.png')}
ALBEDO_TEX = {'Tank_C_BC.png': 'edf6vc_drill_c.dds'}    # each source texture's archive file (one per source)
STEEL = (62, 64, 60)                                     # dark steel: the albedo of the stock materials no mesh draws
FLAT_NORMAL, NEUTRAL_RMO = texfile.FLAT_NORMAL_XY, (150, 110, 255)   # tangent-space up; roughness 0.6, metal 0.43, no occlusion
TEMPLATE_MATERIAL = 'v505_tank'
NORMAL_TEX, RMO_TEX, STEEL_TEX = 'edf6vc_drill_n.dds', 'edf6vc_drill_rmo.dds', 'edf6vc_drill_steel.dds'
# OBJ (+X forward, +Y up) -> game (+Z forward, +Y up, +X left): x -> z, y -> y, z -> -x (a rotation, no mirror)
AXES: tuple[om.Vec3, om.Vec3, om.Vec3] = ((0.0, 0.0, 1.0), (0.0, 1.0, 0.0), (-1.0, 0.0, 0.0))
SCALE = 1.0
OFFSET_Z = 0.25
CONVERSION = om.Conversion(AXES, SCALE, (0.0, 0.0, OFFSET_Z))
DRILL_SPLIT_Z = 4.5 * SCALE + OFFSET_Z      # selects drill components by their front, never cuts a component in half
DRILL_BONE, DRILL_PARENT = 'edf6vc_drill', 'body'
# The stock bone the drill's geometry rides and the plugin turns (src/drill.cpp kSpinBone; see the module docstring).
SPIN_BONE = 'catapi_body'
# The drill's length and base radius as built (src/drill.cpp kDrillLength / kDrillRadius; tools/selftest.py holds them
# equal; check() holds the geometry to them).
DRILL_LENGTH, DRILL_RADIUS = 6.55, 1.55
# Its base in the model (= the vehicle's frame: x, y up, z forward; src/drill.cpp kDrillBaseY / kDrillBaseZ, the
# contact probes' axis) and its rotational repeat: the mesh maps onto itself turned 1/DRILL_FOLDS of a turn (its
# flutes; src/drill.cpp kSpinRepeat caps the drawn turn a frame under it, docs/re/drill-re.md §4).
DRILL_BASE = (0.0, 4.21, 3.35)
DRILL_FOLDS = 16
# The model's vertex positions are half floats: 4..8 m from the origin one step is 1/256 m, so a stored vertex is up
# to half of that off where the OBJ put it in each axis, ~0.003 m off the axis radially. check() holds the drill's
# geometry to its cylinder within one step (it was 1 mm: the drill at 0.8 of its size passed by luck; at full size a
# flute's edge 5.3 m up is stored 1.2 mm past DRILL_RADIUS).
STORED_STEP = 1.0 / 256.0


class DrillModelError(Exception):
    pass


def _req(ok: bool, msg: str) -> None:
    """A check that also holds under python -O (assert would vanish)."""
    if not ok:
        raise DrillModelError(msg)


def model_dir() -> str | None:
    """The folder that holds MODEL_SUBDIR (obj_model.model_dir: $EDF6VC_MODELS, `models` next to the installer, the
    developer's folder), None when no root has it."""
    d = om.model_dir(MODEL_SUBDIR)
    return os.path.dirname(d) if d else None


def obj_path(models: str | None = None) -> str | None:
    """The drill tank's OBJ, or None when it is not there."""
    d = models or model_dir()
    p = os.path.join(d, MODEL_SUBDIR, OBJ_FILE) if d else None
    return p if p and os.path.isfile(p) else None


def member(rab, name: str):  # noqa: ANN001, ANN201 - mdb.Rab / RabFile
    hit = [f for f in rab.files if f.name.lower() == name.lower()]
    _req(len(hit) == 1, f'{name}: {len(hit)} archive members')
    return hit[0]


# ------------------------------------------------------------------------------------------ geometry

def split(parts: list[om.Part]) -> tuple[list[om.Part], list[om.Part]]:
    """Whole connected pieces reaching in front of the hull belong to the drill.

    The widest rear cone spans z=3.346..5.266 (flute-tip radius 1.551), crossing the old per-triangle cut at 4.75. Cutting its
    triangles left most of that fluted segment on body while the front four cones and tip spun. The source has six
    separate rotational pieces, so preserve their connectivity rather than slicing the cone at an arbitrary plane.
    """
    hull, drill = [], []
    for p in parts:
        for component in om.components(p):
            (drill if component.box()[1][2] > DRILL_SPLIT_Z else hull).append(component)
    return hull, drill


def repeat_share(points: list[om.Vec3], base: om.Vec3, folds: int, tol: float = 0.03) -> float:
    """The share of `points` that land on one of them (within `tol` m) turned 1/folds of a turn about the +Z axis
    through `base`: 1.0 for a mesh that repeats every 1/folds turn."""
    cell: dict[tuple[int, int, int], list[om.Vec3]] = {}
    key = lambda p: (round(p[0] / tol), round(p[1] / tol), round(p[2] / tol))  # noqa: E731
    for p in points:
        cell.setdefault(key(p), []).append(p)
    a = 2.0 * math.pi / folds
    c, s = math.cos(a), math.sin(a)
    hits = 0
    for p in points:
        x, y = p[0] - base[0], p[1] - base[1]
        q = (base[0] + c * x - s * y, base[1] + s * x + c * y, p[2])
        k = key(q)
        near = (o for dx in (-1, 0, 1) for dy in (-1, 0, 1) for dz in (-1, 0, 1)
                for o in cell.get((k[0] + dx, k[1] + dy, k[2] + dz), ()))
        hits += any(math.dist(o, q) < tol for o in near)
    return hits / len(points) if points else 0.0


def drill_axis(drill: list[om.Part]) -> tuple[om.Vec3, float, float]:
    """(base: the axis at the drill's back end, length, base radius) of the drill's vertices: the axis along +Z
    through the middle of their x / y extent."""
    P = [v.pos for p in drill for v in p.verts]
    cx = (min(p[0] for p in P) + max(p[0] for p in P)) / 2
    cy = (min(p[1] for p in P) + max(p[1] for p in P)) / 2
    z0, z1 = min(p[2] for p in P), max(p[2] for p in P)
    r = max(math.hypot(p[0] - cx, p[1] - cy) for p in P)
    return (cx, cy, z0), z1 - z0, r


# ------------------------------------------------------------------------------------------ skeleton

def rehome_spin_bone(md: Mdb, name: str, parent: str, origin: om.Vec3) -> tuple[Mdb, int]:
    """`md` with the stock bone `name` made the drill's spin bone: a leaf under `parent` with its bind at model-space
    `origin` (axes the model's); its children are handed to `parent` with their bind worlds unchanged (so they never
    turn with the drill). Bone order, names and count stay the stock ones. Returns (model, its index)."""
    si, pi = md.bone_index(name), md.bone_index(parent)
    _req(si >= 0 and pi >= 0 and md.bones[si].kind == 3, f'no skin bone {name} / {parent}')
    w = bind_world(md)
    inv_parent = inverse_affine(w[pi])
    bones = []
    for b in md.bones:
        if b.index == si:
            world = g.translation(origin)
            b = replace(b, parent=pi, local=mmul(world, inv_parent),
                        inv_bind=g.translation((-origin[0], -origin[1], -origin[2])))
        elif b.parent == si:
            b = replace(b, parent=pi, local=mmul(w[b.index], inv_parent))
        else:
            b = replace(b)
        bones.append(b)
    link(bones)
    return replace(md, bones=bones), si


def insert_bone(md: Mdb, parent: str, name: str, origin: om.Vec3) -> tuple[Mdb, int]:
    """`md` with a skin bone `name` (kind 3, bounded) under `parent` at model-space `origin` (axes the model's),
    placed at the end of the parent's subtree (preorder kept); every later bone, parent link and object bone shifted.
    Returns (model, its index)."""
    pi = md.bone_index(parent)
    _req(pi >= 0, f'no bone {parent}')
    at = max(g.subtree(md, pi)) + 1
    shift = lambda i: i + 1 if i >= at else i  # noqa: E731
    names = list(md.names) + [name]
    w = bind_world(md)
    world = g.translation(origin)
    bones = []
    for b in md.bones:
        bones.append(replace(b, index=shift(b.index), parent=shift(b.parent) if b.parent >= 0 else -1))
    bones.insert(at, Bone(at, pi, -1, -1, len(names) - 1, 0, 3, 0, 1, 0, 0,
                          mmul(world, inverse_affine(w[pi])), g.translation((-origin[0], -origin[1], -origin[2])),
                          [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0]))
    link(bones)
    objects = [replace(o, bone=shift(o.bone)) for o in md.objects]
    return replace(md, names=names, bones=bones, objects=objects), at


# ------------------------------------------------------------------------------------------ build

def albedo_of(material: str) -> str:
    """The archive texture file an OBJ material's albedo slot names."""
    return ALBEDO_TEX[MATERIALS[material][1]]


def textures(obj: om.ObjFile) -> dict[str, bytes]:
    """The archive's new texture files {name: DDS}: each source albedo once, the flat normal, the neutral RMO, the
    steel of the undrawn stock materials."""
    folder = os.path.dirname(obj.path)
    out = {NORMAL_TEX: texfile.solid_bc5(FLAT_NORMAL), RMO_TEX: texfile.solid_dxt1(NEUTRAL_RMO), STEEL_TEX: texfile.solid_dxt1(STEEL)}
    for source in sorted({src for _, src in MATERIALS.values()}):
        out[ALBEDO_TEX[source]] = om.texture_dds(os.path.join(folder, source))
    return out


def texture_coverage(obj: om.ObjFile, size: int = 256) -> dict[str, float]:
    """The share of the atlas's texels (on a size x size grid) each OBJ material's UV triangles cover, and both
    together ('all'): the evidence that MI_Tank_B_CS is laid out on the same atlas (MATERIALS)."""
    cells: dict[str, set[tuple[int, int]]] = {m: set() for m in MATERIALS}
    for o in obj.objects:
        for f in o.faces:
            if f.material not in cells or any(t < 0 for _, t, _ in f.corners):
                continue
            uv = [obj.uvs[t][:2] for _, t, _ in f.corners]
            for k in range(1, len(uv) - 1):
                _raster(cells[f.material], uv[0], uv[k], uv[k + 1], size)
    out = {m: len(c) / size / size for m, c in cells.items()}
    out['all'] = len(set().union(*cells.values())) / size / size
    return out


def _raster(cells: set[tuple[int, int]], a: tuple[float, float], b: tuple[float, float], c: tuple[float, float], n: int) -> None:
    """Add the grid cells whose centres lie in the UV triangle abc (wrapped into 0..1) to `cells`."""
    pts = [((p[0] % 1.0) * n, (p[1] % 1.0) * n) for p in (a, b, c)]
    if max(abs(pts[i][j] - pts[0][j]) for i in (1, 2) for j in (0, 1)) > n / 2:
        return      # a triangle across the wrap: left out of the estimate
    area = (pts[1][0] - pts[0][0]) * (pts[2][1] - pts[0][1]) - (pts[2][0] - pts[0][0]) * (pts[1][1] - pts[0][1])
    if abs(area) < 1e-12:
        return
    x0, x1 = int(min(p[0] for p in pts)), int(max(p[0] for p in pts))
    y0, y1 = int(min(p[1] for p in pts)), int(max(p[1] for p in pts))
    for y in range(max(0, y0), min(n - 1, y1) + 1):
        for x in range(max(0, x0), min(n - 1, x1) + 1):
            px, py = x + 0.5, y + 0.5
            w1 = ((pts[1][0] - px) * (pts[2][1] - py) - (pts[2][0] - px) * (pts[1][1] - py)) / area
            w2 = ((pts[2][0] - px) * (pts[0][1] - py) - (pts[0][0] - px) * (pts[2][1] - py)) / area
            if w1 >= 0 and w2 >= 0 and w1 + w2 <= 1:
                cells.add((x, y))


def blank_unused_materials(md: Mdb) -> tuple[Mdb, list[str]]:
    """`md` with every material no mesh draws (the Blacker's own five: kept, the SGO scrolls the tracks' by name) on the
    model's plain textures (a normal slot NORMAL_TEX, an albedo the dark steel, any other RMO_TEX: all in the archive,
    4 x 4 each), and its texture table cut to the files a material names (renumbered, order kept). What they drew with
    is never drawn: the Blacker's textures then go from the archive (build_with_info, graft_pure.prune_members).
    Returns the model and the blanked materials' names."""
    drawn = {me.material for o in md.objects for me in o.meshes}
    if all(t.filename.lower() != STEEL_TEX.lower() for t in md.textures):   # no drawn material names the steel
        md = replace(md, textures=list(md.textures) + [Texture(len(md.textures), STEEL_TEX.rsplit('.', 1)[0] + '_DDS', STEEL_TEX, 0)])
    files = {t.filename.lower(): t.index for t in md.textures}
    plain = {'normal': NORMAL_TEX, 'albedo': STEEL_TEX}
    mats, blank = [], []
    for m in md.materials:
        if m.index not in drawn:
            m = replace(m, textures=[replace(x, texture=files[plain.get(x.kind.lower(), RMO_TEX).lower()]) for x in m.textures])
            blank.append(md.name_of(m.name))
        mats.append(m)
    named = sorted({x.texture for m in mats for x in m.textures})
    new = {old: k for k, old in enumerate(named)}
    texs = [replace(md.textures[old], index=new[old]) for old in named]
    mats = [replace(m, textures=[replace(x, texture=new[x.texture]) for x in m.textures]) for m in mats]
    return replace(md, textures=texs, materials=mats), blank


def build_model(game, obj_file: str) -> tuple[Mdb, object, dict[str, bytes], dict]:  # noqa: ANN001 - rootcpk.Game
    """(model, host Rab, new textures, info)."""
    rab = rab_read(game.read('OBJECT', HOST_ARC))
    host = mdb_read(member(rab, HOST_MDB).data)
    obj = om.read_obj(obj_file)
    _req(set(obj.materials) >= set(MATERIALS), f'{obj_file}: materials {sorted(obj.materials)}, want {sorted(MATERIALS)}')
    for mat, (_, f) in MATERIALS.items():
        _req(os.path.isfile(os.path.join(os.path.dirname(obj_file), f)), f'{mat}: {f} not next to {obj_file}')
    hull, drill = split(om.obj_parts(obj, CONVERSION))
    _req(bool(hull) and bool(drill), 'the OBJ has no drill past DRILL_SPLIT_Z (or no hull)')
    base, length, radius = drill_axis(drill)
    _req(abs(length - DRILL_LENGTH) < 0.05 and abs(radius - DRILL_RADIUS) < 0.05,
         f'drill {length:.3f} m long, {radius:.3f} m base radius: DRILL_LENGTH / DRILL_RADIUS are {DRILL_LENGTH} / {DRILL_RADIUS}')
    _req(max(abs(a - b) for a, b in zip(base, DRILL_BASE)) < 0.02, f'drill base {base}: DRILL_BASE is {DRILL_BASE}')
    share = repeat_share([v.pos for p in drill for v in p.verts], base, DRILL_FOLDS)
    _req(share > 0.99, f'the drill repeats every 1/{DRILL_FOLDS} turn for {share:.3f} of its vertices: DRILL_FOLDS is off')
    md = replace(host, objects=[o for o in host.objects if host.name_of(o.name) == 'v505_tank'], buffer_order=None)
    _req(len(md.objects) == 1, 'the Blacker model has no v505_tank object')
    md, marker = insert_bone(md, DRILL_PARENT, DRILL_BONE, base)
    md, drill_bone = rehome_spin_bone(md, SPIN_BONE, DRILL_PARENT, base)
    body = md.bone_index(DRILL_PARENT)
    template = next(me for o in host.objects for me in o.meshes if host.name_of(host.materials[me.material].name) == TEMPLATE_MATERIAL)
    meshes = []
    for mat, (name, _) in MATERIALS.items():
        md, mi = om.add_material(md, host, TEMPLATE_MATERIAL, name,
                                 {'albedo': albedo_of(mat), 'normal': NORMAL_TEX, 'param_r_m_occ_hr': RMO_TEX})
        pieces = [(p, om.rigid(p, body)) for p in hull if p.material == mat]
        pieces += [(p, om.rigid(p, drill_bone)) for p in drill if p.material == mat]
        meshes += om.build_meshes(template, pieces, mi, extent=om.reach([*hull, *drill]))
    meshes = [replace(me, mesh_index=k) for k, me in enumerate(meshes)]
    md = replace(md, objects=[replace(md.objects[0], meshes=meshes)])
    md = g.recompute_bounds(md)
    md, blank = blank_unused_materials(md)
    info = {'drill base': base, 'drill length': length, 'drill radius': radius, 'drill repeat': share, 'meshes': len(meshes),
            'triangles': sum(len(me.indices) // 6 for me in meshes), 'drill bone': drill_bone, 'marker bone': marker,
            'blanked materials': blank}
    return md, rab, textures(obj), info


def build_with_info(game, obj_file: str) -> tuple[bytes, Mdb, dict]:  # noqa: ANN001 - rootcpk.Game
    md, rab, tex, info = build_model(game, obj_file)
    data = mdb_write(md)
    stored = cmpl_compress(data)
    _req(cmpl_decompress(stored) == data, 'CMPL round trip failed')
    member(rab, HOST_MDB).stored = stored
    for name, dds in tex.items():
        om.add_texture(rab, name, dds)
    info['members taken out'] = g.prune_members(rab, [HOST_MDB])
    return rab_write(rab), md, info


def build(game, obj_file: str) -> bytes:  # noqa: ANN001 - rootcpk.Game
    """The finished EDF6VC_DRILL.MRAB."""
    return build_with_info(game, obj_file)[0]


def animation(game, md: Mdb) -> bytes:  # noqa: ANN001
    """The stock clips retargeted to this skeleton, leaving the plugin's spin bone alone.

    Its name remains in the CANM table; only the default/fire writes to its local pose
    are removed. Keeping those writes returns the cone to the old track-rig position.
    """
    host = mdb_read(member(rab_read(game.read('OBJECT', HOST_ARC)), HOST_MDB).data)
    return cas_pose.retarget(game.read('OBJECT', HOST_CAS), host, md, {'default', 'fire'}, {SPIN_BONE})


# ------------------------------------------------------------------------------------------ check

def check(arc: bytes, host_bones: list[str] | None = None) -> None:
    """Re-read `arc` and raise DrillModelError unless: the archive and model round-trip; one object, on a kind-2 bone,
    every mesh valid (vertex / index buffers, < 65536 vertices, mesh_index a permutation, material and blend indices in
    range, skinned only to skin bones, weights 1); every material texture (HD and .lod) an archive member, before the
    model in folder-table order, in the stock HD / .lod layout (obj_model.texture_problems); every bone's bind x
    inverse bind the identity; the bone names in order are `host_bones` (the stock Blacker's) with DRILL_BONE
    inserted under `body`; the drill's geometry skinned to SPIN_BONE alone (a childless bone under `body`, at
    DRILL_BASE with the model's axes, like the marker DRILL_BONE, which carries no geometry), inside the cylinder of
    DRILL_RADIUS round its +Z from its origin to DRILL_LENGTH; every other vertex (the hull) on `body`, behind the
    component selection plane and over the ground: nothing of the hull
    turns with the drill and nothing of the drill stays on the hull."""
    rab = rab_read(arc)
    _req(rab_write(rab) == arc, 'archive does not round-trip')
    data = member(rab, HOST_MDB).data
    md = mdb_read(data)
    _req(mdb_write(md) == data, 'model does not round-trip')
    nb = len(md.bones)
    _req(nb < 256 and len(md.objects) == 1, f'{nb} bones, {len(md.objects)} objects')
    files = {f.name.lower() for f in rab.files}
    bad = om.texture_problems(rab, md, HOST_MDB)
    _req(not bad, 'textures: ' + '; '.join(bad))
    o = md.objects[0]
    _req(md.bones[o.bone].kind == 2 and o.meshes, 'the object is not on a kind-2 bone or has no mesh')
    _req(sorted(me.mesh_index for me in o.meshes) == list(range(len(o.meshes))), 'mesh_index not a permutation')
    w = bind_world(md)
    for b in md.bones:
        p = mmul(w[b.index], b.inv_bind)
        err = max(abs(p[k] - (1.0 if k in (0, 5, 10, 15) else 0.0)) for k in range(16))
        _req(err < 1e-4, f'bone {md.name_of(b.name)}: bind x inverse bind off identity by {err}')
    names = [md.name_of(b.name) for b in md.bones]
    mi, di, body = md.bone_index(DRILL_BONE), md.bone_index(SPIN_BONE), md.bone_index(DRILL_PARENT)
    _req(mi > body >= 0 and md.bones[mi].parent == body and md.bones[mi].kind == 3, f'{DRILL_BONE} not a skin bone under body')
    _req(di > body and md.bones[di].parent == body and md.bones[di].kind == 3 and md.bones[di].child == -1
         and not any(b.parent == di for b in md.bones), f'{SPIN_BONE} not a childless skin bone under body')
    if host_bones is not None:
        # (a finished model also has the seats' eye / screen markers and shell children: cockpits.graft_files)
        _req([n for n in names if n != DRILL_BONE and not cockpits.grafted_bone(n)] == host_bones, 'the stock bones changed')
    for k in (mi, di):
        rot = w[k][:3] + w[k][4:7] + w[k][8:11]
        _req(max(abs(a - b) for a, b in zip(rot, (1, 0, 0, 0, 1, 0, 0, 0, 1))) < 1e-5, f'{names[k]}: axes not the model\'s')
        _req(max(abs(a - b) for a, b in zip(w[k][12:15], DRILL_BASE)) < 0.02, f'{names[k]}: origin {w[k][12:15]}, not DRILL_BASE')
    origin = w[di][12:15]
    drill_pts, hull_lo = 0, 1e9
    for j, me in enumerate(o.meshes):
        nv = me.nverts
        tag = f'mesh {j}'
        if cockpits.grafted_material(md.name_of(md.materials[me.material].name)):
            continue   # a seat's cockpit (cockpits.graft_files), not the hull or the drill
        _req(len(me.vdata) == nv * me.vsize and 0 < nv < 0x10000, f'{tag}: {nv} vertices')
        idx = struct.unpack(f'<{len(me.indices) // 2}H', me.indices)
        _req(idx and len(idx) % 3 == 0 and max(idx) < nv, f'{tag}: index buffer')
        _req(0 <= me.material < len(md.materials), f'{tag}: material {me.material}')
        bi, bw = g.skin_columns(me)
        for p, r, wt in zip(g.mesh_positions(me), bi, bw):
            bone = int(r[0])
            _req(bone < nb and md.bones[bone].kind == 3 and abs(sum(wt) - 1.0) < 1e-3, f'{tag}: skin {r} {wt}')
            if bone == di:
                drill_pts += 1
                rr = math.hypot(p[0] - origin[0], p[1] - origin[1])
                _req(rr <= DRILL_RADIUS + STORED_STEP and -STORED_STEP <= p[2] - origin[2] <= DRILL_LENGTH + 0.05,
                     f'{tag}: drill vertex {p} outside its cylinder')
            else:
                _req(cockpits.own_bone(md, bone) == names[body] and p[2] < DRILL_SPLIT_Z + 1e-3, f'{tag}: vertex {p} on bone {bone}')
                hull_lo = min(hull_lo, p[1])
    _req(drill_pts > 1000 and -0.01 <= hull_lo < 0.05, f'{drill_pts} drill vertices, hull bottom {hull_lo:.3f}')
    for m in md.materials:
        if cockpits.grafted_material(md.name_of(m.name)):
            continue
        for x in m.textures:
            fn = md.textures[x.texture].filename
            stem, ext = fn.rsplit('.', 1)
            for want in (fn, f'{stem}.lod.{ext}'):
                _req(want.lower() in files, f'material {md.name_of(m.name)}: texture member {want} missing')
    for problem in drawn_albedo_problems(md):
        raise DrillModelError(problem)


def drawn_albedo_problems(md: Mdb) -> list[str]:
    """Every material a mesh draws is one of MATERIALS with its source atlas as its albedo (never the plain steel
    of the undrawn stock materials): the 2026-10-09 untextured lower hull, as a check."""
    want = {name: albedo_of(mat).lower() for mat, (name, _) in MATERIALS.items()}
    out = []
    for me in (me for o in md.objects for me in o.meshes):
        m = md.materials[me.material]
        name = md.name_of(m.name)
        if cockpits.grafted_material(name):
            continue   # a seat's cockpit (cockpits.graft_files)
        albedo = next((md.textures[x.texture].filename.lower() for x in m.textures if x.kind.lower() == 'albedo'), None)
        if name not in want:
            out.append(f'mesh on material {name}: not one of the OBJ materials')
        elif albedo != want[name]:
            out.append(f'material {name}: albedo {albedo}, want the atlas {want[name]}')
    return out


def stock_bones(game) -> list[str]:  # noqa: ANN001 - rootcpk.Game
    """The stock Blacker model's bone names, in order (check()'s reference)."""
    md = mdb_read(member(rab_read(game.read('OBJECT', HOST_ARC)), HOST_MDB).data)
    return [md.name_of(b.name) for b in md.bones]
