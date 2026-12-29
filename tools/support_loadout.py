"""Out-of-game support loadouts: the editor (installer menu 7 -> l) and the files the plugin needs for them.

The one source of truth is EDF6VehicleCrew.ini [VehicleCrew] (src/support_loadout.h has the syntax; the plugin rereads
the ini on every save):
  SupportPreset_<KEY>=lance@1E3A8A*4,cannon*4      a seated entry's soldiers in seat order, colours, counts
  SupportPreset_<KEY>=rifle+aHandGrenade01*4        ... and a backpack weapon each (src/npc_pack_table.h, PACKS)
  SupportVehicle_<KEY>=HE,AP:25                    a tank's main gun (HE / AP) and the rounds on its pylons beside it
  SupportVehicle_<KEY>=MK82:6,MK82:6               a jet's pylons (the guns always aboard); GUNS: the guns alone
  SupportCrewColour_<KEY>=1E3A8A[:FFFFFF]          a support unit's real crew's colours (X stock; X alone: stock over the
  SupportCrewColour=...                            default); the default of every crew; SupportCrewColour_MISSION the
                                                   mission vehicles' support crews (docs/plans/feature-2026-10-12-room-loadout-menu.md)
This module validates every value the way the plugin does (tests/support_loadout_ini_test.py keeps the tables equal to
the C++ ones), so a value the editor writes is never one the plugin would refuse.

The generated files, written into <game>/Mods and recorded in the ledger (pylib/ledger.py, owner `loadout`), each built
from the game's own files (Root.cpk only read). Their names say what they are, so any of them can be made from its name
alone: a peer that lacked one in an online room listed it in Mods/Plugins/EDF6VehicleCrew.variants_pending.txt
(src/support_variants.cpp), and this tool makes every name listed there too, then clears the list.
  OBJECT/EDF6VC_NPC_<KIND>[_L]_<PRIMARY|X>_<SECONDARY|X>[_<PACK>].SGO   a coloured soldier: the stock AI template of that
      kind (its _LEADER for a leader) with its soldier_color entries recoloured (change_color0 = primary, change_color1 =
      secondary; a face's own entry is kept) and the menu keys of a unified model file (tools/menu_preview.py
      unify_soldier: the 3D preview reads the same file). Nothing else changes: the same class, model, CAS, AI weapon. With a
      backpack weapon (PACK its upper-case WEAPONTABLE name, docs/re/npc-backpack-re.md) the template also loads that
      weapon after its own (soldier_load_weapon), its weapon sets keep only its own weapons (soldier_weapon_slot) and
      the new one is its sub weapon slot (soldier_sub_weapon_slot, as the player templates hold their backpack).
  OBJECT/EDF6VC_LO_<BODY>_<VARIANT>.SGO   a loaded vehicle (VARIANT: support_loadout.h LoadoutVariant, 16 hex digits):
      TANK  the support tank V505_TANK_MISSION (the Mods copy other tools made, else the stock), its main gun the stock
            Blacker A1's mount (WEAPON/EWEAPON419: the 90 mm smooth-bore) for AP, a holder more for each pylon after it
            (src/stores.cpp builds them; src/payload.cpp: the driver and the player switch round them on the gun's control)
      a jet the installed EDF6VC_JET_<BODY>.SGO (tools/make_jets.py) with its weapon list rebuilt: the guns L / R, the
            pylons, the fuel tank fourth (pylib/vcobjects.py with_fuel), at least four holders
  WEAPON/EDF6VC_<STORE>_<rounds>.SGO   a pylon's weapon for that load when no other tool wrote it (pylib/vcobjects.py
      store_sgo: a missile, a bomb, a stock vehicle's round)
Only coloured soldiers and loaded vehicles the ini or the pending list name get a file; files no longer needed are
released.

  python tools/support_loadout.py [game dir]            write / refresh from the game's EDF6VehicleCrew.ini
  python tools/support_loadout.py [game dir] --remove   release them
"""
from __future__ import annotations

import os
import re
import struct
import sys
from typing import Callable

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
from custom_request_names import display_name as custom_request_name  # noqa: E402
import dsgo  # noqa: E402
import fixed_wing  # noqa: E402
import ledger  # noqa: E402
import ground_parts  # noqa: E402
import mech_parts  # noqa: E402
from i18n import is_zh, tr  # noqa: E402
import rootcpk  # noqa: E402
import sgo  # noqa: E402
from modfiles import atomic_write, sha256, sha256_file  # noqa: E402

OWNER = 'loadout'   # pylib/ledger.py
SECTION = 'VehicleCrew'
MOST = 12           # src/support_call.h kSupportLoadoutMost
STOCK = -1          # src/support_loadout.h kStockColour
PENDING = 'EDF6VehicleCrew.variants_pending.txt'   # src/support_variants.cpp NoteMissingVariant (Mods/Plugins)

# src/support_loadout.h kSupportKindNames, in SupportWeapon order, with src/support_soldier.cpp kBodies' templates.
KINDS: tuple[tuple[str, str, str], ...] = (
    ('rifle', '突击兵·步枪', 'N601_COMMON_RANGER_AF'), ('flame', '突击兵·火焰', 'N601_COMMON_RANGER_FL'),
    ('rocket', '突击兵·火箭', 'N601_COMMON_RANGER_RL'), ('shotgun', '突击兵·霰弹', 'N601_COMMON_RANGER_SG'),
    ('sniper', '突击兵·狙击', 'N601_COMMON_RANGER_SN'),
    ('lance', '飞翼潜行兵·长矛', 'N606_AIPALEWING_LANCE'), ('laser', '飞翼潜行兵·激光', 'N606_AIPALEWING_LR'),
    ('monster', '飞翼潜行兵·狙击', 'N606_AIPALEWING_MS'), ('izuna', '飞翼潜行兵·雷链', 'N606_AIPALEWING_IZN'),
    ('thunderbow', '飞翼潜行兵·雷弓', 'N606_AIPALEWING_TB'),
    ('cannon', '剑兵·重炮', 'N607_AIHEAVYARMOR_SC'), ('midcannon', '剑兵·中炮', 'N607_AIHEAVYARMOR_SMC'),
    ('pilebanker', '剑兵·打桩', 'N607_AIHEAVYARMOR_SP'), ('fshotgun', '剑兵·霰弹', 'N607_AIHEAVYARMOR_SSG'),
    # The X-Morph infantry: the installer's own bodies (EDF6VC_XM_SMALL_INFANTRY[_LEADER].SGO), not a Root.cpk template.
    ('xminfantry', 'X-Morph 步兵', 'EDF6VC_XM_SMALL_INFANTRY'),
    # The new classes' support soldiers: make_zw_classes.py's own bodies (EDF6VC_ZW_*[_LEADER].SGO), no looks.
    ('zwvehicler', '载具手', 'EDF6VC_ZW_VEHICLER'), ('zwruneblade', '刻印剑士', 'EDF6VC_ZW_RUNEBLADE'),
    # The Air Raider: make_air_raider_npc.py's own bodies (EDF6VC_AIRRAIDER[_LEADER].SGO, class Engineer), no looks.
    ('airraider', '空袭兵', 'EDF6VC_AIRRAIDER'),
)
KIND_NAMES = tuple(k[0] for k in KINDS)
# The kinds' labels in English (an English installer, pylib/i18n.py; shown only).
KIND_LABELS_EN = {'rifle': 'Ranger: rifle', 'flame': 'Ranger: flamethrower', 'rocket': 'Ranger: rocket',
                  'shotgun': 'Ranger: shotgun', 'sniper': 'Ranger: sniper', 'lance': 'Wing Diver: lance',
                  'laser': 'Wing Diver: laser', 'monster': 'Wing Diver: sniper', 'izuna': 'Wing Diver: chain lightning',
                  'thunderbow': 'Wing Diver: thunder bow', 'cannon': 'Fencer: heavy cannon', 'midcannon': 'Fencer: mid cannon',
                  'pilebanker': 'Fencer: pile banker', 'fshotgun': 'Fencer: shotgun', 'xminfantry': 'X-Morph infantry',
                  'zwvehicler': 'Vehicler', 'zwruneblade': 'Rune Blade', 'airraider': 'Air Raider'}


def kind_label(name: str) -> str:
    return next(label for n, label, _ in KINDS if n == name) if is_zh() else KIND_LABELS_EN[name]
# support_call.h SupportSoldierClass: 0 Ranger, 1 Wing Diver, 2 Fencer (KINDS order: 5 Rangers, 5 Wing Divers, 4 Fencers; the
# X-Morph infantry is a Ranger's class; the two new classes are class 3, the composition panel's 新兵种 row; the Air
# Raider, last, class 4, its own row).
KIND_CLASS = {n: 4 if n == 'airraider' else 3 if n.startswith('zw') else 0 if i < 5 or n == 'xminfantry' else 1 if i < 10
              else 2 for i, n in enumerate(KIND_NAMES)}
# support_call.h SupportKindHasLooks: colours and a backpack are generated from a kind's stock template in Root.cpk; the
# X-Morph infantry has none (its model has no change-colour material), nor do the new classes' own bodies, so they are
# always the plain body; so is the Air Raider's (no stock AI template in Root.cpk).
LOOKLESS = ('xminfantry', 'zwvehicler', 'zwruneblade', 'airraider')


def has_looks(k: str) -> bool:
    return k not in LOOKLESS
