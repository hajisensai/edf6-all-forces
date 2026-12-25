"""The Arsenal Bird's models (武库鸟, docs/plans/feature-support-jet-models.md §6.6): the airframe and its M101 drone out of the ACE
COMBAT 7 mod "Arsenal Bird (AIAS)" (never in the repository), two archives built at install from the model folder
tools/arsenal_blend.py or tools/prep_arsenal_bird.py makes and the player's own Root.cpk:

  EDF6VC_SALVO_INTERCEPTOR.MRAB   the airframe (MODELS['arsenal_bird']): the carrier launching M101s
                                  (vcobjects.ARSENAL_CARRIER_JET)
  EDF6VC_M101.MRAB                the M101 the drone mode launches (MODELS['m101']: vcobjects.M101_JET)

The Blender pack stores gzip-compressed OBJ geometry, 4:4:4 JPEG colour, lossless PNG normals and surface parameters
at their native resolutions. The separate OBJ export folder holds <model>.obj / .mtl in game space and metres (+Y up, +Z the nose, +X its left, standing on its lowest
point, centred; one OBJ object, the hull, one material), each material's colour (<material>_df.png), normal map (_nm)
and R roughness / G metal / B 0 map (_rml), and arsenal_bird.json (each model's bone, material and size).

The skeleton (preorder; the frame the C-130's: c130_model.py), for each:
  mdl (root: the V506 MAB's locators hang on it, vcobjects.JET_MAB_ROOT) -> <model> (the skinned object's bone),
  globalSRT -> body (the V506's anchor, at c130_model.BODY_AT; no geometry) -> <hull> (the airframe, at the origin) ->
  [the Arsenal Bird's VLS_BONE: on the top of its hull, its centre, where its salvos leave from (vcobjects._ARSENAL);
  its PROP_BONES: each of its propellers' blade sets, at its hub, the plugin spins them (src/jet_flight.cpp Props)] ->
  hp_gun, hp_store (jet_hardpoints.with_hardpoints: placed on its belly for the stock muzzles, as on every jet model
  vcobjects.HARDPOINT_FILES names).
Sizes: the folder's at Spec.scale (the Arsenal Bird 200 m across, the maintainer 2026-11-28: 「缩小点吧，200m或者一百米」;
the folder's 106.56 m is the mod mesh's own scale, AC7's is 1100 m).
The M101's wings: stowed in the folder's model (AC7's weapon mesh, folded under its body); unfold_m101 opens them.
No nozzle bones: the Arsenal Bird flies on propellers and the M101's exhaust is not modelled, and the plugin draws no
flame for a model without them (src/booster.cpp ExhaustOf).
The salvo's missiles leave from VLS_BONE at the stock missile pod's four muzzle offsets (vcobjects.STORES['SALVO']):
the bone's place on the top decides where they appear. There is no launcher mesh: the missiles' own glow is the effect.
Materials: the V505's hull material with the folder's maps, as the C-130's.

    python pylib/salvo_model.py [OUT_DIR]     build both archives from the model folder and the game, check, write
"""
from __future__ import annotations

import json
import math
import os
import struct
from dataclasses import dataclass, replace

import c130_model
import obj_model as om
import texfile
import texfile_accel
from mdb import Mdb, Object, Rab, RabFile, bind_world, cmpl_compress, insert_member, inverse_affine, mdb_read, mdb_write, mmul, rab_read, \
    rab_write

MODEL_SUBDIR = 'arsenal_bird'
MANIFEST = 'arsenal_bird.json'


@dataclass(frozen=True)
class Spec:
    archive: str                # its file in Mods/OBJECT
    mdb: str                    # its model member
    hull: str                   # its one rigid bone
    min_triangles: int          # fewer: the folder is not tools/prep_arsenal_bird.py's
    size: tuple[float, float, float]   # m: span, height, length as built (the folder's x scale, within SIZE_SLACK)
    scale: float = 1.0          # what the folder's model (tools/prep_arsenal_bird.py's) is scaled by
    folded: bool = False        # its wings stowed in the folder's model: unfold_m101 opens them


