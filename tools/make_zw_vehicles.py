"""Writes the Vehicler's vehicles (pylib/zw_vehicles.py, docs/re/newclass/vehicler-plan.md §1.2) into <game>/Mods:
  Mods/OBJECT/EDF6VC_ZW_<V>.SGO     each vehicle: its stock hull's SGO with its durability, speed, drive force and guns,
                                    and mission_setup the same as vehicle_setup (the plugin spawns it by
                                    ApplyMissionSetup, which reads mission_setup: a vehicle_setup-only hull comes unarmed)
  Mods/WEAPON/EDF6VC_ZW_<V>_GUN*.SGO  its guns: the stock hull's own weapons with the vehicle's numbers and names
A model vehicle (ZwVehicle.model: V1..V3, their War Thunder models, docs/notes/zw-vehicler-models.md) also has
  Mods/OBJECT/EDF6VC_ZW_<V>.MRAB    its model on the native V603 skeleton (pylib/wt_tracked.py build_with_info), merged and
                                    given its LODs (pylib/model_lod.py finish), as make_tracked_combat builds the PzH 2000
  Mods/OBJECT/EDF6VC_ZW_<V>.CAS     the V603's CAS retargeted to the moved bones (wt_tracked.animation)
  Mods/OBJECT/EDF6VC_ZW_<V>_COLLISION.SHKT  the V603's ragdoll refitted to the model (pylib/tracked_collision.py)
and its SGO selects them; its guns fire from the model's barrels (muzzle and case-port locators, wt_tracked
muzzle_local / ejection_local), a tank gun's with the E551's round, sound and flash (Gun.shell). The later vehicles are
still their stock hull's model (zw_vehicles state 'placeholder'). Built from the player's own Root.cpk (only read), written
atomically and recorded in the ledger as this tool's (pylib/ledger.py 'zwvehicle'); --remove releases them.
  python tools/make_zw_vehicles.py [game dir]            write / refresh
  python tools/make_zw_vehicles.py [game dir] --remove   release them
"""
from __future__ import annotations

import copy
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import dsgo  # noqa: E402
import ledger  # noqa: E402
from modfiles import sha256, sha256_file  # noqa: E402
import sgo  # noqa: E402
import vcobjects as vc  # noqa: E402
import zw_vehicles as zv  # noqa: E402

OWNER = 'zwvehicle'   # pylib/ledger.py


def _need(ok: bool, what: str) -> None:
    if not ok:
        raise ValueError(what)


# A model gun's casing scale (make_tracked_combat.gun_sgo's: a cannon's big case, an autocannon's)
CANNON_CASE, AUTOCANNON_CASE = 1.6, 0.64


def gun_sgo(g: zv.Gun, stock: bytes, shell: bytes | None = None,
            muzzle: tuple[str, tuple[float, float, float]] | None = None,
            ejection: tuple[float, float, float] | None = None) -> bytes:
    """A gun from its stock vehicle weapon (a DSGO): its values and names over the stock's; with `shell` (Gun.shell's
    SGO) that weapon's round, sound and flash (zv.SHELL_KEYS); with `muzzle` / `ejection` (a model vehicle's: the
    holder bone and the point in its frame) its muzzle and case-port locators moved onto the model's barrel."""
    _need(stock[:4] == b'DSGO', f'{g.stock}: not a DSGO')
    doc = dsgo.parse(stock)
    _need(g.cls in zv.GUN_CLASSES and doc.root.get('xgs_scene_object_class') == g.cls,
          f'{g.stock}: not a {g.cls} (a native vehicle gun)')
    for key, value in g.values.items():
        doc.root.get(key)   # KeyError: not the stock gun this was written for
        doc.root.set(key, float(value))
    for lang, key in zv.NAME_KEYS.items():
        doc.root.get(key)
        doc.root.set(key, g.names[lang])
    if shell is not None:
        _need(shell[:4] == b'DSGO', f'{g.shell}: not a DSGO')
        source = dsgo.parse(shell).root
        for key in zv.SHELL_KEYS:
            source.get(key)
            doc.root.get(key)
            doc.root.set(key, copy.deepcopy(source.get(key)))
        vc.wt_tracer(doc.root, f'{g.shell} / {g.stock}')   # the bursting shell's white smoke made a tracer
    elif muzzle is not None:
        import make_tracked_combat as mtc
        fire = doc.root.get('FireSe')
        if isinstance(fire, dsgo.Node) and len(fire.items) == 6:   # the M163's gatling loop: an autocannon's report
            fire.items[:] = mtc.fire_se(float(doc.root.get('FireInterval')), 0.85)
    if muzzle is not None:
        import make_tracked_combat as mtc
        _need(ejection is not None, f'{g.file}: a muzzle without its case port')
        animation = doc.root.get('animation_model')
        block = animation.items[2]
        data = mtc.set_ejection(mtc.set_muzzles(block.data, [muzzle]), ejection)
        animation.items[2] = dsgo.Blob(data, block.kind)
        doc.root.set('ShellCase_CustomParameter',
                     dsgo.Node([CANNON_CASE if shell is not None else AUTOCANNON_CASE], {0: 'scale'}))
    return dsgo.compact(doc)


