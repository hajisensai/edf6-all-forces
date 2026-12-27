"""The out-of-game loadouts' editor and generator (tools/support_loadout.py) against the plugin (src/support_loadout.h,
src/support_soldier.cpp kBodies, src/support_spawn.h, src/support_variants.cpp, src/jet_internal.h): the same kinds,
templates, stores, round counts, bodies, keys, variants, file names and hash, the same verdict on the same values, the
editor writing only values the plugin accepts, the pending list. With the game installed, the generated files from its
own files (read only; nothing is written to the game): a coloured soldier differs from its stock template only in
soldier_color, a loaded vehicle from its base only in its weapon list, holders and preloads."""
from __future__ import annotations

import os
import re
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
import support_config as sc  # noqa: E402
import support_loadout as sl  # noqa: E402
import fixed_wing  # noqa: E402
import sgo  # noqa: E402

checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


def read(rel: str) -> str:
    with open(os.path.join(ROOT, rel), encoding='utf-8') as f:
        return f.read()


def refused_with(error: type, fn, *args) -> bool:
    try:
        fn(*args)
    except error:
        return True
    return False


def refused(fn, *args) -> bool:
    try:
        fn(*args)
    except sl.Invalid:
        return True
    return False


def check_fixed_wings() -> None:
    class InstalledJet:
        def __init__(self, name: str, data: bytes):
            self.name, self.data = name, data

        def read(self, folder: str, file: str) -> bytes:
            assert (folder, file) == ('OBJECT', self.name)
            return self.data

    check(fixed_wing.FACTORY == 'EDF6VC_FixedWing' and
          fixed_wing.LOADOUTS == {'PFIGHTER': 7201., 'PSTRIKE': 7202.}, 'dedicated fixed-wing factories and marks')
    native = read('src/aircraft_class.h')
    registered = re.findall(r'\b(?:kName|kVehicleClass)\s*\[\s*\]\s*=\s*L?"([^"]+)"', native)
    check(registered == [fixed_wing.FACTORY] * 2, 'SGO, native scene factory and vehicle class names match')
    check({float(m) for m in re.findall(r'\bmark\s*==\s*(\d+(?:\.\d*)?)f?', native)} == set(fixed_wing.MARKS.values()),
          'native dedicated player marks match both generator recipes')
    for body, mark in (('PFIGHTER', 7201.), ('PSTRIKE', 7202.), ('FIGHTER', 7002.)):
        base = sl.BODIES[body][0]
        guns = [[name, [.01, .02]] for name in (*sl.GUN_FILES, 'app:/weapon/extra.sgo', sl.FUEL)]
        setup = [[1.], [mark], [1.], guns]
        aircraft = {'xgs_scene_object_class': fixed_wing.LEGACY, 'vehicle_setup': setup, 'mission_setup': setup,
                    'vehicle_weapon_setting': [['gun_l', 0], ['gun_r', 0], ['rack', 0], ['tank', -1]],
                    'vehicle_riding_position': [['door', 'seat', 'seat', '505_TANK_DRIVER', 15]],
                    'animation_model': [['app:/object/test.mrab', 'test.mdb'], 'app:/object/test.cas']}
        load = sl.Loadout(body)
        source = sgo.write(258, aircraft)
        made = sl.jet_sgo(None, InstalledJet(base, source), load)
        sl.check_vehicle(made, source, load)
        result = sgo.load(data=made)
        want = fixed_wing.FACTORY if body in fixed_wing.LOADOUTS else fixed_wing.LEGACY
        check(result['xgs_scene_object_class'] == want and
              result['mission_setup'][1][0] == result['vehicle_setup'][1][0] == mark, f'{body}: correct factory and mark')
        check(sl.jet_sgo(None, InstalledJet(base, made), load) == made, f'{body}: stable when the source is already current')
        if body in fixed_wing.LOADOUTS:
            current = sgo.write(258, dict(aircraft, xgs_scene_object_class=fixed_wing.FACTORY))
            for spec in ('AAM_M:4,AAM_S:2', 'AGM:6,RKT:38,MK82:6,AAM_S:2'):
                armed = sl.parse_vehicle(spec, body)
                rebuilt = sl.jet_sgo(None, InstalledJet(base, source), armed)
                sl.check_vehicle(rebuilt, source, armed)
                check(rebuilt == sl.jet_sgo(None, InstalledJet(base, current), armed),
                      f'{body} {spec}: legacy and current source produce identical network variants')
            for field in ('mission_setup', 'vehicle_setup'):
                wrong = dict(aircraft, **{field: [setup[0], [7002.], *setup[2:]]})
                check(refused_with(ValueError, sl.jet_sgo, None, InstalledJet(base, sgo.write(258, wrong)), load),
                      f'{body}: refuse a mismatched {field} mark')
            bad = dict(aircraft, xgs_scene_object_class='Vehicle505_Tank')
            check(refused_with(ValueError, sl.jet_sgo, None, InstalledJet(base, sgo.write(258, bad)), load),
                  f'{body}: refuse another class')


check_fixed_wings()
header = read('src/support_loadout.h')
kinds = re.findall(r'\{SupportWeapon::(\w+),L"(\w+)",(?:N_\()?L"([^"]+)"\)?\}', header)
check([(n, label) for _, n, label in kinds] == [(n, label) for n, label, _ in sl.KINDS], 'kind names and labels equal the plugin\'s')
check([n for _, n, _ in kinds][:5] == [n for n, _ in sc.WEAPONS], 'the Rangers\' kind names are the ini weapons\'')
bodies = re.findall(r'L"app:/object/(\w+)\.sgo",L"app:/object/(\w+)\.sgo"', read('src/support_soldier.cpp'))
check([(t, t + '_LEADER') for _, _, t in sl.KINDS] == bodies, 'each kind\'s template (and its _LEADER) is the plugin\'s')
# The X-Morph infantry (the last kind): a Ranger's class, no looks (no stock template to recolour, no change-colour material).
call_header = read('src/support_call.h')
lookless = re.search(r'SupportKindHasLooks\(SupportWeapon k\) noexcept \{\s*return k!=SupportWeapon::(\w+) && !SupportKindIsZw\(k\) && '
                     r'!SupportKindIsAirRaider\(k\);\s*\}', call_header)
zw = re.search(r'SupportKindIsZw\(SupportWeapon w\) noexcept \{ return w==SupportWeapon::(\w+) \|\| w==SupportWeapon::(\w+); \}', call_header)
raider = re.search(r'SupportKindIsAirRaider\(SupportWeapon w\) noexcept \{ return w==SupportWeapon::(\w+); \}', call_header)
check(lookless is not None and zw is not None and raider is not None and
      (lookless.group(1).lower(), zw.group(1).lower(), zw.group(2).lower(), raider.group(1).lower()) == sl.LOOKLESS,
      'the kinds without looks equal the plugin\'s')
