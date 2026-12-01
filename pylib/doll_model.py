"""The doll drone's new dolls (src/doll_logic.h CREW_DOLL_VOICES, src/jet_carrier.cpp kDolls), built at install from
the model folders tools/prep_gmod_doll.py made (`doll_<doll>/<look>.obj`, its materials' PNGs, its voice WAVs) on the
stock Ayame decoy (E_THROW_DECOYSCREEN_AYAME, the decoy screen the doll drone throws):

  OBJECT/EDF6VC_DOLL_<NAME>.MRAB   Ayame's archive with her model's meshes replaced by the look's OBJ, every vertex
                                   100 % on her `koshi` bone (so her CAS animations sway it as a whole), her materials and
                                   textures kept (the SGO's material_animation blobs animate them by name) and the look's
                                   own materials added on her stand's snd_BRDF_Common_Basic material (`rogo`): its colour
                                   map, a flat normal, a matte non-metal parameter map; one whose PNG has an alpha
                                   channel (prep_gmod_doll: the VMT alpha-tests) cut out on wt_tracked.CLIP_HOST
  OBJECT/EDF6VC_DOLL_<NAME>.SGO    Ayame's SGO naming that archive and model, her CAS / EFARC / SHKT as they are, her
                                   DecoySettings.animation_table without a `voice` or `answer` (the plugin plays the
                                   doll's own voice: src/doll_voice.cpp), its box the new model's

<NAME> is the doll (nailong) or doll_look (tomori_kowalski ...). Size: H = the height of Ayame's model as stock (the
SGO box agrees: 3.76 m, a chibi on a stand); a doll's looks share one scale factor, the tallest look HEIGHT_SHARE x H.
"""
from __future__ import annotations

import os
import struct
from dataclasses import dataclass, replace

import numpy as np

import alpha_maps
import dsgo
import graft_pure as g
import obj_model as om
import texfile
import wt_tracked
from mdb import Mdb, Object, Rab, RabFile, bind_world, bone_named, cmpl_compress, insert_member, mdb_read, mdb_write, \
    mmul, rab_read, rab_write

STOCK_SGO = 'E_THROW_DECOYSCREEN_AYAME.SGO'
STOCK_MRAB = 'E_THROW_DECOYSCREEN_AYAME.MRAB'
STOCK_MDB = 'e_throw_decoyscreen_ayame.mdb'
STOCK_PATHS = ('app:/Object/e_throw_decoyscreen_ayame.cas', 'app:/object/e_throw_decoyscreen_ayame.efarc',
               'app:/object/e_throw_decoyscreen_ayame.shkt')   # what the new SGO keeps: Ayame's CAS, EFARC, SHKT
SKIN_BONE = 'koshi'      # Ayame's hips: every new vertex on it
BODY = 'rogo'            # Ayame's stand: her one snd_BRDF_Common_Basic material, the new materials' template
STOCK_BONES = 30         # Ayame's skeleton (her root, globalSRT, the stand, the body, the object's `polymesh`)
STRIPPED = ('voice', 'answer')   # animation_table entry keys left out: Ayame's voice lines, her replies
DOLLS = {'nailong': ('nailong',), 'tomori': ('kowalski', 'private', 'rico', 'skipper')}
VOICES = {'nailong': 2, 'tomori': 1}   # src/doll_logic.h CREW_DOLL_VOICES: <doll>_1.wav .. <doll>_<n>.wav
HEIGHT_SHARE = {'nailong': 1.0, 'tomori': 0.75}   # the tallest look's height over Ayame's (the maintainer's brief)
RMO = (190, 0, 255)      # param_r_m_occ_hr: rough, non-metal, no occlusion (cockpits.NEUTRAL_RMO: a matte plush)
NORMAL_TEX = 'edf6vc_doll_flat_nm.dds'
RMO_TEX = 'edf6vc_doll_rmo.dds'
POS_TOL = 4e-3           # m: positions are stored as half floats (2^-9 m steps at 2..4 m)


class DollModelError(Exception):
    pass


def _req(ok: bool, msg: str) -> None:
    if not ok:
        raise DollModelError(msg)


def name(doll: str, look: str) -> str:
    """The doll's (one look) or the look's name: nailong, tomori_kowalski."""
    return doll if DOLLS[doll] == (look,) else f'{doll}_{look}'


