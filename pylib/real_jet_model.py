"""The support calls' real aircraft (docs/plans/feature-support-jet-models.md §9; the user, 2026-12-11: 「召唤的飞机换成现实的那种
飞机，不要用无畏舰的那几个」, then 「来个歼-20、歼-16之类的？苏联的或者说俄罗斯的也来一个」): the strike jet an A-10, the
fighter a J-20, the interceptor a MiG-31, the multirole a J-16, each an archive EDF6VC_REALJET_<MODEL>.MRAB built at
install from the model folder tools/prep_real_jets.py makes out of four Sketchfab models (their licences: the folder's
SOURCE.txt; never in the repository) and the player's own Root.cpk.

The folder holds, per model (MODELS), <model>.obj / .mtl in game space and metres (+Y up, +Z the nose, +X its left; one
OBJ object, the hull, its materials <model>_m<k> and <model>_glass, real_jets.json the manifest), and per
material its colour (<material>_df.png), normal map (_nm) and R roughness / G metal / B 0 map (_rml).

The skeleton (preorder; every bone bound level, as the Dreadnought's fighters': dreadnought_model.py, whose support
role these take over):
  mdl (root: the V506 MAB's locators hang on it, vcobjects.JET_MAB_ROOT) -> <model> (the skinned object's bone),
  globalSRT -> body (the V506's anchor, at BODY_AT; no geometry) -> rj_hull (the airframe, at the origin) ->
  nozzle_<i> (each engine's exhaust exit, jet_models.NOZZLE_EXITS: the plugin's flames). The pilot's first-person
  cockpit (its eye vc_eye_0, the kit's bones and meshes, the shell's visibility children: pylib/cockpits.py) is grafted
  in by tools/make_real_jets.py at its real canopy (pylib/cockpit_fits_plugin.py).
The model stands on its lowest point (origin y = 0), centred on x and z. Its materials are the V505's hull material with
the folder's maps.

    python pylib/real_jet_model.py [OUT_DIR]     build every archive from the model folder and the game, check, write
"""
from __future__ import annotations

import json
import os
import struct
from dataclasses import replace

import obj_model as om
import texfile
import texfile_accel
from mdb import Mdb, Object, Rab, RabFile, bind_world, cmpl_compress, insert_member, mdb_read, mdb_write, mmul, rab_read, \
    rab_write

MODEL_SUBDIR = 'real_jets'
MANIFEST = 'real_jets.json'
MODELS = ('a10', 'j20', 'mig31', 'j16')
HULL = 'rj_hull'
SKELETON_BONES = 5   # mdl, the model's, globalSRT, body, the hull (check_archive holds it; nozzles and the cockpit besides)


def archive_name(model: str) -> str:
    return f'EDF6VC_REALJET_{model.upper()}.MRAB'


def mdb_name(model: str) -> str:
    return f'edf6vc_realjet_{model}.mdb'


FILES = {archive_name(m): m for m in MODELS}   # archive -> model (pylib/jet_models.py REALJET_FILES, which must agree)
BODY_AT = (0.0, 1.637, 0.0)      # the V506 CAS's `default` clip: body's position (dreadnought_model.BODY_AT)
BODY_HOST = ('V505_TANK.MRAB', 'v505_tank.mdb', 'v505_tank')   # (archive, model, material): the hull material
BODY_SLOTS = ('albedo', 'normal', 'param_r_m_occ_hr')     # R roughness, G metal, B occlusion (255: none)
# The real aircraft's span and length (m; tools/prep_real_jets.py SOURCES, which held the sources to them): the A-10's
# 17.53 x 16.26, the J-20's 13.0 x 21.2, the MiG-31's 13.46 x 22.69, the J-16's 14.7 x 21.9.
SIZE = {'a10': (17.53, 16.26), 'j20': (13.0, 21.2), 'mig31': (13.46, 22.69), 'j16': (14.7, 21.9)}
SIZE_SLACK = 0.3
MIN_TRIANGLES = 13000   # every model's (14494 .. 87800 as prepared, 2026-12-12)


class RealJetModelError(Exception):
    pass


def _req(ok: bool, msg: str) -> None:
    if not ok:
        raise RealJetModelError(msg)


def model_dir() -> str | None:
    return om.model_dir(MODEL_SUBDIR)