check(sl.KIND_NAMES[-4] == 'xminfantry' and sl.KIND_CLASS['xminfantry'] == 0 and not sl.has_looks('xminfantry') and sl.has_looks('rifle'),
      'xminfantry: a Ranger\'s class, no looks')
check(sl.KIND_NAMES[-3:-1] == ('zwvehicler', 'zwruneblade') and all(sl.KIND_CLASS[k] == 3 and not sl.has_looks(k) for k in sl.KIND_NAMES[-3:-1]),
      'the new classes: class 3, no looks')
check(refused(sl.parse_preset, 'zwvehicler@1E3A8A', 12) and refused(sl.parse_preset, 'zwruneblade+aHandGrenade01', 12),
      'a colour or a backpack on a new class is refused')
check(sl.KIND_NAMES[-1] == 'airraider' and sl.KIND_CLASS['airraider'] == 4 and not sl.has_looks('airraider') and
      re.search(r'SupportKindIsAirRaider\(w\) \? 4 :', call_header) is not None, 'the Air Raider: last, class 4 as the plugin, no looks')
check([s[0] for s in sl.parse_preset('airraider*2,rifle', 12)] == ['airraider'] * 2 + ['rifle'] and
      refused(sl.parse_preset, 'airraider@1E3A8A', 12) and refused(sl.parse_preset, 'airraider+aHandGrenade01', 12),
      'an Air Raider preset parses; a colour or a backpack on it is refused')
check(re.search(r'w==SupportWeapon::xmInfantry \? 0 :', call_header) is not None, 'the plugin gives it the Ranger class too')
check([s[0] for s in sl.parse_preset('xminfantry*4,rifle', 12)] == ['xminfantry'] * 4 + ['rifle'], 'xminfantry parses')
check(refused(sl.parse_preset, 'xminfantry@1E3A8A', 12) and refused(sl.parse_preset, 'xminfantry+aHandGrenade01', 12) and
      refused(sl.parse_preset, 'xminfantry@X', 12), 'a colour or a backpack on xminfantry is refused')
check(sl.decode_name('EDF6VC_NPC_XMINFANTRY_1E3A8A_X.SGO') is None, 'no variant file is decoded for xminfantry')
check(refused(sl.soldier_file, None, 'xminfantry', False, (0x1E3A8A, -1)), 'no variant SGO is generated for xminfantry (no template is read)')
# What an unset SupportVehicle_<KEY> means: the same table (support_loadout.h kVehicleDefaults), valid on its body, and a
# file of its own wanted exactly where the body's own file does not carry it.
cpp_defaults = {b.upper(): (v, base == 'true')
                for b, v, base in re.findall(r'\{VehicleBody::(\w+),L"([^"]+)",(true|false)\}', header)}
check(cpp_defaults == sl.DEFAULTS and set(sl.DEFAULTS) >= {sl.VEHICLE_KEYS[k] for k in sl.ACTIVE_VEHICLE_KEYS},
      'every configurable body has a default, the plugin\'s and the tool\'s the same')
DEFAULT_FILES = sl.wanted_files('')
check(sorted(DEFAULT_FILES) == sorted({sl.vehicle_file(sl.default_vehicle(sl.VEHICLE_KEYS[k])) for k in sl.ACTIVE_VEHICLE_KEYS
                                       if not sl.DEFAULTS[sl.VEHICLE_KEYS[k]][1]}),
      'an empty ini wants the defaults\' files the bodies do not carry themselves')
check(sl.vehicles('[VehicleCrew]\r\nSupportVehicle_FIGHTER=GUNS\r\n')['FIGHTER'] == sl.Loadout('FIGHTER'),
      'emptied by the player (GUNS): kept empty, not the default')


def wanted(text: str, pending: list[str] = ()) -> list[str]:
    """wanted_files without the defaults' files every ini wants."""
    return [f for f in sl.wanted_files(text, pending) if f not in DEFAULT_FILES]


check(wanted('[VehicleCrew]\r\nSupportPreset_SQUAD=xminfantry*4\r\n') == [], 'a preset of xminfantry wants no generated file')
stores = re.findall(r'\{(\d+),L"(\w+)",(?:N_\()?L"([^"]+)"\)?,LoadRole::(\w+),(true|false),(true|false)\}', header)
check([(int(c), n, label, role, j == 'true', t == 'true') for c, n, label, role, j, t in stores] == list(sl.LOAD_STORES),
      'pylon stores equal the plugin\'s')
check(re.search(r'kRoundCounts\[16\]=\{([^}]*)\}', header).group(1).split(',') == [str(n) for n in sl.ROUND_COUNTS],
      'round counts equal')
rows = re.findall(r'\{VehicleBody::\w+,L"(\w+)",L"([\w.]+)",(\d+),(true|false),([^}]*)\}', header)
check({n: (b, int(m), t == 'true') for n, b, m, t, _ in rows} == sl.BODIES, 'vehicle bodies equal')
# The weight a jet may carry (2026-10-25, "合理的改，不是完全随心所欲"): the plugin's, the editor's and the flight model's
# numbers are the same ones. A pylon weighs what its holder weighs the vehicle at take-off, its rounds and the pylons they
# hang on (2026-11-29, the user: 「算挂架，和载具统一」): the plugin's LoadoutMassKg is store_burden.h HolderLoad over its
# src/stores.inc StoreSpec (no mass column of its own any more), the editor's mass_kg vcobjects Store.load_kg over the
# same STORES. A body's budget: kPayloadSharePercent of its NPC jet's clean mass (vcobjects JET_MASSES).
import vcobjects as vc  # noqa: E402
check('kg+=burden::HolderLoad(*s,rounds,rounds).kg;' in header and 'massKg' not in header,
      'the plugin weighs a pylon with the flight model\'s HolderLoad, no table of its own')
stores_inc = read('src/stores.inc')
burden_h = read('src/store_burden.h')
check('return Load{spec.mass*n+spec.pylonMass*p,spec.drag*n+spec.pylonDrag*p};' in burden_h and
      'const int pylons=Pylons(rounds>left ? rounds : left,spec.perPylon);' in burden_h and
      'return (rounds+per-1)/per;' in burden_h, 'store_burden.h HolderLoad: rounds x mass + ceil(rounds / perPylon) x pylonMass')