def _kept(stock_gun: list) -> bool:
    return any(str(stock_gun[0]).lower() == f'app:/weapon/{w}.sgo' for w in zv.KEPT_WEAPONS)


def _setup_plain(setup: list, v: zv.ZwVehicle) -> list:
    """The vehicle's setup from its stock hull's vehicle_setup (plain values): multipliers, speed and force (a ground
    hull: [multipliers, params, guns]; a flying one, [multipliers, params, flight, guns], keeps its params and flight),
    guns (the stock KEPT_WEAPONS past them kept)."""
    parts = 4 if v.flying else 3
    _need(isinstance(setup, list) and len(setup) == parts,
          f'{v.stock}: vehicle_setup is not {parts} parts ([multipliers, params, {"flight, " if v.flying else ""}guns])')
    multipliers, params, *flight, guns = setup
    _need(len(multipliers) == 2 and len(params) >= 3, f'{v.stock}: vehicle_setup multipliers / params')
    kept = [x for x in guns if _kept(x)]
    guns = [x for x in guns if not _kept(x)]
    _need(len(guns) == len(v.guns), f'{v.stock}: {len(guns)} weapons in its setup, {len(v.guns)} guns registered')
    for stock_gun, g in zip(guns, v.guns):
        _need(str(stock_gun[0]).lower() == f'app:/weapon/{g.stock.lower()}.sgo',
              f'{v.stock}: setup weapon {stock_gun[0]}, want {g.stock} (changed by another mod?)')
    params = list(params) if v.flying else [params[0], v.speed, v.force, *params[3:]]
    return [list(zv.MULTIPLIERS), params, *flight,
            [*([g.path, *stock_gun[1:]] for stock_gun, g in zip(guns, v.guns)), *kept]]


def _as_sgo(value):  # noqa: ANN001, ANN202 - a plain value back into the old SGO's (floats stay floats)
    if isinstance(value, list):
        return [_as_sgo(x) for x in value]
    if isinstance(value, sgo.Float):
        return value.value
    return value


def _node(value):  # noqa: ANN001, ANN202 - a plain value as a DSGO node
    if isinstance(value, list):
        return dsgo.Node([_node(x) for x in value])
    return float(value) if isinstance(value, (int, float)) and not isinstance(value, bool) else value


class Model:
    """A model vehicle's built files (_model): the archive, its model, the CAS, the collision, the SGO's ragdoll binding
    and fitted overrides, and its guns' locators by side (bone, point in its frame)."""

    def __init__(self, arc: bytes, md, cas: bytes, shkt: bytes, binding: bytes, overrides: dict,  # noqa: ANN001
                 muzzles: dict, ejections: dict) -> None:
        self.arc, self.md, self.cas, self.shkt, self.binding, self.overrides = arc, md, cas, shkt, binding, overrides
        self.muzzles, self.ejections = muzzles, ejections


def _model(game, v: zv.ZwVehicle) -> Model:  # noqa: ANN001 - rootcpk.Game
    """`v`'s model files, as make_tracked_combat._build_assets builds a War Thunder kind's: the model on the V603
    skeleton, the V603 ragdoll refitted to it (its collision groups, model.json), the CAS retargeted."""
    import tracked_collision
    import tracked_combat_model as tracked
    import wt_tracked
    _need(v.model in zv.MODEL_KINDS, f'{v.row}: model kind {v.model!r}')
    _need(wt_tracked.available(v.model), f'{v.row}: model folder {wt_tracked.FOLDERS[v.model]} not found')
    arc, md, _info = wt_tracked.build_with_info(game, v.model)
    a = tracked.Assembly(md)
    wt_tracked.parts(a, v.model)
    shkt, binding, overrides, _report = tracked_collision.build(game, v.model, md, a.parts,
                                                                layout=wt_tracked.collision_layout(v.model))
    muzzles = wt_tracked.muzzle_local(game, v.model)
    for side in ('left', 'right'):
        _need(len(muzzles.get(side) or ()) == 1, f'{v.row}: the {side} barrel has {len(muzzles.get(side) or ())} muzzles')
    return Model(arc, md, wt_tracked.animation(game, v.model), shkt, binding, overrides,
                 {side: muzzles[side][0] for side in ('left', 'right')}, wt_tracked.ejection_local(game, v.model))