# The archives' names are the jets' (vcobjects.SALVO_MODEL, M101_MODEL; jet_models.SALVO_FILE, M101_FILE).
MODELS = {
    'arsenal_bird': Spec('EDF6VC_SALVO_INTERCEPTOR.MRAB', 'edf6vc_salvo_interceptor.mdb', 'ab_hull', 110000,
                         (200.0, 27.93, 42.85), 200.0 / 106.56),
    'm101': Spec('EDF6VC_M101.MRAB', 'edf6vc_m101.mdb', 'm101_hull', 4300, (6.37, 1.01, 5.70), folded=True),
}
ARCHIVE = MODELS['arsenal_bird'].archive
# The Arsenal Bird's VLS (vcobjects.ARSENAL_VLS_BONE): a transform-only bone on its hull, its salvos' holder.
VLS_BONE = 'ab_vls'
# Over the top of the hull within VLS_REACH of its centre (x, z: shares of its span, length) the VLS stands highest.
VLS_REACH = (0.05, 0.2)
# The Arsenal Bird's propellers (the user, 2026-11-29: 「螺旋桨不动」): PROP_ENGINES pushers along its trailing edge, each a
# contra-rotating pair of PROP_BLADES-blade sets one behind the other, the blades loose pieces of the hull's mesh (the
# hubs and spinners part of it, round about their axis). Each set rigid on a bone of its own at its hub, in order of the
# engines' x, the forward set first (src/jet_flight.cpp kPropNames, Props spins them about their local z, the nose's
# axis). A blade: a connected piece behind the middle (z < 0), thin along z (less than PROP_THIN, at most a third of its
# reach across) and PROP_REACH across; an engine's blades lie within PROP_LINK of each other across, the engines further.
PROP_ENGINES = 8
PROP_SETS = 2
PROP_BLADES = 4
PROP_BONES = tuple(f'ab_prop{k:02d}' for k in range(PROP_ENGINES * PROP_SETS))
PROP_THIN = 1.7
PROP_REACH = (2.5, 9.5)
PROP_LINK = 7.5
DOCK_BONE = 'ab_dock'
DOCK_MATERIAL = 'ab_latches'
M101_WINGS = ('m101_wing_neg', 'm101_wing_pos')
# The M101's wings (the user, 2026-11-29: 「无人机甚至没展开」): the mod's mesh is AC7's stowed one, its outer wing panels
# folded down and in under the body about hinges along z at its sides, the whole of it rolled a few degrees about z.
# unfold_m101 rolls it back (its two hinges level) and swings each panel, with the pieces lying on it, about its hinge
# out level. A panel: a connected flat piece (its least spread under M101_FLAT of its most) at least M101_PANEL long
# along z, tilted more than M101_FOLD degrees from level; its hinge the line along z through its outermost vertices
# (within M101_EDGE of its reach across). On it: a piece every vertex of which lies within M101_ON of its plane and
# whose centre is more than M101_ROOT from the hinge (the body's hinge fittings right at it stay).
M101_FLAT = 0.06
M101_PANEL = 2.0
M101_FOLD = 30.0
M101_EDGE = 0.02
M101_ON = 0.1
M101_ROOT = 0.25
M101_ROLL = 10.0              # degrees: the most the hinges may be off level (more: not the mod's M101)
SIZE_SLACK = 0.05


class SalvoModelError(Exception):
    pass


def _req(ok: bool, msg: str) -> None:
    if not ok:
        raise SalvoModelError(msg)


def model_dir() -> str | None:
    return om.model_dir(MODEL_SUBDIR)


def read_manifest(folder: str) -> dict:
    with open(os.path.join(folder, MANIFEST), encoding='utf-8') as h:
        m = json.load(h)
    for name in MODELS:
        entry = m.get('models', {}).get(name)
        _req(entry is not None, f'{MANIFEST}: no model {name}')
        _req(set(entry['bones']) == {name} and not entry.get('nozzles') and entry.get('materials'),
             f'{MANIFEST}: {name}: bones {sorted(entry["bones"])}, nozzles {entry.get("nozzles")}')
    if m.get('format') == 'blender':
        props = m['models']['arsenal_bird'].get('prop_pivots', {})
        _req(set(props) == set(PROP_BONES), f'{MANIFEST}: Blender project must have all sixteen propeller pivots')
    return m


