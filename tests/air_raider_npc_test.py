"""The Air Raider support soldier's bodies (tools/make_air_raider_npc.py; src/support_call.h SupportWeapon::airRaider,
src/support_soldier.cpp kBodies, src/room_preview_logic.h kSoldierTemplates; docs/re/air-raider-npc-re.md): the files the
plugin names are the tool's, the AI keys land on the player Air Raider and nothing else moves, a weapon that waits for a
detonator is refused, the ledger lifecycle, and, when Root.cpk is at hand, the built bodies.
Plain asserts: python tests/air_raider_npc_test.py"""
from pathlib import Path
import os
import re
import tempfile

ROOT = Path(__file__).resolve().parents[1]
import dsgo  # noqa: E402
import gamedir  # noqa: E402
import ledger  # noqa: E402
import make_air_raider_npc as ar  # noqa: E402
import support_loadout  # noqa: E402

checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    assert ok, why


def doc(**keys) -> bytes:
    names = {i: k for i, k in enumerate(keys)}
    return dsgo.write(dsgo.Document(dsgo.Node(list(keys.values()), names), []))


def lst(*items) -> dsgo.Node:
    return dsgo.Node(list(items))


# the names the plugin builds are the tool's files
src = (ROOT / 'src' / 'support_soldier.cpp').read_text(encoding='utf-8')
check('L"app:/object/EDF6VC_AIRRAIDER.sgo",L"app:/object/EDF6VC_AIRRAIDER_LEADER.sgo"' in src,
      'kBodies names the member and the leader the tool writes')
check(set(ar.ASSETS) == {'OBJECT/EDF6VC_AIRRAIDER.SGO', 'OBJECT/EDF6VC_AIRRAIDER_LEADER.SGO'}, 'ASSETS: both bodies')
check(dict(((n, t) for n, _, t in support_loadout.KINDS))['airraider'] == 'EDF6VC_AIRRAIDER' and
      support_loadout.KIND_NAMES[-1] == 'airraider', 'support_loadout.KINDS: the Air Raider last, its body the tool\'s')
preview = (ROOT / 'src' / 'room_preview_logic.h').read_text(encoding='utf-8')
check(re.search(r'case SupportWeapon::airRaider: return \{1,\{L"eWeapon134"', preview) is not None and
      ar.WEAPON == 'app:/weapon/eWeapon134.sgo', 'the preview hangs the weapon the body loads')
check(ar.OWNER in ledger.OWNERS, 'a ledger owner')
installer = (ROOT / 'tools' / 'installer.py').read_text(encoding='utf-8')
import buildcache   # the installer builds them as a build cache group (reused while its code and inputs are the same)
check('airraider' in buildcache.ZW_GROUPS and buildcache.generator('airraider') == 'make_air_raider_npc' and
      'make_air_raider_npc.install(game, airraider)' in installer and
      'make_air_raider_npc.remove' in installer, 'the installer writes and removes them')
check("'make_air_raider_npc'" in (ROOT / 'tools' / 'build_release.py').read_text(encoding='utf-8'),
      'the frozen installer carries the tool')

# npc_sgo: SET_KEYS from the template (soldier_color from the member), one load = WEAPON, the rest the player's
raider = doc(xgs_scene_object_class='Engineer', animation_model='app:/object/raider.mdb', ragdoll='raider',
             soldier_load_weapon=lst('app:/weapon/a.sgo', 'app:/weapon/b.sgo', 'app:/weapon/c.sgo'),
             soldier_weapon_slot=lst(lst(0.0, 1.0, 2.0)), soldier_sub_weapon_slot=lst(lst(0.0, 'weapon', 0.0)),
             soldier_color=lst(1.0), game_object_talk_setting='player', human_climb_settings=lst(1.0, 2.0, 3.0),
             human_frame_skip_enable=0.0, human_ragdoll_quality=1.0, own_key='kept')


def template(talk: str, colour: float) -> bytes:
    return doc(xgs_scene_object_class='AssultSoldier', animation_model='app:/object/ranger.mdb', ragdoll='ranger',
               soldier_load_weapon=lst('app:/weapon/aWeapon003.sgo'), soldier_weapon_slot=lst(lst(0.0, 1.0)),
               soldier_sub_weapon_slot=0.0, soldier_color=lst(colour), game_object_talk_setting=talk,
               human_climb_settings=lst(1.0), human_frame_skip_enable=1.0, human_ragdoll_quality=0.0)