def model_paths(v: zv.ZwVehicle) -> tuple[str, str, str]:
    """(archive, CAS, collision) Mods paths of a model vehicle (zw_vehicles.model_files' order)."""
    arc, cas, shkt = zv.model_files(v)
    return arc, cas, shkt


def _app(rel: str) -> str:
    """A Mods path as an SGO names it (make_tracked_combat's spelling: app:/Object/<file in lower case>)."""
    folder, name = rel.split('/', 1)
    return f'app:/{folder.capitalize()}/{name.lower()}'


def _with_model(root: dsgo.Node, v: zv.ZwVehicle, m: Model) -> None:
    """The stock V603's SGO `root` made to draw, animate and collide as `v`'s model (make_tracked_combat.vehicle_sgo's
    steps for a War Thunder kind): animation_model's archive and CAS, the ragdoll's SHKT and binding, the fitted wheel
    overrides, the cameras, the resource list."""
    import tracked_combat_model as tracked
    arc, cas, shkt = model_paths(v)
    _need(root.get('xgs_scene_object_class') == 'Vehicle603_Flak', f'{v.row}: a model vehicle is the stock V603')
    animation = root.get('animation_model')
    animation.items[0].items[0] = _app(arc)
    animation.items[0].items[1] = tracked.HOST_MDB
    animation.items[1] = _app(cas)
    ragdoll = root.get('ragdoll')
    ragdoll.items[0] = _app(shkt)
    ragdoll.items[1] = dsgo.Blob(m.binding, ragdoll.items[1].kind)
    for key, value in m.overrides.items():
        root.set(key, _node(value))
    settings = dsgo.to_py(root.get('vehicle_weapon_setting'))
    _need([s[0] for s in settings] == ['cannon_slide_l', 'cannon_slide_r'], f'{v.row}: V603 gun mounts {settings}')
    _need([m.muzzles[side][0] for side in ('left', 'right')] == ['cannon_slide_l', 'cannon_slide_r'],
          f'{v.row}: the barrels are not on the V603 mounts')
    camera = root.get('game_object_camera_setting')
    view = zv.CAMERAS[v.model]
    camera.items[0] = _node([0.0, view['model_eye'][1], 2.0])
    camera.items[1] = _node([0.0, view['third_person_height'], -view['third_person_distance']])
    resource = root.get('resource') if 'resource' in root.names.values() else None
    if resource is not None:
        for path in (_app(arc), _app(cas), _app(shkt), *(g.path for g in v.guns)):
            if path.lower() not in {str(item).lower() for item in resource.items}:
                resource.items.append(path)


def vehicle_sgo(v: zv.ZwVehicle, stock: bytes, model: Model | None = None) -> bytes:
    """A vehicle from its stock hull's SGO (the old SGO or a DSGO); a model vehicle's (`model`) from the stock V603's
    DSGO with its model selected (_with_model)."""
    _need((model is not None) == bool(v.model), f'{v.row}: model {v.model!r} and its built files')
    if stock[:4] == b'DSGO':
        _need(not v.ride, f'{v.row}: a ride height on a DSGO hull')
        doc = dsgo.parse(stock)
        root = doc.root
        _need(root.get('xgs_scene_object_class') == v.cls, f'{v.stock}: class {root.get("xgs_scene_object_class")}')
        _need(len(root.get('vehicle_riding_position').items) == v.seats, f'{v.stock}: seats')
        root.get('game_object_durability')
        root.set('game_object_durability', v.durability)
        setup = _node(_setup_plain(dsgo.to_py(root.get('vehicle_setup')), v))
        root.set('vehicle_setup', setup)
        root.set('mission_setup', copy.deepcopy(setup))
        if model is not None:
            _with_model(root, v, model)
        return dsgo.compact(doc)
    _need(model is None, f'{v.stock}: a model vehicle needs the DSGO V603')
    version, members = sgo.read(stock)
    _need(members.get('xgs_scene_object_class') == v.cls, f'{v.stock}: class {members.get("xgs_scene_object_class")}')
    _need(len(members.get('vehicle_riding_position') or []) == v.seats, f'{v.stock}: seats')
    _need('game_object_durability' in members, f'{v.stock}: no durability')
    members['game_object_durability'] = v.durability
    setup = _setup_plain(_as_sgo(members['vehicle_setup']), v)
    members['vehicle_setup'] = setup
    members['mission_setup'] = copy.deepcopy(setup)
    if v.ride:
        _ride(members, v)
    return sgo.write_depth_first(version, members)