def model_files(folder: str) -> list[str]:
    """Every file of the folder the archives are made from (the installer's cache hashes them)."""
    manifest = read_manifest(folder)
    models = manifest['models']
    names = [MANIFEST]
    for name in MODELS:
        names.append(_geometry_file(name, manifest.get('format') == 'blender'))
        if manifest.get('format') != 'blender':
            names.append(f'{name}.mtl')
        for material in models[name]['materials']:
            names.extend((_colour_file(material, manifest.get('format') == 'blender'),
                          f'{material}_nm.png', f'{material}_rml.png'))
    return [os.path.join(folder, n) for n in names]


def skeleton(name: str) -> list[tuple[str, str | None]]:
    """(bone, parent) in preorder: the V506's frame, then the hull (hardpoints: added after)."""
    hull = MODELS[name].hull
    out = [('mdl', None), (name, 'mdl'), ('globalSRT', 'mdl'), ('body', 'globalSRT'), (hull, 'body')]
    moving = (VLS_BONE, *PROP_BONES, DOCK_BONE) if name == 'arsenal_bird' else M101_WINGS
    return out + [(b, hull) for b in moving]


def _blade(part: om.Part) -> tuple[float, float, float] | None:
    """The centre of `part` (one connected piece) if it is a propeller blade (PROP_THIN, PROP_REACH), else None."""
    lo, hi = part.box()
    size = [hi[k] - lo[k] for k in range(3)]
    across = max(size[0], size[1])
    centre = tuple((lo[k] + hi[k]) / 2.0 for k in range(3))
    ok = size[2] < PROP_THIN and across > 3.0 * size[2] and PROP_REACH[0] < across < PROP_REACH[1] and centre[2] < 0.0
    return centre if ok else None  # type: ignore[return-value]


def split_props(parts: list[om.Part]) -> tuple[list[om.Part], list[tuple[om.Part, tuple[float, float, float]]]]:
    """(`parts` without their propeller blades, [(a blade set, its hub)] in PROP_BONES' order): the Arsenal Bird's
    blades (_blade) grouped by engine (PROP_LINK), each engine's split by depth into its PROP_SETS sets, the forward one
    first; the hub the mean of a set's blade centres. A model whose blades do not come to PROP_ENGINES engines of
    PROP_SETS x PROP_BLADES is not tools/prep_arsenal_bird.py's."""
    import numpy as np
    rest: list[om.Part] = []
    blades: list[tuple[om.Part, np.ndarray]] = []
    for part in parts:
        keep = []
        for piece in om.components(part):
            c = _blade(piece)
            if c is None:
                keep.append(piece)
            else:
                blades.append((piece, np.array(c)))
        if keep:
            rest.append(om.merge(keep, part.name))
    engines: list[list[tuple[om.Part, np.ndarray]]] = []
    for b in blades:
        near = [e for e in engines if any(np.hypot(*(b[1][:2] - o[1][:2])) < PROP_LINK for o in e)]
        merged = [b]
        for e in near:
            merged += e
            engines.remove(e)
        engines.append(merged)
    sizes = sorted(len(e) for e in engines)
    _req(sizes == [PROP_SETS * PROP_BLADES] * PROP_ENGINES,
         f'propellers: {len(blades)} blades on {len(engines)} engines {sizes}, not {PROP_ENGINES} of '
         f'{PROP_SETS} x {PROP_BLADES}')
    out = []
    for e in sorted(engines, key=lambda e: float(np.mean([c[0] for _p, c in e]))):
        e = sorted(e, key=lambda b: -float(b[1][2]))     # forward first
        for k in range(PROP_SETS):
            group = e[k * PROP_BLADES:(k + 1) * PROP_BLADES]
            if k:
                _req(float(e[k * PROP_BLADES - 1][1][2]) - float(group[0][1][2]) > PROP_THIN * 0.25,
                     f'propellers: an engine sets not one behind the other ({[round(float(c[2]), 2) for _p, c in e]})')
            hub = np.mean([c for _p, c in group], axis=0)
            out.append((om.merge([p for p, _c in group], f'{PROP_BONES[len(out)]}'), tuple(float(x) for x in hub)))
    return rest, out