member, leader_t = template('npc', 7.0), template('npc_leader', 9.0)
for leader in (False, True):
    out = dsgo.to_py(dsgo.parse(ar.npc_sgo(raider, leader_t if leader else member, member, leader)).root)
    check(out['xgs_scene_object_class'] == 'Engineer' and out['animation_model'] == 'app:/object/raider.mdb' and
          out['ragdoll'] == 'raider' and out['own_key'] == 'kept', 'the Air Raider keeps its class, body and own keys')
    check(out['soldier_load_weapon'] == [ar.WEAPON, ar.BEACON], 'it loads the Limpet Detector and the stock gunship marker')
    check(out['soldier_weapon_slot'] == [[0, 1]] and out['soldier_sub_weapon_slot'] == 0, 'one weapon set, no backpack')
    check(out['game_object_talk_setting'] == ('npc_leader' if leader else 'npc') and out['soldier_color'] == [7],
          'the template\'s voice, the member\'s colours for both')
    check(out['human_frame_skip_enable'] == 1 and out['human_ragdoll_quality'] == 0 and out['human_climb_settings'] == [1],
          'the AI\'s frame skip, ragdoll and climb')
try:
    ar.npc_sgo(template('npc', 1.0), member, member, False)
    check(False, 'a player body of another class is refused')
except ValueError:
    check(True, 'a player body of another class is refused')
two_doc = dsgo.parse(member)
two_doc.root.set('soldier_load_weapon', lst('app:/weapon/a.sgo', 'app:/weapon/b.sgo'))
two = dsgo.write(two_doc)
try:
    ar.npc_sgo(raider, two, member, False)
    check(False, 'a template loading two weapons is refused')
except ValueError:
    check(True, 'a template loading two weapons is refused')

# ai_delta: the keys that differ, missing ones counted
check(ar.ai_delta(dsgo.parse(doc(a=1.0, b='x')).root, dsgo.parse(doc(a=1.0, b='y', c=2.0)).root) == {'b', 'c'},
      'ai_delta: changed and added keys')

# weapon_problems: a weapon the AI cannot set off is refused
check(ar.weapon_problems(doc(SecondaryFire_Type=0.0, AmmoClass='BombBullet02')) == [], 'proximity Limpet: fine')
check(len(ar.weapon_problems(doc(SecondaryFire_Type=1.0, AmmoClass='BombBullet02'))) == 1, 'detonator Limpet: refused')
check(len(ar.weapon_problems(doc(SecondaryFire_Type=0.0))) == 1, 'no AmmoClass: refused')

# ledger lifecycle in a scratch game dir: write, refresh, release
with tempfile.TemporaryDirectory(prefix='edf6vc-ar-') as game:
    files = {rel: f'fake {rel}'.encode() for rel in ar.ASSETS}
    written = ar.install(game, files)
    check(len(written) == len(files) and all(os.path.isfile(p) for p in written), 'install writes every file')
    check(ar.install(game, files) == [], 'unchanged: nothing rewritten')
    deleted, kept = ar.remove(game)
    check(len(deleted) == len(files) and not kept and not any(os.path.exists(p) for p in written), 'remove releases all')

# with the game: the bodies built from Root.cpk (CI has no game)
game_root = gamedir.find()
if game_root is None:
    print('air_raider_npc: no game here, Root.cpk part skipped')
else:
    built = ar.build(game_root)
    check(set(built) == set(ar.ASSETS), 'build: both bodies')
    for rel, data in built.items():
        root = dsgo.to_py(dsgo.parse(data).root)
        check(root['xgs_scene_object_class'] == ar.RAIDER_FACTORY, f'{rel}: an Engineer')
        check(root['soldier_load_weapon'] == [ar.WEAPON, ar.BEACON] and root['soldier_weapon_slot'][0][0] == [0, 1],
              f'{rel}: the Limpet and gunship marker are both selectable in the hand set')
        check(root['human_frame_skip_enable'] == 1, f'{rel}: the AI\'s frame skip')
print(f'air_raider_npc: {checks} checks passed')