def _ride(members: dict, v: zv.ZwVehicle) -> None:
    """Every car_base_wheel row's rest length [3] and travel [4] set to v.ride (a CarBase hull's wheels:
    [bone, dir, offset, rest, travel, ...])."""
    wheels = members.get('car_base_wheel')
    _need(isinstance(wheels, list) and wheels, f'{v.stock}: no car_base_wheel')
    rest, travel = v.ride
    _need(0.0 < rest <= 3.0 and 0.0 <= travel <= 2.0, f'{v.row}: ride {v.ride}')
    for w in wheels:
        _need(isinstance(w, list) and len(w) >= 5 and isinstance(w[0], str), f'{v.stock}: a car_base_wheel row {w!r}')
        w[3] = float(rest)
        w[4] = float(travel)


def build(root: str) -> dict[str, bytes]:
    """Every file this tool writes, {path under Mods: bytes}, from the game's Root.cpk (only read)."""
    game = vc.Game(root)
    out: dict[str, bytes] = {}
    for v in zv.VEHICLES:
        m = _model(game, v) if v.model else None
        out[v.rel] = vehicle_sgo(v, game.read('OBJECT', f'{v.stock.upper()}.SGO'), m)
        if m is not None:
            arc, cas, shkt = model_paths(v)
            out[arc], out[cas], out[shkt] = m.arc, m.cas, m.shkt
        for side, g in zip(('left', 'right') if m is not None else (), v.guns):
            out[g.rel] = gun_sgo(g, game.read('WEAPON', f'{g.stock.upper()}.SGO'),
                                 game.read('WEAPON', f'{g.shell.upper()}.SGO') if g.shell else None,
                                 m.muzzles[side], m.ejections[side])
        for g in v.guns:
            if g.rel not in out:
                out[g.rel] = gun_sgo(g, game.read('WEAPON', f'{g.stock.upper()}.SGO'),
                                     game.read('WEAPON', f'{g.shell.upper()}.SGO') if g.shell else None)
    if sorted(out) != sorted(zv.files()):
        raise AssertionError('build and zw_vehicles.files disagree')
    # every model merged by material and given its LODs (pylib/model_lod.py), as every generated vehicle's
    import model_lod
    import cockpits
    # One archive at a time: this generator is also called from non-spawn-safe offline tools.
    for v in zv.VEHICLES:
        if v.model:
            arc = model_paths(v)[0]
            out.update(cockpits.graft_files(game, {arc: out[arc]}))
    out = model_lod.finish(out)
    return {rel: out[rel] for rel in zv.files()}


def install(root: str, files: dict[str, bytes]) -> list[str]:
    """Writes `files` (build) as this tool's, each one only when it is not already exactly that (every install rebuilds
    them: an unchanged file is not rewritten, as make_zw_classes.install); what it wrote before and does not now is
    released. Returns the paths written."""
    led = ledger.Ledger(root)
    before = set(led.owned_by(OWNER))
    paths = []
    for rel, data in files.items():
        if sha256_file(led.disk(rel)) == sha256(data) and (ledger.key(rel) in before or led.owners(rel)):
            if ledger.key(rel) not in before:
                led.need(OWNER, rel)
            continue
        led.put(OWNER, rel, data, written=paths)
    led.release(OWNER, sorted(before - {ledger.key(rel) for rel in files}))
    return paths


def remove(root: str) -> tuple[list[str], list[str]]:
    """Releases this tool's files: (deleted, kept changed)."""
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def main(argv: list[str]) -> int:
    args = [a for a in argv if not a.startswith('--')]
    root = args[0] if args else vc.DEFAULT_GAME
    if '--remove' in argv:
        deleted, kept = remove(root)
        for path in deleted:
            print('删除', path)
        for path in kept:
            print('保留（已被别人改过）', path)
        return 0
    for path in install(root, build(root)):
        print('写入', path)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