def _turned(part: om.Part, about: tuple[float, float], angle: float) -> om.Part:
    """`part` turned `angle` radians about the z axis through (x, y) `about`, positions and normals."""
    c, s = math.cos(angle), math.sin(angle)

    def pos(p):  # noqa: ANN001, ANN202
        x, y = p[0] - about[0], p[1] - about[1]
        return (about[0] + c * x - s * y, about[1] + s * x + c * y, p[2])

    def nrm(n):  # noqa: ANN001, ANN202
        return (c * n[0] - s * n[1], s * n[0] + c * n[1], n[2])
    return replace(part, verts=[replace(v, pos=pos(v.pos), normal=nrm(v.normal)) for v in part.verts])


def unfold_m101(parts: list[om.Part]) -> tuple[list[om.Part], dict[str, tuple[float, float, float, float]]]:
    """The M101's `parts` (the model folder's, in its space) with its wings out (M101_*): rolled level by its two
    hinges, each folded panel and the pieces on it turned about its hinge until it reaches straight out to its side.
    A model without exactly two folded panels, one each side, is not tools/prep_arsenal_bird.py's."""
    import numpy as np
    pieces = [(c, k) for k, part in enumerate(parts) for c in om.components(part)]

    def plane(c: om.Part):  # noqa: ANN202 - (centre, normal, least / most spread)
        P = np.array(c.positions())
        ctr = P.mean(0)
        _u, s, vt = np.linalg.svd(P - ctr, full_matrices=False)
        return ctr, vt[2], (float(s[2] / s[0]) if s[0] > 0 else 1.0)
    panels = []
    for k, (c, _n) in enumerate(pieces):
        lo, hi = c.box()
        ctr, n, flat = plane(c)
        if flat < M101_FLAT and hi[2] - lo[2] >= M101_PANEL and abs(n[1]) < math.cos(math.radians(M101_FOLD)):
            P = np.array(c.positions())
            edge = P[np.abs(P[:, 0]) > np.abs(P[:, 0]).max() - M101_EDGE]
            panels.append((k, ctr, n, (float(edge[:, 0].mean()), float(edge[:, 1].mean()))))
    _req(len(panels) == 2 and panels[0][3][0] * panels[1][3][0] < 0,
         f'm101: {len(panels)} folded wing panels {[tuple(round(x, 2) for x in p[3]) for p in panels]}, not one each side')
    panels.sort(key=lambda p: p[3][0])
    (lx, ly), (rx, ry) = panels[0][3], panels[1][3]
    roll = -math.atan2(ry - ly, rx - lx)
    _req(abs(math.degrees(roll)) < M101_ROLL, f'm101: its hinges {math.degrees(roll):.1f} degrees off level')
    owner = {panel[0]: j for j, panel in enumerate(panels)}
    hinges = {}
    cr, sr = math.cos(roll), math.sin(roll)
    for j, (_, ctr, n, hinge) in enumerate(panels):
        x, y = hinge
        opened = (0.0 if x > 0.0 else math.pi) - roll
        angle = math.remainder(opened - math.atan2(ctr[1] - y, ctr[0] - x), math.tau)
        hinges[M101_WINGS[j]] = (cr*x - sr*y, sr*x + cr*y, 0.0, angle)
        for i, (c, _n) in enumerate(pieces):
            if i in owner:
                continue
            P = np.array(c.positions())
            mid = P.mean(0)
            if np.abs((P - ctr) @ n).max() < M101_ON and math.hypot(mid[0] - hinge[0], mid[1] - hinge[1]) > M101_ROOT:
                owner[i] = j
    out: dict[tuple[int, str], list[om.Part]] = {}
    for i, (c, at) in enumerate(pieces):
        bone = 'm101'
        if i in owner:
            side = owner[i]
            bone = M101_WINGS[side]
            c = _turned(c, panels[side][3], hinges[bone][3])
        out.setdefault((at, bone), []).append(_turned(c, (0.0, 0.0), roll))
    return [om.merge(v, bone) for (_at, bone), v in sorted(out.items())], hinges