def read_manifest(folder: str) -> dict:
    with open(os.path.join(folder, MANIFEST), encoding='utf-8') as h:
        m = json.load(h)
    _req(set(MODELS) <= set(m.get('models', {})), f'{MANIFEST}: models {sorted(set(MODELS) - set(m.get("models", {})))} missing')
    return m


def model_files(folder: str) -> list[str]:
    """Every file of the folder the archives are made from (the installer's cache hashes them)."""
    names = [MANIFEST] + [f'{m}.{x}' for m in MODELS for x in ('obj', 'mtl')]
    names += sorted(f for f in os.listdir(folder) if f.endswith(('_df.png', '_nm.png', '_rml.png')))
    return [os.path.join(folder, n) for n in names]


def skeleton(model: str) -> list[tuple[str, str | None]]:
    """(bone, parent) in preorder: the V506's frame, then the hull."""
    return [('mdl', None), (model, 'mdl'), ('globalSRT', 'mdl'), ('body', 'globalSRT'), (HULL, 'body')]


def _member(rab: Rab, name: str) -> RabFile:
    hits = [f for f in rab.files if f.name.lower() == name.lower()]
    _req(len(hits) == 1, f'{name}: {len(hits)} archive members')
    return hits[0]


def _host(game):  # noqa: ANN001, ANN202 - rootcpk.Game -> (Mdb, mdb.Mesh)
    md = mdb_read(_member(rab_read(game.read('OBJECT', BODY_HOST[0])), BODY_HOST[1]).data)
    mesh = next((me for o in md.objects for me in o.meshes if md.name_of(md.materials[me.material].name) == BODY_HOST[2]), None)
    _req(mesh is not None, f'{BODY_HOST[0]}: no mesh in material {BODY_HOST[2]}')
    return md, mesh