def names() -> list[str]:
    return [name(d, look) for d, looks in DOLLS.items() for look in looks]


def archive(n: str) -> str:
    return f'EDF6VC_DOLL_{n.upper()}.MRAB'


def sgo_file(n: str) -> str:
    return f'EDF6VC_DOLL_{n.upper()}.SGO'


def mdb_member(n: str) -> str:
    return f'edf6vc_doll_{n}.mdb'


def sgo_path(n: str) -> str:
    """What the plugin spawns (src/doll_logic.h)."""
    return f'app:/object/edf6vc_doll_{n}.sgo'


def model_dir(doll: str) -> str | None:
    return om.model_dir(f'doll_{doll}')


def voice_files(doll: str) -> list[str]:
    return [f'{doll}_{i}.wav' for i in range(1, VOICES[doll] + 1)]


# ------------------------------------------------------------------------------------------ the stock doll

@dataclass
class Stock:
    rab: Rab
    md: Mdb
    sgo: bytes
    height: float          # H: its model's height as stock


def _member(rab: Rab, member: str) -> RabFile:
    hits = [f for f in rab.files if f.name.lower() == member.lower()]
    _req(len(hits) == 1, f'{member}: {len(hits)} archive members')
    return hits[0]


def stock(game) -> Stock:  # noqa: ANN001 - rootcpk.Game
    rab = rab_read(game.read('OBJECT', STOCK_MRAB))
    md = mdb_read(_member(rab, STOCK_MDB).data)
    _req(len(md.bones) == STOCK_BONES, f'{STOCK_MDB}: {len(md.bones)} bones, not {STOCK_BONES}')
    _req(len(md.objects) == 1 and md.bones[md.objects[0].bone].kind == 2, f'{STOCK_MDB}: not one skinned object')
    ys = [p[1] for me in md.objects[0].meshes for p in g.mesh_positions(me)]
    return Stock(rab, md, game.read('OBJECT', STOCK_SGO), max(ys) - min(ys))


# ------------------------------------------------------------------------------------------ the looks

def _parts(folder: str, look: str, k: float) -> tuple[om.ObjFile, list[om.Part]]:
    obj = om.read_obj(os.path.join(folder, f'{look}.obj'))
    return obj, om.obj_parts(obj, om.Conversion(scale=k, flip_v=True))


def raw_height(folder: str, look: str) -> float:
    obj = om.read_obj(os.path.join(folder, f'{look}.obj'))
    ys = [p[1] for p in obj.positions]
    return max(ys) - min(ys)


def scale(folder: str, doll: str, height: float) -> float:
    """The factor of all `doll`'s looks: its tallest HEIGHT_SHARE x `height` (Ayame's)."""
    return HEIGHT_SHARE[doll] * height / max(raw_height(folder, look) for look in DOLLS[doll])


def alpha(png: str) -> dict | None:
    """A material's cut-out ('alpha' entry): its PNG has an alpha channel only when its VMT alpha-tests or is translucent
    (tools/prep_gmod_doll.py), which the game cannot sort on a doll: alpha-tested at the usual cutoff."""
    with open(png, 'rb') as h:
        a = alpha_maps.texture_alpha(h.read())
    return None if a is None else alpha_maps.classify(a, declared='MASK')


def _textures(folder: str, obj: om.ObjFile, material: str, cut: dict | None) -> dict[str, tuple[str, bytes]]:
    png = om.texture_path(obj, material)
    stem = f'edf6vc_doll_{material}'.lower()
    m = {'albedo': os.path.relpath(png, folder), 'alpha': cut}
    out = {'albedo': (f'{stem}.dds', wt_tracked.albedo_dds(folder, m)),
           'normal': (NORMAL_TEX, texfile.solid_bc5(texfile.FLAT_NORMAL_XY)),
           'param_r_m_occ_hr': (RMO_TEX, texfile.solid_dxt1(RMO))}
    if cut is not None:
        out.update(wt_tracked.clip_textures())
    return out