def _dock_latches(parts: list[om.Part]) -> om.Part:
    """Retractable clamps under each of the six port/starboard launch pairs, set against the local wing underside."""
    import procmesh
    rack = procmesh.Part(0)
    points = [v.pos for p in parts for v in p.verts]
    for x in (-90., -75., -60., -45., -30., -15., 15., 30., 45., 60., 75., 90.):
        span = [p for p in points if abs(p[0]-x) < 2.5]
        anchor = min(span, key=lambda p: abs(p[2]))
        local = [p[1] for p in span if abs(p[2]-anchor[2]) < 3.0]
        y, z = max(0.7, min(local) + 0.2), anchor[2]
        procmesh.hard_box(rack, (x, y+0.15, z), (1.65, 0.32, 2.1), [])
        for jaw in (-1.2, 1.2):
            procmesh.hard_box(rack, (x+jaw, y-0.27, z), (0.29, 0.38, 1.7), [])
    normals = [(0., 0., 0.)] * len(rack.pos)
    for a, b, c in rack.tris:
        n = om.norm(om.cross(tuple(rack.pos[b]-rack.pos[a]), tuple(rack.pos[c]-rack.pos[a])))
        normals[a] = normals[b] = normals[c] = n
    verts = [om.Vertex(tuple(p), n, u) for p, n, u in zip(rack.pos, normals, rack.uv)]
    return om.Part(DOCK_BONE, DOCK_MATERIAL, verts, rack.tris)


def skeleton_bones(name: str) -> int:
    """The built model's bones: its skeleton and the two hardpoints (check_archive holds it)."""
    return len(skeleton(name)) + 2


def _geometry_file(name: str, blender: bool) -> str:
    return name + ('.obj.gz' if blender else '.obj')


def _colour_file(material: str, blender: bool) -> str:
    return material + ('_df.jpg' if blender else '_df.png')


def _image(folder: str, filename: str) -> texfile.Image:
    from PIL import Image
    with Image.open(os.path.join(folder, filename)) as image:
        return texfile.Image(*image.size, bytearray(image.convert('RGBA').tobytes()))