# src/npc_pack_table.h kPackWeapons (tests/support_loadout_ini_test.py compares): the backpack weapons a support soldier may
# carry, (code, WEAPONTABLE name, class, use, category, lift, area, label).
PACKS: tuple[tuple[int, str, int, str, int, float, float, str], ...] = (
    (1, 'aHandGrenade01', 0, 'thrown', 20, 0.125, 0.0, 'MG11'),
    (2, 'aWeapon221', 0, 'thrown', 20, 0.125, 0.0, 'MG11J'),
    (3, 'aWeapon222', 0, 'thrown', 20, 0.125, 0.0, 'T5 Mouse'),
    (4, 'aWeapon223', 0, 'thrown', 20, 0.0, 0.0, 'DNG1'),
    (5, 'aWeapon224', 0, 'thrown', 20, 0.125, 0.0, 'Firecracker 1'),
    (6, 'aWeapon225', 0, 'thrown', 20, 0.125, 0.0, 'MG12'),
    (7, 'aWeapon226', 0, 'thrown', 20, 0.125, 0.0, 'MG13'),
    (8, 'aWeapon227', 0, 'thrown', 20, 0.125, 0.0, 'T44 Mouse'),
    (9, 'aWeapon228', 0, 'thrown', 20, 0.125, 0.0, 'MG13JA'),
    (10, 'aWeapon229', 0, 'thrown', 20, 0.125, 0.0, 'MG14'),
    (11, 'aWeapon230', 0, 'thrown', 20, 0.125, 0.0, 'MG14J'),
    (12, 'aWeapon231', 0, 'thrown', 20, 0.125, 0.0, 'Firecracker 2'),
    (13, 'aWeapon232', 0, 'thrown', 20, 0.125, 0.0, 'T6 Mouse'),
    (14, 'aWeapon233', 0, 'thrown', 20, 0.0, 0.0, 'DNG2'),
    (15, 'aWeapon234', 0, 'thrown', 20, 0.125, 0.0, 'MG15'),
    (16, 'aWeapon235', 0, 'thrown', 20, 0.1, 0.0, 'MG20'),
    (17, 'aWeapon236', 0, 'thrown', 20, 0.125, 0.0, 'Firecracker 3'),
    (18, 'aWeapon237', 0, 'thrown', 20, 0.1, 0.0, 'TJ444 Mouse'),
    (19, 'aWeapon238', 0, 'thrown', 20, 0.1, 0.0, 'MG21J'),
    (20, 'aWeapon239', 0, 'thrown', 20, 0.1, 0.0, 'MG21'),
    (21, 'aWeapon240', 0, 'thrown', 20, 0.0, 0.0, 'DNG3'),
    (22, 'aWeapon241', 0, 'thrown', 20, 0.125, 0.0, 'Firecracker 4'),
    (23, 'aWeapon242', 0, 'thrown', 20, 0.1, 0.0, 'MG22'),
    (24, 'aWeapon243', 0, 'thrown', 20, 0.125, 0.0, 'Bound Grenade'),
    (25, 'aWeapon244', 0, 'thrown', 20, 0.07, 0.0, 'MG30'),
    (26, 'aWeapon245', 0, 'thrown', 20, 0.125, 0.0, 'TJO Mouse'),
    (27, 'aWeapon246', 0, 'thrown', 20, 0.125, 0.0, 'Firecracker 0'),
    (28, 'aWeapon247', 0, 'thrown', 20, 0.0, 0.0, 'DNG9'),
    (29, 'aWeapon248', 0, 'thrown', 20, 0.07, 0.0, 'MG40'),
    (30, 'aWeapon249', 0, 'thrown', 20, 0.07, 0.0, 'TZ6 Mouse'),
    (31, 'aWeapon250', 0, 'thrown', 20, 0.05, 0.0, 'MG50'),
    (32, 'aWeapon251', 0, 'thrown', 20, 0.0, 0.0, 'DNG10'),
    (33, 'aWeapon252', 0, 'thrown', 20, 0.125, 0.0, 'Firecracker 1000'),
    (34, 'aWeapon253', 0, 'thrown', 20, 0.05, 0.0, 'TZ8 Mouse'),
    (35, 'aWeapon254', 0, 'thrown', 23, 0.125, 8.0, 'Thermite Round'),
    (36, 'aWeapon255', 0, 'thrown', 23, 0.125, 8.0, 'Nanothermite Round'),
    (37, 'aWeapon256', 0, 'thrown', 23, 0.1, 8.0, 'M2 Thermite Round'),
    (38, 'aWeapon257', 0, 'thrown', 23, 0.07, 8.0, 'BX Nanothermite Round'),
    (39, 'aWeapon258', 0, 'thrown', 23, 0.07, 8.0, 'Metathermite Round'),
    (40, 'aWeapon259', 0, 'thrown', 23, 0.05, 8.0, 'M3 Thermite Round'),
    (41, 'aWeapon260', 0, 'thrown', 23, 0.05, 8.0, 'M9 Thermite Round'),
    (42, 'aWeapon266', 0, 'thrown', 23, 0.125, 8.0, 'A61 Binary Round'),
    (43, 'aWeapon267', 0, 'thrown', 23, 0.1, 8.0, 'A62 Binary Round'),
    (44, 'aWeapon268', 0, 'thrown', 23, 0.07, 8.0, 'A71 Binary Round'),
    (45, 'aWeapon269', 0, 'thrown', 23, 0.05, 8.0, 'A72 Binary Round'),
    (46, 'pHandGrenade01', 1, 'thrown', 110, 0.0, 0.0, 'Blink Ball α'),
    (47, 'pWeapon197', 1, 'thrown', 110, 0.0, 0.0, 'Starmine'),
    (48, 'pWeapon198', 1, 'thrown', 110, 0.0, 0.0, 'Blink Ball'),
    (49, 'pWeapon199', 1, 'thrown', 110, 0.0, 0.0, 'Split Ball'),
    (50, 'pWeapon200', 1, 'thrown', 110, 0.0, 0.0, 'Blink Ball B'),
    (51, 'pWeapon201', 1, 'thrown', 110, 0.0, 0.0, 'Starmine 2'),
    (52, 'pWeapon202', 1, 'thrown', 110, 0.0, 0.0, 'Blink Ball C'),
    (53, 'pWeapon203', 1, 'thrown', 110, 0.0, 0.0, 'Blink Fork'),
    (54, 'pWeapon204', 1, 'thrown', 110, 0.0, 0.0, 'Starmine F'),
    (55, 'pWeapon205', 1, 'thrown', 110, 0.0, 0.0, 'Blink Ball D'),
    (56, 'pWeapon206', 1, 'thrown', 110, 0.0, 0.0, 'Split Ball AT'),
    (57, 'pWeapon207', 1, 'thrown', 110, 0.0, 0.0, 'Starmine Z'),
    (58, 'pWeapon208', 1, 'thrown', 110, 0.0, 0.0, 'Blink Ball FZ'),
    (59, 'pWeapon216', 1, 'direct', 111, 0.0, 0.0, 'Handy Saber'),
    (60, 'pWeapon217', 1, 'direct', 111, 0.0, 0.0, 'Short Saber'),
    (61, 'pWeapon218', 1, 'direct', 111, 0.0, 0.0, 'Handy Saber 2'),
    (62, 'pWeapon219', 1, 'direct', 111, 0.0, 0.0, 'Handy Saber 3'),
    (63, 'pWeapon220', 1, 'direct', 111, 0.0, 0.0, 'Short Saber 2'),
    (64, 'pWeapon221', 1, 'direct', 111, 0.0, 0.0, 'Power Saber'),
    (65, 'pWeapon222', 1, 'direct', 111, 0.0, 0.0, 'Handy Saber S'),
    (66, 'pWeapon223', 1, 'direct', 111, 0.0, 0.0, 'Valiant Saber'),
    (67, 'pWeapon238', 1, 'direct', 116, 0.0, 0.0, 'Pulsar Spear M1'),
    (68, 'pWeapon239', 1, 'direct', 116, 0.0, 0.0, 'Glow Spear'),
    (69, 'pWeapon240', 1, 'direct', 116, 0.0, 0.0, 'Pulsar Spear M2'),
    (70, 'pWeapon241', 1, 'direct', 116, 0.0, 0.0, 'Pulsar Spear M3'),
    (71, 'pWeapon242', 1, 'direct', 116, 0.0, 0.0, 'Power Spear'),
    (72, 'pWeapon243', 1, 'direct', 116, 0.0, 0.0, 'Pulsar Spear M4'),
    (73, 'pWeapon244', 1, 'direct', 116, 0.0, 0.0, 'Glow Spear S'),
    (74, 'pWeapon245', 1, 'direct', 116, 0.0, 0.0, 'Power Spear S3'),
)
PACK_BY_NAME = {p[1].upper(): p for p in PACKS}
# src/npc_tiers.inc kFencerHands (tools/gen_npc_tiers.py fencer_hands; tests/support_loadout_ini_test.py compares): the
# weapon table rows of the Fencer's hand weapons (categories 200-205), what a preset's #R:L may name.
FENCER_HAND_RANGES: tuple[tuple[int, int], ...] = (
    (690, 865), (1359, 1361), (1368, 1369), (1373, 1374), (1413, 1427), (1508, 1525))


def fencer_hand(row: int) -> bool:
    return any(a <= row <= b for a, b in FENCER_HAND_RANGES)


def ascii_number(t: str, most: int) -> bool:
    """1..`most` ASCII digits, as the plugin's parsers take them (support_loadout.h RowId: L'0'..L'9' only). str.isdigit
    would also pass full-width digits (int() reads them, the plugin refuses) and superscripts (int() raises a bare
    ValueError the callers do not catch)."""
    return re.fullmatch(r'[0-9]{1,%d}' % most, t) is not None


def hands(text: str, k: str) -> tuple[int, int]:
    """A preset's #R:L for kind `k` as the plugin reads it (ParseSupportPreset, HandsFit): (right, left) weapon rows."""
    if KIND_CLASS[k] != 2:
        raise Invalid(tr('只有剑兵能指定左右手武器：#', 'only a Fencer takes its two hands: #') + text)
    right, colon, left = text.partition(':')
    ok = colon and all(ascii_number(t.strip(), 5) for t in (right, left))
    if not ok:
        raise Invalid(tr('左右手应为 #右手行号:左手行号（武器表行号）：#', 'the hands are #RIGHT:LEFT (weapon table rows): #') + text)
    r, l = int(right.strip()), int(left.strip())
    if not fencer_hand(r) or not fencer_hand(l):
        raise Invalid(tr('不是剑兵的手持武器（武器表 200-205 类）：#', 'not a Fencer hand weapon (weapon table 200-205): #') + text)
    return r, l


def pack(text: str, k: str) -> str:
    """A preset's +PACK for kind `k` as the plugin reads it (PackNamed, PackFits): the canonical WEAPONTABLE name."""
    row = PACK_BY_NAME.get(text.strip().upper())
    if row is None:
        raise Invalid(tr(f'未知或不支持的背包武器：{text.strip()}', f'unknown or unsupported backpack weapon: {text.strip()}'))
    if row[2] != KIND_CLASS[k]:
        raise Invalid((tr('剑兵没有背包武器：', 'Fencers carry no backpack weapon: ') if KIND_CLASS[k] == 2 else
                       tr('背包武器与兵种不符：', 'the backpack weapon does not fit the class: ')) + text.strip())
    return row[1]


def pack_path(name: str) -> str:
    """The backpack weapon's file as the weapon table names it (WEAPONTABLE.SGO column 1)."""
    return f'app:/weapon/{name}.sgo'
# The catalog entries a player can fill (src/support_dispatch.cpp SupportCallSeats) and their seats.
SEATS: dict[str, int] = {'SQUAD': 12, 'PLATOON': 12, 'TRANSPORT_CREWED': 4, 'TRUCK_CREWED': 4,
                         'SQUAD_HELI': 12, 'PLATOON_HELI': 12, 'SQUAD_AIRDROP': 12, 'PLATOON_AIRDROP': 12}
LABELS = {'SQUAD': '步兵小队', 'PLATOON': '步兵大队', 'TRANSPORT_CREWED': '装甲运兵车·有人（乘客）',
          'TRUCK_CREWED': '民用轻卡·有人（乘客）', 'SQUAD_HELI': '直升机机降·小队', 'PLATOON_HELI': '直升机机降·大队',
          'SQUAD_AIRDROP': '运输机空降·小队', 'PLATOON_AIRDROP': '运输机空降·大队'}

# Crews (src/support_loadout.h CrewColour; the plugin reads SupportCrewColour_<KEY> for every catalog key but these, the
# default SupportCrewColour and SupportCrewColour_MISSION). A crew wears its kind's coloured member template: a ground
# vehicle's crew SupportVehicleCrewWeapon's, every other crew SupportAircraftCrewWeapon's (src/support_dispatch.cpp Plan),
# the mission vehicles' support crews the rifle (its first seat a leader: src/mission_crew_support.cpp Build).
CREWLESS = ('SQUAD', 'PLATOON',
            'BARRAGE_ROCKETS', 'BARRAGE_GUIDED', 'BARRAGE_THERMO', 'BARRAGE_CLUSTER', 'BARRAGE_CREEPING',
            'BARRAGE_MRSI', 'BARRAGE_HEAVY', 'BARRAGE_CRUISE', 'BARRAGE_BALLISTIC', 'ULTIMATE', 'BLACKHOLE')  # kCrewlessKeys
MISSION = 'MISSION'                                         # kCrewMissionKey
VEHICLE_CREW_KEYS = ('TANK_CREWED', 'TANK_DELIVERY', 'TRANSPORT_CREWED', 'TRANSPORT_DELIVERY', 'TRUCK_CREWED', 'TRUCK_DELIVERY')
# The crews the editors list (src/room_menu.h kDefaultUnits' crew entries, in its order; '' the default).
CREW_KEYS: tuple[str, ...] = ('TRANSPORT_CREWED', 'TRUCK_CREWED', 'SQUAD_HELI', 'PLATOON_HELI', 'SQUAD_AIRDROP',
                              'PLATOON_AIRDROP', 'TANK_CREWED', 'TANK_DELIVERY', 'STRIKE', 'FIGHTER',
                              'INTERCEPTOR', 'MULTIROLE', '', MISSION)
CREW_LABELS = {'': '所有支援乘员（默认）', MISSION: '任务载具的支援乘员'}
LABELS_EN = {'SQUAD': 'Infantry squad', 'PLATOON': 'Infantry platoon', 'TRANSPORT_CREWED': 'APC, crewed (passengers)',
             'TRUCK_CREWED': 'Light truck, crewed (passengers)', 'SQUAD_HELI': 'Helicopter insertion: squad',
             'PLATOON_HELI': 'Helicopter insertion: platoon', 'SQUAD_AIRDROP': 'Airdrop: squad',
             'PLATOON_AIRDROP': 'Airdrop: platoon'}
CREW_LABELS_EN = {'': 'every support crew (default)', MISSION: 'the mission vehicles\' support crews'}

# src/support_loadout.h kLoadStores: (code, name, label, role, on jets, on tanks).
LOAD_STORES: tuple[tuple[int, str, str, str, bool, bool], ...] = (
    (1, 'AAM_S', 'AIM-9X 近程空空导弹', 'air', True, False),
    (2, 'AAM_M', 'AIM-120 中程空空导弹', 'air', True, False),
    (3, 'AAM_L', 'AIM-54 远程空空导弹', 'air', True, False),
    (4, 'AGM', 'AGM-65 空地导弹', 'ground', True, False),
    (5, 'AGM_L', 'AGM-114 轻型空地导弹', 'ground', True, False),
    (6, 'MK82', 'Mk 82 炸弹', 'bomb', True, False),
    (7, 'RKT', 'Hydra 70 火箭巢', 'rocket', True, False),
    (8, 'AP', 'APFSDS 穿甲弹', 'gun', False, True),
    (9, 'HE', 'HE 榴弹', 'gun', False, True),
    (10, 'GLM', 'LAHAT 炮射导弹', 'ground', False, True),
)
STORE_CODE = {s[1]: s[0] for s in LOAD_STORES}
STORE_LABELS_EN = {'AAM_S': 'AIM-9X short-range AAM', 'AAM_M': 'AIM-120 medium-range AAM', 'AAM_L': 'AIM-54 long-range AAM',
                   'AGM': 'AGM-65 air-to-ground missile', 'AGM_L': 'AGM-114 light air-to-ground missile',
                   'MK82': 'Mk 82 bomb', 'RKT': 'Hydra 70 rocket pod', 'AP': 'APFSDS round', 'HE': 'HE shell',
                   'GLM': 'LAHAT gun-launched missile'}