def _textures(folder: str, material: str, made: bool = True) -> tuple[dict[str, bytes], dict[str, str]]:
    """({archive file: DDS}, {slot: file}) of one material: its colour, normal map, roughness / metal (B 255: no
    occlusion). Not `made`: the files named, empty (a model only measured: jet_models._model_of)."""
    stem = f'edf6vc_realjet_{material.lower()}'
    if not made:
        names = [f'{stem}_df.dds', f'{stem}_nm.dds', f'{stem}_rm.dds']
        return dict.fromkeys(names, b''), dict(zip(BODY_SLOTS, names))
    rml = texfile.load_image(os.path.join(folder, f'{material}_rml.png'))
    px = bytearray(rml.rgba)
    px[2::4] = b'\xff' * (len(px) // 4)
    rml = texfile.Image(rml.width, rml.height, px)
    files = {f'{stem}_df.dds': texfile_accel.bc7_dds(texfile.load_image(os.path.join(folder, f'{material}_df.png'))),
             f'{stem}_nm.dds': texfile_accel.bc5_normal_file(os.path.join(folder, f'{material}_nm.png')),
             f'{stem}_rm.dds': texfile_accel.dxt1_dds(rml)}
    return files, dict(zip(BODY_SLOTS, files))


def build_model(game, folder: str, model: str, textures: bool = True) -> tuple[Mdb, dict[str, bytes], dict]:  # noqa: ANN001
    """(model, its textures {file: DDS}, info): `game` a rootcpk.Game. Without `textures` the textures are named, not made
    (empty): the model alone, as jet_models measures it. Its nozzles (jet_models.NOZZLE_EXITS) on; no cockpit yet
    (tools/make_real_jets.py grafts it)."""
    import numpy as np
    import jet_models
    import procmesh
    entry = read_manifest(folder)['models'][model]
    bones = skeleton(model)
    names = [n for n, _ in bones]
    parts = om.obj_parts(om.read_obj(os.path.join(folder, f'{model}.obj')), om.Conversion(flip_v=True))
    _req(all(p.name == model for p in parts), f'{model}.obj: objects {sorted({p.name for p in parts})}, not one {model}')
    lo = min(v.pos[1] for p in parts for v in p.verts)
    xs = [v.pos[0] for p in parts for v in p.verts]
    zs = [v.pos[2] for p in parts for v in p.verts]
    shift = (-(min(xs) + max(xs)) / 2.0, -lo, -(min(zs) + max(zs)) / 2.0)   # stand it on its lowest point, centred
    pieces = [(replace(p, verts=[replace(v, pos=tuple(v.pos[k] + shift[k] for k in range(3))) for v in p.verts]),
               names.index(HULL)) for p in parts]
    pivots = {'mdl': (0.0, 0.0, 0.0), model: (0.0, 0.0, 0.0), 'globalSRT': (0.0, 0.0, 0.0), 'body': BODY_AT,
              HULL: (0.0, 0.0, 0.0)}
    joints = [(n, names.index(p) if p else -1, pivots[n]) for n, p in bones]
    host_md, host_mesh = _host(game)
    md = Mdb(host_md.version, names, [], [], [], [])
    tex: dict[str, bytes] = {}
    meshes = []
    extent = om.reach(p for p, _b in pieces)     # the whole model's: its materials store positions alike
    _req(sorted(entry['materials']) == sorted({p.material for p, _b in pieces}),
         f'{model}: materials {entry["materials"]}, the OBJ\'s {sorted({p.material for p, _b in pieces})}')
    for material in entry['materials']:
        files, slots = _textures(folder, material, textures)
        tex.update(files)
        md, mi = om.add_material(md, host_md, BODY_HOST[2], f'realjet_{material.lower()}', slots)
        group = [(p, b) for p, b in pieces if p.material == material]
        meshes += om.build_meshes(host_mesh, [(p, om.rigid(p, b)) for p, b in group], mi, extent=extent)
    meshes = [replace(me, mesh_index=k) for k, me in enumerate(meshes)]
    posed = [(np.array(p.positions()), [list(s) for s in om.rigid(p, b)]) for p, b in pieces]
    skel = procmesh.bones(joints, model, posed, 1.0)
    all_names = list(md.names) + [model] if model not in md.names else list(md.names)
    md = replace(md, names=all_names, bones=skel, objects=[Object(all_names.index(model), names.index(model), meshes)])
    tris = sum(len(me.indices) // 6 for me in meshes)
    _req(tris >= MIN_TRIANGLES, f'{model}: {tris} triangles: the model folder is not tools/prep_real_jets.py\'s')
    size = np.ptp(np.vstack([q for q, _ in posed]), axis=0)
    span, length = SIZE[model]
    _req(abs(size[0] - span) < SIZE_SLACK and abs(size[2] - length) < SIZE_SLACK,
         f'{model}: {size[0]:.2f} m across, {size[2]:.2f} m long, not {span} x {length}')
    md = jet_models.with_nozzles(md, jet_models.exit_nozzles(md, archive_name(model)))
    info = {'triangles': tris, 'meshes': len(meshes), 'materials': len(md.materials), 'bones': len(md.bones),
            'size': [round(float(x), 2) for x in size],
            'nozzles': [[round(x, 3) for x in n.bind[12:15]] + [n.width] for n in jet_models.nozzle_bones(md)]}
    return md, tex, info


def build_archive(game, folder: str, model: str) -> tuple[bytes, dict, Mdb]:  # noqa: ANN001 - rootcpk.Game
    """EDF6VC_REALJET_<MODEL>.MRAB (the model and its textures, the stock archives' folder layout), info, the model."""
    md, tex, info = build_model(game, folder, model)
    data = mdb_write(md)
    _req(mdb_write(mdb_read(data)) == data, f'{model}: the model does not round-trip')
    template = rab_read(game.read('OBJECT', BODY_HOST[0]))
    rab = Rab(template.version, ['TEXTURE', 'MODEL', 'HD-TEXTURE'], [])
    insert_member(rab, RabFile(mdb_name(model), rab.folders.index('MODEL'), 0, cmpl_compress(data)))
    for name, dds in tex.items():
        om.add_texture(rab, name, dds)
    out = rab_write(rab)
    check_archive(out, model)
    return out, info, md


def check_archive(arc: bytes, model: str) -> None:
    """Re-read `arc`: archive and model round-trip; the V506 frame's bones first, then the hull; its nozzles as
    jet_models measures them (check_nozzle_bones) besides; one object on the kind-2 bone `model`; every texture member
    in place; bind x inverse bind the identity; every vertex 100 % on the hull; the model standing on its origin. The
    pilot's cockpit tools/make_real_jets.py grafts in (pylib/cockpits.py: its marker bones, its kit's materials, the
    shell's children of the hull) is left out of the bones' and the meshes' checks (make_real_jets.check_cockpit)."""
    import cockpits
    import graft_pure as g
    import jet_models
    rab = rab_read(arc)
    _req(rab_write(rab) == arc, 'archive does not round-trip')
    data = _member(rab, mdb_name(model)).data
    md = mdb_read(data)
    _req(mdb_write(md) == data, 'model does not round-trip')
    names = [md.name_of(b.name) for b in md.bones]
    _req(names[:5] == ['mdl', model, 'globalSRT', 'body', HULL], f'{model}: bones {names[:6]}')
    own = [n for n in names if not cockpits.grafted_bone(n) and not n.startswith(jet_models.NOZZLE_BONE)]
    _req(len(own) == SKELETON_BONES, f'{model}: {len(names)} bones {names}')
    jet_models.check_nozzle_bones(md, jet_models.exit_nozzles(jet_models.strip_nozzles(md), archive_name(model)))
    _req(len(jet_models.nozzle_bones(md)) == 2, f'{model}: nozzles {jet_models.nozzle_bones(md)}, not its two engines')
    bad = om.texture_problems(rab, md, mdb_name(model))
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
    hull = names.index(HULL)
    shown: list[tuple[list, list]] = []
    for j, me in enumerate(md.objects[0].meshes):
        idx = struct.unpack(f'<{len(me.indices) // 2}H', me.indices)
        _req(bool(idx) and len(idx) % 3 == 0 and max(idx) < me.nverts < 0x10000, f'mesh {j}: index buffer')
        if cockpits.grafted_material(md.name_of(md.materials[me.material].name)):
            continue
        shown.append((g.mesh_positions(me), idx))
        bi, bw = g.skin_columns(me)
        for p, r, wt in zip(g.mesh_positions(me), bi, bw):
            # a cockpit shell region's child stands for the hull (cockpits.own_bone)
            _req(cockpits.own_bone(md, int(r[0])) == HULL and md.bones[hull].kind == 3 and abs(wt[0] - 1.0) < 1e-3,
                 f'mesh {j}: skin {r} {wt}')
            lo = min(lo, p[1])
    _req(-0.05 < lo < 0.05, f'{model}: its lowest point at y {lo:.3f}, not the origin')
    check_sides(shown, model)


BACK_VIEWS_PIXEL = 0.05   # m: check_sides' views' pixel
BACK_SEEN_MOST = 0.002    # of a view's covered pixels, the most showing a back face (tools/prep_real_jets.py back_faces
                          # leaves 0.0004 at most; a one-sheet fin seen from behind is 0.14 of the J-16's side view)


def check_sides(meshes: list[tuple[list, list]], model: str) -> None:
    """Seen from outside (pylib/outside_views.py: the 6 axes and 8 corners), the model shows back faces nowhere: the game
    culls them, a part the source drew one-sided (a fin, a strake: tools/prep_real_jets.py back_faces) would be a hole."""
    import numpy as np
    import outside_views
    P = np.concatenate([np.asarray(p, dtype=np.float64) for p, _ in meshes])
    starts = np.cumsum([0] + [len(p) for p, _ in meshes[:-1]])
    T = np.concatenate([np.asarray(i, dtype=np.int64).reshape(-1, 3) + o for (_p, i), o in zip(meshes, starts)])
    for d, covered, back, where in outside_views.back_fraction(P, T, outside_views.directions(False), BACK_VIEWS_PIXEL):
        _req(back <= BACK_SEEN_MOST, f'{model}: seen along {np.round(d, 2).tolist()}, {100 * back:.2f} % of its {covered} '
             f'pixels are back faces (the game culls them: holes), round {np.round(where[:4], 1).tolist()}')


def main(argv: list[str]) -> int:
    import mdb
    folder = model_dir()
    if folder is None:
        print(f'no {MODEL_SUBDIR} model folder (obj_model.model_roots: {om.model_roots()})')
        return 1
    out = argv[0] if argv else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build')
    os.makedirs(out, exist_ok=True)
    game = mdb._game()
    for model in MODELS:
        arc, info, _md = build_archive(game, folder, model)
        with open(os.path.join(out, archive_name(model)), 'wb') as h:
            h.write(arc)
        print(model, json.dumps(info), f'{len(arc) / 1e6:.1f} MB')
    return 0


if __name__ == '__main__':
    import sys
    sys.exit(main(sys.argv[1:]))