def _bounds(md: Mdb, k: int, pts: np.ndarray, model_space: bool) -> Mdb:
    """Bone `k`'s half / centre over `pts` (model space): in its bind frame (a skin bone's, procmesh.bones), or as they
    are (the object's kind-2 bone)."""
    if not model_space:
        inv = np.array(md.bones[k].inv_bind, dtype=np.float64).reshape(4, 4)
        pts = (np.hstack([pts, np.ones((len(pts), 1))]) @ inv)[:, :3]
    lo, hi = pts.min(axis=0), pts.max(axis=0)
    bones = list(md.bones)
    bones[k] = replace(bones[k], half=[float(x) for x in (hi - lo) / 2] + [1.0],
                       centre=[float(x) for x in (hi + lo) / 2] + [1.0])
    return replace(md, bones=bones)


def build_model(game, base: Stock, folder: str, doll: str, look: str, k: float  # noqa: ANN001 - rootcpk.Game
                ) -> tuple[Mdb, dict[str, bytes], dict]:
    """(model, its new textures {file: DDS}, info): Ayame's model with her object's meshes the look's, scaled by `k`."""
    obj, parts = _parts(folder, look, k)
    _req(bool(parts), f'{look}.obj: no faces')
    md = base.md
    koshi = bone_named(md, SKIN_BONE)
    _req(md.bones[koshi].kind == 3, f'{SKIN_BONE}: not a skin bone')
    # stand it on the origin (Ayame's stand's base), centred on x and z as prep_gmod_doll left it (it re-centres: the
    # scale keeps the centre)
    lo = [min(v.pos[c] for p in parts for v in p.verts) for c in range(3)]
    hi = [max(v.pos[c] for p in parts for v in p.verts) for c in range(3)]
    shift = (-(lo[0] + hi[0]) / 2, -lo[1], -(lo[2] + hi[2]) / 2)
    parts = [replace(p, verts=[replace(v, pos=tuple(v.pos[c] + shift[c] for c in range(3))) for v in p.verts])
             for p in parts]
    extent = om.reach(parts)
    files: dict[str, bytes] = {}
    meshes = []
    cut_out = []
    for p in parts:
        cut = alpha(om.texture_path(obj, p.material))
        tex = _textures(folder, obj, p.material, cut)
        files.update({fn: dds for fn, dds in tex.values()})
        m = {'name': f'edf6vc_doll_{p.material}'.lower(), 'template': BODY, 'alpha': cut}
        md, mi, template = wt_tracked.add_surface_material(game, md, base.md, BODY, m,
                                                           {kind: fn for kind, (fn, _d) in tex.items()})
        if cut is not None:
            cut_out.append(p.material)
        meshes += om.build_meshes(template, [(p, om.rigid(p, koshi))], mi, extent=extent)
    meshes = [replace(me, mesh_index=i) for i, me in enumerate(meshes)]
    obj0 = md.objects[0]
    md = replace(md, objects=[replace(obj0, meshes=meshes)], bones=list(md.bones))
    pts = np.array([v.pos for p in parts for v in p.verts], dtype=np.float64)
    md = _bounds(md, koshi, pts, model_space=False)
    md = _bounds(md, obj0.bone, pts, model_space=True)
    size = pts.max(axis=0) - pts.min(axis=0)
    info = {'scale': k, 'size': [round(float(x), 3) for x in size], 'triangles': sum(len(me.indices) // 6 for me in meshes),
            'meshes': len(meshes), 'cut_out': cut_out}
    return md, files, info


def build_archive(game, base: Stock, folder: str, doll: str, look: str, k: float  # noqa: ANN001
                  ) -> tuple[bytes, Mdb, dict]:
    """EDF6VC_DOLL_<NAME>.MRAB: Ayame's archive, her model replaced by the look's (member renamed), its textures added."""
    n = name(doll, look)
    md, tex, info = build_model(game, base, folder, doll, look, k)
    data = mdb_write(md)
    _req(mdb_write(mdb_read(data)) == data, f'{n}: the model does not round-trip')
    rab = Rab(base.rab.version, list(base.rab.folders), [f for f in base.rab.files if f.name.lower() != STOCK_MDB])
    insert_member(rab, RabFile(mdb_member(n), rab.folders.index('MODEL'), 0, cmpl_compress(data)))
    for fn, dds in tex.items():
        om.add_texture(rab, fn, dds)
    return rab_write(rab), md, info


def _strip(v: dsgo.Value) -> dsgo.Value:
    """A copy of an animation_table value without STRIPPED keys anywhere in it."""
    if not isinstance(v, dsgo.Node):
        return v
    items, names = [], {}
    for i, c in enumerate(v.items):
        if v.names.get(i) in STRIPPED:
            continue
        if i in v.names:
            names[len(items)] = v.names[i]
        items.append(_strip(c))
    return dsgo.Node(items, names)


def build_sgo(base: Stock, n: str, md: Mdb) -> bytes:
    """Ayame's SGO naming the new archive and model, without her voice lines, its box the model's x, z and top."""
    doc = dsgo.parse(base.sgo)
    am = doc.root.get('animation_model')
    files = am.items[0]
    files.items[0] = f'app:/object/edf6vc_doll_{n}.mrab'
    files.items[1] = mdb_member(n)
    box = md.bones[md.objects[0].bone]
    lo = [box.centre[c] - box.half[c] for c in range(3)]
    hi = [box.centre[c] + box.half[c] for c in range(3)]
    box_node = am.items[3]
    mn, mx = box_node.items[1], box_node.items[2]
    for c in (0, 2):
        mn.items[c], mx.items[c] = float(lo[c]), float(hi[c])
    mx.items[1] = float(hi[1])      # its bottom as stock (-1: under the stand)
    ds = doc.root.get('DecoySettings')
    ds.set('animation_table', _strip(ds.get('animation_table')))
    return dsgo.compact(doc)


def build(game, base: Stock, doll: str) -> tuple[dict[str, bytes], dict]:  # noqa: ANN001 - rootcpk.Game
    """{OBJECT/<file>: bytes} of every look of `doll` (its model folder present), and info per look."""
    folder = model_dir(doll)
    _req(folder is not None, f'no doll_{doll} model folder')
    k = scale(folder, doll, base.height)
    out: dict[str, bytes] = {}
    info = {}
    for look in DOLLS[doll]:
        n = name(doll, look)
        arc, md, info[n] = build_archive(game, base, folder, doll, look, k)
        out[f'OBJECT/{archive(n)}'] = arc
        out[f'OBJECT/{sgo_file(n)}'] = build_sgo(base, n, md)
    check(game, base, doll, out)
    return out, info


# ------------------------------------------------------------------------------------------ check

def _walk(v: dsgo.Value, keys: set[str]) -> None:
    if isinstance(v, dsgo.Node):
        keys.update(v.names.values())
        for c in v.items:
            _walk(c, keys)


def check_sgo(data: bytes, n: str) -> None:
    """The SGO names its archive and model, Ayame's CAS / EFARC / SHKT, no voice / answer, and a box with the stock's
    bottom."""
    v = dsgo.to_py(dsgo.parse(data).root)
    am = v['animation_model']
    _req(am[0] == [f'app:/object/edf6vc_doll_{n}.mrab', mdb_member(n)], f'{n}: model {am[0]}')
    _req((am[1], am[5]['path'], v['ragdoll'][0]) == STOCK_PATHS, f'{n}: CAS / EFARC / SHKT {am[1]} {am[5]} {v["ragdoll"][0]}')
    _req(v['xgs_scene_object_class'] == 'Decoy', f'{n}: class {v["xgs_scene_object_class"]}')
    keys: set[str] = set()
    _walk(dsgo.parse(data).root.get('DecoySettings'), keys)
    _req(not keys & set(STRIPPED), f'{n}: DecoySettings still has {sorted(keys & set(STRIPPED))}')
    table = v['DecoySettings']['animation_table']
    _req(all(e.get('animation') for group in table.values() for e in group), f'{n}: an animation_table entry without its animation')


def check_archive(arc: bytes, n: str, base: Stock) -> dict:
    """Re-read `arc`: archive and model round-trip; Ayame's bones as they were (but koshi's and the object's bounds);
    every vertex 100 % on koshi; every material and texture name in place, Ayame's included; standing on the origin."""
    rab = rab_read(arc)
    _req(rab_write(rab) == arc, f'{n}: archive does not round-trip')
    data = _member(rab, mdb_member(n)).data
    md = mdb_read(data)
    _req(mdb_write(md) == data, f'{n}: model does not round-trip')
    _req(not [f for f in rab.files if f.name.lower() == STOCK_MDB], f'{n}: Ayame\'s model still in the archive')
    stock_names = [base.md.name_of(b.name) for b in base.md.bones]
    _req([md.name_of(b.name) for b in md.bones] == stock_names, f'{n}: bones not Ayame\'s')
    koshi = bone_named(md, SKIN_BONE)
    obj = md.objects
    _req(len(obj) == 1 and obj[0].bone == base.md.objects[0].bone, f'{n}: not one object on Ayame\'s object bone')
    for a, b in zip(md.bones, base.md.bones):
        same = replace(a, half=b.half, centre=b.centre) if a.index in (koshi, obj[0].bone) else a
        _req(same == b, f'{n}: bone {md.name_of(a.name)} changed')
    w = bind_world(md)
    for b in md.bones:
        p = mmul(w[b.index], b.inv_bind)
        _req(max(abs(p[i] - (1.0 if i in (0, 5, 10, 15) else 0.0)) for i in range(16)) < 1e-4,
             f'{n}: bone {md.name_of(b.name)} bind x inverse bind off identity')
    stock_mats = [base.md.name_of(m.name) for m in base.md.materials]
    mats = [md.name_of(m.name) for m in md.materials]
    _req(mats[:len(stock_mats)] == stock_mats, f'{n}: Ayame\'s materials not kept')
    ours = mats[len(stock_mats):]
    _req(bool(ours) and all(x.startswith('edf6vc_doll_') for x in ours), f'{n}: its materials {ours}')
    bad = om.texture_problems(rab, md, mdb_member(n))
    _req(not bad, f'{n}: textures: ' + '; '.join(bad))
    used = set()
    lo = hi = None
    verts = 0
    for j, me in enumerate(obj[0].meshes):
        _req(me.material >= len(stock_mats), f'{n}: mesh {j} on Ayame\'s material {mats[me.material]}')
        used.add(me.material)
        idx = struct.unpack(f'<{len(me.indices) // 2}H', me.indices)
        _req(bool(idx) and len(idx) % 3 == 0 and max(idx) < me.nverts < 0x10000, f'{n}: mesh {j}: index buffer')
        bi, bw = g.skin_columns(me)
        for r, wt in zip(bi, bw):
            _req(int(r[0]) == koshi and abs(wt[0] - 1.0) < 1e-3 and all(abs(x) < 1e-3 for x in wt[1:]),
                 f'{n}: mesh {j}: skin {r} {wt}, not 100 % on {SKIN_BONE}')
        pos = np.array(g.mesh_positions(me), dtype=np.float64)
        lo = pos.min(axis=0) if lo is None else np.minimum(lo, pos.min(axis=0))
        hi = pos.max(axis=0) if hi is None else np.maximum(hi, pos.max(axis=0))
        verts += me.nverts
    _req(used == set(range(len(stock_mats), len(mats))), f'{n}: a material of its own without meshes')
    _req(abs(float(lo[1])) < POS_TOL, f'{n}: its lowest point at y {float(lo[1]):.4f}, not the origin')
    ob = md.bones[obj[0].bone]
    for c in range(3):
        _req(abs(ob.centre[c] - ob.half[c] - lo[c]) < POS_TOL and abs(ob.centre[c] + ob.half[c] - hi[c]) < POS_TOL,
             f'{n}: the object bone\'s box is not the model\'s')
    return {'vertices': verts, 'materials': ours, 'size': [round(float(x), 3) for x in hi - lo], 'bottom': float(lo[1])}


def check(game, base: Stock, doll: str, files: dict[str, bytes]) -> dict:  # noqa: ANN001 - rootcpk.Game
    """`files` (build's for `doll`): each look's archive and SGO, and the looks' heights (the tallest HEIGHT_SHARE x H)."""
    want = {f'OBJECT/{f(name(doll, look))}' for look in DOLLS[doll] for f in (archive, sgo_file)}
    _req(set(files) == want, f'{doll}: files {sorted(set(files) ^ want)}')
    out = {}
    for look in DOLLS[doll]:
        n = name(doll, look)
        out[n] = check_archive(files[f'OBJECT/{archive(n)}'], n, base)
        check_sgo(files[f'OBJECT/{sgo_file(n)}'], n)
    tallest = max(r['size'][1] for r in out.values())
    _req(abs(tallest - HEIGHT_SHARE[doll] * base.height) < 2 * POS_TOL,
         f'{doll}: tallest {tallest:.3f} m, not {HEIGHT_SHARE[doll]} x {base.height:.3f} m')
    return out
