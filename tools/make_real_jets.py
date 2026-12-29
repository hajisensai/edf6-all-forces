"""The support calls' strike jet, fighter, interceptor and multirole in real aircraft (docs/plans/feature-support-jet-models.md
§9; the user, 2026-12-11: 「召唤的飞机换成现实的那种飞机，不要用无畏舰的那几个」, then 「来个歼-20、歼-16之类的？苏联的或者说
俄罗斯的也来一个」): an A-10, a J-20, a MiG-31 and a J-16, built at install from the model folder `real_jets/`
(tools/prep_real_jets.py made it out of four Sketchfab models: its SOURCE.txt) and the player's own Root.cpk (only read):

  Mods/OBJECT/EDF6VC_REALJET_<MODEL>.MRAB            each aircraft (pylib/real_jet_model.py: its hull on the V506
                                                     frame, a nozzle at each engine's exhaust), its pilot's first-person
                                                     cockpit under its canopy grafted in (pylib/cockpit_fits_plugin.py)
                                                     and its LODs (pylib/model_lod.py)
  Mods/OBJECT/EDF6VC_REALJET_<MODEL>_AIRFRAME.SHKT   its collision, measured off it as built (pylib/aircraft_collision.py)
  Mods/OBJECT/EDF6VC_REALJET_SUPPORT_<ROLE>.SGO      the support aircraft (src/jet_internal.h Body::sup*): each its kind's
                                                     arms, durability and mass under a mark of its own (pylib/vcobjects.py
                                                     SUPPORT_JETS, 7073-7076)

Without the model folder none of it is written (the installer says so once): those supports are then not deployed
(src/jet_spawn.cpp SupportAircraftReady refuses them at planning; the model pack is part of the install, CLAUDE.md).
Built in memory first, written atomically and recorded in the ledger as this tool's; --remove releases them.

  python tools/make_real_jets.py [game dir]                  write / refresh
  python tools/make_real_jets.py [game dir] --out DIR        build and check only, the files written under DIR
  python tools/make_real_jets.py [game dir] --remove         release them
"""
from __future__ import annotations

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import aircraft_collision  # noqa: E402
import real_jet_model as rm  # noqa: E402
from i18n import tr  # noqa: E402
import jet_models  # noqa: E402
import ledger  # noqa: E402
import make_jets  # noqa: E402
import model_lod  # noqa: E402
import sgo  # noqa: E402
import vcobjects as vc  # noqa: E402
from mdb import mdb_read, rab_read  # noqa: E402

OWNER = 'real_jets'   # pylib/ledger.py
SGOS = {vc.support_file(role): name for role, (name, *_rest) in vc.SUPPORT_JETS.items()}   # SGO -> JETS name
MODEL_OF = {vc.support_file(role): model for role, (_n, _m, model, *_r) in vc.SUPPORT_JETS.items()}
assert sorted(MODEL_OF.values()) == sorted(rm.MODELS), (MODEL_OF, rm.MODELS)


def build(root: str, *, models: tuple[str, ...] = rm.MODELS) -> dict[str, bytes]:
    """Every file for the given models (all for installation), {path under Mods: bytes}; none without the pack."""
    game = vc.Game(root)
    folder = rm.model_dir()
    if folder is None:
        print(tr(f'未找到现实战机模型（{rm.MODEL_SUBDIR}/{rm.MANIFEST}，可用环境变量 EDF6VC_MODELS 指定模型目录）：'
                 'A-10 对地攻击机 / 歼-20 制空战斗机 / 米格-31 截击机 / 歼-16 多用途机的支援与呼叫不会出动。'
                 '放好模型包后重新安装即可。',
                 f'The real aircraft models were not found ({rm.MODEL_SUBDIR}/{rm.MANIFEST}; the environment variable '
                 'EDF6VC_MODELS can name the model folder): the A-10 strike, J-20 fighter, MiG-31 interceptor and J-16 '
                 'multirole supports and calls will not deploy. Put the model pack in place and install again.'))
        return {}
    files: dict[str, bytes] = {}
    for model in models:
        name = rm.archive_name(model)
        arc, _info, md = rm.build_archive(game, folder, model)
        files[f'OBJECT/{name}'] = arc
        jet_models._MODELS_MADE[(id(game), name)] = md   # what jet_sgo measures (model_box, _model_of): this one, built once
        # its collision measured off it as built, about its whole model's box centre (the vehicle's position as its SGO has it)
        files[f'OBJECT/{aircraft_collision.REALJET_FILES[name]}'] = aircraft_collision.airframe(
            game, md, jet_models.model_box(game, name)[0])
    for file, name in SGOS.items():
        if MODEL_OF[file] in models:
            files[f'OBJECT/{file}'] = vc.jet_sgo(game, name)
    import cockpits
    # its pilot's first-person cockpit (pylib/cockpits.py), then its models merged by material and given their LODs
    files = model_lod.finish(cockpits.graft_files(game, files))
    check(files, game, models=models)   # what is written is held to the same contract
    return files