def _textures(folder: str, name: str, material: str, made: bool = True, *, blender=False) -> tuple[dict[str, bytes], dict[str, str]]:
    """({archive file: DDS}, {slot: file}) of one material: its colour (BC7), normal map (BC5), roughness / metal (DXT1, B
    255: no occlusion). Not `made`: the files named, empty (the model only measured: jet_models._model_of)."""
    stem = f'edf6vc_{name}_{material}'
    names = [f'{stem}_df.dds', f'{stem}_nm.dds', f'{stem}_rm.dds']
    if not made:
        return dict.fromkeys(names, b''), dict(zip(c130_model.BODY_SLOTS, names))
    if material == DOCK_MATERIAL:
        def solid(rgba):
            return texfile.Image(4, 4, bytes(rgba) * 16)
        layers = (texfile_accel.bc7_dds(solid((89, 96, 102, 255))),
                  texfile_accel.bc5_normal_dds(solid((128, 128, 255, 255))),
                  texfile_accel.dxt1_dds(solid((132, 98, 255, 255))))
        return dict(zip(names, layers)), dict(zip(c130_model.BODY_SLOTS, names))
    rml = _image(folder, f'{material}_rml.png')
    px = bytearray(rml.rgba)
    px[2::4] = b'\xff' * (len(px) // 4)
    rml = texfile.Image(rml.width, rml.height, px)
    files = dict(zip(names, (texfile_accel.bc7_dds(_image(folder, _colour_file(material, blender))),
                             texfile_accel.bc5_normal_file(os.path.join(folder, f'{material}_nm.png')),
                             texfile_accel.dxt1_dds(rml))))
    return files, dict(zip(c130_model.BODY_SLOTS, names))


def build_model(game, folder: str, textures: bool = True, name: str = 'arsenal_bird') -> tuple[Mdb, dict[str, bytes], dict]:  # noqa: ANN001
    """(model `name`, its textures {file: DDS}, info; info['shift'] what moved the folder's model onto its origin): `game`
    a rootcpk.Game. Without `textures` the textures are named, not made (empty): the model alone, as jet_models measures
    it. Its hardpoints on."""
    import numpy as np
    import jet_hardpoints
    import jet_models
    import procmesh
    spec = MODELS[name]
    manifest = read_manifest(folder)
    entry = manifest['models'][name]
    blender = manifest.get('format') == 'blender'
    bones = skeleton(name)
    names = [n for n, _ in bones]
    obj = om.read_obj(os.path.join(folder, _geometry_file(name, blender)))
    parts = om.obj_parts(obj, om.Conversion(flip_v=True))
    hinges = entry.get('wing_pivots', {}) if blender else {}
    if blender:
        count = sum(len(p.tris) for p in parts)
        _req(count == entry['polygons'], f'{name}: read {count} source triangles, expected {entry["polygons"]}')
    if spec.folded and not blender:
        parts, hinges = unfold_m101(parts)
    elif name == 'm101' and not hinges:
        # The first Blender exports stored an open pose without the names of its wing groups.
        hinges = {b: (x, 0.51, 0.0, math.copysign(math.radians(115.0), x))
                  for b, x in zip(M101_WINGS, (-1.55, 1.55))}
        def owner(points):
            if max(p[0] for p in points) <= -1.45:
                return M101_WINGS[0]
            if min(p[0] for p in points) >= 1.45:
                return M101_WINGS[1]
            return name
        parts = [replace(group, name=bone) for p in parts for bone, group in om.split_part(p, owner).items()]
    lo = min(v.pos[1] for p in parts for v in p.verts)
    xs = [v.pos[0] for p in parts for v in p.verts]
    zs = [v.pos[2] for p in parts for v in p.verts]
    shift = (-(min(xs) + max(xs)) / 2.0, -lo, -(min(zs) + max(zs)) / 2.0)   # stand it on its lowest point, centred
    k_ = spec.scale

    def moved(p):  # noqa: ANN001, ANN202 - om.Part
        return replace(p, verts=[replace(v, pos=tuple((v.pos[k] + shift[k]) * k_ for k in range(3))) for v in p.verts])
    prop_pivots = entry.get('prop_pivots', {}) if blender else {}
    has_module = name == 'arsenal_bird' and bool(entry.get('moving_dock'))
    expected = {name, *prop_pivots, *hinges}
    if has_module:
        expected.add(DOCK_BONE)
    _req({p.name for p in parts} == expected, f'{name}.obj: unexpected objects')
    hull = names.index(spec.hull)
    pivots = {'mdl': (0.0, 0.0, 0.0), name: (0.0, 0.0, 0.0), 'globalSRT': (0.0, 0.0, 0.0), 'body': c130_model.BODY_AT,
              spec.hull: (0.0, 0.0, 0.0)}
    moved_parts = [moved(p) for p in parts]
    if prop_pivots:
        pieces = [(p, hull if p.name == name else names.index(p.name)) for p in moved_parts]
        for bone, hub in prop_pivots.items():
            pivots[bone] = tuple((hub[k] + shift[k]) * k_ for k in range(3))
    elif PROP_BONES[0] in names:
        moved_parts, sets = split_props(moved_parts)
        pieces = [(p, hull) for p in moved_parts]
        for bone, (p, hub) in zip(PROP_BONES, sets):
            pieces.append((p, names.index(bone)))
            pivots[bone] = hub
    else:
        pieces = [(p, hull if p.name == name else names.index(p.name)) for p in moved_parts]
        for bone, pivot in hinges.items():
            pivots[bone] = tuple((pivot[k] + shift[k]) * k_ for k in range(3))
    materials = list(entry['materials'])
    if VLS_BONE in names:
        span, _h, length = [v * k_ for v in entry['size']] if blender else spec.size
        top = [v.pos[1] for p, _b in pieces for v in p.verts
               if abs(v.pos[0]) < span * VLS_REACH[0] and abs(v.pos[2]) < length * VLS_REACH[1]]
        _req(bool(top), f'{name}: no hull over its centre for the VLS')
        pivots[VLS_BONE] = (0.0, max(top), 0.0)
        pivots[DOCK_BONE] = (0.0, 0.0, 0.0)
        pieces.append((_dock_latches([p for p, b in pieces if b == hull]), names.index(DOCK_BONE)))
        materials.append(DOCK_MATERIAL)
    joints = [(n, names.index(p) if p else -1, pivots[n]) for n, p in bones]
    host_md, host_mesh = c130_model._host(game)
    md = Mdb(host_md.version, names, [], [], [], [])
    tex: dict[str, bytes] = {}
    meshes = []
    extent = om.reach(p for p, _b in pieces)     # the whole model's: its materials store positions alike
    for material in materials:
        group = [(p, b) for p, b in pieces if p.material == material]
        _req(bool(group), f'{name}.obj: no faces in material {material}')
        files, slots = _textures(folder, name, material, textures, blender=blender)
        tex.update(files)
        md, mi = om.add_material(md, host_md, c130_model.BODY_HOST[2], f'{name}_{material}', slots)
        meshes += om.build_meshes(host_mesh, [(p, om.rigid(p, b)) for p, b in group], mi, extent=extent)
    _req({p.material for p, _b in pieces} <= set(materials), f'{name}.obj: a material not in {MANIFEST}')
    meshes = [replace(me, mesh_index=k) for k, me in enumerate(meshes)]
    posed = [(np.array(p.positions()), [list(s) for s in om.rigid(p, b)]) for p, b in pieces]
    skel = procmesh.bones(joints, name, posed, 1.0)
    for bone, (*_, angle) in hinges.items():
        # An open bind with the opening turn in its axes lets the runtime recover the folded endpoint.
        index = names.index(bone)
        b = skel[index]
        c, s = math.cos(angle), math.sin(angle)
        b.local[:8] = [c, s, 0.0, 0.0, -s, c, 0.0, 0.0]
        b.inv_bind = inverse_affine(b.local[:12] + [*pivots[bone], 1.0])
        rotation = np.reshape(b.inv_bind, (4, 4))[:3, :3]
        owned = np.vstack([p for (p, _), (_, i) in zip(posed, pieces) if i == index])
        local = (owned - pivots[bone]) @ rotation
        lower, upper = local.min(axis=0), local.max(axis=0)
        b.centre = [*((lower+upper)*0.5), 1.0]
        b.half = [*((upper-lower)*0.5), 1.0]
    all_names = list(md.names) + [name] if name not in md.names else list(md.names)
    md = replace(md, names=all_names, bones=skel, objects=[Object(all_names.index(name), names.index(name), meshes)])
    md = jet_hardpoints.with_hardpoints(md, jet_models.hardpoints_for(game, md, spec.archive))
    tris = sum(len(me.indices) // 6 for me in meshes)
    _req(tris > 0 if blender else tris >= spec.min_triangles, f'{name}: unexpected packed triangle count {tris}')
    size = np.ptp(np.vstack([q for q, _ in posed]), axis=0)
    want = [v * k_ for v in entry['size']] if blender else spec.size
    _req(all(abs(size[k] - want[k]) < SIZE_SLACK * max(1.0, want[k] / 10.0) for k in range(3)),
         f'{name}: {[round(float(x), 2) for x in size]} m, expected {want}')
    import cockpits
    md = cockpits.airframe_eyes(md, spec.hull)
    info = {'triangles': tris, 'meshes': len(meshes), 'materials': len(md.materials), 'bones': len(md.bones),
            'size': [round(float(x), 2) for x in size], 'shift': list(shift)}
    return md, tex, info


def build_archive(game, name: str = 'arsenal_bird') -> tuple[bytes, dict, Mdb]:  # noqa: ANN001 - rootcpk.Game
    """MODELS[name]'s archive (the model and its textures, the stock archives' folder layout), info, the model."""
    folder = model_dir()
    _req(folder is not None, f'no {MODEL_SUBDIR} model folder')
    spec = MODELS[name]
    md, tex, info = build_model(game, folder, name=name)
    data = mdb_write(md)
    _req(mdb_write(mdb_read(data)) == data, 'the model does not round-trip')
    template = rab_read(game.read('OBJECT', c130_model.BODY_HOST[0]))
    rab = Rab(template.version, ['TEXTURE', 'MODEL', 'HD-TEXTURE'], [])
    insert_member(rab, RabFile(spec.mdb, rab.folders.index('MODEL'), 0, cmpl_compress(data)))
    for file, dds in tex.items():
        om.add_texture(rab, file, dds)
    out = rab_write(rab)
    check_archive(out, name)
    return out, info, md


def check_archive(arc: bytes, name: str = 'arsenal_bird') -> None:
    """Re-read `arc`: archive and model round-trip; the V506 frame's bones first, then the hull; no nozzle bones; its
    hardpoints (hp_gun, hp_store) and VLS_BONE transform-only bones on the hull, its PROP_BONES skinned bones on it; one
    object on the kind-2 bone `name`; every texture member in place; bind x inverse bind the identity; every vertex 100 %
    on the hull or a propeller bone, each of those with some; the model standing on its origin.
    A cockpit grafted in later (pylib/cockpits.py: its marker bones, its kit's materials) is left out of the bones' and the
    meshes' checks."""
    import cockpits
    import graft_pure as g
    import jet_hardpoints
    import jet_models
    spec = MODELS[name]
    rab = rab_read(arc)
    _req(rab_write(rab) == arc, 'archive does not round-trip')
    data = c130_model._member(rab, spec.mdb).data
    md = mdb_read(data)
    _req(mdb_write(md) == data, 'model does not round-trip')
    names = [md.name_of(b.name) for b in md.bones]
    _req(names[:5] == ['mdl', name, 'globalSRT', 'body', spec.hull], f'bones {names[:6]}')
    _req(len([n for n in names if not cockpits.grafted_bone(n)]) == skeleton_bones(name), f'{len(names)} bones {names}')
    _req(not any(n.startswith(jet_models.NOZZLE_BONE) for n in names), f'{name}: nozzle bones {names}')
    hull = names.index(spec.hull)
    extra = [VLS_BONE] if name == 'arsenal_bird' else []
    for b in (*jet_hardpoints.HARDPOINT_BONES, *extra):
        _req(b in names and md.bones[names.index(b)].parent == hull and md.bones[names.index(b)].kind == 0,
             f'{b}: not a transform-only bone on {spec.hull}')
    moving = (*PROP_BONES, DOCK_BONE) if name == 'arsenal_bird' else M101_WINGS
    for b in moving:
        _req(b in names and md.bones[names.index(b)].parent == hull and md.bones[names.index(b)].kind == 3,
             f'{b}: not a skinned bone on {spec.hull}')
    skinned = {hull: 0, **{names.index(b): 0 for b in moving}}
    bad = om.texture_problems(rab, md, spec.mdb)
    _req(not bad, 'textures: ' + '; '.join(bad))
    _req(len(md.objects) == 1 and md.bones[md.objects[0].bone].kind == 2, 'not one object on a kind-2 bone')
    w = bind_world(md)
    for b in md.bones:
        if cockpits.grafted_bone(md.name_of(b.name)):
            continue
        p = mmul(w[b.index], b.inv_bind)
        err = max(abs(p[k] - (1.0 if k in (0, 5, 10, 15) else 0.0)) for k in range(16))
        _req(err < 1e-4, f'bone {md.name_of(b.name)}: bind x inverse bind off identity by {err}')
    lo = 1e9
    for j, me in enumerate(md.objects[0].meshes):
        idx = struct.unpack(f'<{len(me.indices) // 2}H', me.indices)
        _req(bool(idx) and len(idx) % 3 == 0 and max(idx) < me.nverts < 0x10000, f'mesh {j}: index buffer')
        if cockpits.grafted_material(md.name_of(md.materials[me.material].name)):
            continue
        bi, bw = g.skin_columns(me)
        for p, r, wt in zip(g.mesh_positions(me), bi, bw):
            own = cockpits.own_bone(md, int(r[0]))   # a cockpit shell region's child stands for its bone
            at = names.index(own) if own in names else -1
            _req(at in skinned and abs(wt[0] - 1.0) < 1e-3, f'mesh {j}: skin {r} {wt}')
            skinned[at] += 1
            lo = min(lo, p[1])
    _req(all(skinned.values()), f'bones without vertices: {[names[b] for b, n in skinned.items() if not n]}')
    _req(-0.05 < lo < 0.05, f'its lowest point at y {lo:.3f}, not the origin')


def main(argv: list[str]) -> int:
    import mdb
    if model_dir() is None:
        print(f'no {MODEL_SUBDIR} model folder (obj_model.model_roots: {om.model_roots()})')
        return 1
    out = argv[0] if argv else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build')
    os.makedirs(out, exist_ok=True)
    game = mdb._game()
    for name, spec in MODELS.items():
        arc, info, md = build_archive(game, name)
        with open(os.path.join(out, spec.archive), 'wb') as h:
            h.write(arc)
        hps = {md.name_of(b.name): [round(x, 2) for x in bind_world(md)[b.index][12:15]] for b in md.bones
               if md.name_of(b.name).startswith('hp_')}
        print(name, json.dumps(info), 'hardpoints', json.dumps(hps), f'{len(arc) / 1e6:.1f} MB')
    return 0


if __name__ == '__main__':
    import sys
    sys.exit(main(sys.argv[1:]))