def store_label(name: str) -> str:
    return next(s[2] for s in LOAD_STORES if s[1] == name) if is_zh() else STORE_LABELS_EN[name]
STORE_BY_CODE = {s[0]: s for s in LOAD_STORES}
ROUND_COUNTS = (1, 2, 3, 4, 5, 6, 8, 10, 12, 15, 19, 20, 25, 30, 38, 40)   # kRoundCounts
PYLONS_MOST = 7                                                            # kPylonsMost
# kVehicleBodies payloadKg: the most a body's pylons may weigh, kPayloadSharePercent of the jet's clean mass
# (pylib/vcobjects.py JET_MASSES of its NPC mark); 0 = not weighed (the tank). tests/support_loadout_ini_test.py
# derives them from vcobjects and the C++ table.
PAYLOAD_SHARE_PERCENT = 40
PAYLOAD_KG = {'TANK': 0, 'STRIKE': 21600 * PAYLOAD_SHARE_PERCENT // 100, 'FIGHTER': 19300 * PAYLOAD_SHARE_PERCENT // 100,
              'INTERCEPTOR': 27200 * PAYLOAD_SHARE_PERCENT // 100, 'MULTIROLE': 21200 * PAYLOAD_SHARE_PERCENT // 100,
              'PFIGHTER': 19300 * PAYLOAD_SHARE_PERCENT // 100, 'PSTRIKE': 21600 * PAYLOAD_SHARE_PERCENT // 100,
              'RFIGHTER': 19300 * PAYLOAD_SHARE_PERCENT // 100, 'RINTERCEPTOR': 27200 * PAYLOAD_SHARE_PERCENT // 100,
              'RMULTIROLE': 21200 * PAYLOAD_SHARE_PERCENT // 100, 'MECH': 0, 'GROUND': 0,
              'CRAWLER': 0}
# src/support_loadout.h kVehicleBodies: name -> (base file, most pylons, tank).
BODIES: dict[str, tuple[str, int, bool]] = {
    'TANK': ('V505_TANK_MISSION.SGO', 4, True),
    'STRIKE': ('EDF6VC_REALJET_SUPPORT_STRIKE.SGO', 5, False),
    'FIGHTER': ('EDF6VC_REALJET_SUPPORT_FIGHTER.SGO', 5, False),
    'INTERCEPTOR': ('EDF6VC_REALJET_SUPPORT_INTERCEPTOR.SGO', 5, False),
    'MULTIROLE': ('EDF6VC_REALJET_SUPPORT_MULTIROLE.SGO', 5, False),
    # A player's own summons (kPlayerVehicles): the request's twin is the base.
    'PFIGHTER': ('EDF6VC_PJET_FIGHTER.SGO', 5, False),
    'PSTRIKE': ('EDF6VC_PJET_STRIKE.SGO', 5, False),
    'RFIGHTER': ('EDF6VC_FLY_FIGHTER.SGO', 5, False),
    'RINTERCEPTOR': ('EDF6VC_FLY_INTERCEPTOR.SGO', 5, False),
    'RMULTIROLE': ('EDF6VC_FLY_MULTIROLE.SGO', 5, False),
    # A player's mech (pylib/mech_parts.py): no pylons, built on the frame its loadout names.
    'MECH': ('V504_BEGARUTA.SGO', 0, False),
    # A player's own ground vehicle / Depth Crawler (pylib/ground_parts.py): built on the hull its loadout names.
    'GROUND': ('V505_TANK.SGO', 0, False),
    'CRAWLER': ('VEHICLE502_GROUNDROBO.SGO', 0, False),
}
GROUND_FAMILY = {'GROUND': 'vehicle', 'CRAWLER': 'crawler'}   # support_loadout.h GroundFamilyOfBody
# kVehicleKeys: catalog key -> body.
VEHICLE_KEYS: dict[str, str] = {
    'TANK_CREWED': 'TANK', 'TANK_DELIVERY': 'TANK', 'STRIKE': 'STRIKE', 'FIGHTER': 'FIGHTER',
    'INTERCEPTOR': 'INTERCEPTOR', 'MULTIROLE': 'MULTIROLE',
    'OWN_PFIGHTER': 'PFIGHTER', 'OWN_PSTRIKE': 'PSTRIKE', 'OWN_FIGHTER': 'RFIGHTER', 'OWN_INTERCEPTOR': 'RINTERCEPTOR',
    'OWN_MULTIROLE': 'RMULTIROLE', 'OWN_MECH': 'MECH', 'OWN_GROUND': 'GROUND', 'OWN_CRAWLER': 'CRAWLER',
}
PLAYER_VEHICLE_KEYS = ('OWN_PFIGHTER', 'OWN_PSTRIKE', 'OWN_FIGHTER', 'OWN_INTERCEPTOR', 'OWN_MULTIROLE', 'OWN_MECH',
                       'OWN_GROUND', 'OWN_CRAWLER')   # kPlayerVehicles
# Keep the old keys and variant IDs readable, but do not offer or build retired bomber requests.
ACTIVE_VEHICLE_KEYS = tuple(k for k, body in VEHICLE_KEYS.items()
                            if k not in PLAYER_VEHICLE_KEYS or body in ('MECH', 'GROUND', 'CRAWLER'))
VEHICLE_LABELS = {'TANK_CREWED': '坦克·有人', 'TANK_DELIVERY': '坦克·空车交付', 'STRIKE': '对地攻击机',
                  'FIGHTER': '制空战斗机', 'INTERCEPTOR': '截击机', 'MULTIROLE': '多用途机', 'OWN_PFIGHTER': '我召唤的·玩家战斗机', 'OWN_PSTRIKE': '我召唤的·玩家攻击机',
                  'OWN_FIGHTER': '我召唤的·制空战斗机', 'OWN_INTERCEPTOR': '我召唤的·截击机', 'OWN_MULTIROLE': '我召唤的·多用途机',
                  'OWN_MECH': '我召唤的·机甲', 'OWN_GROUND': '我召唤的·地面载具', 'OWN_CRAWLER': '我召唤的·蜘蛛车'}
VEHICLE_LABELS_EN = {'TANK_CREWED': 'Tank, crewed', 'TANK_DELIVERY': 'Tank, delivered empty', 'STRIKE': 'Ground attack jet',
                     'FIGHTER': 'Air superiority fighter', 'INTERCEPTOR': 'Interceptor',
                     'MULTIROLE': 'Multirole jet', 'OWN_PFIGHTER': 'My summons: player fighter',
                     'OWN_PSTRIKE': 'My summons: player attack jet', 'OWN_FIGHTER': 'My summons: air superiority fighter',
                     'OWN_INTERCEPTOR': 'My summons: interceptor', 'OWN_MULTIROLE': 'My summons: multirole jet',
                     'OWN_MECH': 'My summons: mech', 'OWN_GROUND': 'My summons: ground vehicle',
                     'OWN_CRAWLER': 'My summons: Depth Crawler'}


def label(key: str) -> str:
    return LABELS[key] if is_zh() else LABELS_EN[key]


def vehicle_label(key: str) -> str:
    return VEHICLE_LABELS[key] if is_zh() else VEHICLE_LABELS_EN[key]


APPLIED, VEHICLE = 1 << 63, 1 << 62   # kVariantApplied, kVariantVehicle
AP_CALL = 'EWEAPON419.SGO'                      # the stock Blacker A1 request: the AP gun's mount
AP_GUN = 'app:/weapon/v_505tank_cannon01s.sgo'
HE_GUN = 'app:/weapon/v_505tank_cannon01.sgo'
GUN_FILES = ('app:/weapon/edf6vc_jet_gun_l.sgo', 'app:/weapon/edf6vc_jet_gun_r.sgo')   # a jet's guns (vcobjects _GUNS)
FUEL = 'app:/weapon/v_fuel01.sgo'
FUEL_AT = 3                                     # pylib/vcobjects.py FUEL_AT
MISSILE_PARAMS, BOMB_PARAMS, NO_RECOIL = [0.01, 0.1], [0.0001, 0.1], [0.0, 0.0]


class Invalid(ValueError):
    """A value the plugin would refuse; the message names it."""


Look = tuple[int, int]   # (primary, secondary), 0xRRGGBB or STOCK
Hands = tuple[int, int] | None   # a Fencer's (right, left) weapon table rows (#R:L), None: the requester's own pick
Soldier = tuple[str, Look, str, Hands]   # (kind, look, backpack weapon: its WEAPONTABLE name, '' none; hands)
Pylon = tuple[str, int]  # (store name, rounds)


class Loadout:
    """A vehicle's pylons (support_loadout.h VehicleLoadout): its body, a tank's AP main gun, the pylons in order."""

    def __init__(self, body: str, ap_gun: bool = False, pylons: list[Pylon] | None = None,
                 mech: mech_parts.Mech | None = None, ground: ground_parts.Ground | None = None) -> None:
        self.body, self.ap_gun, self.pylons, self.mech = body, ap_gun, list(pylons or []), mech   # mech: body MECH's
        self.ground = ground   # body GROUND's / CRAWLER's

    def __eq__(self, other: object) -> bool:
        return isinstance(other, Loadout) and (self.body, self.ap_gun, self.pylons, self.mech, self.ground) == (
            other.body, other.ap_gun, other.pylons, other.mech, other.ground)

    def __repr__(self) -> str:
        return f'Loadout({self.body!r}, {self.ap_gun}, {self.pylons}, {self.mech!r}, {self.ground!r})'


def _tokens(text: str) -> list[str]:
    return [t.strip() for t in re.split(r'[,，;、]', text) if t.strip()]


def _colour(text: str) -> int:
    t = text.strip()
    if t in ('X', 'x'):
        return STOCK
    if not re.fullmatch(r'[0-9A-Fa-f]{6}', t):
        raise Invalid(tr(f'颜色应为 @RRGGBB 或 @RRGGBB:RRGGBB（X = 原色）：@{text}',
                         f'a colour is @RRGGBB or @RRGGBB:RRGGBB (X = stock): @{text}'))
    return int(t, 16)


def _count(text: str, most: int, what: str) -> int:
    t = text.strip()
    if not ascii_number(t, 5) or not 1 <= int(t) <= most:
        raise Invalid(tr(f'{what}应为 1 到 {most}：{text}', f'{what} must be 1 to {most}: {text}'))
    return int(t)


def kind(text: str) -> str:
    t = text.strip().lower()
    if t not in KIND_NAMES:
        raise Invalid(tr(f'未知兵种：{text}（可选 ', f'unknown class: {text} (one of ')
                      + ' / '.join(f'{n}={kind_label(n)}' for n in KIND_NAMES) + tr('）', ')'))
    return t


def parse_preset(text: str, seats: int) -> list[Soldier]:
    """A SupportPreset_<KEY> value as the plugin reads it (ParseSupportPreset): the soldiers in seat order."""
    out: list[Soldier] = []
    for token in _tokens(text):
        head, star, n = token.partition('*')
        head, plus, packed = head.partition('+')
        head, sharp, held = head.partition('#')
        name, at, colours = head.partition('@')
        k = kind(name)
        if not has_looks(k) and (at or plus):
            raise Invalid(tr('该兵种没有涂装与背包：', 'this kind has no colours and no backpack: ')
                          + token.partition('*')[0].strip())
        look: Look = (STOCK, STOCK)
        if at:
            primary, colon, secondary = colours.partition(':')
            look = (_colour(primary), _colour(secondary) if colon else STOCK)
        two = hands(held, k) if sharp else None
        carried = pack(packed, k) if plus else ''
        count = _count(n, MOST, tr('人数 *', 'the count *')) if star else 1
        if len(out) + count > MOST:
            raise Invalid(tr(f'超过 {MOST} 人', f'more than {MOST} soldiers'))
        out += [(k, look, carried, two)] * count
    if out and len(out) > seats:
        raise Invalid(tr('该单位没有可编组的座位', 'this unit has no seats to fill') if seats <= 0 else
                      tr(f'人数 {len(out)} 超过该单位的座位数 {seats}', f'{len(out)} soldiers, more than the unit\'s {seats} seats'))
    return out