for _, n, _, _, _, _ in stores:
    row = re.search(r'\{L"EDF6VC_' + n + r'_","[^"]*",StoreRole::\w+,([\d.]+)f,[\d.]+f,.*,([\d.]+)f,[\d.]+f,(\d+)u\},\n', stores_inc)
    check(row is not None, f'{n}: its StoreSpec in src/stores.inc')
    mass, pylon_mass, per = float(row.group(1)), float(row.group(2)), int(row.group(3))
    s = vc.STORES[n]
    check((s.mass, s.pylon_mass, s.per_pylon) == (mass, pylon_mass, per), f'{n}: stores.inc is vcobjects STORES')
    for r in sl.ROUND_COUNTS:
        plugin = int(mass * r + pylon_mass * (-(-r // per) if per else 0) + 0.5)
        check(sl.mass_kg(sl.Loadout('FIGHTER', False, [(n, r)])) == plugin, f'{n} x{r}: the editor weighs it as the plugin ({plugin} kg)')
check(all(vc.STORES[n].load_kg(40) == 0 for n in ('AP', 'HE', 'GLM')), 'the tank\'s rounds weigh nothing (nor any rack)')
check(sl.mass_kg(sl.Loadout('FIGHTER', False, [('RKT', 20)])) == 20 * 32 + 2 * 40, '20 Hydra 70: two pods of 19')
share = int(re.search(r'kPayloadSharePercent=(\d+);', header).group(1))
check(share == sl.PAYLOAD_SHARE_PERCENT, 'payload share equal')
budget = {}
for n, _, _, _, expr in rows:
    m = re.fullmatch(r'(\d+)\*kPayloadSharePercent/100', expr.strip())
    budget[n] = int(m.group(1)) * share // 100 if m else int(expr)
check(budget == sl.PAYLOAD_KG, f'payload budgets: the plugin\'s {budget} == the editor\'s {sl.PAYLOAD_KG}')
for body in ('STRIKE', 'FIGHTER', 'INTERCEPTOR', 'MULTIROLE'):
    jet = vc.JETS[f'edf6tr_jet_{body.lower()}_mission']
    check(sl.PAYLOAD_KG[body] == int(vc.JET_MASSES[jet.mark]) * share // 100, f'{body}: its budget is {share} % of its clean mass')
    # Its stock arms (the loadout it always came with) fit.
    pylons = []
    for w in jet.weapons:
        m = re.fullmatch(r'app:/weapon/edf6vc_([a-z_]+?)_(\d+)\.sgo', w)
        if m and m.group(1).upper() in sl.STORE_CODE:
            pylons.append((m.group(1).upper(), int(m.group(2))))
    check(pylons and sl.within_payload(sl.Loadout(body, False, pylons)), f'{body}: its stock arms {pylons} fit its budget')
for body, jet_name in (('PFIGHTER', 'edf6tr_pjet_fighter_mission'), ('PSTRIKE', 'edf6tr_pjet_strike_mission'),
                       ('RFIGHTER', 'edf6tr_jet_fighter_mission'), ('RINTERCEPTOR', 'edf6tr_jet_interceptor_mission'),
                       ('RMULTIROLE', 'edf6tr_jet_multirole_mission')):
    jet = vc.JETS[jet_name]
    check(sl.PAYLOAD_KG[body] == int(vc.JET_MASSES[jet.mark]) * share // 100, f"{body}: a player's own jet weighed as its kind")
check(sl.PAYLOAD_KG['TANK'] == 0, 'the tank is not weighed')
check(refused(sl.parse_vehicle, 'AAM_L:40,AAM_L:40,AAM_L:40,AAM_L:40,AAM_L:40', 'INTERCEPTOR') and
      refused(sl.parse_vehicle, 'MK82:40', 'STRIKE') and refused(sl.parse_vehicle, 'MK82:25,MK82:12', 'STRIKE') and
      sl.parse_vehicle('MK82:25,MK82:5', 'STRIKE') is not None and
      sl.parse_vehicle('MK82:6,MK82:6,MK82:4', 'FIGHTER') is not None,
      'over the weight refused, all bombs within it kept (the user\'s own examples)')
over = sl.Loadout('INTERCEPTOR', False, [('AAM_L', 40)])
check(sl.of_variant(sl.variant(over), 'INTERCEPTOR') is None and sl.decode_name(sl.vehicle_file(over)) is None,
      'a peer\'s / a host list\'s over-weight loadout is no loadout: never generated')
check(dict(re.findall(r'\{L"(\w+)",VehicleBody::(\w+)\}', header)) == {k: b.lower() for k, b in sl.VEHICLE_KEYS.items()},
      'vehicle keys equal')
check(set(sl.VEHICLE_KEYS) - set(sl.PLAYER_VEHICLE_KEYS) <= set(sc.UNIT_KEYS) and not set(sl.PLAYER_VEHICLE_KEYS) & set(sc.UNIT_KEYS),
      "support vehicle keys are catalog keys, a player's own summons are not")
players = re.findall(r'\{L"(OWN_\w+)",VehicleBody::(\w+),L"([\w.]+)"\}', header)
check([k for k, _, _ in players] == list(sl.PLAYER_VEHICLE_KEYS) and
      all(sl.VEHICLE_KEYS[k].lower() == b and sl.BODIES[sl.VEHICLE_KEYS[k]][0] == twin for k, b, twin in players),
      "kPlayerVehicles == PLAYER_VEHICLE_KEYS: each key's body built on the twin its request makes")
calls_src = read('tools/calls.py')
check(all(f"vehicle='{twin[:-4]}'" in calls_src for _, b, twin in players if b not in ('mech', 'ground', 'crawler')),
      'every jet twin is a vehicle request of tools/calls.py (the mech: the stock requests, pylib/mech_parts.py)')
check(f'L"{sl.BODIES["TANK"][0]}"' in header and f'L"app:/Object/{sl.BODIES["TANK"][0]}"' in read('src/support_spawn.h'),
      'the loaded tank is made from the support tank')
check(all(f'L"{base}"' in read('src/jet_internal.h') for name, (base, _, tank) in sl.BODIES.items() if not tank and name not in ('PFIGHTER', 'PSTRIKE', 'RFIGHTER', 'RINTERCEPTOR', 'RMULTIROLE', 'MECH', 'GROUND', 'CRAWLER')),
      'a loaded jet is made from the plugin\'s jet of that body')
check('kVariantApplied=1ull<<63,kVariantVehicle=1ull<<62' in header and sl.APPLIED == 1 << 63 and sl.VEHICLE == 1 << 62, 'variant bits')
check(f'L"Plugins\\\\{sl.PENDING}"' in read('src/support_variants.cpp'), 'the pending list is the one the plugin writes')
check('L"SupportPreset_%ls"' in read('src/support_config.cpp') and 'L"SupportVehicle_%ls"' in read('src/support_config.cpp'),
      'the plugin reads both keys')
prefer = re.search(r'constexpr Prefer LoadoutPrefer\(.*?\n}', read('src/jet_internal.h'), re.S).group(0)
check(prefer in read('tests/support_loadout_test.cpp'), 'the jets\' load preference tested is the plugin\'s own text')
spawn = read('src/support_spawn.h')
rows_seats = dict(re.findall(r'L"app:/Object/(\w+)\.SGO",(\d+)', spawn))
check(sl.SEATS['TRANSPORT_CREWED'] == int(rows_seats['V507_RESCUETANK_AI']) - 1 and
      sl.SEATS['TRUCK_CREWED'] == int(rows_seats['V512_KEITRUCK_BGP']) - 1, 'the crewed vehicles\' passenger seats')

# The same values, the same verdict (tests/support_loadout_test.cpp has the C++ side of each).
p = sl.parse_preset('rifle@1E3A8A*2, rocket ，sniper@x:ffffff', 4)
check(p == [('rifle', (0x1E3A8A, -1), '', None)] * 2 + [('rocket', (-1, -1), '', None), ('sniper', (-1, 0xFFFFFF), '', None)],
      'a preset parses as in the plugin')
for bad, seats in (('rifle*5', 4), ('rifle@12345', 12), ('rifle@GGGGGG', 12), ('rifle@123456:', 12), ('rifle*0', 12),
                   ('bogus', 12), ('rifle*13', 12), ('@123456', 12)):
    check(refused(sl.parse_preset, bad, seats), f'preset {bad!r} refused as in the plugin')
check(sl.parse_vehicle('HE,AP:25', 'TANK') == sl.Loadout('TANK', False, [('AP', 25)]), 'tank: HE gun, 25 AP rounds beside it')
check(sl.parse_vehicle('ap , AP:20 , GLM:4', 'TANK') == sl.Loadout('TANK', True, [('AP', 20), ('GLM', 4)]), 'tank: AP gun')
check(sl.parse_vehicle('MK82:6,MK82:6,MK82:4', 'FIGHTER').pylons == [('MK82', 6), ('MK82', 6), ('MK82', 4)], 'jet: all bombs')
check(sl.parse_vehicle('GUNS', 'MULTIROLE') == sl.Loadout('MULTIROLE'), 'jet: the guns alone')
check(sl.parse_vehicle('', 'STRIKE') is None, 'empty: stock')
for bad, body in (('AP:20', 'TANK'), ('HE,MK82:6', 'TANK'), ('AP:20', 'FIGHTER'), ('MK82:7', 'FIGHTER'), ('MK82', 'FIGHTER'),
                  ('GUNS,MK82:6', 'STRIKE'), ('HE,AP:20,AP:20,AP:20,AP:20,AP:20', 'TANK'),
                  ('MK82:2,MK82:2,MK82:2,MK82:2,MK82:2,MK82:2', 'STRIKE'), ('HE', 'SQUAD')):
    check(refused(sl.parse_vehicle, bad, body), f'loadout {bad!r} on {body} refused as in the plugin')
tank = sl.parse_vehicle('HE,AP:25', 'TANK')
check(sl.vehicle_file(tank) == 'EDF6VC_LO_TANK_4000000000000C81.SGO', 'the tank\'s file name as the plugin\'s')
check(sl.vehicle_file(sl.parse_vehicle('MK82:6,MK82:6', 'FIGHTER')) == 'EDF6VC_LO_FIGHTER_4000000000056562.SGO', 'a jet\'s')
check(sl.of_variant(sl.variant(tank) | sl.APPLIED, 'TANK') == tank and sl.of_variant(sl.variant(tank), 'FIGHTER') is None,
      'a variant decodes back for its body only')
check(sl.look_file('rifle', True, (0x1E3A8A, -1)) == 'EDF6VC_NPC_RIFLE_L_1E3A8A_X.SGO', 'a look file name as the plugin\'s')
check(sl.variant_hash('EDF6VC_NPC_RIFLE_L_1E3A8A_X.SGO') == 0x69A64712A798737F and '0x69A64712A798737Full' in
      read('tests/support_loadout_test.cpp'), 'the filter\'s hash is the plugin\'s')
check(sl.decode_name('edf6vc_lo_tank_4000000000000c81.sgo') == ('lo', tank) and
      sl.decode_name('EDF6VC_NPC_LANCE_L_1E3A8A_X.SGO') == ('npc', 'lance', True, (0x1E3A8A, -1), ''), 'names decode back')
for bad in ('EDF6VC_NPC_RIFLE_X_X.SGO', 'EDF6VC_LO_TANK_C000000000000C81.SGO', 'EDF6VC_LO_TANK_4000000000000C8F.SGO',
            'EDF6VC_LO_HELI_4000000000000000.SGO', 'EDF6VC_NPC_GATLING_FFFFFF_X.SGO', 'readme.txt',
            'EDF6VC_NPC_CANNON_X_X_AHANDGRENADE01.SGO', 'EDF6VC_NPC_LANCE_X_X_AHANDGRENADE01.SGO',
            'EDF6VC_NPC_RIFLE_X_X_AWEAPON261.SGO', 'EDF6VC_NPC_RIFLE_X_X_.SGO'):
    check(sl.decode_name(bad) is None, f'{bad} makes no file')

# Backpack weapons (src/npc_pack_table.h; docs/re/npc-backpack-re.md): the same table, grammar, names and verdicts.
pack_table = read('src/npc_pack_table.h')
rows = re.findall(r'\{(\d+),L"(\w+)",(\d),PackUse::(\w+),(\d+),([\d.]+)f,([\d.]+)f,L"([^"]+)"\}', pack_table)
check([(int(c), n, int(k), u, int(cat), float(lift), float(area), label) for c, n, k, u, cat, lift, area, label in rows] ==
      list(sl.PACKS) and len(sl.PACKS) == 74, 'the backpack weapons equal the plugin\'s table')
check('#include "npc_pack_table.h"' in header and 'look.pack=pack->code;' in header, 'the plugin\'s preset reads the same table')
pp = sl.parse_preset('rifle+ahandgrenade01*2, lance@1E3A8A+pWeapon216 ,cannon', 4)
check(pp == [('rifle', (-1, -1), 'aHandGrenade01', None)] * 2 + [('lance', (0x1E3A8A, -1), 'pWeapon216', None),
             ('cannon', (-1, -1), '', None)],
      'a preset with backpack weapons parses as in the plugin (tools/npc_backpack_check.cpp Grammar)')
check(sl.format_preset(pp) == 'rifle+aHandGrenade01*2,lance@1E3A8A+pWeapon216,cannon', 'its shortest spelling')
for bad in ('cannon+aHandGrenade01', 'rifle+pWeapon216', 'lance+aHandGrenade01', 'rifle+bogus', 'rifle+', 'rifle+aWeapon261',
            'rifle@GGGGGG+aHandGrenade01'):
    check(refused(sl.parse_preset, bad, 4), f'preset {bad!r} refused as in the plugin')
check(all(f"L\"{bad}\"" in read('tools/npc_backpack_check.cpp') for bad in ('cannon+aHandGrenade01', 'rifle+aWeapon261')),
      'the C++ check refuses the same values')
check(sl.look_file('rifle', True, (-1, -1), 'aHandGrenade01') == 'EDF6VC_NPC_RIFLE_L_X_X_AHANDGRENADE01.SGO' and
      'L"EDF6VC_NPC_RIFLE_L_X_X_AHANDGRENADE01.SGO"' in read('tools/npc_backpack_check.cpp'), 'a pack\'s file name as the plugin\'s')
check(sl.decode_name('edf6vc_npc_thunderbow_l_1e3a8a_x_pweapon216.sgo') == ('npc', 'thunderbow', True, (0x1E3A8A, -1), 'pWeapon216'),
      'a pack\'s name decodes back')
check(wanted('[VehicleCrew]\r\nSupportPreset_SQUAD=rifle+aHandGrenade01*4,lance+pWeapon216\r\n') ==
      ['EDF6VC_NPC_RIFLE_L_X_X_AHANDGRENADE01.SGO', 'EDF6VC_NPC_RIFLE_X_X_AHANDGRENADE01.SGO', 'EDF6VC_NPC_LANCE_L_X_X_PWEAPON216.SGO'],
      'a pack alone wants its file (a leader every four)')
# A Fencer's two hands (#R:L, 2026-11-21; docs/plans/feature-npc-weapon-tier.md 2.5): the same rows, grammar and verdicts as the
# plugin (tests/support_loadout_test.cpp FencerHands), and no file for them (they are weapon words, not a look).
inc_hands = sorted(int(r) for r in re.findall(r'^\s*\{(\d+),L"\w+"\},', read('src/npc_tiers.inc').split('kFencerHands')[1], re.M))
check(len(inc_hands) == 216 and [r for r in range(2000) if sl.fencer_hand(r)] == inc_hands,
      'the preset\'s Fencer hand rows are the plugin\'s kFencerHands')
fh = sl.parse_preset('pilebanker#715:773*2, cannon@1E3A8A# 803 : 690 ,cannon', 4)
check(fh == [('pilebanker', (-1, -1), '', (715, 773))] * 2 + [('cannon', (0x1E3A8A, -1), '', (803, 690)),
                                                               ('cannon', (-1, -1), '', None)], 'a preset with hands parses as in the plugin')
check(sl.format_preset(fh) == 'pilebanker#715:773*2,cannon@1E3A8A#803:690,cannon', 'its shortest spelling keeps the hands')
for bad in ('rifle#715:773', 'lance#715:773', 'pilebanker#715', 'pilebanker#715:', 'pilebanker#:773', 'pilebanker#715:26',
            'pilebanker#26:773', 'pilebanker#x:773', 'pilebanker#７１５:７７３', 'pilebanker#715:7²',
            'pilebanker#¹:773', 'pilebanker#715:773*²', 'pilebanker#715:773*２',
            'pilebanker#715:773@FFFFFF', 'xminfantry#715:773', 'pilebanker#715:773+aHandGrenade01'):
    check(refused(sl.parse_preset, bad, 4), f'preset {bad!r} refused as in the plugin')
check(wanted('[VehicleCrew]\r\nSupportPreset_SQUAD=pilebanker#715:773*4\r\n') == [], 'hands alone want no file')
check(wanted('[VehicleCrew]\r\nSupportPreset_SQUAD=cannon@1E3A8A#715:773\r\n') == ['EDF6VC_NPC_CANNON_L_1E3A8A_X.SGO'],
      'coloured hands want the colour\'s file alone')
packed_ini = '[VehicleCrew]\r\nSupportPreset_SQUAD=rifle@1E3A8A+aHandGrenade01*4\r\n'
packed_names = ['EDF6VC_NPC_RIFLE_L_1E3A8A_X_AHANDGRENADE01.SGO', 'EDF6VC_NPC_RIFLE_L_1E3A8A_X.SGO',
                'EDF6VC_NPC_RIFLE_1E3A8A_X_AHANDGRENADE01.SGO', 'EDF6VC_NPC_RIFLE_1E3A8A_X.SGO']
check(wanted(packed_ini) == packed_names, 'a coloured pack also generates its old-peer colour resources')
with tempfile.TemporaryDirectory() as root:
    made = {'OBJECT/' + n: b'test resource' for n in packed_names}
    made.update({rel: b'test resource' for n in DEFAULT_FILES for rel in ['OBJECT/' + n, *sl.menu_files(n)]})
    sl.install_new(root, made)
    os.makedirs(os.path.dirname(sl.pending_path(root)), exist_ok=True)
    with open(sl.pending_path(root), 'w', encoding='utf-8') as f:
        f.write('\n'.join(packed_names))
    sl.clear_pending(root, made)
    check(not sl.read_pending(root) and not sl.stale(root, packed_ini) and not sl.missing_names(root, packed_ini),
          'after pending is cleared, configuration still retains every complete and compatible resource')
check('NpcBackpack=1' in read('EDF6VehicleCrew.ini') and '+背包武器' in read('EDF6VehicleCrew.ini'),
      'the shipped ini documents the backpack weapons')

# The editor: menu 7 -> l. Soldiers, then a vehicle's pylons (载具 → 挂点 → 武器); only values the plugin accepts.
ini = '[VehicleCrew]\r\nEnabled=1\r\n'
answers = iter(['l', '6', 'lance@1E3A8A*4,cannon*4', '1', 'rifle*13',
                'v1', 'd', 'd', 'a', '1', '25', '', 'v4', 'd', 'd', 'a', '6', '6', 'a', '6', '6', '2', '4', '2', '', '', ''])
out = sc.edit(ini, lambda _prompt: next(answers))
check(sl.get(out, 'SupportPreset_PLATOON_HELI') == 'lance@1E3A8A*4,cannon*4' and sl.get(out, 'SupportPreset_SQUAD') == '',
      'a preset written, a refused one not')
check(sl.get(out, 'SupportVehicle_TANK_CREWED') == 'HE,AP:25', 'tank: an AP pylon of 25 beside the HE gun')
check(sl.get(out, 'SupportVehicle_FIGHTER') == 'MK82:6,AGM:2', 'fighter: pylon 1 a bomb load, pylon 2 changed to Mavericks')
check(out.endswith('\r\n') and '\n' not in out.replace('\r\n', ''), 'CRLF kept')
cleared = sl.edit(out, lambda _p, a=iter(['v1', 's', '']): next(a))
check(sl.get(cleared, 'SupportVehicle_TANK_CREWED') == '' and
      sl.vehicles(cleared)['TANK_CREWED'] == sl.default_vehicle('TANK'), 's restores the default')
untouched = sl.edit(out, lambda _p, a=iter(['v3', '', '']): next(a))
check(sl.get(untouched, 'SupportVehicle_STRIKE') == '', 'opening a vehicle and leaving it writes nothing')
check(wanted(out, ['EDF6VC_NPC_RIFLE_X_FFFFFF.SGO', 'junk']) ==
      ['EDF6VC_NPC_LANCE_L_1E3A8A_X.SGO', 'EDF6VC_NPC_LANCE_1E3A8A_X.SGO', 'EDF6VC_LO_TANK_4000000000000C81.SGO',
       sl.vehicle_file(sl.parse_vehicle('MK82:6,AGM:2', 'FIGHTER')), 'EDF6VC_NPC_RIFLE_X_FFFFFF.SGO'],
      'the files wanted: the presets\' looks, the loadouts, the pending list\'s decodable names')
shipped = read('EDF6VehicleCrew.ini')
check(re.search(r'SupportPreset_[A-Z_]+=[a-z]', shipped) and re.search(r'SupportVehicle_[A-Z_]+=[A-Z]', shipped) and
      'SupportTankRounds' not in shipped, 'the shipped ini documents both keys (and no retired one)')

# Crew colours (stage 5; docs/plans/feature-2026-10-12-room-loadout-menu.md): the same keys, grammar, files and editor rows.
menu = read('src/room_menu.h')
crew_specs = re.findall(r'\{(L"[A-Z_]*"|kCrewMissionKey),(?:N_\()?L"[^"]+"\)?,\d+,true\}', menu)
check([s[2:-1] if s.startswith('L"') else sl.MISSION for s in crew_specs] == list(sl.CREW_KEYS),
      'the crews the in-game menu lists are the installer menu 8 ones, in its order')
check('kCrewMissionKey=L"' + sl.MISSION + '"' in header and
      re.search(r'kCrewlessKeys\[\]=\{([^}]*)\}', header).group(1) == ','.join(f'L"{k}"' for k in sl.CREWLESS),
      'the mission key and the crewless keys equal the plugin\'s')
config_cpp = read('src/support_config.cpp')
check('L"SupportCrewColour"' in config_cpp and 'L"SupportCrewColour_MISSION"' in config_cpp and
      'L"SupportCrewColour_%ls"' in config_cpp, 'the plugin reads the default, the mission\'s and every unit\'s crew colour')
check(set(sl.VEHICLE_CREW_KEYS) == set(sc.GROUND_KEYS[2:8]) and set(sl.CREW_KEYS) - {'', sl.MISSION} <= set(sc.UNIT_KEYS) and
      not set(sl.CREWLESS) & set(sl.CREW_KEYS), 'the ground vehicles\' crews; every crew key a catalog key with a crew')
ground_cpp = re.search(r'kGroundCrewKeys\[\]=\{([^}]*)\}', header)
check(ground_cpp is not None and re.findall(r'L"([A-Z_]+)"', ground_cpp.group(1)) == list(sl.VEHICLE_CREW_KEYS),
      'the plugin\'s ground crew keys (support_loadout.h kGroundCrewKeys) are VEHICLE_CREW_KEYS, in order')
ground_fn = re.search(r'inline bool IsGroundCrewKey\(const wchar_t\* key\) noexcept \{(.*?)\n\}', header, re.S)
check(ground_fn is not None and '_wcsicmp(k,key)' in ground_fn.group(1) and '_wcsnicmp' not in ground_fn.group(1) and
      'kGroundCrewPrefixes' not in header, 'IsGroundCrewKey matches whole keys, never a prefix')
check(not {'TANK_AIRDROP', 'TRANSPORT_AIRDROP', 'TRUCK_AIRDROP'} & set(sl.VEHICLE_CREW_KEYS) and
      all(k in sc.UNIT_KEYS for k in ('TANK_AIRDROP', 'TRANSPORT_AIRDROP', 'TRUCK_AIRDROP')),
      'the container deliveries (a transport helicopter\'s pilot) are aircraft crews')
dispatch = read('src/support_dispatch.cpp')
# The ground vehicles' drivers: a support hull's, and underground the drill transport's (support_dispatch.cpp DrillPlan).
check(dispatch.count('PlanCfg().vehicleCrew') == 2 and 'crew[i]=i>0 && composed ? SupportLoadoutResource' in dispatch and
      'driver=SupportSoldierResource(PlanCfg().vehicleCrew,false)' in dispatch,
      'support hulls and drill transport drivers use the requesting member\'s SupportVehicleCrewWeapon')
for value, canonical in (('1E3A8A', '1E3A8A'), ('1e3a8a:ffffff', '1E3A8A:FFFFFF'), ('X', 'X'), ('x:X', 'X'), ('X:FFFFFF', 'X:FFFFFF'),
                         (' 101010 ', '101010'), ('', '')):
    look = sl.parse_crew(value)
    check(sl.format_crew(look) == canonical and sl.parse_crew(sl.format_crew(look)) == look,
          f'crew colour {value!r}: the canonical spelling the in-game menu writes')
check(sl.parse_crew('') is None and sl.parse_crew('X') == (-1, -1), 'empty: the default; X: stock over it')
for bad in ('12345', 'GGGGGG', '1E3A8A:', '1E3A8A,FFFFFF', 'rifle@1E3A8A', '1E3A8A:FFFFFF:000000', '@1E3A8A'):
    check(refused(sl.parse_crew, bad), f'crew colour {bad!r} refused as in the plugin')
check(re.search(r'"12345",L"GGGGGG",L"1E3A8A:",L"1E3A8A,FFFFFF"', read('tests/room_menu_test.cpp')) is not None,
      'the C++ tests refuse the same values')
crew_ini = ('[VehicleCrew]\r\nSupportCrewColour=1E3A8A\r\nSupportCrewColour_TANK_CREWED=X:FFFFFF\r\nSupportCrewColour_HELI=X\r\n'
            'SupportCrewColour_MISSION=FFFFFF\r\nSupportCrewColour_FIGHTER=bogus\r\nSupportCrewColour_SQUAD=123456\r\n'
            'SupportAircraftCrewWeapon=sniper\r\nSupportVehicleCrewWeapon=nonsense\r\n')
check(sl.crew_files(crew_ini) ==
      ['EDF6VC_NPC_RIFLE_FFFFFF_X.SGO', 'EDF6VC_NPC_RIFLE_L_FFFFFF_X.SGO', 'EDF6VC_NPC_SNIPER_1E3A8A_X.SGO',
       'EDF6VC_NPC_RIFLE_X_FFFFFF.SGO', 'EDF6VC_NPC_RIFLE_1E3A8A_X.SGO'],
      'crew files: the mission\'s rifle member and leader, the aircraft crews\' sniper (the default; X stock), the tank\'s own, '
      'the other ground crews\' default (a bad crew weapon: the rifle, as the plugin)')
check(sl.crew_files('[VehicleCrew]\r\nSupportCrewColour_TANK_CREWED=X\r\n') == [] and sl.crew_files('') == [],
      'no colour anywhere: no crew file')
check(all(f in sl.wanted_files(crew_ini) for f in sl.crew_files(crew_ini)) and all(sl.decode_name(f) for f in sl.crew_files(crew_ini)),
      'the crew files are wanted (installer and loadout-generate) and decodable (a peer\'s pending list)')
with tempfile.TemporaryDirectory(prefix='edf6vc-crew-') as root:
    os.makedirs(os.path.join(root, 'Mods', 'OBJECT'))
    open(os.path.join(root, 'Mods', 'OBJECT', 'EDF6VC_NPC_RIFLE_X_FFFFFF.SGO'), 'wb').close()
    missing = sl.missing_names(root, crew_ini)
    check('EDF6VC_NPC_SNIPER_1E3A8A_X.SGO' in missing and 'EDF6VC_NPC_RIFLE_X_FFFFFF.SGO' not in missing,
          'loadout-generate makes the crew files not there yet, never the ones already made')
# The editor: menu 8 c<n> (the same crews as the in-game menu).
answers = iter(['l', 'c7', '1e3a8a:ffffff', 'c13', 'X', 'c14', 'zz', 'c3', '-', ''])
crew_out = sc.edit('[VehicleCrew]\r\nSupportCrewColour_SQUAD_HELI=101010\r\n', lambda _prompt: next(answers, ''))
check(sl.get(crew_out, 'SupportCrewColour_TANK_CREWED') == '1E3A8A:FFFFFF' and sl.get(crew_out, 'SupportCrewColour') == 'X' and
      sl.get(crew_out, 'SupportCrewColour_MISSION') == '' and sl.get(crew_out, 'SupportCrewColour_SQUAD_HELI') == '',
      'c7 the tank crew, c13 the default (X), a bad value not written, - clears the helicopter assault\'s crew')
check('SupportCrewColour' in read('EDF6VehicleCrew.ini'), 'the shipped ini documents the crew colours')

# The pending list (src/support_variants.cpp writes it, this tool clears what it made).
with tempfile.TemporaryDirectory(prefix='edf6vc-pending-') as root:
    os.makedirs(os.path.join(root, 'Mods', 'Plugins'))
    with open(sl.pending_path(root), 'w', encoding='utf-8', newline='') as f:
        f.write('EDF6VC_NPC_RIFLE_X_FFFFFF.SGO\r\nEDF6VC_LO_TANK_4000000000000C81.SGO\r\nnot a file\r\n')
    check(sl.read_pending(root) == ['EDF6VC_NPC_RIFLE_X_FFFFFF.SGO', 'EDF6VC_LO_TANK_4000000000000C81.SGO', 'not a file'], 'read')
    gone = sl.clear_pending(root, {'OBJECT/EDF6VC_NPC_RIFLE_X_FFFFFF.SGO': b''})
    check(gone == ['EDF6VC_NPC_RIFLE_X_FFFFFF.SGO', 'not a file'] and sl.read_pending(root) == ['EDF6VC_LO_TANK_4000000000000C81.SGO'],
          'what was made (and what no file can be made from) leaves the list; the rest stays')
    sl.clear_pending(root, {'OBJECT/EDF6VC_LO_TANK_4000000000000C81.SGO': b''})
    check(not os.path.isfile(sl.pending_path(root)), 'an empty list is removed')

# One file that cannot be made (a pending name for a jet this machine lacks: jet_sgo raises) leaves out that one alone,
# reported by name; the others are made, and install keeps the copy already on disk (the 2026-10-10 review: one failure
# threw away the whole build, every run, and the coloured soldiers of this machine's own presets with it).
bad_name, good_name = 'EDF6VC_NPC_RIFLE_X_FFFFFF.SGO', 'EDF6VC_NPC_RIFLE_X_000000.SGO'
check(sl.decode_name(bad_name) and sl.decode_name(good_name), 'two decodable soldier names')
real_soldier_file = sl.soldier_file


def fake_soldier_file(game, kind, leader, look, carried=''):
    if look == sl.decode_name(bad_name)[3]:
        raise ValueError('its template is not installed here')
    return b'made'


sl.soldier_file = fake_soldier_file
try:
    errors: dict[str, str] = {}
    files = sl.build_named(None, [bad_name, good_name], object(), errors)
    check(files == {'OBJECT/' + good_name: b'made'} and list(errors) == [bad_name] and 'not installed' in errors[bad_name],
          'one file that cannot be made: left out and reported, the other made')
    check(refused_with(ValueError, sl.build_named, None, [bad_name, good_name], object()), 'without errors given: it raises')
finally:
    sl.soldier_file = real_soldier_file
with tempfile.TemporaryDirectory(prefix='edf6vc-keep-') as root:
    for folder in ('OBJECT', 'WEAPON', 'Plugins'):
        os.makedirs(os.path.join(root, 'Mods', folder))
    sl.install(root, {'OBJECT/' + bad_name: b'old', 'OBJECT/' + good_name: b'old'})
    sl.install(root, {'OBJECT/' + good_name: b'made'}, keep=['OBJECT/' + bad_name])
    check(os.path.isfile(os.path.join(root, 'Mods', 'OBJECT', bad_name)), 'a file not made this time is kept on disk')
    sl.install(root, {'OBJECT/' + good_name: b'made'})
    check(not os.path.isfile(os.path.join(root, 'Mods', 'OBJECT', bad_name)), 'one no longer wanted is released')

# With the game: the generated files, from its own files (read only).
try:
    import rootcpk
    game = rootcpk.default()
except Exception as e:   # no game on this machine (CI): the text checks above stand
    print(f'support_loadout_ini_test: no game ({e}); generated files not checked')
    game = None
if game is not None:
    real = rootcpk.DEFAULT_GAME
    # the fighter's base (sl.BODIES: the support fighter in its Dreadnought model, tools/make_dreadnought.py) installed
    jets_installed = os.path.isfile(os.path.join(real, 'Mods', 'OBJECT', sl.BODIES['FIGHTER'][0]))
    text = out if jets_installed else sl.put(out, 'SupportVehicle_FIGHTER', '')
    files = sl.build(real if jets_installed else None, text, game)
    for leader in (True, False):
        made = sgo.load(data=files['OBJECT/' + sl.look_file('lance', leader, (0x1E3A8A, -1))])
        stock = sgo.load(data=game.read('OBJECT', 'N606_AIPALEWING_LANCE' + ('_LEADER' if leader else '') + '.SGO'))
        check({k for k in stock if made[k] != stock[k]} == {'soldier_color'}, 'a coloured soldier: only soldier_color differs')
    # A soldier with a backpack weapon: its template carries it as the player templates do theirs, nothing else changes.
    weapon_table = sgo.load(data=game.read('WEAPON', 'WEAPONTABLE.SGO'))['table']
    by_name = {row[0].upper(): row for row in weapon_table}
    for code, name, cls, use, category, lift, area, label in sl.PACKS:
        row = by_name.get(name.upper())
        check(row is not None and row[1] == sl.pack_path(name) and int(row[2]) == category and int(row[3]) == 1,
              f'{name}: a base game WEAPONTABLE row of category {category} at {sl.pack_path(name)}')
        weapon = sgo.load(data=game.read('WEAPON', name.upper() + '.SGO'))
        vector = weapon.get('FireVector') or []
        check(weapon['xgs_scene_object_class'] == 'Weapon_Sub' and
              abs((vector[1] / vector[2] if len(vector) == 3 else 0.0) - lift) < 1e-6, f'{name}: a Weapon_Sub, its lift its FireVector\'s')
        check((weapon['AmmoClass'] == 'NapalmBullet01') == (area > 0.0), f'{name}: an area only for a burning / gas round')
    player = sgo.load(data=game.read('OBJECT', 'P605_RANGER.SGO'))
    check(player['soldier_sub_weapon_slot'] == [[2.0, 'weapon', 0.0], [3.0, 'weapon', 0.0]], 'the player Ranger\'s backpack slots')
    for kind, leader, carried in (('rifle', True, 'aHandGrenade01'), ('lance', False, 'pWeapon216'), ('izuna', True, 'pHandGrenade01')):
        template = {n: t for n, _, t in sl.KINDS}[kind] + ('_LEADER' if leader else '')
        stock = sgo.load(data=game.read('OBJECT', template + '.SGO'))
        made = sgo.load(data=sl.soldier_file(game, kind, leader, (-1, -1), carried))
        check({k for k in stock if made[k] != stock[k]} == {'soldier_load_weapon', 'soldier_weapon_slot', 'soldier_sub_weapon_slot'},
              f'{template} with {carried}: only its weapons, weapon sets and sub weapon slot differ')
        own = len(stock['soldier_load_weapon'])
        check(made['soldier_load_weapon'] == stock['soldier_load_weapon'] + [sl.pack_path(carried)] and
              made['soldier_sub_weapon_slot'] == [[float(own), 'weapon', 0.0]] and
              all(all(i < own for i in entry[0]) for entry in made['soldier_weapon_slot']),
              f'{template}: {carried} loaded after its own, in a sub slot, in no weapon set')
        both = sgo.load(data=sl.soldier_file(game, kind, leader, (0x1E3A8A, -1), carried))
        check({k for k in stock if both[k] != stock[k]} ==
              {'soldier_color', 'soldier_load_weapon', 'soldier_weapon_slot', 'soldier_sub_weapon_slot'}, f'{template}: colours and a pack')
    crew_made = sl.build(None, '[VehicleCrew]\r\nSupportCrewColour=1E3A8A:FFFFFF\r\n', game)
    for name in ('EDF6VC_NPC_RIFLE_1E3A8A_FFFFFF.SGO',):
        made = sgo.load(data=crew_made['OBJECT/' + name])
        stock = sgo.load(data=game.read('OBJECT', 'N601_COMMON_RANGER_AF.SGO'))
        check({k for k in stock if made[k] != stock[k]} == {'soldier_color'}, 'a coloured crew member: only soldier_color differs')
    check({f for f in crew_made if '_NPC_' in f} == {'OBJECT/EDF6VC_NPC_RIFLE_1E3A8A_FFFFFF.SGO', 'OBJECT/EDF6VC_NPC_RIFLE_L_1E3A8A_FFFFFF.SGO'},
          'the default crew colour: the rifle crew member and the mission crews\' rifle leader')
    made = sgo.load(data=files['OBJECT/EDF6VC_LO_TANK_4000000000000C81.SGO'])
    check([w[0] for w in made['mission_setup'][2]] == [sl.HE_GUN, 'app:/weapon/edf6vc_ap_25.sgo'] and
          len(made['vehicle_weapon_setting']) == 2 and made['mission_setup'][2][1][1] == made['mission_setup'][2][0][1],
          'the tank: its HE gun, 25 AP rounds on a holder of their own, recoiling as the gun')
    if 'WEAPON/EDF6VC_AP_25.SGO' in files:
        ap = sgo.load(data=files['WEAPON/EDF6VC_AP_25.SGO'])
        check(ap['AmmoCount'] == 25.0 and ap['AmmoClass'] == 'SolidBullet01Rail', 'the 25-round AP weapon made from the stock round')
    if jets_installed:
        f = sgo.load(data=files['OBJECT/' + sl.vehicle_file(sl.parse_vehicle('MK82:6,AGM:2', 'FIGHTER'))])
        check([w[0] if isinstance(w, list) else w for w in f['mission_setup'][3]] ==
              [*sl.GUN_FILES, 'app:/weapon/edf6vc_mk82_6.sgo', sl.FUEL, 'app:/weapon/edf6vc_agm_2.sgo'],
              'the fighter: guns, its bombs, the fuel tank fourth, its Mavericks')
        guns = sl.jet_sgo(real, game, sl.Loadout('FIGHTER'))
        check(len(sgo.load(data=guns)['vehicle_weapon_setting']) == 4, 'guns alone: four holders (an empty one), as the 506 builds')
    else:
        print('support_loadout_ini_test: the jets are not installed here; loaded jets not checked')
print(f'support_loadout_ini_test: {checks} checks passed')
