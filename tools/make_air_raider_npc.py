"""Writes the Air Raider support soldier's bodies (src/support_call.h SupportWeapon::airRaider; docs/re/air-raider-npc-re.md)
into <game>/Mods:
  Mods/OBJECT/EDF6VC_AIRRAIDER.SGO, EDF6VC_AIRRAIDER_LEADER.SGO   the member and the leader (src/support_soldier.cpp kBodies)

Root.cpk has no Air Raider AI template (OBJECT/N60x_* are Rangers, Wing Divers and Fencers only), so each is made from
the stock player Air Raider (CONFIG.SGO SoldierInit[2][2][0], P508_AIRRADER: class Engineer, its model, EDF6Engineer.cas,
its ragdoll) the way the stock N601 Ranger templates are made from the player Ranger: the keys N601_COMMON_RANGER_AF[_LEADER]
holds over the player Ranger (P505_RANGER; AI_KEYS: the AI's weapon load and its one weapon set, no backpack slots, the
NPC voice, frame skip, the cheap ragdoll, the AI's climb, soldier colours of its own) are set to the template's on the Air Raider. build()
checks that delta is still exactly AI_KEYS + BODY_KEYS, so a game whose templates grew another AI key is refused rather
than guessed at. The weapon the body loads is the stock Limpet Detector (WEAPON): its rounds go off by themselves when an
enemy comes near (SecondaryFire_Type 0), so the AI, which never presses a detonator, still uses it as made; build()
refuses a weapon that needs one. The second load is the stock Autocannon B marker, whose primary shot calls the Whale.

Each file is also a unified model file (docs/re/unified-model-re.md, tools/menu_preview.py): the stock menu Air Raider's
(SoldierInit[2][5][1][0], MENUOBJECT/P508_AIRRADER) menu CAS, MAB and idle poses on the body's own model, so the room / HQ
preview (src/room_preview_logic.h kSoldierTemplates) shows the very file the battle loads; menu_preview.check refuses a
file either loader would lack something in.

Written into <game>/Mods as this tool's in the ledger (pylib/ledger.py, owner OWNER); Root.cpk only read.
  build(game) -> {Mods path: bytes}   install(root, files) -> paths   remove(root)
  python tools/make_air_raider_npc.py [game dir]            write / refresh
  python tools/make_air_raider_npc.py [game dir] --remove   release them
"""
from __future__ import annotations

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import dsgo  # noqa: E402
import ledger  # noqa: E402
import menu_model  # noqa: E402
import sgo  # noqa: E402
import vcobjects as vc  # noqa: E402
from modfiles import sha256, sha256_file  # noqa: E402

OWNER = 'airraider'   # pylib/ledger.py OWNERS
CONFIG = ('DEFAULTPACKAGE', 'CONFIG.SGO')
RANGER_CLASS, RAIDER_CLASS = 0, 2   # CONFIG.SGO SoldierInit's Ranger / Air Raider
RAIDER_FACTORY = 'Engineer'         # the stock Air Raider's xgs_scene_object_class (EDF.dll factory vtable 0x17CF0B0)
TEMPLATE = 'N601_COMMON_RANGER_AF'  # the stock AI template made from the player Ranger (support_loadout.KINDS' rifle)
# The keys the N601 template holds over the player Ranger that make it an AI soldier: set to the template's on the Air
# Raider (soldier_load_weapon then names WEAPON). soldier_color: the member's for both (the leader's colours its Ranger
# head, a material the Air Raider's model does not have); the leader keeps its own voice.
# human_climb_settings: the template's lacks the player's animation_speed / step_over_animation_speed (the rest is the
# player Ranger's, which the player Air Raider's equals).
AI_KEYS = ('game_object_talk_setting', 'human_climb_settings', 'human_frame_skip_enable', 'human_ragdoll_quality',
           'soldier_color', 'soldier_load_weapon', 'soldier_sub_weapon_slot')
# Set from the template as well: its one weapon set of loads [0, 1] (the player Ranger's is that already, so it is no
# delta; the player Air Raider's lists three loads).
SET_KEYS = AI_KEYS + ('soldier_weapon_slot',)
MEMBER_ONLY = ('soldier_color',)
# The keys the template differs in only because its body is another model (the Air Raider keeps its own).
BODY_KEYS = ('animation_model', 'ragdoll')
WEAPON = 'app:/weapon/eWeapon134.sgo'   # the Limpet Detector (WEAPONTABLE eWeapon134; room_preview_logic.h MenuWeaponsOf)
WEAPON_REL = ('WEAPON', 'EWEAPON134.SGO')
BEACON = 'app:/weapon/eWeapon023.sgo'


def npc(leader: bool) -> str:
    return f'OBJECT/EDF6VC_AIRRAIDER{"_LEADER" if leader else ""}.SGO'


ASSETS: dict[str, tuple[str, str]] = {npc(x): ('SoldierInit[2][2][0] + ' + TEMPLATE + ('_LEADER' if x else ''), 'generated')
                                      for x in (False, True)}


def _rel(path: str) -> tuple[str, str]:
    """'app:/object/p508_airRader.sgo' -> ('OBJECT', 'P508_AIRRADER.SGO')."""
    folder, name = path.split(':/', 1)[1].split('/')
    return folder.upper(), name.upper()


def _class(init: list, n: int, name: str) -> list:
    row = init[n]
    if row[0] != n or row[1] != name:
        raise ValueError(f'CONFIG.SGO SoldierInit[{n}] is {row[:2]}, not {name}')
    return row