def check(files: dict[str, bytes], game: vc.Game, *, models: tuple[str, ...] = rm.MODELS) -> None:
    """Every SGO names its model (and the V506's CAS) and its airframe, carries its mark and its kind's durability and
    arms, every weapon on a bone its model has; every archive passes real_jet_model.check_archive; nothing else is
    written."""
    want = set(names(models=models))
    assert set(files) == want, sorted(set(files) ^ want)
    assert not model_lod.check_files(files), model_lod.check_files(files)   # the LOD tables model_lod.finish adds
    kinds = {name: (kind, kind_mark, mark) for name, mark, _m, kind, kind_mark in vc.SUPPORT_JETS.values()}
    for file, name in SGOS.items():
        model = MODEL_OF[file]
        if model not in models:
            continue
        arc = files[f'OBJECT/{rm.archive_name(model)}']
        rm.check_archive(arc, model)
        md = mdb_read(next(f for f in rab_read(arc).files if f.name.lower() == rm.mdb_name(model)).data)
        bones = {md.name_of(b.name) for b in md.bones}
        jet = vc.JETS[name]
        kind_name, kind_mark, mark = kinds[name]
        kind = vc.JETS[kind_name]
        v = sgo.load(data=files[f'OBJECT/{file}'])
        assert jet.file == rm.archive_name(model) and jet.cas is None, (file, jet.file, jet.cas)
        assert v['xgs_scene_object_class'] == 'Vehicle506_Helicopter', (file, v['xgs_scene_object_class'])
        assert v['animation_model'][0][:2] == list(jet.model) and \
            v['animation_model'][1] == 'app:/object/v506_heli.cas', (file, v['animation_model'][:2])
        setup = v['mission_setup']
        assert setup[1][0] == jet.mark == mark and kind.mark == kind_mark, (file, setup[1][0])
        assert v['game_object_durability'] == jet.durability == kind.durability, file
        held = [w[0] for w in setup[3] if w[0] != 'app:/weapon/v_fuel01.sgo']   # vcobjects.with_fuel puts the tank in
        assert held == list(jet.weapons) == list(kind.weapons), (file, setup[3])
        airframe = aircraft_collision.REALJET_FILES[jet.file]
        assert v['ragdoll'][0] == 'app:/object/' + airframe.lower(), (file, v['ragdoll'][0])
        assert v[vc.AIRFRAME_MEMBER] == 1, f'{file}: its body is not its airframe compound'
        missing = {b for b, _ in v['vehicle_weapon_setting']} - bones
        assert not missing, f'{file}: model lacks weapon bones {missing}'
        make_jets.check_own_model(files, file)
        check_cockpit(md, rm.archive_name(model))
    make_jets.check_weapon_bones(files, game)


CANOPY_REACH = 2.5   # m round the eye: the canopy (the farthest glass of the four, the A-10's bubble's back, 2.3 m)
CANOPY_UNDER = 0.6   # m: the canopy's glass reaches no lower under the eye (its sills; a light's lens under the
                     # fuselage, the A-10's 2 m down, is behind the fuselage's skin)
EDGE_ON = 0.1        # a face turned to the eye less than this (cosine, 6 degrees) is seen edge-on: it covers nothing
                     # (the J-20 lens's back end, slivers at eye height 1.3 m behind it)
SHELL_SEAT0 = 1      # cockpit_shell's seat mask bit of the pilot's seat