def _colour_text(v: int) -> str:
    return 'X' if v == STOCK else f'{v:06X}'


def format_preset(soldiers: list[Soldier]) -> str:
    """The shortest value for `soldiers` (consecutive equal soldiers as *n)."""
    out: list[str] = []
    i = 0
    while i < len(soldiers):
        j = i
        while j < len(soldiers) and soldiers[j] == soldiers[i]:
            j += 1
        k, (p, s), carried, two = soldiers[i]
        token = k + ('' if (p, s) == (STOCK, STOCK) else '@' + _colour_text(p) + ('' if s == STOCK else ':' + _colour_text(s)))
        token += f'#{two[0]}:{two[1]}' if two else ''
        token += '+' + carried if carried else ''
        out.append(token + (f'*{j - i}' if j - i > 1 else ''))
        i = j
    return ','.join(out)


def look_file(k: str, leader: bool, look: Look, carried: str = '') -> str:
    """src/support_loadout.h SupportLookFile."""
    tail = '_' + carried.upper() if carried else ''
    return f'EDF6VC_NPC_{k.upper()}{"_L" if leader else ""}_{_colour_text(look[0])}_{_colour_text(look[1])}{tail}.SGO'


# ------------------------------------------------------------------------------------------------ crew colours


def crew_key(key: str) -> str:
    """The ini key of `key`'s crew colours ('' the default's)."""
    return 'SupportCrewColour' + ('_' + key if key else '')


def parse_crew(text: str) -> Look | None:
    """A SupportCrewColour value as the plugin reads it (ParseCrewColour): None empty (the default applies), else the look
    (X alone: stock, over the default)."""
    t = text.strip()
    if not t:
        return None
    primary, colon, secondary = t.partition(':')
    try:
        return _colour(primary), (_colour(secondary) if colon else STOCK)
    except Invalid:
        raise Invalid(tr(f'乘员颜色应为 RRGGBB 或 RRGGBB:RRGGBB（X = 原色）：{t}',
                         f'a crew colour is RRGGBB or RRGGBB:RRGGBB (X = stock): {t}')) from None


def format_crew(look: Look | None) -> str:
    """The shortest value (SerialiseCrew): empty for the default, the primary, then :secondary when not stock."""
    if look is None:
        return ''
    return _colour_text(look[0]) + ('' if look[1] == STOCK else ':' + _colour_text(look[1]))


def _crew_weapon(text: str, key: str) -> str:
    """The crews' kind the plugin reads (support_config.cpp ReadWeapon: a Ranger's name or label; anything else the rifle)."""
    import support_config
    value = get(text, key)
    for name, label in support_config.WEAPONS:
        if value.lower() == name or value == label:
            return name
    return 'rifle'


def crews(text: str) -> dict[str, Look | None]:
    """Every crew's own valid colours in the ini, {key: look or None (not set)}: the catalog keys with a crew, '' the
    default and MISSION; an invalid value is not set (the plugin ignores it too)."""
    import support_config
    out: dict[str, Look | None] = {}
    for key in ('', MISSION) + tuple(k for k in support_config.UNIT_KEYS if k not in CREWLESS):
        try:
            out[key] = parse_crew(get(text, crew_key(key)))
        except Invalid:
            out[key] = None
    return out


def crew_files(text: str) -> list[str]:
    """The coloured soldiers every crew wears (support_dispatch.cpp SupportCrewVariant): each crew's own colours, else the
    default's, as its kind's member template; the mission crews' rifle member and leader."""
    own = crews(text)
    default = own['']
    kinds = {'vehicle': _crew_weapon(text, 'SupportVehicleCrewWeapon'), 'aircraft': _crew_weapon(text, 'SupportAircraftCrewWeapon')}
    out: list[str] = []
    for key, look in own.items():
        look = look if look is not None else default
        if key == '' or look is None or look == (STOCK, STOCK):
            continue
        if key == MISSION:
            out += [look_file('rifle', False, look), look_file('rifle', True, look)]
        else:
            out.append(look_file(kinds['vehicle' if key in VEHICLE_CREW_KEYS else 'aircraft'], False, look))
    return list(dict.fromkeys(out))


# ------------------------------------------------------------------------------------------------ vehicle pylons


def parse_vehicle(text: str, body: str) -> Loadout | None:
    """A SupportVehicle_<KEY> value for `body` as the plugin reads it (ParseVehicleLoadout); None: empty (stock)."""
    tokens = _tokens(text)
    if not tokens:
        return None
    if body not in BODIES:
        raise Invalid(tr('该单位没有可配置的挂点', 'this unit has no pylons to set'))
    if body == 'MECH':
        try:
            return Loadout(body, mech=mech_parts.parse(tokens))
        except mech_parts.Invalid as e:
            raise Invalid(tr(e.args[0], e.args[1])) from None
    if body in GROUND_FAMILY:
        try:
            return Loadout(body, ground=ground_parts.parse(tokens, GROUND_FAMILY[body]))
        except ground_parts.Invalid as e:
            raise Invalid(tr(e.args[0], e.args[1])) from None
    _, most, tank = BODIES[body]
    out = Loadout(body)
    if not tank and len(tokens) == 1 and tokens[0].upper() == 'GUNS':
        return out
    if not tank and any(t.upper() == 'GUNS' for t in tokens):
        raise Invalid(tr('GUNS 表示只带机炮，不能再写挂载', 'GUNS means the guns only; no stores after it'))
    if tank:
        if tokens[0].upper() not in ('HE', 'AP'):
            raise Invalid(tr(f'坦克的第一项是主炮 HE 或 AP：{tokens[0]}', f'a tank\'s first item is its main gun, HE or AP: {tokens[0]}'))
        out.ap_gun = tokens[0].upper() == 'AP'
        tokens = tokens[1:]
    for token in tokens:
        name, colon, n = token.partition(':')
        name = name.strip().upper()
        store = STORE_BY_CODE.get(STORE_CODE.get(name, 0))
        if store is None or not (store[5] if tank else store[4]):
            raise Invalid((tr('坦克可挂：AP / HE / GLM，不能挂：', 'a tank carries AP / HE / GLM, not: ') if tank else
                           tr('飞机可挂：AAM_S / AAM_M / AAM_L / AGM / AGM_L / MK82 / RKT，不能挂：',
                              'a jet carries AAM_S / AAM_M / AAM_L / AGM / AGM_L / MK82 / RKT, not: ')) + name)
        t = n.strip()
        if not colon or not ascii_number(t, 5) or int(t) not in ROUND_COUNTS:
            raise Invalid(tr('挂点写成 名称:数量，数量可选 ', 'a pylon is NAME:COUNT, the count one of ')
                          + ' '.join(map(str, ROUND_COUNTS)) + f': {token}')
        if len(out.pylons) >= most:
            raise Invalid(tr('坦克最多 4 个挂点', 'a tank has at most 4 pylons') if tank else
                          tr('飞机最多 5 个挂点', 'a jet has at most 5 pylons'))
        out.pylons.append((name, int(t)))
    if not within_payload(out):
        raise Invalid(tr(f'挂载共重 {mass_kg(out)} kg，超过该机可挂的 {PAYLOAD_KG[body]} kg',
                         f'the stores weigh {mass_kg(out)} kg, more than the {PAYLOAD_KG[body]} kg this jet can carry'))
    return out


# support_loadout.h kVehicleDefaults: what an unset SupportVehicle_<KEY> means, and whether the body's own file is it.
DEFAULTS: dict[str, tuple[str, bool]] = {
    'TANK': ('HE,AP:20,GLM:4', False),
    'STRIKE': ('AGM:6,RKT:38,MK82:6,AAM_S:2', True),
    'FIGHTER': ('AAM_M:4,AAM_S:2', True),
    'INTERCEPTOR': ('AAM_L:4,AAM_M:2,AAM_S:2', True),
    'MULTIROLE': ('AAM_M:2,AAM_S:2,AGM:2,RKT:19,MK82:4', True),
    'PFIGHTER': ('AAM_M:4,AAM_S:2', True),
    'PSTRIKE': ('AGM:6,RKT:38,MK82:6,AAM_S:2', True),
    'RFIGHTER': ('AAM_M:4,AAM_S:2', True),
    'RINTERCEPTOR': ('AAM_L:4,AAM_M:2,AAM_S:2', True),
    'RMULTIROLE': ('AAM_M:2,AAM_S:2,AGM:2,RKT:19,MK82:4', True),
    'MECH': ('EWEAPON356', False),
    'GROUND': ('EWEAPON418', False),
    'CRAWLER': ('GROUNDROBO01', False),
}


def default_vehicle(body: str) -> Loadout:
    """support_loadout.h DefaultVehicleLoadout."""
    value = DEFAULTS[body][0]
    if body == 'MECH':
        slots = mech_parts.REQUEST_BY[value].slots
        return Loadout(body, mech=mech_parts.Mech(value, weapons=tuple('' if s == mech_parts.NONE else s for s in slots)))
    if body in GROUND_FAMILY:
        return Loadout(body, ground=ground_parts.Ground(value))
    l = parse_vehicle(value, body)
    assert l is not None
    return l


def mass_kg(l: Loadout) -> int:
    """support_loadout.h LoadoutMassKg: each pylon's holder as the vehicle weighs it at the start, its rounds and the
    pylons they hang on (pylib/vcobjects.py Store.load_kg; 2026-11-29, the user: 「算挂架，和载具统一」)."""
    import vcobjects   # what the stores weigh is theirs (src/stores.inc is generated from the same table)
    return int(sum(vcobjects.STORES[name].load_kg(rounds) for name, rounds in l.pylons) + 0.5)


def within_payload(l: Loadout) -> bool:
    """support_loadout.h WithinPayload: a jet at most PAYLOAD_KG; the tank is not weighed."""
    return PAYLOAD_KG.get(l.body, 0) <= 0 or mass_kg(l) <= PAYLOAD_KG[l.body]


def format_vehicle(l: Loadout) -> str:
    if l.mech is not None:
        return mech_parts.format_mech(l.mech)
    if l.ground is not None:
        return ground_parts.format_ground(l.ground)
    parts =(['AP' if l.ap_gun else 'HE'] if BODIES[l.body][2] else []) + [f'{n}:{r}' for n, r in l.pylons]
    return ','.join(parts) or 'GUNS'


def variant(l: Loadout) -> int:
    """support_loadout.h LoadoutVariant."""
    if l.mech is not None:
        return mech_parts.variant(l.mech)
    if l.ground is not None:
        return ground_parts.variant(l.ground)
    v = VEHICLE | len(l.pylons) | (8 if l.ap_gun else 0)
    for i, (name, rounds) in enumerate(l.pylons):
        v |= (STORE_CODE[name] | ROUND_COUNTS.index(rounds) << 4) << (4 + 8 * i)
    return v


def of_variant(v: int, body: str) -> Loadout | None:
    """support_loadout.h LoadoutOfVariant: None when it does not decode for `body`."""
    bits = v & ~APPLIED
    if body == 'MECH':
        m = mech_parts.of_variant(bits)
        return Loadout(body, mech=m) if m is not None else None
    if body in GROUND_FAMILY:
        g = ground_parts.of_variant(bits, GROUND_FAMILY[body])
        return Loadout(body, ground=g) if g is not None else None
    if body not in BODIES or not bits & VEHICLE or (bits >> 60) & 3:
        return None
    _, most, tank = BODIES[body]
    count, ap = bits & 7, bool(bits & 8)
    if count > most or (ap and not tank):
        return None
    out = Loadout(body, ap)
    for i in range(PYLONS_MOST):
        byte = (bits >> (4 + 8 * i)) & 0xFF
        if i >= count:
            if byte:
                return None
            continue
        store = STORE_BY_CODE.get(byte & 0xF)
        if store is None or not (store[5] if tank else store[4]):
            return None
        out.pylons.append((store[1], ROUND_COUNTS[byte >> 4]))
    return out if within_payload(out) else None


def vehicle_file(l: Loadout) -> str:
    """support_loadout.h VehicleVariantFile."""
    return f'EDF6VC_LO_{l.body}_{variant(l):016X}.SGO'


def store_file(name: str, rounds: int) -> str:
    return f'EDF6VC_{name}_{rounds}.SGO'   # pylib/vcobjects.py store_file