def _dsgo(data: bytes, what: str) -> dsgo.Document:
    if data[:4] != b'DSGO':
        raise ValueError(f'{what} is not a DSGO')
    return dsgo.parse(data)


def ai_delta(player: dsgo.Node, template: dsgo.Node) -> set[str]:
    """The top-level keys `template` (an AI template) differs from `player` (the player SGO it was made from) in."""
    a, b = dsgo.to_py(player), dsgo.to_py(template)
    return {k for k in set(a) | set(b) if a.get(k, None) != b.get(k, None)}


def weapon_problems(data: bytes) -> list[str]:
    """Why the Limpet Detector's SGO would not do for an AI (empty: it does)."""
    doc = _dsgo(data, 'the AI weapon')
    py = dsgo.to_py(doc.root)
    out = []
    if py.get('SecondaryFire_Type') not in (0, 0.0):
        out.append(f'SecondaryFire_Type {py.get("SecondaryFire_Type")}: its rounds wait for a detonation the AI never presses')
    if not py.get('AmmoClass'):
        out.append('no AmmoClass')
    return out


def npc_sgo(raider: bytes, template: bytes, member: bytes, leader: bool) -> bytes:
    """The Air Raider body: `raider` (the player Air Raider) with SET_KEYS from `template` (N601[_LEADER]; soldier_color
    from `member`, the N601 member), with the Limpet and gunship marker in hand set [0, 1]."""
    doc = _dsgo(raider, 'the player Air Raider')
    if doc.root.get('xgs_scene_object_class') != RAIDER_FACTORY:
        raise ValueError(f'the player Air Raider is a {doc.root.get("xgs_scene_object_class")}, not an {RAIDER_FACTORY}')
    tmpl = _dsgo(template, TEMPLATE + ('_LEADER' if leader else '')).root
    mem = _dsgo(member, TEMPLATE).root
    for key in SET_KEYS:
        doc.root.set(key, (mem if key in MEMBER_ONLY else tmpl).get(key))
    loads = doc.root.get('soldier_load_weapon')
    if not isinstance(loads, dsgo.Node) or len(loads.items) != 1 or not isinstance(loads.items[0], str):
        raise ValueError(f'{TEMPLATE} does not load exactly one weapon')
    loads.items[:] = [WEAPON, BEACON]
    return dsgo.compact(doc)


def unify(game: vc.Game, name: str, battle: bytes, menu_rel: tuple[str, str]) -> bytes:
    """`battle` with the stock menu Air Raider's menu keys (menu_preview.unify_soldier's, from another stock menu SGO);
    ValueError when the result is no unified file or a battle key moved."""
    import menu_preview
    doc = _dsgo(battle, name)
    archive, model = menu_preview.body(doc.root)
    sels = menu_preview.selectors(doc.root, menu_preview.colourable(game, archive, model))
    _, menu = sgo.read(game.read(*menu_rel))
    menu_model.add_dsgo(doc.root, menu_model.soldier_menu_keys(menu, archive, model, sels))
    out = dsgo.write(doc)
    menu_preview.check(game, name, battle, out)
    return out


def build(root: str) -> dict[str, bytes]:
    """Both bodies, {path under Mods: bytes}, from the game's Root.cpk (only read)."""
    game = vc.Game(root)
    init = sgo.plain(sgo.read(game.read(*CONFIG))[1])['SoldierInit']
    ranger, raider = _class(init, RANGER_CLASS, 'SoldierType_Ranger'), _class(init, RAIDER_CLASS, 'SoldierType_AirRaider')
    player_ranger = _dsgo(game.read(*_rel(ranger[2][0])), 'the player Ranger').root
    member = game.read('OBJECT', TEMPLATE + '.SGO')
    for leader in (False, True):
        tmpl = _dsgo(game.read('OBJECT', TEMPLATE + ('_LEADER' if leader else '') + '.SGO'), TEMPLATE).root
        delta = ai_delta(player_ranger, tmpl)
        if delta != set(AI_KEYS) | set(BODY_KEYS):
            raise ValueError(f'{TEMPLATE}{"_LEADER" if leader else ""} differs from the player Ranger in '
                             f'{sorted(delta)}, not exactly {sorted(set(AI_KEYS) | set(BODY_KEYS))}')
    problems = weapon_problems(game.read(*WEAPON_REL))
    beacon = _dsgo(game.read(*_rel(BEACON)), 'Autocannon B').root
    if beacon.get('xgs_scene_object_class') != 'Weapon_BasicShoot' or beacon.get('AmmoClass') != 'SmokeCandleBullet02':
        problems.append('the Autocannon B is missing its gunship marker')
    if problems:
        raise ValueError(f'{WEAPON}: {problems}')
    player_raider = game.read(*_rel(raider[2][0]))
    menu_rel = _rel(raider[5][1][0])
    out: dict[str, bytes] = {}
    for leader in (False, True):
        template = game.read('OBJECT', TEMPLATE + ('_LEADER' if leader else '') + '.SGO')
        battle = npc_sgo(player_raider, template, member, leader)
        out[npc(leader)] = unify(game, npc(leader), battle, menu_rel)
    if set(out) != set(ASSETS):
        raise AssertionError('build and ASSETS disagree')
    return out


def install(root: str, files: dict[str, bytes]) -> list[str]:
    """Writes `files` (build) as this tool's, each only when it is not already exactly that; what it wrote before and
    does not now is released. Returns the paths written."""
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
    """Releases this tool's files: (deleted or put back, kept changed)."""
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