def check_cockpit(md, archive: str) -> None:  # noqa: ANN001 - mdb.Mdb, as written
    """The pilot's cockpit (pylib/cockpits.py) where its fit puts it, and the canopy kept out of its view: the eye's
    marker on the hull at the fit's eye; the room round the eye closed on every side (its native cabin a shell region,
    cockpit_shell: hidden from the seat); every glass triangle of the canopy (within CANOPY_REACH of the eye, at most
    CANOPY_UNDER under it) that faces it more than EDGE_ON (would be drawn to it: the canopy is opaque) on a shell
    child hidden from seat 0. Without the cockpit assets nothing is
    grafted (cockpits.graft_files says so): then no eye at all."""
    import numpy as np
    import cockpits
    import cockpit_fits
    import cockpit_shell
    import graft_pure as g
    from mdb import bind_world, read_elem
    names = [md.name_of(b.name) for b in md.bones]
    eye_bone = cockpits.MARKER.format(0)
    if not cockpits.assets_present():
        assert eye_bone not in names, f'{archive}: an eye without the cockpit assets'
        return
    (fit,) = cockpit_fits.FITS[archive.removesuffix('.MRAB')]
    assert eye_bone in names, f'{archive}: no cockpit (bones {names[:8]} ...)'
    eye = md.bones[names.index(eye_bone)]
    assert names[eye.parent] == fit.bone == rm.HULL, f'{archive}: its eye on {names[eye.parent]}'
    at = np.array(bind_world(md)[eye.index]).reshape(4, 4)[3, :3]
    assert np.allclose(at, fit.eye, atol=2e-3), f'{archive}: its eye at {at}, not {fit.eye}'
    shells = [n for n in names if n.startswith(cockpit_shell.PREFIX)]
    assert shells, f'{archive}: the native cabin round the eye is not a shell region (its room open on a side)'
    o = np.array(fit.eye)
    drawn = []
    for me in md.objects[0].meshes:
        if 'glass' not in md.name_of(md.materials[me.material].name):
            continue
        p = np.array(g.mesh_positions(me))
        t = p[np.array(g.triangles(me))]
        bone = np.array(read_elem(me, 'BLENDINDICES', 0))[np.array(g.triangles(me))[:, 0], 0]
        c = t.mean(1)
        n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        to_eye = o - c
        dist = np.linalg.norm(to_eye, axis=1)
        cos = (n * to_eye).sum(1) / np.maximum(np.linalg.norm(n, axis=1) * dist, 1e-12)
        facing = (cos > EDGE_ON) & (dist < CANOPY_REACH) & (c[:, 1] > o[1] - CANOPY_UNDER)
        for k in np.flatnonzero(facing):
            name = names[int(bone[k])]
            hidden = name.startswith(cockpit_shell.PREFIX) and int(name.split('_')[2]) & SHELL_SEAT0
            if not hidden:
                drawn.append(tuple(round(float(x), 2) for x in c[k]))
    assert not drawn, f'{archive}: {len(drawn)} canopy triangles face the pilot\'s eye and are drawn to it: {drawn[:6]}'


def names(*, models: tuple[str, ...] = rm.MODELS) -> list[str]:
    """Every path under Mods this tool writes (with the model folder)."""
    out = []
    for model in models:
        name = rm.archive_name(model)
        out += [f'OBJECT/{name}', f'OBJECT/{aircraft_collision.REALJET_FILES[name]}']
    return out + [f'OBJECT/{f}' for f in SGOS if MODEL_OF[f] in models]


def install(root: str, files: dict[str, bytes]) -> list[str]:
    """Writes `files` (build) as this tool's; what it wrote before and does not now is released."""
    led = ledger.Ledger(root)
    before = set(led.owned_by(OWNER))
    paths = led.put_files(OWNER, files)
    led.release(OWNER, sorted(before - {ledger.key(rel) for rel in files}))
    return paths


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def write_out(files: dict[str, bytes], out: str) -> list[str]:
    """The files under `out` (a scratch folder, never the game's): for an offline build and check."""
    paths = []
    for rel, data in files.items():
        p = os.path.join(out, *rel.split('/'))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as h:
            h.write(data)
        paths.append(p)
    return paths


def main(argv: list[str]) -> int:
    out = argv[argv.index('--out') + 1] if '--out' in argv else None
    args = [a for i, a in enumerate(argv) if not a.startswith('--') and (i == 0 or argv[i - 1] != '--out')]
    root = args[0] if args else vc.DEFAULT_GAME
    if '--remove' in argv:
        deleted, kept = remove(root)
        for path in deleted:
            print('删除', path)
        for path in kept:
            print('保留（已被别人改过）', path)
        return 0
    files = build(root)
    for path in write_out(files, out) if out else install(root, files):
        print('写入', path)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