def variant_hash(file: str) -> int:
    """support_loadout.h VariantHash: FNV-1a 64 of the upper-case name, two bytes a UTF-16 unit."""
    h = 1469598103934665603
    for ch in file.upper():
        c = ord(ch)
        for byte in (c & 0xFF, (c >> 8) & 0xFF):
            h = ((h ^ byte) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


_NPC_NAME = re.compile(r'EDF6VC_NPC_([A-Z]+)(_L)?_([0-9A-F]{6}|X)_([0-9A-F]{6}|X)(?:_([A-Z0-9]+))?\.SGO$')
_LO_NAME = re.compile(r'EDF6VC_LO_([A-Z]+)_([0-9A-F]{16})\.SGO$')


def decode_name(file: str) -> tuple | None:
    """A generated file's name back into what it is: ('npc', kind, leader, look, backpack weapon or '') or ('lo', Loadout);
    None: not one."""
    name = file.strip().upper()
    m = _NPC_NAME.match(name)
    if m and m.group(1).lower() in KIND_NAMES and has_looks(m.group(1).lower()):
        k = m.group(1).lower()
        look = tuple(STOCK if g == 'X' else int(g, 16) for g in (m.group(3), m.group(4)))
        carried = ''
        if m.group(5):
            row = PACK_BY_NAME.get(m.group(5))
            if row is None or row[2] != KIND_CLASS[k]:
                return None
            carried = row[1]
        if look != (STOCK, STOCK) or carried:
            return 'npc', k, bool(m.group(2)), look, carried
        return None
    m = _LO_NAME.match(name)
    if m:
        l = of_variant(int(m.group(2), 16), m.group(1))
        if l is not None and not int(m.group(2), 16) & APPLIED and vehicle_file(l) == name:
            return 'lo', l
    return None


# ------------------------------------------------------------------------------------------------ ini text


def _line(lines: list[str], key: str) -> int | None:
    section = ''
    for i, line in enumerate(lines):
        m = re.match(r'^\s*\[([^\]]+)\]', line)
        if m:
            section = m.group(1).strip().lower()
            continue
        m = re.match(r'^\s*([A-Za-z0-9_]+)\s*=', line)
        if m and section == SECTION.lower() and m.group(1).lower() == key.lower():
            return i
    return None


def get(text: str, key: str) -> str:
    """The value as the plugin reads it (GetPrivateProfileString: trimmed, nothing taken off)."""
    lines = text.splitlines()
    i = _line(lines, key)
    return '' if i is None else lines[i].split('=', 1)[1].strip()


def presets(text: str) -> dict[str, list[Soldier]]:
    """Every valid preset in the ini, {key: soldiers}; an invalid one is left out (the plugin ignores it too)."""
    out = {}
    for key, seats in SEATS.items():
        try:
            soldiers = parse_preset(get(text, 'SupportPreset_' + key), seats)
        except Invalid:
            continue
        if soldiers:
            out[key] = soldiers
    return out


def vehicles(text: str) -> dict[str, Loadout]:
    """Every vehicle loadout the plugin uses that needs its own file, {key: loadout}: the ini's valid ones, and for an
    unset key its body's default when the body's own file does not carry it (support_loadout.h ParseVehicleSetting)."""
    out = {}
    for key in ACTIVE_VEHICLE_KEYS:
        body = VEHICLE_KEYS[key]
        try:
            l = parse_vehicle(get(text, 'SupportVehicle_' + key), body)
        except Invalid:
            continue
        if l is None and not DEFAULTS[body][1]:
            l = default_vehicle(body)
        if l is not None:
            out[key] = l
    return out


def wanted_files(text: str, pending: list[str] = ()) -> list[str]:
    """Every generated file the ini's presets, loadouts and crew colours need, then the pending list's (decodable ones), in
    order."""
    out: list[str] = []
    for soldiers in presets(text).values():
        for i, (k, look, carried, _) in enumerate(soldiers):
            if look != (STOCK, STOCK) or carried:
                out.append(look_file(k, i % 4 == 0, look, carried))
            if carried and look != (STOCK, STOCK):
                # A peer without backpack support receives these colours without the pack. Generate and retain that
                # resource too: its name is no longer on the pending list after a successful generation.
                out.append(look_file(k, i % 4 == 0, look))
    out += [vehicle_file(l) for l in vehicles(text).values()]
    out += crew_files(text)
    out += [p.strip().upper() for p in pending if decode_name(p)]
    return list(dict.fromkeys(out))


# ------------------------------------------------------------------------------------------------ generated files


def _source(root: str | None, game: rootcpk.Game, folder: str, name: str) -> bytes | None:
    """`folder`/`name` as the game would load it: the Mods copy another tool made, else Root.cpk's (None: neither)."""
    loose = os.path.join(root, 'Mods', folder, name) if root else ''
    if loose and os.path.isfile(loose):
        with open(loose, 'rb') as f:
            return f.read()
    try:
        return game.read(folder, name)
    except KeyError:
        return None


def recolour(data: bytes, look: Look) -> bytes:
    """A soldier template (DSGO) with its soldier_color recoloured; every other value as it was."""
    if data[:4] != b'DSGO':
        raise ValueError('不是 DSGO 士兵模板')
    doc = dsgo.parse(data)
    colours = doc.root.get('soldier_color')
    changed = 0
    for entry in colours.items:
        selectors, rgba = entry.items
        channels = {sel.items[1] for sel in selectors.items}
        meshes = [sel.items[0] for sel in selectors.items]
        if any(isinstance(m, str) and 'face' in m.lower() for m in meshes):
            continue   # the Wing Diver leader's face tint: a face is not a uniform
        for channel, value in (('change_color0', look[0]), ('change_color1', look[1])):
            if channel in channels and value != STOCK:
                rgba.items[0:3] = [((value >> s) & 0xFF) / 255.0 for s in (16, 8, 0)]
                changed += 1
    if look != (STOCK, STOCK) and not changed:
        raise ValueError('模板里没有可改的 soldier_color')
    return dsgo.write(doc)


def with_pack(data: bytes, carried: str) -> bytes:
    """A soldier template (DSGO) carrying backpack weapon `carried` (its WEAPONTABLE name) as the player templates hold
    theirs: loaded after the template's own weapons (soldier_load_weapon), out of its weapon sets (soldier_weapon_slot keeps
    only the indices it loads) and in a sub weapon slot of its own (soldier_sub_weapon_slot [[index, 'weapon', 0]],
    P605_RANGER.SGO's form): the game's setup 0x592FA0 reads it into the soldier's sub weapons (+0x19F8), the only list
    its backpack use reads (docs/re/npc-backpack-re.md). Every other value as it was."""
    if data[:4] != b'DSGO':
        raise ValueError('不是 DSGO 士兵模板')
    doc = dsgo.parse(data)
    loads = doc.root.get('soldier_load_weapon')
    if not isinstance(loads, dsgo.Node) or not loads.items or not all(isinstance(w, str) for w in loads.items):
        raise ValueError('模板没有 soldier_load_weapon 武器表')
    index = len(loads.items)
    loads.items.append(pack_path(carried))
    sets = doc.root.get('soldier_weapon_slot')
    if not isinstance(sets, dsgo.Node) or not sets.items:
        raise ValueError('模板没有 soldier_weapon_slot')
    for entry in sets.items:
        indices = entry.items[0]
        indices.items[:] = [i for i in indices.items if isinstance(i, float) and int(i) < index]
        if not indices.items:
            raise ValueError('soldier_weapon_slot 的一组没有模板自己的武器')
    if not isinstance(doc.root.get('soldier_sub_weapon_slot'), float):
        raise ValueError('模板已经有 soldier_sub_weapon_slot')
    doc.root.set('soldier_sub_weapon_slot', dsgo.Node([dsgo.Node([float(index), 'weapon', 0.0])]))
    return dsgo.write(doc)


def soldier_file(game: rootcpk.Game, k: str, leader: bool, look: Look, carried: str = '') -> bytes:
    if not has_looks(k):
        raise Invalid(f'{k} 没有涂装与背包，不生成变体文件')
    template = {n: t for n, _, t in KINDS}[k] + ('_LEADER' if leader else '')
    data = game.read('OBJECT', template + '.SGO')
    if look != (STOCK, STOCK):
        data = recolour(data, look)
    if carried:
        data = with_pack(data, carried)
    import menu_preview   # a unified model file as its template (docs/re/unified-model-re.md): the 3D preview reads it too
    return menu_preview.unify_soldier(game, template, data)


def _as_sgo(v: object) -> sgo.Value:
    if isinstance(v, list):
        return [_as_sgo(c) for c in v]
    if isinstance(v, float):
        return sgo.Float(struct.pack('<f', v))
    return v


def ap_mount(game: rootcpk.Game) -> list:
    """The stock Blacker A1's gun mount ([weapon, recoil, turret]), from its request's vehicle setup."""
    call = sgo.load(data=game.read('WEAPON', AP_CALL))
    mount = call['Ammo_CustomParameter'][4][3][2][0]
    if not (isinstance(mount, list) and isinstance(mount[0], str) and mount[0].lower() == AP_GUN):
        raise ValueError(f'{AP_CALL} 不是原版布莱克 A1（主炮不是 {AP_GUN}）')
    return mount


def _weapon(name: str) -> str:
    return 'app:/weapon/' + name.lower()


def _store_params(name: str, beside: list | None = None) -> list:
    """A pylon's per-weapon parameters: a tank round recoils as the gun beside it (tools/make_stock_stores.py _params),
    a missile none; on a jet, a missile's or rocket's and a bomb's as the jets' own (tools/make_jets.py)."""
    role = STORE_BY_CODE[STORE_CODE[name]][3]
    if role == 'gun':
        return list(beside) if isinstance(beside, list) and len(beside) == 2 else list(NO_RECOIL)
    if beside is not None:   # a tank's missile (the gun-launched LAHAT)
        return list(NO_RECOIL)
    return list(BOMB_PARAMS if role == 'bomb' else MISSILE_PARAMS)


def tank_sgo(root: str | None, game: rootcpk.Game, l: Loadout) -> bytes:
    """The support tank with `l`: its main gun (AP: the A1's mount), then a holder a pylon after it."""
    data = _source(root, game, 'OBJECT', BODIES['TANK'][0])
    version, members = sgo.read(data)
    rows = members.get('vehicle_weapon_setting')
    if not isinstance(rows, list) or len(rows) != 1:
        raise ValueError(f'{BODIES["TANK"][0]} 不是一个挂点的布局')
    main = _as_sgo(ap_mount(game)) if l.ap_gun else None
    for key in ('mission_setup', 'vehicle_setup'):
        guns = members.get(key)
        if not isinstance(guns, list) or len(guns) < 3 or not isinstance(guns[2], list) or len(guns[2]) != 1:
            raise ValueError(f'{BODIES["TANK"][0]} 的 {key} 不是一门主炮的布局')
        if str(guns[2][0][0]).lower() != HE_GUN:
            raise ValueError(f'{BODIES["TANK"][0]} 的 {key} 主炮不是 {HE_GUN}（被别的 MOD 改过？）')
        if main is not None:
            guns[2][0] = main
        beside = [x.value if isinstance(x, sgo.Float) else x for x in guns[2][0][1]]
        for name, rounds in l.pylons:
            guns[2].append([_weapon(store_file(name, rounds)), _as_sgo(_store_params(name, beside))])
    members['vehicle_weapon_setting'] = rows + [list(rows[0]) for _ in l.pylons]
    resource = members.get('resource')
    if isinstance(resource, list):
        for path in ([AP_GUN] if l.ap_gun else []) + [_weapon(store_file(n, r)) for n, r in l.pylons]:
            if path not in [str(x).lower() for x in resource]:
                resource.append(path)
    return sgo.write_depth_first(version, members)


def jet_sgo(root: str | None, game: rootcpk.Game, l: Loadout) -> bytes:
    """The installed jet of `l.body` with its weapon list rebuilt from `l`: guns, pylons, fuel fourth, four holders at
    least (an empty holder is the stock 0.0 entry: the Heron YG10's missile has one)."""
    base = BODIES[l.body][0]
    data = _source(root, game, 'OBJECT', base)
    if data is None:
        raise ValueError(f'{base} 还没有安装：先用安装器选 1 安装')
    version, members = sgo.read(data)
    if l.body in fixed_wing.LOADOUTS:
        # A peer can ask for a new loadout before the next full install.
        # A matching legacy source is safe once both setup marks agree.
        fixed_wing.assign(members, fixed_wing.LOADOUTS[l.body])
    setup, rows = members['mission_setup'], members['vehicle_weapon_setting']
    guns = setup[3]
    if [str(g[0]).lower() for g in guns[:2]] != list(GUN_FILES) or not any(
            isinstance(g, list) and str(g[0]).lower() == FUEL for g in guns):
        raise ValueError(f'{base} 不是插件战机的武器表（机炮 L / R 与油箱）')
    gun_rows = rows[:2]
    fuel = next(g for g in guns if isinstance(g, list) and str(g[0]).lower() == FUEL)
    fuel_at = [i for i, g in enumerate(guns) if isinstance(g, list) and str(g[0]).lower() == FUEL][0]
    fuel_row = rows[fuel_at]
    weapons = list(guns[:2]) + [[_weapon(store_file(n, r)), _as_sgo(_store_params(n))] for n, r in l.pylons]
    # The pylons hang where the jet's own stores hang (its first store holder: vcobjects.jet_weapon_bones, the model's
    # hp_store, not the guns' hp_gun: pylib/jet_hardpoints.py); a jet without one, where its guns do.
    store_row = next((rows[i] for i, g in enumerate(guns) if i >= 2 and i != fuel_at and isinstance(g, list)), gun_rows[0])
    w_rows = list(gun_rows) + [list(store_row) for _ in l.pylons]
    while len(weapons) < FUEL_AT:
        weapons.append(sgo.Float(struct.pack('<f', 0.0)))
        w_rows.append(list(gun_rows[0]))
    weapons.insert(FUEL_AT, fuel)
    w_rows.insert(FUEL_AT, fuel_row)
    setup[3] = weapons
    members['vehicle_weapon_setting'] = w_rows
    if 'vehicle_setup' in members:
        members['vehicle_setup'][3] = weapons
    return sgo.write_depth_first(version, members)


def check_vehicle(made: bytes, base: bytes, l: Loadout) -> None:
    """A loaded vehicle retains its base apart from the player-aircraft factory migration, weapons, holders and tank
    preloads. The weapon list and the holders agree, and hold the guns, the pylons and (a jet) the fuel tank fourth."""
    a, b = sgo.load(data=made), sgo.load(data=base)
    if l.body in fixed_wing.LOADOUTS:
        fixed_wing.assign(b, fixed_wing.LOADOUTS[l.body])
    assert set(a) == set(b), 'same members'
    tank = BODIES[l.body][2]
    at = 2 if tank else 3
    for key in a:
        if key in ('mission_setup', 'vehicle_setup'):
            assert a[key][:at] == b[key][:at] and a[key][at + 1:] == b[key][at + 1:], key
            assert len(a[key][at]) == len(a['vehicle_weapon_setting']), f'{key}: a weapon a holder'
        elif key in ('vehicle_weapon_setting', 'resource'):
            continue
        else:
            assert a[key] == b[key], key
    weapons = [w[0].lower() if isinstance(w, list) else None for w in a['mission_setup'][at]]
    stores = [_weapon(store_file(n, r)) for n, r in l.pylons]
    if tank:
        assert weapons == [AP_GUN if l.ap_gun else HE_GUN] + stores, weapons
    else:
        assert weapons[:2] == list(GUN_FILES) and weapons[FUEL_AT] == FUEL, weapons
        assert [w for i, w in enumerate(weapons) if i >= 2 and i != FUEL_AT and w] == stores, weapons
        assert len(weapons) >= 4, 'the 506 builds four holders without the plugin'


def menu_files(name: str) -> list[str]:
    """The menu model files (pylib/menu_graft.py: the merged archive and its callouts) a wanted_files name comes with:
    a loaded mech's or jet's; [] for a soldier and a tank (nothing to graft: its rounds leave from the main gun)."""
    import menu_graft
    what = decode_name(name)
    if not what or what[0] != 'lo' or what[1].ground is not None or (what[1].mech is None and BODIES[what[1].body][2]):
        return []
    return [menu_graft.archive_rel(name), menu_graft.callouts_rel(name)]


def _menu_model(root: str | None, game: rootcpk.Game, file: str, made: bytes, l: Loadout) -> dict[str, bytes]:
    """`file`'s merged menu model and callouts (pylib/menu_graft.py), from its battle file `made`."""
    import menu_graft
    import menu_model
    import vcobjects as vc

    def read(folder: str, name: str) -> bytes | None:
        return _source(root, game, folder, name)
    members = menu_model.members_of(made)
    if l.mech is not None:
        slots = [(s, mech_parts.row_of(mech_parts.WEAPON_BY[t], s), mech_parts.weapon_path(mech_parts.WEAPON_BY[t], s))
                 for s, t in enumerate(l.mech.weapons) if t]
        return menu_graft.mech(read, file, members, slots)
    weapons = members['mission_setup'][3]
    stores = [(k, vc.store_of(w[0])[0]) for k, w in enumerate(weapons)
              if isinstance(w, list) and w and isinstance(w[0], str) and vc.store_of(w[0])]
    return menu_graft.jet(read, file, members, stores)


def _build_one(root: str | None, game: rootcpk.Game, file: str, out: dict[str, bytes]) -> dict[str, bytes]:
    """`file` (a wanted_files name), its menu model files (menu_files) and the pylon weapons it carries that neither the
    disk nor `out` has yet. Only the unified file's menu key names the merged model: its battle keys are the battle
    file's (menu_preview.check)."""
    import menu_graft
    import menu_preview
    what = decode_name(file)
    if what[0] == 'npc':
        return {'OBJECT/' + file: soldier_file(game, *what[1:])}
    l = what[1]
    if l.mech is not None:   # the frame with its setup (pylib/mech_parts.py); its weapons are the game's own
        made = mech_parts.mech_sgo(game, l.mech)
        mech_parts.check_sgo(made, game.read('OBJECT', l.mech.frame_file()), l.mech)
        one = _menu_model(root, game, file, made, l)
        one['OBJECT/' + file] = menu_preview.unify_vehicle(game, file, made, root, menu_graft.menu_model_ref(file))
        return one
    if l.ground is not None:   # the hull with its setup (pylib/ground_parts.py); its weapons are the game's own
        read = ground_parts.reader(game, root and os.path.join(root, 'Mods'))
        made = ground_parts.ground_sgo(read, l.ground)
        ground_parts.check_sgo(made, read('OBJECT', l.ground.hull_row().file), l.ground)
        # Battle only: the room previews the hull's own file (src/room_preview_logic.h), and a hull without a CAS (the
        # Titan's) could not carry the menu keys anyway (pylib/menu_model.py menu_problems).
        return {'OBJECT/' + file: made}
    tank = BODIES[l.body][2]
    made = tank_sgo(root, game, l) if tank else jet_sgo(root, game, l)
    check_vehicle(made, _source(root, game, 'OBJECT', BODIES[l.body][0]), l)
    # A unified model file (docs/re/unified-model-re.md): a jet's base already is one (pylib/vcobjects.py jet_sgo).
    if tank:
        one = {'OBJECT/' + file: menu_preview.unify_vehicle(game, file, made, root)}
    else:
        one = _menu_model(root, game, file, made, l)
        one['OBJECT/' + file] = menu_preview.unify_vehicle(game, file, made, root, menu_graft.menu_model_ref(file))
    for name, rounds in l.pylons:
        weapon = store_file(name, rounds)
        there = root and os.path.isfile(os.path.join(root, 'Mods', 'WEAPON', weapon))
        if not there and 'WEAPON/' + weapon not in out and 'WEAPON/' + weapon not in one:
            import vcobjects as vc
            one['WEAPON/' + weapon] = vc.store_sgo(game, weapon)
    return one


def build(root: str | None, ini_text: str, game: rootcpk.Game | None = None, pending: list[str] = (),
          errors: dict[str, str] | None = None) -> dict[str, bytes]:
    """Every file this tool writes, {path under Mods: bytes}: the ini's (and the pending list's) coloured soldiers and
    loaded vehicles, and the pylon weapons they carry that are not on disk yet.
    `errors`: given, a file that cannot be made is left out (with its weapons) and its name -> why recorded there, the
    others made all the same: one name the host listed for a jet this machine has not installed (jet_sgo: not
    installed yet) must not stop every coloured soldier of this machine's own presets. Without it the first one raises."""
    return build_named(root, wanted_files(ini_text, pending), game, errors)


def missing_names(root: str, ini_text: str, pending: list[str] = ()) -> list[str]:
    """The wanted_files names with no file under Mods/OBJECT yet: all the headless generator (installer.py
    loadout-generate) makes. A name says what its file holds, so one already there is already right; one whose menu model
    files (menu_files) are not there yet is made again."""
    return [n for n in wanted_files(ini_text, pending)
            if not all(os.path.isfile(os.path.join(root, 'Mods', *rel.split('/'))) for rel in ['OBJECT/' + n, *menu_files(n)])]


def build_named(root: str | None, names: list[str], game: rootcpk.Game | None = None,
                errors: dict[str, str] | None = None) -> dict[str, bytes]:
    """build for these wanted_files names (none: nothing read, not even Root.cpk's index)."""
    if not names:
        return {}
    game = game or (rootcpk.Game(root) if root else rootcpk.default())
    out: dict[str, bytes] = {}
    for file in names:
        try:
            one = _build_one(root, game, file, out)
        except Exception as e:   # reported to the caller by name, never dropped silently
            if errors is None:
                raise
            errors[file] = f'{type(e).__name__}: {e}'
            continue
        out.update(one)
    return out


def install(root: str, files: dict[str, bytes], keep: list[str] = ()) -> list[str]:
    """Writes `files` (build) as this tool's, each one only when it is not already exactly that (every install and every
    menu-7 save rebuilds them: an unchanged file is not rewritten); what it wrote before and does not now is released,
    but for `keep` (build's errors, as OBJECT/ paths: wanted still, only not made this time: the copy on disk stays).
    A pylon weapon another tool already wrote is only recorded as needed. Returns the paths written."""
    led = ledger.Ledger(root)
    held = set()
    for rel in keep:   # a kept vehicle keeps the pylon weapons it carries
        held.add(ledger.key(rel))
        held |= {ledger.key(m) for m in menu_files(rel.split('/')[-1])}   # and its menu model
        what = decode_name(rel.split('/')[-1])
        for name, rounds in (what[1].pylons if what and what[0] == 'lo' else []):
            held.add(ledger.key('WEAPON/' + store_file(name, rounds)))
    before = set(led.owned_by(OWNER)) - held
    paths = []
    for rel, data in files.items():
        if sha256_file(led.disk(rel)) == sha256(data) and (ledger.key(rel) in before or led.owners(rel)):
            if ledger.key(rel) not in before:
                led.need(OWNER, rel)
            continue
        led.put(OWNER, rel, data, written=paths)
    needed = _need_pylons(led, files)
    led.release(OWNER, sorted(before - {ledger.key(rel) for rel in files} - needed))
    return paths


def _need_pylons(led: ledger.Ledger, files: dict[str, bytes]) -> set[str]:
    """The pylon weapons a loaded vehicle of `files` carries that another tool wrote (tools/make_jets.py,
    make_stock_stores.py): needed by this one too, so releasing theirs never pulls one from under it. Their ledger keys."""
    needed = set()
    for rel in files:
        what = decode_name(rel.split('/')[-1]) if rel.upper().startswith('OBJECT/') else None
        for name, rounds in (what[1].pylons if what and what[0] == 'lo' else []):
            weapon = 'WEAPON/' + store_file(name, rounds)
            if weapon not in files and os.path.isfile(led.disk(weapon)):
                led.need(OWNER, weapon)
                needed.add(ledger.key(weapon))
    return needed


def install_new(root: str, files: dict[str, bytes]) -> list[str]:
    """Writes the `files` (build_named) whose names are still free, each to a temporary file renamed onto its name
    (ledger.put_new): never a file overwritten or deleted, nothing released, so the game may be running. Returns the
    paths written."""
    led = ledger.Ledger(root)
    paths = [p for p in (led.put_new(OWNER, rel, data) for rel, data in files.items()) if p]
    _need_pylons(led, files)
    return paths


def stale(root: str, ini_text: str, pending: list[str] = ()) -> list[str]:
    """This tool's generated files (by the ledger: never a file it does not own) that neither the ini nor the pending list
    names any more, with the pylon weapons only such vehicles carried: what a room's pre-sync and old configurations
    leave behind (the plugin preloads only what its configuration, the room host's list and the pending list name,
    src/support_variants.h). Ledger keys, sorted."""
    led = ledger.Ledger(root)
    keep: set[str] = set()
    for name in wanted_files(ini_text, pending):
        keep.add(ledger.key('OBJECT/' + name))
        keep |= {ledger.key(m) for m in menu_files(name)}
        what = decode_name(name)
        for store, rounds in (what[1].pylons if what and what[0] == 'lo' else []):
            keep.add(ledger.key('WEAPON/' + store_file(store, rounds)))
    return sorted(k for k in led.owned_by(OWNER) if k not in keep)


def remove_stale(root: str, ini_text: str, pending: list[str] = ()) -> tuple[list[str], list[str]]:
    """stale's files released (ledger.release: deleted when no other tool needs them and nobody changed them since):
    (deleted, kept changed). The game must not be running (it may have them preloaded)."""
    gone = stale(root, ini_text, pending)
    return ledger.Ledger(root).release(OWNER, gone) if gone else ([], [])


def remove(root: str) -> tuple[list[str], list[str]]:
    """Releases this tool's files: (deleted, kept changed)."""
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def pending_path(root: str) -> str:
    return os.path.join(root, 'Mods', 'Plugins', PENDING)


def read_pending(root: str) -> list[str]:
    """The names the plugin listed (src/support_variants.cpp NoteMissingVariant); undecodable lines are ignored."""
    path = pending_path(root)
    if not os.path.isfile(path):
        return []
    with open(path, encoding='utf-8', errors='replace') as f:
        return [line.strip() for line in f if line.strip()]


def clear_pending(root: str, made: dict[str, bytes]) -> list[str]:
    """Drops from the pending list every name now made (or one no file can be made from); returns the names dropped."""
    path = pending_path(root)
    names = read_pending(root)
    if not names:
        return []
    keep = [n for n in names if decode_name(n) and 'OBJECT/' + n.upper() not in made]
    gone = [n for n in names if n not in keep]
    if keep:
        atomic_write(path, ''.join(n + '\r\n' for n in keep).encode('utf-8'))
    else:
        os.remove(path)
    return gone


# ------------------------------------------------------------------------------------------------ the editor


def put(text: str, key: str, value: str) -> str:
    import support_config
    return support_config.put(text, key, value)


def describe(soldiers: list[Soldier]) -> str:
    parts = []
    for i in range(0, len(soldiers), 4):
        squad = soldiers[i:i + 4]
        parts.append('[' + tr('、', ', ').join(kind_label(k) + ('' if look == (STOCK, STOCK) else f'@{_colour_text(look[0])}:{_colour_text(look[1])}')
                                     + (f'#{two[0]}:{two[1]}' if two else '') + (f'+{carried}' if carried else '')
                                     for k, look, carried, two in squad) + ']')
    return ' '.join(parts)


def describe_vehicle(l: Loadout | None) -> str:
    if l is None:
        return tr('（原版挂载）', '(stock stores)')
    if l.mech is not None:
        return describe_mech(l.mech)
    if l.ground is not None:
        return describe_ground(l.ground)
    head =([tr('主炮 ', 'main gun ') + (tr('90mm 滑膛炮（AP，30 发）', '90mm smoothbore (AP, 30 rounds)') if l.ap_gun else
                                       tr('105mm 榴弹炮（HE，25 发）', '105mm howitzer (HE, 25 rounds)'))] if BODIES[l.body][2]
            else [tr('机炮', 'guns')])
    return tr('，', ', ').join(head + [tr(f'挂点{i + 1} ', f'pylon {i + 1} ') + f'{store_label(n)}×{r}' for i, (n, r) in enumerate(l.pylons)])


def summary(text: str) -> str:
    rows = [tr('  小队预设（游戏外编辑，呼叫时套用；空 = 该单位自己的兵员）：',
               '  Squad presets (edited outside the game, applied when called; empty = the unit\'s own soldiers):')]
    for i, key in enumerate(SEATS, 1):
        value = get(text, 'SupportPreset_' + key)
        try:
            soldiers = parse_preset(value, SEATS[key])
            shown = describe(soldiers) if soldiers else tr('（默认兵员）', '(default soldiers)')
        except Invalid as e:
            shown = tr(f'（无效，插件按默认兵员：{e}）', f'(not valid, the plugin uses the default soldiers: {e})')
        rows.append(f'  {i:2d}. {label(key)} ({key}, ' + tr(f'{SEATS[key]} 座', f'{SEATS[key]} seats') + f'): {shown}')
    rows.append(tr('  载具挂载（战前配置每个挂点的武器）：', '  Vehicle stores (each pylon\'s weapon, set before the battle):'))
    for i, key in enumerate(ACTIVE_VEHICLE_KEYS, 1):
        try:
            l = parse_vehicle(get(text, 'SupportVehicle_' + key), VEHICLE_KEYS[key])
            shown = describe_vehicle(l) if l else tr('（默认）', '(default) ') + describe_vehicle(default_vehicle(VEHICLE_KEYS[key]))
        except Invalid as e:
            shown = tr(f'（无效，插件按原版挂载：{e}）', f'(not valid, the plugin uses the stock stores: {e})')
        rows.append(f'   v{i}. {vehicle_label(key)} ({key}): {shown}')
    rows.append(tr('  乘员颜色（载具驾驶员 / 机组 / 飞行员；空 = 用默认，默认空 = 原色）：',
                   '  Crew colours (vehicle drivers / crews / pilots; empty = the default, an empty default = stock):'))
    for i, key in enumerate(CREW_KEYS, 1):
        rows.append(f'   c{i}. {_crew_label(key)} ({crew_key(key)}): {_describe_crew(text, key)}')
    return '\n'.join(rows)


def _crew_label(key: str) -> str:
    if is_zh():
        return CREW_LABELS.get(key) or VEHICLE_LABELS.get(key) or LABELS.get(key, key)
    return CREW_LABELS_EN.get(key) or VEHICLE_LABELS_EN.get(key) or LABELS_EN.get(key, key)


def _describe_crew(text: str, key: str) -> str:
    try:
        look = parse_crew(get(text, crew_key(key)))
    except Invalid as e:
        return tr(f'（无效，插件按默认：{e}）', f'(not valid, the plugin uses the default: {e})')
    if look is None:
        return tr('（原色）', '(stock)') if key == '' else tr('（默认）', '(default)')
    return tr('原色', 'stock') if look == (STOCK, STOCK) else \
        tr(f'主色 {_colour_text(look[0])}，副色 {_colour_text(look[1])}', f'main {_colour_text(look[0])}, second {_colour_text(look[1])}')


def crew_help() -> str:
    return tr('  写法：RRGGBB 或 RRGGBB:RRGGBB（主色:副色，X = 原色；只写 X = 原色、不用默认）；直接回车 = 不改；- = 清除（用默认）。',
              '  Write RRGGBB or RRGGBB:RRGGBB (main:second, X = stock; X alone = stock, not the default); just Enter = no '
              'change; - = clear (use the default).')


def edit_crew(text: str, key: str, ask: Callable[[str], str]) -> str:
    """One crew's colours (SupportCrewColour[_<KEY>]): only a value the plugin accepts is written."""
    print(crew_help())
    value = ask(tr(f'{_crew_label(key)} 乘员颜色 = ', f'{_crew_label(key)} crew colour = ')).strip()
    if not value:
        return text
    if value == '-':
        return put(text, crew_key(key), '')
    look = parse_crew(value)
    text = put(text, crew_key(key), format_crew(look))
    assert parse_crew(get(text, crew_key(key))) == look   # what the plugin reads back
    return text


def preset_help() -> str:
    kinds = ' '.join(f'{n}={kind_label(n)}' for n in KIND_NAMES)
    return tr('  写法：兵种[@主色[:副色]][#右手:左手][*人数]，逗号分隔，按座位顺序，每 4 人第一位是队长。\n'
              f'  兵种：{kinds}\n'
              '  颜色：6 位十六进制 RRGGBB（如 1E3A8A），X = 保留原色；例：lance@1E3A8A*4,cannon*4,rifle@X:FFFFFF*4\n'
              '  剑兵左右手：#右手行号:左手行号（武器表行号，任意重装手持武器），例：pilebanker#715:773*4（爆破长枪 + 德克斯特霰弹：冲跳）\n'
              '  直接回车 = 不改；输入 - = 清除（恢复该单位默认兵员）。',
              '  Write CLASS[@MAIN[:SECOND]][#RIGHT:LEFT][*COUNT], comma separated, in seat order; the first of every 4 leads them.\n'
              f'  Classes: {kinds}\n'
              '  Colours: 6 hex digits RRGGBB (like 1E3A8A), X = keep stock; e.g. lance@1E3A8A*4,cannon*4,rifle@X:FFFFFF*4\n'
              '  A Fencer\'s hands: #RIGHT:LEFT weapon table rows (any Fencer hand weapon), e.g. pilebanker#715:773*4 (spear + shotgun: dash-jump)\n'
              '  Just Enter = no change; - = clear (the unit\'s default soldiers).')


def _pick(ask: Callable[[str], str], options: list[tuple[str, str]], prompt: str) -> str:
    for i, (_, shown) in enumerate(options, 1):
        print(f'    {i}. {shown}')
    got = ask(prompt).strip()
    if not got.isdigit() or not 1 <= int(got) <= len(options):
        raise Invalid(tr(f'没有第 {got} 项', f'there is no item {got}'))
    return options[int(got) - 1][0]


def _mech_label(part: object) -> str:
    return part.labels[1] if is_zh() else part.labels[0]


def describe_mech(m: mech_parts.Mech) -> str:
    req = mech_parts.REQUEST_BY[m.request]
    frame = mech_parts.FRAME_BY[m.frame or req.frame]
    core = mech_parts.CORE_BY[m.core or req.core]
    slots = [tr(mech_parts.SLOT_LABELS[i][1], mech_parts.SLOT_LABELS[i][0]) + ' '
             + (_mech_label(mech_parts.WEAPON_BY[t]) if t else tr('空', 'empty')) for i, t in enumerate(m.weapons)]
    return tr('，', ', ').join([tr('配装模板 ', 'template ') + _mech_label(req), tr('机体 ', 'frame ') + _mech_label(frame), *slots,
                               tr('核心 ', 'core ') + _mech_label(core)])


def edit_mech(text: str, key: str, ask: Callable[[str], str]) -> str:
    """The mech's seven fields (pylib/mech_parts.py), until an empty answer. Writes only a loadout the plugin accepts."""
    try:
        l = parse_vehicle(get(text, 'SupportVehicle_' + key), 'MECH')
    except Invalid:
        l = None
    m = l.mech if l is not None else None
    changed = False
    while True:
        name = custom_request_name('SC' if is_zh() else 'EN', 'mech')
        print(f'  {name}: ' + (describe_mech(m) if m else tr('（未配置）', '(not configured)')))
        pick = ask(tr('r 换配装模板；f 机体；1-4 武器槽（右臂 / 左臂 / 右肩 / 左肩）；c 核心；s 清除配装；回车保存并返回：',
                      'r template; f frame; 1-4 a weapon slot (right arm / left arm / right shoulder / left shoulder); c core; '
                      's clear loadout; Enter to save and go back: ')).strip().lower()
        if not pick:
            if changed and m:
                text = put(text, 'SupportVehicle_' + key, mech_parts.format_mech(m))
                assert parse_vehicle(get(text, 'SupportVehicle_' + key), 'MECH') == Loadout('MECH', mech=m)
            return text
        try:
            if pick == 's':
                return put(text, 'SupportVehicle_' + key, '')
            if pick == 'r':
                token = _pick(ask, [(r.token, f'{_mech_label(r)}  Lv{r.level:g}') for r in mech_parts.REQUESTS],
                              tr('哪个配装模板（编号）：', 'Which loadout template (number): '))
                req = mech_parts.REQUEST_BY[token]
                if m is None:
                    m = mech_parts.Mech(token, weapons=tuple('' if s == mech_parts.NONE else s for s in req.slots))
                else:   # what no longer fits its level cleared; nothing left: its stock weapons
                    weapons = tuple(t if t and mech_parts.allowed(mech_parts.WEAPON_BY[t], i, req) else ''
                                    for i, t in enumerate(m.weapons))
                    if not any(weapons):
                        weapons = tuple('' if s == mech_parts.NONE else s for s in req.slots)
                    core = m.core if m.core and mech_parts.core_allowed(mech_parts.CORE_BY[m.core], req) else ''
                    m = mech_parts.Mech(token, m.frame, weapons, core)
                changed = True
                continue
            if m is None:
                raise Invalid(tr('先选配装模板（r）', 'pick the loadout template first (r)'))
            req = mech_parts.REQUEST_BY[m.request]
            if pick == 'f':
                options = [('', tr('（请求自己的）', '(the request\'s own)'))] + [(f.token, _mech_label(f)) for f in mech_parts.FRAMES]
                candidate = mech_parts.Mech(m.request, _pick(ask, options, tr('哪个机体（编号）：', 'Which frame (number): ')),
                                            m.weapons, m.core)
            elif pick == 'c':
                options = [('', tr('（请求自己的）', '(the request\'s own)'))] + [
                    (c.token, f'{_mech_label(c)}  Lv{c.level:g}') for c in mech_parts.CORES if mech_parts.core_allowed(c, req)]
                candidate = mech_parts.Mech(m.request, m.frame, m.weapons, _pick(ask, options, tr('哪个核心（编号）：', 'Which core (number): ')))
            elif pick in ('1', '2', '3', '4'):
                slot = int(pick) - 1
                options = [('', tr('（空）', '(empty)'))] + [
                    (w.token, f'{_mech_label(w)}  Lv{w.level:g}') for w in mech_parts.WEAPONS if mech_parts.allowed(w, slot, req)]
                weapons = list(m.weapons)
                weapons[slot] = _pick(ask, options, tr('装什么（编号）：', 'Which weapon (number): '))
                candidate = mech_parts.Mech(m.request, m.frame, tuple(weapons), m.core)
            else:
                raise Invalid(tr(f'不认识“{pick}”', f'"{pick}" is not a choice'))
            try:
                mech_parts.check(candidate)
            except mech_parts.Invalid as e:
                raise Invalid(tr(e.args[0], e.args[1])) from None
            m = candidate
            changed = True
        except Invalid as e:
            print(tr(f'  未修改：{e}', f'  Not changed: {e}'))


def describe_ground(g: ground_parts.Ground) -> str:
    req, h, e = ground_parts.REQUEST_BY[g.request], g.hull_row(), g.engine_row()
    names = ground_parts.SLOT_LABELS[h.family]
    slots = [tr(names[i][1], names[i][0]) + ' '
             + (_mech_label(ground_parts.WEAPON_BY[g.weapon_in(i)]) if g.weapon_in(i) else tr('空', 'empty'))
             for i in range(ground_parts.SLOT_COUNT) if h.slots[i]]
    return tr('，', ', ').join([tr('配装模板 ', 'template ') + _mech_label(req), tr('车体 ', 'hull ') + _mech_label(h), *slots,
                               tr('引擎 ', 'engine ') + _mech_label(e)])


def edit_ground(text: str, key: str, ask: Callable[[str], str]) -> str:
    """A ground vehicle's / Depth Crawler's seven fields (pylib/ground_parts.py), until an empty answer. Only the parts of
    its own kind are offered; writes only a loadout the plugin accepts."""
    body = VEHICLE_KEYS[key]
    family = GROUND_FAMILY[body]
    try:
        l = parse_vehicle(get(text, 'SupportVehicle_' + key), body)
    except Invalid:
        l = None
    g = l.ground if l is not None else None
    changed = False
    while True:
        name = custom_request_name('SC' if is_zh() else 'EN', family)
        print(f'  {name}: ' + (describe_ground(g) if g else tr('（未配置）', '(not configured)')))
        pick = ask(tr('r 换配装模板；h 车体；1-4 武器槽；e 引擎；s 清除配装；回车保存并返回：',
                      'r template; h hull; 1-4 a weapon slot; e engine; s clear loadout; Enter to save and go back: ')).strip().lower()
        if not pick:
            if changed and g:
                text = put(text, 'SupportVehicle_' + key, ground_parts.format_ground(g))
                assert parse_vehicle(get(text, 'SupportVehicle_' + key), body) == Loadout(body, ground=g)
            return text
        try:
            if pick == 's':
                return put(text, 'SupportVehicle_' + key, '')
            if pick == 'r':
                token = _pick(ask, [(r.token, f'{_mech_label(r)}  Lv{r.level:g}') for r in ground_parts.REQUESTS
                                    if ground_parts.family_of(r) == family],
                              tr('哪个配装模板（编号）：', 'Which loadout template (number): '))
                req = ground_parts.REQUEST_BY[token]
                if g is None:
                    g = ground_parts.stock(req)
                else:   # what no longer fits its level cleared
                    hull = g.hull if g.hull and ground_parts.hull_allowed(ground_parts.HULL_BY[g.hull], req) else ''
                    h = ground_parts.HULL_BY[hull] if hull else ground_parts.hull_of_request(req)
                    weapons = tuple(t if t and ground_parts.allowed(ground_parts.WEAPON_BY[t], i, h, req) else ''
                                    for i, t in enumerate(g.weapons))
                    engine = g.engine if g.engine and ground_parts.engine_allowed(ground_parts.ENGINE_BY[g.engine], req) else ''
                    g = ground_parts.Ground(token, hull, weapons, engine)
                changed = True
                continue
            if g is None:
                raise Invalid(tr('先选配装模板（r）', 'pick the loadout template first (r)'))
            req = ground_parts.REQUEST_BY[g.request]
            if pick == 'h':
                options = [('', tr('（请求自己的）', '(the request\'s own)'))] + [
                    (h.token, f'{_mech_label(h)}  Lv{h.level:g}') for h in ground_parts.HULLS if ground_parts.hull_allowed(h, req)]
                hull = _pick(ask, options, tr('哪个车体（编号）：', 'Which hull (number): '))
                h = ground_parts.HULL_BY[hull] if hull else ground_parts.hull_of_request(req)
                weapons = tuple(t if t and ground_parts.fits(ground_parts.WEAPON_BY[t], i, h) else ''
                                for i, t in enumerate(g.weapons))   # what the new hull cannot mount: as it comes
                candidate = ground_parts.Ground(g.request, hull, weapons, g.engine)
            elif pick == 'e':
                options = [('', tr('（车体自己的）', '(the hull\'s own)'))] + [
                    (e.token, f'{_mech_label(e)}  {e.power_kw:g} kW  Lv{e.level:g}') for e in ground_parts.ENGINES
                    if ground_parts.engine_allowed(e, req)]
                candidate = ground_parts.Ground(g.request, g.hull, g.weapons, _pick(ask, options, tr('哪个引擎（编号）：', 'Which engine (number): ')))
            elif pick in ('1', '2', '3', '4'):
                slot, h = int(pick) - 1, g.hull_row()
                options = [('', tr('（原样）', '(as it comes)'))] + [
                    (w.token, f'{_mech_label(w)}  Lv{w.level:g}') for w in ground_parts.WEAPONS if ground_parts.allowed(w, slot, h, req)]
                if len(options) == 1:
                    raise Invalid(tr('这个车体的这个槽不能换武器', 'this hull\'s slot takes no other weapon'))
                weapons = list(g.weapons)
                weapons[slot] = _pick(ask, options, tr('装什么（编号）：', 'Which weapon (number): '))
                candidate = ground_parts.Ground(g.request, g.hull, tuple(weapons), g.engine)
            else:
                raise Invalid(tr(f'不认识“{pick}”', f'"{pick}" is not a choice'))
            try:
                ground_parts.check(candidate, family)
            except ground_parts.Invalid as e:
                raise Invalid(tr(e.args[0], e.args[1])) from None
            g = candidate
            changed = True
        except Invalid as e:
            print(tr(f'  未修改：{e}', f'  Not changed: {e}'))


def edit_vehicle(text: str, key: str, ask: Callable[[str], str]) -> str:
    """载具 → 挂点 → 武器: one vehicle's pylons, until an empty answer. Writes only a loadout the plugin accepts."""
    body = VEHICLE_KEYS[key]
    if body == 'MECH':
        return edit_mech(text, key, ask)
    if body in GROUND_FAMILY:
        return edit_ground(text, key, ask)
    _, most, tank = BODIES[body]
    try:
        l = parse_vehicle(get(text, 'SupportVehicle_' + key), body) or default_vehicle(body)
    except Invalid:
        l = Loadout(body)
    allowed = [(s[1], f'{s[1]}  {store_label(s[1])}') for s in LOAD_STORES if (s[5] if tank else s[4])]
    changed = False
    while True:
        print(f'  {vehicle_label(key)}: {describe_vehicle(l)}')
        menu = tr('编号 = 改那个挂点；a 加挂点；d 删最后一个挂点；' + ('g 换主炮（HE / AP）；' if tank else 'g 只带机炮（清空挂点）；') +
                  's 恢复默认；回车保存并返回：',
                  'A number = change that pylon; a add a pylon; d delete the last pylon; '
                  + ('g switch the main gun (HE / AP); ' if tank else 'g guns only (clear the pylons); ')
                  + 's back to the default; Enter to save and go back: ')
        pick = ask(menu).strip().lower()
        if not pick:
            if changed:
                text = put(text, 'SupportVehicle_' + key, format_vehicle(l))
                assert parse_vehicle(get(text, 'SupportVehicle_' + key), body) == l   # what the plugin reads back
            return text
        try:
            if pick == 's':
                return put(text, 'SupportVehicle_' + key, '')
            if pick == 'g':
                if tank:
                    l.ap_gun = not l.ap_gun
                else:
                    l.pylons = []
                changed = True
                continue
            if pick == 'd':
                l.pylons = l.pylons[:-1]
                changed = True
                continue
            if pick == 'a' or (pick.isdigit() and 1 <= int(pick) <= len(l.pylons)):
                if pick == 'a' and len(l.pylons) >= most:
                    raise Invalid(tr(f'最多 {most} 个挂点', f'at most {most} pylons'))
                name = _pick(ask, allowed, tr('挂什么（编号）：', 'Which store (number): '))
                rounds = ask(tr('数量（', 'Count (') + ' '.join(map(str, ROUND_COUNTS)) + tr('）：', '): ')).strip()
                if not rounds.isdigit() or int(rounds) not in ROUND_COUNTS:
                    raise Invalid(tr(f'数量“{rounds}”不在可选范围内', f'count "{rounds}" is not one of the choices'))
                pylon = (name, int(rounds))
                pylons = l.pylons + [pylon] if pick == 'a' else [pylon if i == int(pick) - 1 else p for i, p in enumerate(l.pylons)]
                candidate = Loadout(body, l.ap_gun, pylons)
                if not within_payload(candidate):   # the plugin would refuse it: over the jet's weight
                    raise Invalid(tr(f'挂载共重 {mass_kg(candidate)} kg，超过该机可挂的 {PAYLOAD_KG[body]} kg',
                                     f'the stores weigh {mass_kg(candidate)} kg, more than the {PAYLOAD_KG[body]} kg this jet can carry'))
                l.pylons = pylons
                changed = True
                continue
            raise Invalid(tr(f'不认识“{pick}”', f'"{pick}" is not a choice'))
        except Invalid as e:
            print(tr(f'  未修改：{e}', f'  Not changed: {e}'))


def edit(text: str, ask: Callable[[str], str]) -> str:
    """The loadout menu: `ask(prompt) -> str` until an empty answer. Returns the edited text (validated values only)."""
    while True:
        print(summary(text))
        pick = ask(tr('输入编号编辑小队预设，v编号编辑载具挂载（如 v1），c编号编辑乘员颜色（如 c1），回车返回：',
                      'Enter a number to edit a squad preset, v and a number a vehicle\'s stores (like v1), c and a number '
                      'a crew\'s colours (like c1), Enter to go back: ')).strip().lower()
        if not pick:
            return text
        try:
            if pick.isdigit() and 1 <= int(pick) <= len(SEATS):
                key = list(SEATS)[int(pick) - 1]
                print(preset_help())
                value = ask(tr(f'{LABELS[key]}（最多 {SEATS[key]} 人）= ', f'{LABELS_EN[key]} (at most {SEATS[key]}) = ')).strip()
                if not value:
                    continue
                if value == '-':
                    text = put(text, 'SupportPreset_' + key, '')
                    continue
                text = put(text, 'SupportPreset_' + key, format_preset(parse_preset(value, SEATS[key])))
            elif pick.startswith('v') and pick[1:].isdigit() and 1 <= int(pick[1:]) <= len(ACTIVE_VEHICLE_KEYS):
                text = edit_vehicle(text, ACTIVE_VEHICLE_KEYS[int(pick[1:]) - 1], ask)
            elif pick.startswith('c') and pick[1:].isdigit() and 1 <= int(pick[1:]) <= len(CREW_KEYS):
                text = edit_crew(text, CREW_KEYS[int(pick[1:]) - 1], ask)
            else:
                raise Invalid(tr(f'不认识“{pick}”', f'"{pick}" is not a choice'))
        except Invalid as e:
            print(tr(f'  未修改：{e}', f'  Not changed: {e}'))


def main(argv: list[str]) -> int:
    args = [a for a in argv if not a.startswith('--')]
    root = args[0] if args else rootcpk.DEFAULT_GAME
    if '--remove' in argv:
        deleted, kept = remove(root)
        for path in deleted:
            print('删除', path)
        for path in kept:
            print('保留（已被别人改过）', path)
        return 0
    ini = os.path.join(root, 'Mods', 'Plugins', 'EDF6VehicleCrew.ini')
    text = open(ini, encoding='utf-8-sig').read() if os.path.isfile(ini) else ''
    errors: dict[str, str] = {}
    files = build(root, text, pending=read_pending(root), errors=errors)
    for name, why in errors.items():
        print(f'！ 没有生成 {name}（留在待生成清单里，插件按原版出动）：{why}')
    for path in install(root, files, keep=['OBJECT/' + name for name in errors]):
        print('写入', path)
    for name in clear_pending(root, files):
        print('已生成联机时缺少的文件', name)
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
