"""EDF6 test range: builds a mission script from the chosen vehicles and enemy waves and installs it as the
one mission of its own mission pack (tools/make_edf5_campaign.py RANGE: Mods/MISSION/EDF6/EDF6TR_RANGE).

The range is the open plain of mission M045 (map ig_Heigen601): its point file (MISSION.RMPA) is
copied next to the generated script, so every point the script names exists. Both files are made on
this machine from the player's own Root.cpk and never distributed.
"""
from __future__ import annotations

import contextlib
import hashlib
import json
import math
import os
import re
import shutil
import sys
from dataclasses import dataclass, field, replace
from functools import partial
from typing import Callable

HERE = os.path.dirname(os.path.abspath(__file__))
import jet_models  # noqa: E402
import dsgo  # noqa: E402
import ledger  # noqa: E402
import modfiles  # noqa: E402
import make_edf5_campaign as packs  # noqa: E402
import catalog  # noqa: E402
import recoil  # noqa: E402
import rmpa  # noqa: E402
import dreadnought_model  # noqa: E402
import sazabi_model  # noqa: E402
import sgo  # noqa: E402
import xm_units  # noqa: E402
# The generated jets and vehicles are shared with tools/make_jets.py and tools/make_sub.py (pylib/vcobjects.py).
from vcobjects import (DEFAULT_GAME, DREADNOUGHT_JET, DREADNOUGHT_TURRETS, SAZABI_JET, JET_ELEVON_FILE, JET_ELEVON_MODEL, JETS as BASE_JETS, PARKED_KINDS, Game,  # noqa: E402,F401
                       GROUND_VEHICLES, SUPPORT_JETS, TRACKED, WALKERS, as_mission_sgo, jet_guns, jet_sgo, object_dir, parked_name, weapon_dir)

# Reserve the EDF bomber shapes for native airstrikes. Mission names and marks also encode the
# side, seats and pilot, so change the airframe only. The installer's source recipes stay untouched.
RANGE_AIRFRAMES = {'edf6tr_pjet_fighter_mission': 'fighter', 'edf6tr_pjet_strike_mission': 'strike',
                   'edf6tr_jet_enemy_fighter_mission': 'interceptor'}
for role, (_, _, _, kind, _) in SUPPORT_JETS.items():
    RANGE_AIRFRAMES[kind] = RANGE_AIRFRAMES[parked_name(kind)] = role
JETS = BASE_JETS.copy()
for mission, role in RANGE_AIRFRAMES.items():
    airframe = BASE_JETS[SUPPORT_JETS[role][0]]
    JETS[mission] = replace(BASE_JETS[mission], model=airframe.model, file=airframe.file, body=airframe.body, anchor=airframe.anchor)

OWNER = 'testrange'   # pylib/ledger.py: the files the range writes or uses
MARKER = 'EDF6TestRange.txt'
EDITOR_BACKUP = 'EDF6MapEditor.backup.json'


# The range's mission folder: the one row of its own mission pack (make_edf5_campaign.RANGE: an offline and an online
# mode, row 0 open from the start, a save of its own). Its map and points are the site's (SITES).
RANGE_MISSION = packs.RANGE_MISSION
# Where ranges before 2026-10-09 were: over offline missions 14 「转机」 (RM015) and 2 (M001). The range's script never
# ends, so the story could not go past it; install and uninstall take a range found there out (by its MARKER).
LEGACY_SLOTS = ('RM015', 'M001')


@dataclass(frozen=True)
class Site:
    source: str        # stock mission whose map, weather and points (MISSION.RMPA) the range uses
    map: str
    weather: str
    label: str


# Only missions with a 'プレイヤー' point and room for vehicles around it: of the city missions RM016B
# (TrainCity) has the most, 11 flat spots within 800 m and 11 enemy spots.
SITES = [
    Site('M045', 'app:/Map/ig_Heigen601.mac', 'cloudy', '平原（M045）'),
    Site('RM016B', 'app:/Map/nw_TrainCity.mac', 'finecloud', '城区（RM016B 列车城）'),
]
DEFAULT_SITE = SITES[0].source


def site_of(source: str) -> Site:
    return next(x for x in SITES if x.source == source)

# (sgo, label). Only SGOs with a `mission_setup` block (weapon set-up for script-placed vehicles):
# CreateVehicle2 reads it, and a player call-in SGO without it crashes the game (EDF.dll+0x52E44).
# Stock missions place the `_mission` variants. No helicopter has one, so the range makes its own
# (see DERIVED): the call-in SGO with `vehicle_setup` renamed to `mission_setup` (same layout).
# Four heli bodies: V506 Eros (and its DLC No. 6 body), VEHICLE409 Nereid, VEHICLE410 Brute, V602 Heron
# (a DSGO; class Vehicle506_Helicopter like the Eros, two nose gatlings and a missile).
# OWN_VEHICLES: the range's own (made into Mods/OBJECT by install, DERIVED) with their launcher labels; the stock ones, the
# installer's and EDF4.1's follow from testrange/catalog.py (VEHICLES below).
OWN_VEHICLES: list[tuple[str, str]] = [
    ('edf6tr_v506_heli_mission', '直升机 506 Eros（测试场生成）'),
    ('edf6tr_v506_heli_edf6benefits_mission', '直升机 Eros No.6（测试场生成）'),
    ('edf6tr_vehicle409_heli_mission', '直升机 409 Nereid（测试场生成）'),
    ('edf6tr_vehicle410_heli_mission', '直升机 410 Brute（测试场生成）'),
    ('edf6tr_v602_heli_mission', '直升机 602 Heron（测试场生成）'),
    ('edf6tr_jet_strike_mission', '对地攻击机（插件驾驶，测试场生成）'),
    ('edf6tr_jet_fighter_mission', '制空战斗机（插件驾驶，测试场生成）'),
    ('edf6tr_jet_interceptor_mission', '截击机（远程导弹，插件驾驶，测试场生成）'),
    ('edf6tr_jet_enemy_fighter_mission', '敌方战斗机（插件驾驶，敌方阵营：攻击你和友军飞机，测试场生成）'),
    ('edf6tr_jet_primer_fighter_mission', '星导者扑翼战斗机（插件驾驶，敌方阵营，测试场生成）'),
    ('edf6tr_jet_multirole_mission', '多用途战斗机（插件驾驶，测试场生成）'),
    ('edf6tr_jet_carrier_mission', '空中航母（放攻击无人机，插件驾驶，测试场生成）'),
    ('edf6tr_jet_blast_carrier_mission', '自爆无人机母舰（插件驾驶，测试场生成）'),
    ('edf6tr_jet_doll_carrier_mission', '人偶无人机母舰（插件驾驶，测试场生成）'),
    ('edf6tr_sub_carrier_mission', '航空潜舰（插件驾驶，原尺寸 1664 米，放在最远的点；测试场生成）'),
    ('edf6tr_pjet_fighter_mission', '玩家战斗机（自己驾驶，空着停放；测试场生成）'),
    ('edf6tr_pjet_strike_mission', '玩家攻击机（自己驾驶，空着停放；测试场生成）'),
    (SAZABI_JET, '沙扎比 MSN-04（自己驾驶，空着停放；要有沙扎比模型目录）'),
    (DREADNOUGHT_JET, '无畏舰（自己驾驶，空着停放，全长 500 米，放在最远的点；要有无畏舰模型目录）'),
    # The NPC kinds parked for the player (BOARDABLE_PARKED): each one's parked twin (vcobjects Jet.parked: the whole
    # plane is solid, its boarding point at its side on the ground, every class may fly it).
    (parked_name('edf6tr_jet_fighter_mission'), '制空战斗机·停放（自己驾驶；测试场生成）'),
    (parked_name('edf6tr_jet_interceptor_mission'), '截击机·停放（自己驾驶；测试场生成）'),
    (parked_name('edf6tr_jet_strike_mission'), '对地攻击机·停放（自己驾驶；测试场生成）'),
    (parked_name('edf6tr_jet_multirole_mission'), '多用途战斗机·停放（自己驾驶；测试场生成）'),
    (parked_name('edf6tr_jet_carrier_mission'), '空中航母·停放（自己驾驶；测试场生成）'),
    (parked_name('edf6tr_jet_blast_carrier_mission'), '自爆无人机母舰·停放（自己驾驶；测试场生成）'),
    (parked_name('edf6tr_jet_doll_carrier_mission'), '人偶无人机母舰·停放（自己驾驶；测试场生成）'),
    ('edf6tr_vehicle401_striker_mission', '装甲车 Grape 401（NPC 搭乘原版 AI；测试场生成）'),
    ('edf6tr_katyusha_mission', '喀秋莎火箭炮车（自己驾驶；测试场生成）'),
    ('edf6tr_andryusha_mission', '安德柳沙燃烧子母火箭炮车（自己驾驶；测试场生成）'),
    ('edf6tr_artillery_mission', '自行榴弹炮（自己驾驶；测试场生成）'),
    *((f'edf6tr_{kind}_mission', f'{name}（自己驾驶；测试场生成）') for kind, name in TRACKED.items()),
    *((f'edf6tr_{kind}_mission', f'{name}（自己驾驶；测试场生成）') for kind, name in WALKERS.items()),
    ('edf6tr_drill_mission', '钻头战车（自己驾驶；测试场生成）'),
    ('edf6tr_sidecar_mission', '边三轮摩托（自己驾驶或坐边车；测试场生成）'),
    ('edf6tr_vehicle502_groundrobo_mission', '多足机 Depth Crawler 502（插件驾驶；测试场生成）'),
]
# What the launcher says after a stock vehicle's name (catalog.STOCK_VEHICLES has the names).
STOCK_NOTES = {'vehicle403_tank_mission': '（AutoTurret 副炮）', 'vehicle404_bigtank': '（AutoTurret 副炮）',
               'v603_flak_mission': '（AutoTurret）', 'v515_retrobalam_mission': '（VehicleImpact）'}
# Every vehicle the range places: its own, the stock ones, the installer's (catalog.INSTALLER_VEHICLES: the civilian
# sedan) and EDF4.1's (catalog.edf41_rows: in Mods once the installer has put them there; install leaves out one whose
# files are not there: catalog.available, OPTIONAL_SOURCES).
VEHICLES: list[tuple[str, str]] = (
    OWN_VEHICLES
    + [(s, label + STOCK_NOTES.get(s, '')) for s, label in catalog.STOCK_VEHICLES]
    + [(s, label + '（安装器生成）') for s, label, _ in catalog.INSTALLER_VEHICLES]
    + [(r.sgo, r.label + '（EDF4.1 移植，安装器装的）') for r in catalog.edf41_rows() if r.category == 'vehicle']
)
# The vehicles whose files the installer (not the range) writes: (sgo -> its catalog row).
OPTIONAL_VEHICLES: dict[str, catalog.Row] = {
    **{s: catalog.Row(s, label, 'ours', 'installer') for s, label, _ in catalog.INSTALLER_VEHICLES},
    **{r.sgo: r for r in catalog.edf41_rows() if r.category == 'vehicle'},
    # Old saved plans used the NPC twin before the empty 4.1 tank was available.
    # Keep direct plan callers optional/readable too; the current panel shows the empty tank.
    'vehicle301_tank_ai': catalog.Row('vehicle301_tank_ai', '4.1 坦克（旧配置）', 'vehicle', 'edf41')}

# Vehicles the range generates into Mods/OBJECT (name -> stock SGO it is made from). The DERIVED_PREFIX
# marks them as ours: install/uninstall only ever touch files with it.
DERIVED_PREFIX = 'edf6tr_'
# Keep saved-plan/UI stock IDs stable; only the script's actual resource names
# are private, so uninstalling a range never overwrites a loose stock SGO.
PROTEUS_MISSION = {name: DERIVED_PREFIX + name for name in
                   ('v614_proteus_mk2_mission', 'vehicle407_bigbegaruta_mission')}
OPTIC_MISSION = {name: DERIVED_PREFIX + name for name in
                 ('vehicle403_tank_mission', 'vehicle404_bigtank', 'v505_tank_mission')}
DERIVED: dict[str, str] = {
    **{private: source.upper() for source, private in {**PROTEUS_MISSION, **OPTIC_MISSION}.items()},
    'edf6tr_katyusha_mission': 'EDF6VC_KATYUSHA',     # GROUND_MISSION: made from our own SGO, not a stock one
    'edf6tr_andryusha_mission': 'EDF6VC_ANDRYUSHA',
    'edf6tr_artillery_mission': 'EDF6VC_ARTILLERY',
    **{f'edf6tr_{kind}_mission': GROUND_VEHICLES[kind].sgo for kind in (*TRACKED, *WALKERS)},
    'edf6tr_drill_mission': 'EDF6VC_DRILL',
    'edf6tr_sidecar_mission': 'EDF6VC_SIDECAR',
    'edf6tr_v506_heli_mission': 'V506_HELI',
    'edf6tr_v506_heli_edf6benefits_mission': 'V506_HELI_EDF6BENEFITS',
    'edf6tr_vehicle409_heli_mission': 'VEHICLE409_HELI',
    'edf6tr_vehicle410_heli_mission': 'VEHICLE410_HELI',
    'edf6tr_v602_heli_mission': 'V602_HELI',
    'edf6tr_jet_strike_mission': 'V506_HELI',
    'edf6tr_jet_fighter_mission': 'V506_HELI',
    'edf6tr_jet_interceptor_mission': 'V506_HELI',
    'edf6tr_jet_enemy_fighter_mission': 'V506_HELI',
    'edf6tr_jet_primer_fighter_mission': 'V506_HELI',
    'edf6tr_jet_multirole_mission': 'V506_HELI',
    'edf6tr_jet_carrier_mission': 'V506_HELI',
    'edf6tr_jet_blast_carrier_mission': 'V506_HELI',
    'edf6tr_jet_doll_carrier_mission': 'V506_HELI',
    'edf6tr_sub_carrier_mission': 'V506_HELI',
    'edf6tr_pjet_fighter_mission': 'V506_HELI',
    'edf6tr_pjet_strike_mission': 'V506_HELI',
    SAZABI_JET: 'V506_HELI',   # the Sazabi: its own model on the V506 body (vcobjects JETS)
    DREADNOUGHT_JET: 'V506_HELI',   # the Dreadnought: the same (tools/make_dreadnought.py)
    **{parked_name(k): 'V506_HELI' for k in PARKED_KINDS},
    # Ground vehicles with no stock `_mission` SGO: the call-in one, vehicle_setup renamed (same layout).
    'edf6tr_vehicle401_striker_mission': 'VEHICLE401_STRIKER',
    'edf6tr_vehicle502_groundrobo_mission': 'VEHICLE502_GROUNDROBO',
}
# Vehicles too big for a spot by the player (the 1664 m submarine, the 500 m Dreadnought): they take the farthest free points.
BIG = frozenset({'edf6tr_sub_carrier_mission', DREADNOUGHT_JET})
# The range's own vehicles the M map's 「摆放」 makes (empty, for the player to drive: testrange/catalog.py category 'ours'):
# install writes every one of them whether the plan places it or not (placeable_derived). Not an NPC kind of jet (empty,
# it is its parked twin's place), not the enemy's jets, not the submarine carrier (1664 m: NOT_PLACEABLE). The Dreadnought
# is BIG for the plan's layout but placed by the map where the player clicks (the plugin holds it and sets it down, src/
# dreadnought.cpp): BIG once took it off the panel too (the user, 2026-10-25: 「摆放里面怎么找不到无畏舰了」).
NOT_PLACEABLE = frozenset({'edf6tr_sub_carrier_mission'})
PLACEABLE_DERIVED: tuple[str, ...] = tuple(
    s for s, _ in OWN_VEHICLES
    if s in DERIVED and s not in NOT_PLACEABLE and not (s in JETS and not (JETS[s].player or JETS[s].parked)))
# The ones made from a model folder that is not in the repository (pylib/obj_model.py DEV_MODELS, the release's models/).
MODEL_FOLDERS = {SAZABI_JET: sazabi_model.model_dir, DREADNOUGHT_JET: dreadnought_model.model_dir}


def makeable(sgo_name: str) -> bool:
    """Whether this machine can make the range's vehicle `sgo_name`: one made from a model folder that is not in the
    repository only with that folder here (the Sazabi and the Dreadnought: MODEL_FOLDERS; an X-Morph unit: its model
    pack's folder, make_xmorph.deployable). Every other one is made from the game's own files. One test for both what
    install writes besides the plan (placeable_derived) and what a plan may hold (without_missing): a unit this machine
    cannot make is left out and said so, never stops the install (test site #35, docs/feedback/feedback-2026-11-08-testrange-xm.md).
    The M map's panel lists every row whatever the machine (src/spawn_catalog.inc is generated in CI) and shows a row
    whose Mods files install did not write as not installed (src/debug_spawn.cpp ModRowLacks: catalog.files_of)."""
    if sgo_name in RANGE_AIRFRAMES:
        import real_jet_model
        return bool(real_jet_model.model_dir())
    if sgo_name in MODEL_FOLDERS:
        return bool(MODEL_FOLDERS[sgo_name]())
    if GROUND_MISSION.get(sgo_name) == 'make_xmorph':
        import make_xmorph
        return make_xmorph.deployable(sgo_name.removeprefix(DERIVED_PREFIX).removesuffix('_mission'))
    # An emplacement (make_emp's Dreadnought secondary turrets, the real guns): its model folder (test site #119: a
    # package without models/dreadnought stopped the install in emplacement_model._stamp).
    import emplacement_model
    kind = sgo_name.removeprefix(DERIVED_PREFIX).removesuffix('_mission')
    if kind in emplacement_model.KINDS:
        return emplacement_model.source_folder(kind) is not None
    return True


def placeable_derived() -> set[str]:
    """PLACEABLE_DERIVED that this machine can make (makeable)."""
    return {s for s in PLACEABLE_DERIVED if makeable(s)}


# The Primer creatures (see PRIMER_FILES): what the range places, at most how many a wave, in all, and how far
# over the ground spot it comes out (the centipede crawls: just over it; the dragonfly flies).
PRIMER_KINDS: dict[str, tuple[int, int, float]] = {'edf6vc_centipede': (16, 64, 4.0), 'edf6vc_dragonfly': (4, 16, 40.0),
    'edf6vc_hawkmoth': (4, 16, 45.), 'edf6vc_emperor': (2, 8, 96.),
    'edf6vc_butterfly': (2, 8, 38.)}
# The waves' enemies (sgo, label, flying): the stock ones, EDF5's DLC fortress and EDF4.1's (testrange/catalog.py; install
# refuses one whose files are not in Mods: catalog.available), and the Primer creatures (placed like a jet, below). The
# ships (made hundreds of metres up: catalog lift WAVE_LIFT_MOST and more) are no wave, whose groups come out on the
# ground points; the M map's 「摆放」 makes them at their height.
WAVE_LIFT_MOST = 100.0
ENEMIES: list[tuple[str, str, bool]] = (
    [(s, label if s != 'shootingtarget' else '训练靶子（地面 + 空中，不动）', flying)
     for s, label, flying, lift, _ in catalog.STOCK_ENEMIES if lift < WAVE_LIFT_MOST]
    + [('edf6vc_centipede', '星导者·百足龙虫（插件；会合体成长龙）', False),
       ('edf6vc_hawkmoth', '星导者·天蛾（快速轰炸）', True),
       ('edf6vc_emperor', '星导者·皇蛾（重型轰炸）', True),
       ('edf6vc_dragonfly', '星导者·蜻蜓空优机（插件，飞）', True)]
    + [(r.sgo, r.label + '（安装器装的）', r.flying) for r in (*catalog.edf5dlc_rows(), *catalog.edf41_rows())
       if r.category in ('enemy', 'enemy41') and r.lift < WAVE_LIFT_MOST]
)


def enemy_row(sgo_name: str) -> catalog.Row | None:
    """A waves' enemy whose files the installer writes (EDF5's fortress, EDF4.1's): its catalog row; None: a stock one
    or the Primers'."""
    return next((r for r in (*catalog.edf5dlc_rows(), *catalog.edf41_rows()) if r.sgo == sgo_name), None)
# The Primer creatures (src/primer.cpp, docs/plans/primer-plan.md) are placed like a jet (CreateFriend; the plugin turns
# them to the enemy's side). Their SGOs are the installer's (tools/make_jets.py), which the range only uses
# (PRIMER_FILES). per_wave of them (at most PRIMER_KINDS' first) come once no enemy is left, at most its second
# in all: without the plugin they stay friends and would pile up.
PRIMER_FILES = ('OBJECT/EDF6VC_BUTTERFLY.SGO', 'OBJECT/EDF6VC_BUTTERFLY.MRAB',
                'OBJECT/EDF6VC_HAWKMOTH.SGO', 'OBJECT/EDF6VC_EMPEROR.SGO',
                'OBJECT/EDF6VC_HAWKMOTH.MRAB', 'OBJECT/EDF6VC_EMPEROR.MRAB',
                'WEAPON/EDF6VC_HAWK_SCALE.SGO', 'WEAPON/EDF6VC_ROYAL_SCALE.SGO',
                'OBJECT/EDF6VC_CENTIPEDE.SGO', 'OBJECT/EDF6VC_DRAGONFLY.SGO', 'OBJECT/EDF6VC_CENTIPEDE.MRAB',
                'OBJECT/EDF6VC_DRAGONFLY.MRAB', 'WEAPON/EDF6VC_PRIMER_SPIT.SGO', 'WEAPON/EDF6VC_PRIMER_NEEDLE.SGO',
                'WEAPON/EDF6VC_PRIMER_BARB.SGO', 'WEAPON/EDF6VC_PRIMER_STING.SGO')
# The targets (enemy TARGET): groups of per_wave on the target spots (target_spots), every other spot raised
# TARGET_AIR m (the written MISSION.RMPA, rmpa.raised) for targets in the air, the jets' fighters' prey. One
# target a raised spot stayed up there on 2026-10-03 (EDF6VehicleCrew.log: its jets' targets marked (air)).
TARGET = 'shootingtarget'
TARGET_AIR = 80.0


@dataclass
class Waves:
    enabled: bool = True
    enemy: str = 'giantant01'
    per_wave: int = 8
    max_alive: int = 12      # a new wave comes once fewer than this many enemies live
    first_delay: float = 30.0  # seconds before the first wave (time to try the vehicles)
    interval: float = 20.0
    level: float = 1.0


# Enemy jets in waves (an air battle): once fewer than max_alive enemies are left, per_wave more enemy fighters come in
# from the far points (CreateFriend: the plugin puts them on the enemy team on first sight, src/jet.cpp CrewPlaced).
# It counts every enemy, so with it on the ground waves and targets are left out (one loop: a script has one Main).
AIR_ENEMY = 'edf6tr_jet_enemy_fighter_mission'


@dataclass
class AirWaves:
    enabled: bool = False
    per_wave: int = 2
    max_alive: int = 6
    first_delay: float = 20.0
    interval: float = 15.0


@dataclass
class Plan:
    vehicles: dict[str, int] = field(default_factory=lambda: {
        'vehicle403_tank_mission': 1, 'v603_flak_mission': 1, 'v504_begaruta_mission': 1})
    vehicle_level: float = 1.0
    waves: Waves = field(default_factory=Waves)
    loadout: dict = field(default_factory=dict)
    site: str = DEFAULT_SITE
    # Vehicles spawned with an NPC driver (CreateFriend, as stock missions spawn allied vehicles). An
    # NPC-piloted heli is flown by the plugin, several of them in formation.
    friends: dict[str, int] = field(default_factory=dict)
    air: AirWaves = field(default_factory=AirWaves)
    scenario: str = ''   # '' the waves above; GRAND the grand battle (grand_battle); BENCH a pinned population
    # Friendly soldier squads (GRAND_SOLDIERS, six each) by the player before the waves: real soldiers the plugin's
    # auto-crew walks to the empty vehicles (with NpcCrewTest=1 no player has to drive them first).
    squads: int = 0
    # Enemies made once at the start (CreateEnemy), each on an enemy spot of its own (PVP_ENEMY_GAP apart): the PvP
    # presets' giants (PVP_PLANS). The launcher's plans have none (save_plan leaves it out).
    enemies: dict[str, int] = field(default_factory=dict)


# An air battle (the test range's 「空战」 button): the player's fighter, a few friendly jets, eight enemy fighters to
# start with and more in waves; no ground enemies.
def air_battle(plan: Plan) -> Plan:
    plan.vehicles = {'edf6tr_pjet_fighter_mission': 1}
    plan.friends = {'edf6tr_jet_fighter_mission': 2, 'edf6tr_jet_interceptor_mission': 1, AIR_ENEMY: 8}
    plan.waves.enabled = False
    plan.air = AirWaves(enabled=True, per_wave=2, max_alive=8, first_delay=30.0, interval=10.0)
    return plan


# The grand battle (the user, 2026-10-05: "the mothership, teleport ships, the Primers' fighters against our jets and
# NPCs; a fierce battle in the sky above, a fierce one on the plain below, on one map"): on the big map
# (tools/make_bigmap.py) the mothership high up, the Primers' new ship and two teleport ships lower down, enemy jets
# and UFOs coming in waves in the sky while Martians and Berserkers come in waves on the plain; on our side the
# player's fighter, NPC fighters, interceptors and strike jets, NPC tanks and soldier squads. The sky and the ground
# run in threads of their own (GRAND_THREADS), each topping its side up to its own cap.
GRAND = 'grand'
GRAND_SHIPS = (('app:/object/e511_mothership_edf6.sgo', 900.0), ('app:/object/e611_timeship.sgo', 400.0),
               ('app:/object/e508_carrier.sgo', 250.0), ('app:/object/e508_carrier.sgo', 250.0))
GRAND_GROUND = ('app:/object/e601_martian_gs.sgo', 'app:/object/e602_berserker.sgo', 'app:/object/e601_martian_ls.sgo')
# The sky's waves: a pair of jets (CreateFriend: the plugin puts each on the enemy team on first sight, its body hostile)
# or a group of UFOs, in turn; the Primers' flapping fighters among them.
PRIMER_FIGHTER = 'edf6tr_jet_primer_fighter_mission'
GRAND_AIR = ('app:/object/' + AIR_ENEMY + '.sgo', 'app:/object/e507_goldufo.sgo', 'app:/object/' + PRIMER_FIGHTER + '.sgo',
             'app:/object/e605_spinnerufo.sgo')
GRAND_SQUADS = 3
# Shield Bearers on the plain (src/shield.cpp: slow rounds and planes through their shields, fast ones stopped).
GRAND_BEARER = 'app:/object/e513_shieldbearer.sgo'
GRAND_BEARERS = 2
GRAND_SOLDIERS = ('app:/object/AiArmySoldier_S_AF_Leader.sgo', 'app:/object/AiArmySoldier_S_Follower1.sgo')
GRAND_GROUND_CAP, GRAND_AIR_CAP = 30, 14   # enemies on each side it tops up to (counted together: the cap is the sum)
# Far points the sky's waves spawn on besides the ships' (GrandSky makes its jets on them, on the ground).
GRAND_SKY_SPAWNS = 2

# A benchmark population (tools/perfrun.py bench:E[:S[:ENEMY]]; the user, 2026-11-27: stress:N held 2541 enemies one run
# and 3332 the next, the noise swamping any A/B): the same E enemies and S soldiers every run, a count that stays put.
# The enemies are mortal but all but unkillable: NOT invincible (an invincible one made the plugin's WastedFire call
# every enemy 'cannot be hurt', so the soldiers' target choice fell back to a full scan and the NPC parallel think hit
# nothing -- not a real fight). Their level is BENCH_ENEMY_LEVEL times the mission's: an enemy's HP is its SGO durability
# x level / 10 (SetLevel 0x54E740 -> +0x49C, docs/notes/edf41-classes.md section 3), so 1000x the stock HP outlasts the
# window (a few hundred soldiers' fire over minutes does not get through it; one that dies anyway is refilled). Every
# soldier squad takes no damage from the enemy (SetTeamDamageAdjust_Squad 0; the stock M017 uses 2) and comes back
# should one fall anyway (the stock M045's SetAutoResurrectionSquad), the player invincible: the fight goes on at full
# strength, never one-sided. The refill loop tops the enemies up to E (one dead or fallen out of the world):
# BENCH_BATCH a call, BENCH_GAP s apart, the enemy spots in a fixed order; once the E are out it spawns nothing more
# (the spawning's own cost is the fill, before the window). No vehicles: no shelling, no wrecks.
BENCH = 'bench'
BENCH_ENEMY_LEVEL = 1000.0
BENCH_BATCH, BENCH_GAP, BENCH_SPREAD = 100, 0.25, 40.0


# The plugin's aircraft the player boards (src/playerjet_kinds.h kBoardable) that have a range SGO: the grand battle
# parks one of each empty, on the ground for the player. An NPC-flown one is in the air at once (the user, 2026-10-05:
# the air carrier, placed as an NPC-flown friend for them to fly, "flew straight off", 405 m off its spot chasing
# targets): only H calls it down. (The bombers, the gunship and the drones have none: called or launched.)
# Each is its kind's parked twin (vcobjects PARKED_KINDS, Jet.parked): parked as the NPC SGO, its fuselage box let the
# player walk through the wings and its door was under the middle of the plane (「飞机缺少实体」「空母缺少登机口」,
# 2026-10-05); the NPC-flown ones keep their own SGO.
BOARDABLE_PARKED = tuple(parked_name(k) for k in PARKED_KINDS)


def grand_battle(plan: Plan) -> Plan:
    # Parked jets the player can board, several of each (the user, 2026-10-05: more planes on the ground to get in).
    # Every vehicle we added that the player drives (the user, 2026-10-05): the player's jets, the Katyusha and the
    # howitzer, the drill tank, the helicopters the range makes placeable, the tanks and the flak EDF6AutoTurret arms, the Depth Crawler;
    # and one of each of the plugin's other aircraft the player can fly (BOARDABLE_PARKED), parked empty.
    plan.vehicles = {'edf6tr_pjet_fighter_mission': 4, 'edf6tr_pjet_strike_mission': 3,
                     **{sgo: 1 for sgo in BOARDABLE_PARKED},
                     'edf6tr_katyusha_mission': 2, 'edf6tr_artillery_mission': 2, 'edf6tr_drill_mission': 2,
                     # One sidecar: the plain (M045) has 48 points; a second one (38 placements) took a far point the
                     # ships and the sky's spawns need (grand_points: 5 left of 6, the install stopped, 2026-10-06).
                     'edf6tr_sidecar_mission': 1,
                     'edf6tr_v506_heli_mission': 1, 'edf6tr_vehicle409_heli_mission': 1, 'edf6tr_vehicle410_heli_mission': 1,
                     'edf6tr_v602_heli_mission': 1, 'vehicle403_tank_mission': 1, 'vehicle404_bigtank': 1,
                     'v603_flak_mission': 1, 'edf6tr_vehicle502_groundrobo_mission': 1}
    # Our NPC-flown jets in the battle (H calls the nearest down to the player, docs/manual); the multirole and the carrier
    # are parked above instead (they were here only for the player to fly).
    plan.friends = {'edf6tr_jet_fighter_mission': 2, 'edf6tr_jet_interceptor_mission': 1, 'edf6tr_jet_strike_mission': 2,
                    'vehicle403_tank_mission': 3}
    if sazabi_model.model_dir():   # the Sazabi (tools/make_sazabi.py) only with its model: without it there is none
        # The plain's 37 spots are all taken: the second drill tank gives up its spot.
        plan.vehicles[SAZABI_JET] = 1
        plan.vehicles['edf6tr_drill_mission'] = 1
    plan.waves.enabled = False
    plan.air = AirWaves(enabled=False)
    plan.scenario = GRAND
    return plan


# The test range the installer writes (tools/installer.py; the user, 2026-10-06, on the 0.8.0 pack's range, which was the
# grand battle: 「测试场的怪给我去掉吧，留下靶子。然后载具再补充一下我们新加的」): no enemy at all, only targets (TARGET, the
# waves' target loop: a group comes back once one is shot down, every other spot up in the air), and every vehicle we
# added or reworked that the player drives and the range can place: the grand battle's (the player's jets, every
# boardable kind parked, the Katyusha, the howitzer, the drill tank, the sidecar, the helicopters, the tanks and the flak
# EDF6AutoTurret arms, the Depth Crawler) and RANGE_REWORKED.
# Room: the plain (M045) has 36 flat vehicle spots out to 450 m (layout: 15 m apart) and they are not all room (a
# carrier keeps 50 m clear, a jet 15-22 m: footprint). On the real plain (tools/selftest.py
# target_range_fits_the_real_plain) the grand battle's 37 placements and these three overlap by up to 6.2 m, so the
# range keeps one of each ground vehicle the grand battle has two of (the player's jets stay four and three: one a
# player online), leaves out the NPC tanks (an empty tank gets an NPC driver anyway, docs/manual 「NPC 自动上车」) and keeps one
# NPC-flown fighter of five (H calls it down, docs/manual; a second one overlaps the Nix by 2.3 m).
# The stock vehicles the plugin reworks while the player rides them: the EMC's charged beam (src/emc.cpp), the Nix's
# torso (src/nix.cpp), the Proteus's two seats and modes (src/proteus.cpp).
RANGE_REWORKED = ('v510_maser_mission', 'v612_nix_g_mission', 'v614_proteus_mk2_mission')
# What came in since (the user, 2026-10-17: 「测试场的东西该更新了」): the stock rescue APC 507 (its `_AI` SGO has the
# mission_setup a script needs), the installer's civilian sedan and EDF4.1's tank (in Mods once the installer has run:
# install leaves out one that is not, without_missing), plus the authored M163/BMPT, generated here with all model and
# weapon dependencies. The real plain has room for all 36 placements and 8 safe target spots, with no footprint
# overlap (tests/test_tracked_range.py); the player's four fighters and three strike jets still fit. 4.1's Balam (VEHICLE501_FORTRESSROBO) is not here: a giant whose
# footprint the range does not know; the M map's 「摆放」 places it, and every 4.1 enemy, mothership and UFO robot.
RANGE_NEW = ('v507_rescuetank_ai', 'edf6vc_sedan', 'vehicle301_tank',
             'edf6tr_vulcan_mission', 'edf6tr_bmpt_mission')
# The V603 kinds added 2026-10-24 (the quad Vulcan, the emplacements, the 2S6, the PzH 2000, the Sturmtiger and the
# real guns: vcobjects.TRACKED past the M163 / BMPT): the plain's 36 spots are all taken, so the installer's range does
# not place them; the M map's 「摆放」 does (their spawn catalog rows), and a range plan may hold them (GROUND_MISSION).
CATALOG_ONLY = (tuple(f'edf6tr_{kind}_mission' for kind in (*TRACKED, *WALKERS) if kind not in ('vulcan', 'bmpt'))
                + ('edf6tr_andryusha_mission',))   # the Katyusha's truck again: the M map's row, not the plan's
RANGE_FRIENDS = {'edf6tr_jet_fighter_mission': 1}
RANGE_WAVES = Waves(enabled=True, enemy=TARGET, per_wave=4, max_alive=24, first_delay=5.0, interval=5.0)


def target_range(plan: Plan) -> Plan:
    """The installer's range (see RANGE_REWORKED): targets only, every vehicle we added."""
    fleet = grand_battle(Plan())
    plan.vehicles = {**{s: n if s in JETS else min(n, 1) for s, n in fleet.vehicles.items()},
                     **{s: 1 for s in RANGE_REWORKED}, **{s: 1 for s in RANGE_NEW}}
    plan.friends = dict(RANGE_FRIENDS)
    plan.waves = replace(RANGE_WAVES)
    plan.air = AirWaves(enabled=False)
    plan.scenario = ''
    return plan


# The PvP presets (tools/make_edf5_campaign.py PVP_ROWS: the range pack's rows after the range, the user, 2026-10-25:
# 「直接弄几个预制关卡就行了」): each a mission folder of its own on one of the SITES, only empty vehicles parked by the
# start for the players to board (one per player and spares), no enemy and no target. The sides are the M map's PvP
# panel's: a vehicle takes its driver's (src/pvp.h).
def pvp_plan(site: str, vehicles: dict[str, int], enemies: dict[str, int] | None = None) -> Plan:
    return Plan(vehicles=dict(vehicles), waves=Waves(enabled=False), site=site, air=AirWaves(enabled=False),
                enemies=dict(enemies or {}))


PVP_FIGHTER, PVP_EROS, PVP_BRUTE = 'edf6tr_pjet_fighter_mission', 'edf6tr_v506_heli_mission', 'edf6tr_vehicle410_heli_mission'
PVP_TANK, PVP_BALAM, PVP_BEGARUTA = 'vehicle403_tank_mission', 'v515_retrobalam_mission', 'v504_begaruta_mission'
# Erginus (the user, 2026-10-25: 「巴尔加直接对战埃尔基努斯呢」, as EDF4.1's 「巨人的战场」): the native enemy team, which
# is PvP side 1 (docs/feedback/feedback-2026-10-18-pvp.md: sides 1 / 2 are the native teams 1 / 2, 2 the players'). Without
# PvP both players fight them in Balams; with it, a side-1 player takes one over (M map 「操控此单位」) and the other
# stays the game's AI on that side.
PVP_ERGINUS = 'monster501'
PVP_ENEMY_GAP = 80.0   # m between two preset enemies' spots: a giant on each, never one inside the other
PVP_PLANS: dict[str, Plan] = {
    'EDF6TR_PVP_JET': pvp_plan('M045', {PVP_FIGHTER: 4}),
    'EDF6TR_PVP_HELI': pvp_plan('M045', {PVP_EROS: 2, PVP_BRUTE: 2}),
    'EDF6TR_PVP_TANK': pvp_plan('RM016B', {PVP_TANK: 4}),
    'EDF6TR_PVP_BALAM': pvp_plan('M045', {PVP_BALAM: 2}),
    'EDF6TR_PVP_ERGINUS': pvp_plan('M045', {PVP_BALAM: 2}, {PVP_ERGINUS: 2}),
    'EDF6TR_PVP_INFANTRY': pvp_plan('RM016B', {}),
    'EDF6TR_PVP_MIXED': pvp_plan('M045', {PVP_FIGHTER: 2, PVP_EROS: 2, PVP_TANK: 2, PVP_BALAM: 2, PVP_BEGARUTA: 2}),
}
PVP_MISSIONS = packs.PVP_MISSIONS


def grand_air() -> tuple[str, ...]:
    """The same available aircraft for the script, its preload list and the generated objects."""
    return tuple(s for s in GRAND_AIR if s != f'app:/object/{AIR_ENEMY}.sgo' or makeable(AIR_ENEMY))


def grand_points(lay: Layout) -> list[tuple[str, float, rmpa.Point]]:
    """(ship SGO, height, its point): the farthest free points, raised (install writes them up in MISSION.RMPA)."""
    far = lay.far_points[::-1]
    if len(far) < len(GRAND_SHIPS) + GRAND_SKY_SPAWNS:
        raise ValueError('大混战：这张地图远处的空闲点位不够放舰船')
    return [(sgo, dy, p) for (sgo, dy), p in zip(GRAND_SHIPS, far)]


# Walking mechs (the Begaruta / Nix / Proteus / old robot / Balam families, the X-Morph walkers on them): a plan may not put
# one in `friends`. CreateFriend makes the vehicle with its own AI driver, and a mech's slot 6 (0x642970 and kin, docs/
# ground-ai-re.md) builds the attack table from the SGO's `ai_attack_setting`: the range's mission / call-in SGOs of a mech
# have none, the read throws bad_variant_access (0x6434A9) and the game dies. A mech goes in `vehicles` (placed empty; the
# plugin's real NPC driver takes the seat and sets the table up, src/npcpost.cpp EnsureMechAiSetup).
WALKER_NAME = re.compile(r'begaruta|nix|proteus|oldrobot|retrobalam')


def is_walker(sgo: str) -> bool:
    return (sgo in WALKER_MISSION or bool(WALKER_NAME.search(sgo))
            or sgo in {f'{DERIVED_PREFIX}{u.key}_mission' for u in xm_units.requested() if u.family == 'mech'})


def check_friends(plan: Plan) -> None:
    """Refuses a walking mech in plan.friends (see WALKER_NAME)."""
    bad = sorted(s for s, n in plan.friends.items() if n > 0 and is_walker(s))
    if bad:
        raise ValueError(
            f'friends（CreateFriend）里不能放步行机甲：{", ".join(bad)}。机甲第 6 槽读不到 ai_attack_setting，游戏必崩；'
            f'请把它放进 vehicles（空车，由插件的真实 NPC 驾驶员上座）或驾驶员位。')


def placements(plan: Plan) -> list[tuple[str, bool]]:
    """(sgo, NPC-driven) for every vehicle to place, empty ones first, the BIG ones last. A player jet
    (Jet.player) is always placed empty: it is the player's to fly, and an NPC in it would be flown as a heli."""
    check_friends(plan)
    chosen = ([(s, False) for s, n in plan.vehicles.items() for _ in range(max(0, n))] +
              [(s, not (s in JETS and (JETS[s].player or JETS[s].parked))) for s, n in plan.friends.items()
               for _ in range(max(0, n))])
    return [c for c in chosen if c[0] not in BIG] + [c for c in chosen if c[0] in BIG]


def enemy_spots(plan: Plan, lay: Layout) -> list[tuple[str, rmpa.Point]]:
    """(enemy SGO, its spot) for plan.enemies: the enemy spots nearest first, each PVP_ENEMY_GAP from those taken."""
    wanted = [kind for kind, n in plan.enemies.items() for _ in range(max(0, n))]
    spots: list[rmpa.Point] = []
    for p in lay.enemy_points:
        if len(spots) == len(wanted):
            break
        if all(_apart(p, q) >= PVP_ENEMY_GAP for q in spots):
            spots.append(p)
    if len(spots) < len(wanted):
        raise ValueError(f'敌人太多：这张地图的敌人点位只放得下 {len(spots)} 个（相隔 {PVP_ENEMY_GAP:.0f} 米）')
    return list(zip(wanted, spots))


def mission_vehicle(name: str) -> str:
    """Actual script resource, independent of the stable plan/spacing identity."""
    row = OPTIONAL_VEHICLES.get(name)
    if row and row.spawn_sgo:
        return row.spawn_sgo
    return PROTEUS_MISSION.get(name, OPTIC_MISSION.get(name, name))


def small_count(plan: Plan) -> int:
    return sum(1 for s, _ in placements(plan) if s not in BIG)


def save_plan(path: str, plan: Plan) -> None:
    data = {'vehicles': plan.vehicles, 'vehicle_level': plan.vehicle_level,
            'waves': plan.waves.__dict__, 'air': plan.air.__dict__, 'loadout': plan.loadout,
            'site': plan.site, 'friends': plan.friends, 'scenario': plan.scenario, 'squads': plan.squads}
    with open(path, 'w', encoding='utf-8') as f:
        json.dump(data, f, ensure_ascii=False, indent=2)


def load_plan(path: str) -> Plan:
    try:
        with open(path, encoding='utf-8') as f:
            data = json.load(f)
    except (OSError, ValueError):
        return Plan()
    plan = Plan()
    known = {sgo for sgo, _ in VEHICLES}
    def vehicles(values: dict) -> dict[str, int]:
        out: dict[str, int] = {}
        for name, count in values.items():
            name = 'vehicle301_tank' if name == 'vehicle301_tank_ai' else name
            if name in known:
                out[name] = out.get(name, 0) + int(count)
        return out
    plan.vehicles = vehicles(data.get('vehicles', plan.vehicles))
    plan.friends = vehicles(data.get('friends', {}))
    check_friends(plan)
    plan.vehicle_level = float(data.get('vehicle_level', plan.vehicle_level))
    plan.waves = Waves(**{k: v for k, v in data.get('waves', {}).items() if k in Waves.__dataclass_fields__})
    plan.air = AirWaves(**{k: v for k, v in data.get('air', {}).items() if k in AirWaves.__dataclass_fields__})
    plan.loadout = data.get('loadout', {})
    if data.get('site') in {x.source for x in SITES}:
        plan.site = data['site']
    plan.scenario = GRAND if data.get('scenario') == GRAND else ''
    plan.squads = max(0, int(data.get('squads', 0)))
    return plan



@dataclass
class Layout:
    player: rmpa.Point
    vehicle_points: list[rmpa.Point]
    enemy_points: list[rmpa.Point]
    far_points: list[rmpa.Point] = field(default_factory=list)   # free points past the enemy ring
    # What spots_for placed (and the player's start, a SPOT), each with its footprint: no target group comes out on them.
    taken: list[tuple[rmpa.Point, float]] = field(default_factory=list)


# How far out vehicle spots are taken, ring by ring, until there are as many as wanted: the plain has 12
# within 160 m, 21 within 300 m, 39 within 450 m and 44 within 800 m.
SPOT_RINGS = (160.0, 300.0, 450.0, 800.0)


# How many far points a range of targets keeps for them (target_ranged): RANGE_WAVES' groups, three on the ground and
# three in the air.
TARGET_SPOTS = 6


def target_ranged(plan: Plan) -> bool:
    """Does `plan` put up targets (TARGET in the waves) rather than enemies? (The air waves leave them out, AirWaves.)"""
    return plan.waves.enabled and plan.waves.enemy == TARGET and not plan.air.enabled


def far_reserved(plan: Plan) -> int:
    """How many of the farthest points `plan` keeps for itself (no vehicle stands on them): the grand battle's ships
    and its sky's spawns, or a range's targets (TARGET_SPOTS)."""
    if plan.scenario == GRAND:
        return len(GRAND_SHIPS) + GRAND_SKY_SPAWNS
    return TARGET_SPOTS if target_ranged(plan) else 0


def layout(points: list[rmpa.Point], need: int = 0, reserve: int = 0) -> Layout:
    """Vehicle spots: flat points from 30 m off the player start, 15 m apart, nearest first, out to
    160 m or as far out (SPOT_RINGS) as `need` of them takes; enemy spots 180-450 m, the nearest `need` vehicle
    spots left out (all of them when that leaves none; spots_for then drops the ones it really took: spaced may
    take farther ones of them for a wide vehicle). The `reserve` farthest points past 450 m are never vehicle spots
    (far_reserved: the 800 m ring once handed the grand battle's ship points to its jets, 2026-10-06)."""
    player = next(p for p in points if p.name == 'プレイヤー')
    by_distance = sorted(points, key=lambda p: math.dist(p.pos, player.pos))
    outer = [p for p in by_distance if math.dist(p.pos, player.pos) > 450]
    kept = {p.name for p in outer[len(outer) - reserve:]} if reserve else set()
    spots: list[rmpa.Point] = []
    for far in SPOT_RINGS:
        for p in by_distance:
            d = math.dist(p.pos, player.pos)
            if (30 <= d <= far and abs(p.pos[1] - player.pos[1]) < 4 and p not in spots and p.name not in kept
                    and all(math.dist(p.pos, s.pos) >= 15 for s in spots)):
                spots.append(p)
        if len(spots) >= need:
            break
    taken = {p.name for p in spots[:need]}
    ring = [p for p in by_distance if 180 <= math.dist(p.pos, player.pos) <= 450]
    enemies = [p for p in ring if p.name not in taken] or ring
    far = [p for p in by_distance if math.dist(p.pos, player.pos) > 450 and p.name not in taken]
    return Layout(player, spots, enemies, far)


def spots_for(plan: Plan, lay: Layout) -> list[tuple[str, bool, rmpa.Point]]:
    """Each placement's point: the small ones the vehicle spots, nearest first; the BIG ones the farthest
    free points (taken out of the target spots)."""
    chosen = placements(plan)
    small = [c for c in chosen if c[0] not in BIG]
    big = [c for c in chosen if c[0] in BIG]
    if len(small) > len(lay.vehicle_points):
        raise ValueError(f'载具太多：这张地图玩家附近只有 {len(lay.vehicle_points)} 个空位')
    if len(big) > len(lay.far_points):
        raise ValueError(f'大型载具太多：这张地图远处只有 {len(lay.far_points)} 个空位')
    points = spaced(small, lay.vehicle_points, lay.player)
    # What the vehicles stand on is no enemy's or ship's point (layout left out only the nearest `need`).
    lay.enemy_points = [p for p in lay.enemy_points if p not in points] or lay.enemy_points
    lay.far_points = [p for p in lay.far_points if p not in points]
    far = lay.far_points[::-1][:len(big)]
    lay.far_points = [p for p in lay.far_points if p not in far]
    lay.taken = [(lay.player, SPOT)] + [(p, footprint(s)) for (s, _), p in zip(small + big, points + far)]
    return [(s, npc, p) for (s, npc), p in zip(small, points)] + [(s, npc, p) for (s, npc), p in zip(big, far)]


# Each placement keeps a circle of its footprint's radius clear round its point (m): two stand at least the sum of
# theirs apart, so nothing is placed inside another (overlapping bodies are pushed apart, up, at the mission's start:
# the air carrier, 33 m from a jet, began 11 m over its spot on 2026-10-05). The vehicle spots are 15 m apart (layout),
# which keeps two SPOT ones apart already: a tank or a car takes the nearest spot left, as before.
SPOT = 7.5
# Parked jets stand at least JET_GAP m apart (the fighter is 16 m across, the strike jet's wings wider): several
# parked jets side by side would lock wings at the start (the grand battle parks a dozen, the user, 2026-10-05).
JET_GAP = 30.0
# The other vehicles kept JET_GAP apart like the jets: the helicopters' rotors.
WIDE = frozenset({'edf6tr_v506_heli_mission', 'edf6tr_v506_heli_edf6benefits_mission', 'edf6tr_vehicle409_heli_mission',
                  'edf6tr_vehicle410_heli_mission', 'edf6tr_v602_heli_mission'})
# Stock vehicles longer than a SPOT, by how far their model reaches from its origin across the ground (m, the bind pose's
# vertices in the SGO's model, Root.cpk; tools/selftest.py footprint_covers_the_stock_models measures them again): the
# EMC's barrel 21.0 (v510_maser.mdb), the big tank's 16.6 (in WIDE before: 15), the Proteus's legs 12.0. Each its reach,
# rounded up.
REACH: dict[str, float] = {'v510_maser_mission': 21.5, 'vehicle404_bigtank': 17.0, 'v614_proteus_mk2_mission': 12.5,
                           'vehicle407_bigbegaruta_mission': 11.5,
                           # the Sazabi: its shield and funnel packs 11.1 m out to a side (its tubes reach 15.1 m back,
                           # but 13 m up: over every vehicle parked round it)
                           SAZABI_JET: 12.0,
                           # the stock Balam (the PvP presets park it): its arms 19.4 m out (v515_retrobalam.mdb)
                           'v515_retrobalam_mission': 20.0}
# The air carriers (pylib/vcobjects.py JETS: the EDF transport x 1.6, 59 x 77 m): half its diagonal (48.5 m), whichever
# way it faces, and a margin.
CARRIER_MODEL = 'EDF6VC_CARRIER.MRAB'
CARRIER_RADIUS = 50.0


# A jet in the elevon bomber (the strike jet's and the fighter's model, 24.8 m across, its nose 17.9 m ahead of its origin:
# jet_models.model_box) reaches 21.7 m from its point whichever way it faces; a whole-model box (a player jet's, a
# parked one's: vcobjects Jet.player / parked) that far out would lock with a neighbour's JET_GAP off.
ELEVON_RADIUS = 22.0


def footprint(sgo: str) -> float:
    """The radius (m) `sgo` keeps clear round its point (see SPOT)."""
    if sgo in REACH:
        return REACH[sgo]
    jet = JETS.get(sgo)
    if jet and jet.file == CARRIER_MODEL:
        return CARRIER_RADIUS
    if jet and jet.file is None and (jet.player or jet.parked):
        return ELEVON_RADIUS
    return JET_GAP / 2 if jet or sgo in WIDE else SPOT


def _apart(a: rmpa.Point, b: rmpa.Point) -> float:
    return ((a.pos[0] - b.pos[0]) ** 2 + (a.pos[2] - b.pos[2]) ** 2) ** 0.5


def overlap(p: rmpa.Point, r: float, taken: list[tuple[rmpa.Point, float]]) -> float:
    """How far (m) a footprint of radius `r` at `p` reaches into the worst of `taken`'s, OVERLAP_SLACK and less
    counted as none (the spots are 15 m apart in 3-D, a little less across the ground)."""
    worst = max([0.0] + [r + rt - _apart(p, t) for t, rt in taken])
    return worst if worst > OVERLAP_SLACK else 0.0


OVERLAP_SLACK = 1.0


def spaced(chosen: list[tuple[str, bool]], points: list[rmpa.Point], player: rmpa.Point | None = None) -> list[rmpa.Point]:
    """A point for each of `chosen` (in order): the player's (empty) ones before the NPC-driven ones, each group the
    widest first (footprint). Each takes, of the spots left, the one whose footprint reaches least into those taken
    so far (and the player's start, a SPOT); of those, the one whose footprint covers fewest of the other spots left
    (a SPOT's room round each: what a wide one stands over no other vehicle can use, so the carrier takes a spot off
    by itself rather than the cluster round the player); of those, the nearest. For a SPOT one every spot covers none
    (they are 15 m apart): the nearest left, as before."""
    left = list(points)
    taken: list[tuple[rmpa.Point, float]] = [(player, SPOT)] if player else []
    out: list[rmpa.Point | None] = [None] * len(chosen)
    for i in sorted(range(len(chosen)), key=lambda k: (chosen[k][1], -footprint(chosen[k][0]))):
        r = footprint(chosen[i][0])

        def cost(n: int) -> tuple[float, int, int]:
            q = left[n]
            covered = sum(1 for o in left if o is not q and overlap(q, r, [(o, SPOT)]) > 0.0)
            return overlap(q, r, taken), covered, n
        p = left.pop(min(range(len(left)), key=cost))
        taken.append((p, r))
        out[i] = p
    return out


# A target group comes out within this many m of its spot (script: CreateEnemyGroup's radius).
TARGET_SPREAD = 30.0


def target_spots(lay: Layout) -> list[rmpa.Point]:
    """Where targets (TARGET) stand: the enemy spots and the free points past them (the plain has 48 points,
    the vehicles take most: 7 enemy spots were too few), but none whose group (TARGET_SPREAD round it) would come out
    on a placed vehicle or the player's start (lay.taken, spots_for: with the vehicles out to 376 m on the plain, a target
    group on a free point among them would come out on the parked jets). All of them when every one would."""
    every = lay.enemy_points + lay.far_points
    return [p for p in every if overlap(p, TARGET_SPREAD, lay.taken) == 0.0] or every


def air_targets(lay: Layout) -> list[rmpa.Point]:
    """The target spots raised for targets in the air (TARGET): every other one."""
    return target_spots(lay)[1::2]


def _q(text: str) -> str:
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'


SPAWN_BATCH, SPAWN_GAP = 4, 0.25
SQUAD_BATCH = 10   # soldier squads made in one frame (six soldiers each), SPAWN_GAP apart


def script(plan: Plan, lay: Layout, *, arena: Site | None = None, resources: tuple[str, ...] = (),
           events: tuple[str, ...] = ()) -> str:
    """The mission script. Same skeleton as the stock generated scripts (event 0 = Main)."""
    chosen = placements(plan)
    site = arena or site_of(plan.site)
    placed = spots_for(plan, lay)
    w = plan.waves
    air = plan.air
    if air.enabled:   # one loop: the air battle's (see AirWaves)
        w = Waves(**{**w.__dict__, 'enabled': False})
    targets = w.enemy == TARGET
    flying = next((f for s, _, f in ENEMIES if s == w.enemy), False)
    grand = plan.scenario == GRAND
    preload = sorted({f'app:/object/{mission_vehicle(s)}.sgo' for s, _ in chosen} | ({f'app:/object/{w.enemy}.sgo'} if w.enabled else set())
                     | ({f'app:/object/{AIR_ENEMY}.sgo'} if air.enabled else set())
                     | ({s for s, _ in GRAND_SHIPS} | set(GRAND_GROUND) | set(grand_air()) | set(GRAND_SOLDIERS) | {GRAND_BEARER}
                        if grand else set())
                     | (set(GRAND_SOLDIERS) if plan.squads > 0 else set())
                     | {f'app:/object/{e}.sgo' for e in plan.enemies} | set(resources))
    lines = [
        '//',
        '// EDF6 test range, generated by testrange/gen.py (EDF6VehicleCrew). The test range pack\'s mission.',
        '//',
        '',
        '#include "app:/Mission/AsCommon.h"',
        '',
        'Talkers g_soldiers;',
        '',
        'class __EventData {',
        '\tuint m_counter  = 0;',
        '\tbool m_is_break = false;',
        '\tbool m_is_pass = false;',
        '\tinternal_SyncCounter m_game_thread_sync;',
        '\tinternal_SyncCounter m_voice_thread_sync;',
        '\tMutex m_mutex;',
        '};',
        '',
        '__EventData __0000_data;',
        '',
        'const uint __END_SYNC = 0x7fffffff;',
        '',
        'void Main()',
        '{',
        '\tif( IsBoolState(0,::__0000_data.m_is_break,::__0000_data.m_is_break) ) return;',
        '\t::__0000_data.m_counter++;',
        '\tconst uint32 MAX_EVENT_ID = 1;',
        '\tinternal_Initialize(MAX_EVENT_ID);',
        '\tinternal_GetEventState(0).SetName("開始");',
        '\tMutex_LockObject@ __internal_thread_lock = ::__0000_data.m_mutex.Lock();',
        '\tinternal_InitEventThread(0, ::__0000_data.m_counter, "Main", "開始");',
        '',
        '\tBeginLoading();',
        f'\tPreloadMap({_q(site.map)}, {_q(site.weather)}, -1);',
        '\tPreload("app:/ui/UiResourceGroup_InMission.sgo", -1);',
        '\tPreload("app:/ui/UiResourceGroup_MissionCleared.sgo", -1);',
        '\tPreload("app:/ui/UiResourceGroup_MissionFailed.sgo", -1);',
        *[f'\tPreload({_q(p)}, -1);' for p in preload],
        '\tPreloadPlayerResource();',
        '\tWaitPreload();',
        '\tOnline_WaitStart();',
        '\tEndLoading();',
        '',
        '\tWaitVoice();',
        '\tg_soldiers = GetTalkers();',
        '\t::__0000_data.m_game_thread_sync.Reset();',
        '\t::__0000_data.m_voice_thread_sync.Reset();',
        '\t::internal_CreateThread("__0000_voice_event");',
        '',
        '\tMain_usercode();',
        '',
        '\t::__0000_data.m_game_thread_sync.Update(__END_SYNC);',
        '\t::__0000_data.m_voice_thread_sync.Wait(__END_SYNC);',
        '}',
        '',
        'void Main_usercode()',
        '{',
        f'\tMap({_q(site.map)}, {_q(site.weather)});',
        f'\tCreatePlayer({_q(lay.player.name)});',
    ]
    lines.extend(events)
    # The NPC vehicles come out SPAWN_BATCH at a time, SPAWN_GAP s apart: 37 of them created in the first frame
    # (each a model, a body and a plugin entry set up at once) were the hitch the mission started with.
    # The player's own vehicles first, all at once: only the NPC ones wait.
    friends = 0
    for sgo, npc, point in sorted(placed, key=lambda e: bool(e[1])):
        path = _q('app:/object/' + mission_vehicle(sgo) + '.sgo')
        if npc:   # last argument: does it join the player's squad (no: the plugin flies/drives it)
            if friends and friends % SPAWN_BATCH == 0:
                lines.append(f'\tWait({SPAWN_GAP:.2f});')
            friends += 1
            lines.append(f'\tCreateFriend({_q(point.name)}, {path}, {plan.vehicle_level:.2f}, false);')
        else:
            lines.append(f'\tCreateVehicle2({_q(point.name)}, {path}, {plan.vehicle_level:.2f});')
    for kind, point in enemy_spots(plan, lay):
        lines.append(f'	CreateEnemy({_q(point.name)}, {_q("app:/object/" + kind + ".sgo")}, {plan.vehicle_level:.2f}, true);')
    bench = plan.scenario == BENCH
    if bench:
        lines.append('\tSetObjectInvincible(GetPlayerObject(0), true);   // (BENCH: nothing dies)')
    for i in range(0 if grand else plan.squads):
        if i and i % SQUAD_BATCH == 0:   # (perfrun's stress: hundreds of squads, not all in one frame)
            lines.append(f'\tWait({SPAWN_GAP:.2f});')
        lines.append(f'	CreateFriendSquad({_q(lay.player.name)}, 20, {_q(GRAND_SOLDIERS[0])}, {_q(GRAND_SOLDIERS[1])}, 6, '
                     f'{plan.vehicle_level:.2f}, false)' +
                     ('.SetTeamDamageAdjust_Squad(TEAM_ID_ENEMY, 0.0).SetAutoResurrectionSquad(true);' if bench else ';'))
    if bench and w.enabled and lay.enemy_points:
        pts = ', '.join(_q(p.name) for p in lay.enemy_points)
        lines += [
            '',
            f'\t// BENCH: the enemies topped up to {int(w.max_alive)}, {BENCH_BATCH} a call, the spots in a fixed order; they',
            '\t// are mortal but BENCH_ENEMY_LEVEL tough, so once out the count stays put (a dead one is made up).',
            f'\tarray<string> spots = {{ {pts} }};',
            '\tuint next = 0;',
            f'\tWait({w.first_delay:.1f});',
            '\twhile( true ) {',
            f'\t\tint slots = {int(w.max_alive)} - int(GetTeamObjectCount(TEAM_ID_ENEMY));',
            '\t\tif( slots > 0 ) {',
            f'\t\t\tint count = slots < {BENCH_BATCH} ? slots : {BENCH_BATCH};',
            f'\t\t\tCreateEnemyGroup(spots[next % spots.length()], {BENCH_SPREAD:.0f}, '
            f'{_q("app:/object/" + w.enemy + ".sgo")}, count, {w.level:.2f}, true);',
            '\t\t\tnext++;',
            f'\t\t\tWait({BENCH_GAP:.2f});',
            '\t\t} else {',
            '\t\t\tWait(1.0);',
            '\t\t}',
            '\t}',
        ]
    elif w.enabled and target_spots(lay) and targets:
        spots = target_spots(lay)
        per = max(1, int(w.per_wave))
        limit = min(int(w.max_alive), len(spots) * per)
        pts = ', '.join(_q(p.name) for p in spots)
        lines += [
            '',
            '\t// Refill free target slots up to per_wave at a time. Every other position is in the air.',
            f'\tarray<string> spots = {{ {pts} }};',
            '\tuint next = 0;',
            f'\tWait({w.first_delay:.1f});',
            '\twhile( true ) {',
            f'\t\tint slots = {limit} - int(GetTeamObjectCount(TEAM_ID_ENEMY));',
            '\t\tif( slots > 0 ) {',
            f'\t\t\tint count = slots < {per} ? slots : {per};',
            f'\t\t\tCreateEnemyGroup(spots[next % spots.length()], {TARGET_SPREAD:.0f}, {_q("app:/object/" + w.enemy + ".sgo")}, count, {w.level:.2f}, true);',
            '\t\t\tnext++;',
            '\t\t}',
            '\t\tWait(1.0);',
            '\t}',
        ]
    elif w.enabled and lay.enemy_points and w.enemy in PRIMER_KINDS:
        most, total, _ = PRIMER_KINDS[w.enemy]
        per = max(1, min(int(w.per_wave), most))
        pts = ', '.join(_q(p.name) for p in lay.enemy_points)
        lines += [
            '',
            '\t// The Primer creatures (EDF6VehicleCrew turns each to the enemy): the next',
            f'\t// {per} once no enemy is left, at most {total} in all.',
            f'\tarray<string> spots = {{ {pts} }};',
            '\tuint next = 0;',
            '\tuint made = 0;',
            f'\tWait({w.first_delay:.1f});',
            '\twhile( true ) {',
            f'\t\tif( GetTeamObjectCount(TEAM_ID_ENEMY) == 0 && made < {total} ) {{',
            f'\t\t\tfor( uint i = 0; i < {per}; i++ ) {{',
            f'\t\t\t\tCreateFriend(spots[next % spots.length()], {_q("app:/object/" + w.enemy + ".sgo")}, {w.level:.2f}, false);',
            '\t\t\t\tnext++;',
            '\t\t\t\tmade++;',
            '\t\t\t}',
            f'\t\t\tWait({max(w.interval, 10.0):.1f});',
            '\t\t}',
            '\t\tWait(1.0);',
            '\t}',
        ]
    elif w.enabled and lay.enemy_points:
        spawn = 'CreateEnemyGroup'
        pts = ', '.join(_q(p.name) for p in lay.enemy_points)
        per = max(1, int(w.per_wave))
        lines += [
            '',
            '\t// Enemy waves: once fewer than max_alive enemies live, the next spot gets a new group.',
            f'\tarray<string> spots = {{ {pts} }};',
            '\tuint next = 0;',
            f'\tWait({w.first_delay:.1f});',
            '\twhile( true ) {',
            f'\t\tint slots = {int(w.max_alive)} - int(GetTeamObjectCount(TEAM_ID_ENEMY));',
            '\t\tif( slots > 0 ) {',
            f'\t\t\tint count = slots < {per} ? slots : {per};',
            f'\t\t\t{spawn}(spots[next % spots.length()], 20, {_q("app:/object/" + w.enemy + ".sgo")}, count, {w.level:.2f}, true);',
            '\t\t\tnext++;',
            f'\t\t\tWait({w.interval:.1f});',
            '\t\t}',
            '\t\tWait(1.0);',
            '\t}',
        ]
        if flying:
            lines.insert(lines.index('\twhile( true ) {'), '\t// flying enemies are spawned at ground points too; they take off on their own')
    if air.enabled and (lay.far_points or lay.enemy_points):
        pts = ', '.join(_q(p.name) for p in (lay.far_points or lay.enemy_points))
        enemy = _q('app:/object/' + AIR_ENEMY + '.sgo')
        per = max(1, int(air.per_wave))
        lines += [
            '',
            '\t// Enemy jets in waves (AirWaves): once fewer than max_alive enemies are left, per_wave more from the far points.',
            f'\tarray<string> air = {{ {pts} }};',
            '\tuint nextAir = 0;',
            f'\tWait({air.first_delay:.1f});',
            '\twhile( true ) {',
            f'\t\tint slots = {int(air.max_alive)} - int(GetTeamObjectCount(TEAM_ID_ENEMY));',
            '\t\tif( slots > 0 ) {',
            f'\t\t\tint count = slots < {per} ? slots : {per};',
            '\t\t\tfor( int k = 0; k < count; k++ ) {',
            f'\t\t\t\tCreateFriend(air[nextAir % air.length()], {enemy}, {plan.vehicle_level:.2f}, false);',
            '\t\t\t\tnextAir++;',
            '\t\t\t}',
            f'\t\t\tWait({air.interval:.1f});',
            '\t\t}',
            '\t\tWait(1.0);',
            '\t}',
        ]
    if grand:
        lines += grand_main(plan, lay)
    lines += [
        '\t// The mission must never return on its own (stock scripts end the same way); leave from the pause menu.',
        '\twhile( true ) sys_Yield();',
        '}',
        '',
        *(grand_threads(plan, lay) if grand else []),
        'void __0000_voice_event()',
        '{',
        '\t::__0000_data.m_voice_thread_sync.Update(__END_SYNC);',
        '\t::__0000_data.m_game_thread_sync.Wait(__END_SYNC);',
        '}',
        '',
    ]
    return '\n'.join(lines)


def grand_main(plan: Plan, lay: Layout) -> list[str]:
    """The grand battle's opening in Main: the ships up on their raised points, the soldier squads by the player, the
    two threads started."""
    out = ['', '\t// The grand battle (GRAND): the ships, the squads, then the sky and the ground in threads of their own.']
    for sgo, _, p in grand_points(lay):
        out.append(f'\tCreateEnemy({_q(p.name)}, {_q(sgo)}, {plan.vehicle_level:.2f}, true);')
    for p in lay.enemy_points[-GRAND_BEARERS:]:
        out.append(f'\tCreateEnemy({_q(p.name)}, {_q(GRAND_BEARER)}, {plan.vehicle_level:.2f}, true);')
    spots = lay.enemy_points[:GRAND_SQUADS] or [lay.player]
    for p in spots:
        out.append(f'\tCreateFriendSquad({_q(lay.player.name)}, 40, {_q(GRAND_SOLDIERS[0])}, {_q(GRAND_SOLDIERS[1])}, 6, '
                   f'{plan.vehicle_level:.2f}, false);')
    out += ['\t::internal_CreateThread("GrandGround");', '\t::internal_CreateThread("GrandSky");']
    return out


def grand_threads(plan: Plan, lay: Layout) -> list[str]:
    """The two threads: the ground tops itself up with groups on the enemy spots, the sky with enemy jets and UFOs on
    the far points (and up high), each every few seconds while the enemies number under the caps."""
    ground = ', '.join(_q(p.name) for p in lay.enemy_points) or _q(lay.player.name)
    ships = {p.name for _, _, p in grand_points(lay)}
    far = ', '.join(_q(p.name) for p in lay.far_points if p.name not in ships) or ground
    gk = ', '.join(_q(x) for x in GRAND_GROUND)
    ak = ', '.join(_q(x) for x in grand_air())
    lv = f'{plan.vehicle_level:.2f}'
    return [
        'void GrandGround()',
        '{',
        f'\tarray<string> spots = {{ {ground} }};',
        f'\tarray<string> kinds = {{ {gk} }};',
        '\tuint next = 0;',
        '\tWait(15.0);',
        '\twhile( true ) {',
        f'\t\tif( GetTeamObjectCount(TEAM_ID_ENEMY) < {GRAND_GROUND_CAP + GRAND_AIR_CAP} ) {{',
        f'\t\t\tCreateEnemyGroup(spots[next % spots.length()], 30, kinds[next % kinds.length()], 6, {lv}, true);',
        '\t\t\tnext++;',
        '\t\t}',
        '\t\tWait(8.0);',
        '\t}',
        '}',
        '',
        'void GrandSky()',
        '{',
        f'\tarray<string> spots = {{ {far} }};',
        f'\tarray<string> kinds = {{ {ak} }};',
        '\tuint next = 0;',
        '\tWait(20.0);',
        '\twhile( true ) {',
        f'\t\tif( GetTeamObjectCount(TEAM_ID_ENEMY) < {GRAND_GROUND_CAP + GRAND_AIR_CAP} ) {{',
        '\t\t\tstring k = kinds[next % kinds.length()];',
        f'\t\t\tif( k.findFirst("edf6tr_jet") >= 0 ) {{ CreateFriend(spots[next % spots.length()], k, {lv}, false); '
        f'CreateFriend(spots[(next + 1) % spots.length()], k, {lv}, false); }}',
        f'\t\t\telse CreateEnemyGroup(spots[next % spots.length()], 40, k, 3, {lv}, true);',
        '\t\t\tnext++;',
        '\t\t}',
        '\t\tWait(10.0);',
        '\t}',
        '}',
        '',
    ]


# Our ground vehicles made placeable (the user, 2026-10-05: every vehicle we added on the map, to drive): the call-in
# SGO their own tool makes (tools/make_katyusha.py, make_artillery.py: its model and weapons are what that tool, and
# the installer, write) turned into a mission one (as_mission_sgo).
# These authored tracked vehicles are also buildable by a standalone range. Their
# call-in SGOs are not mission resources: keep private mission twins, and retain
# every generated model/weapon under the range's ledger owner as well.
TRACKED_MISSION = {DERIVED_PREFIX + kind + '_mission': GROUND_VEHICLES[kind] for kind in TRACKED}
# The X-Morph walkers (pylib/xm_walker.py on the Nix / the Proteus): built the same way, their files the model and the
# weapons (no collision or animation of their own: the host's).
WALKER_MISSION = {DERIVED_PREFIX + kind + '_mission': GROUND_VEHICLES[kind] for kind in WALKERS}
GROUND_MISSION: dict[str, str] = {'edf6tr_katyusha_mission': 'make_katyusha', 'edf6tr_artillery_mission': 'make_artillery',
                                  'edf6tr_andryusha_mission': 'make_katyusha',
                                  'edf6tr_drill_mission': 'make_drill', 'edf6tr_sidecar_mission': 'make_sidecar',
                                  # every vcobjects.TRACKED kind (tools/selftest.py holds them together); a literal: the
                                  # build cache reads the tools it names (pylib/buildcache.py source_recipes)
                                  'edf6tr_vulcan_mission': 'make_vulcan', 'edf6tr_bmpt_mission': 'make_bmpt',
                                  'edf6tr_quadvulcan_mission': 'make_quadvulcan',
                                  # the Dreadnought's three in one tool, one archive (tools/make_emp.py)
                                  'edf6tr_emp_mid_mission': 'make_emp',
                                  'edf6tr_emp_short_mission': 'make_emp',
                                  'edf6tr_emp_long_mission': 'make_emp',
                                  'edf6tr_tunguska_mission': 'make_tunguska',
                                  'edf6tr_pzh2000_mission': 'make_pzh2000',
                                  'edf6tr_sturmtiger_mission': 'make_sturmtiger', 'edf6tr_ciws_phalanx_mission': 'make_ciws_phalanx', 'edf6tr_flak88_mission': 'make_flak88', 'edf6tr_apocalypse_mission': 'make_apocalypse', 'edf6tr_gdf005_mission': 'make_gdf005', 'edf6tr_laser_mission': 'make_laser', 'edf6tr_railgun_mission': 'make_railgun', 'edf6tr_tos1_mission': 'make_tos1', 'edf6tr_patriot_mission': 'make_patriot'}
# The X-Morph units (pylib/xm_units.py): all built by tools/make_xmorph.py, its builder per unit (ground_tool). The V603
# ones and the walkers; the cars are the installer's rows (catalog INSTALLER_VEHICLES: edf6vc_<key>), the aircraft not on
# the range (yet).
GROUND_MISSION.update({f'{DERIVED_PREFIX}{u.key}_mission': 'make_xmorph'
                       for u in xm_units.requested() if u.family in (*xm_units.V603, 'mech')})


# GROUND_MISSION rows whose tool makes another vehicle by default: the vehicle_sgo argument naming theirs.
GROUND_VARIANTS: dict[str, tuple] = {'edf6tr_andryusha_mission': (GROUND_VEHICLES['andryusha'],),
                                     **{f'edf6tr_{k}_mission': (k,) for k in ('emp_mid', 'emp_short', 'emp_long')}}


def ground_tool(sgo_name: str):  # noqa: ANN201 - a make_<kind> module or make_xmorph's builder (buildcache.tool)
    """The generator of a GROUND_MISSION vehicle (build(root), vehicle_sgo(game)): its tool, an X-Morph unit's builder."""
    import buildcache
    import importlib
    kind = sgo_name.removeprefix(DERIVED_PREFIX).removesuffix('_mission')
    return buildcache.tool(kind) if kind in buildcache.XMORPH else importlib.import_module(GROUND_MISSION[sgo_name])


def range_files(sgo_name: str) -> tuple[str, ...]:
    """The generated Mods files a range row needs (also the M-map availability contract).

    The tracked builders emit one authored MRAB and their complete native weapon
    set and fitted collision; Root.cpk still supplies the native CAS dependency.
    A call-in SGO is not used by the range and must not be claimed on its behalf.
    """
    own = f'OBJECT/{sgo_name.upper()}.SGO'
    walker = WALKER_MISSION.get(sgo_name)
    if walker is not None:
        return (own, f'OBJECT/{walker.sgo}.MRAB', *(path.removeprefix('app:/').upper() for path in walker.weapons if path))
    vehicle = TRACKED_MISSION.get(sgo_name)
    if vehicle is None:
        return (own,)
    import texshare
    from make_tracked_combat import animation_path, collision_path
    kind = sgo_name.removeprefix(DERIVED_PREFIX).removesuffix('_mission')
    # its model's archive as its tool writes it: one merged with others' (pylib/texshare.py SHARED: the Dreadnought's
    # three emplacements, tools/make_emp.py)
    arc = f'{vehicle.sgo}.MRAB'
    return (own, f'OBJECT/{texshare.SHARED_IN.get(arc, arc)}', collision_path(kind), animation_path(kind),
            *(path.removeprefix('app:/').upper() for path in vehicle.weapons))



# The stock ground vehicles the range makes placeable from their call-in SGO (DERIVED), and the player call whose gun
# mounts they take (the first tier: its guns are the call-in SGO's). The call-in OBJECT's own vehicle_setup is not what
# the player gets (the call carries its own setup), and its recoil is not the call's: the Grape's [0.3, 5.5] against
# the call's [0.01, 0.1]; the helis' [0.0001, 0.1] / [0.01, 0.1] against [0, 0] (docs/re/recoil-re.md). The Nereid (409)
# already agrees; the Depth Crawler's mounts carry no recoil.
PLAYER_CALLS: dict[str, str] = {
    'edf6tr_vehicle401_striker_mission': 'EVEHICLE_STRIKER01',     # Grape
    'edf6tr_v506_heli_mission': 'EWEAPON394',                       # N9 Eros
    # Eros No. 6: its own call (DLC_VEHICLE_HELI_EDF6BENEFITS) carries napalm where the call-in SGO has the Eros's
    # missile, so it takes the call that mounts the same guns.
    'edf6tr_v506_heli_edf6benefits_mission': 'EWEAPON394',
    'edf6tr_v602_heli_mission': 'AWEAPON371',                       # Heron YG10E (the YG10 has no missile)
    'edf6tr_vehicle410_heli_mission': 'AWEAPON367',                 # HU04 Brute
}


def player_mounts(game: Game, sgo_name: str) -> list[recoil.Mount | None] | None:
    """The gun mounts (weapon, recoil) of the call that brings this vehicle to the player: ours (GROUND_MISSION) are
    requested by their own call, which tools/call_weapons.py makes from the vehicle's stock request
    (vcobjects.GROUND_VEHICLES); the stock ones by PLAYER_CALLS. None: no player call to follow."""
    if sgo_name in GROUND_MISSION:
        import call_weapons
        key = sgo_name.removeprefix(DERIVED_PREFIX).removesuffix('_mission')
        call = next(c for c in call_weapons.CALLS if c.ground == key)
        template = game.read('WEAPON', call_weapons.template_of(call).upper() + '.SGO')
        # The tier only scales the multipliers; the mounts are the request's whatever the level.
        return recoil.mounts_of(call_weapons.weapon_sgo(template, call, [(0.0, 1.0, 1.0)]), call.id)
    if sgo_name in PLAYER_CALLS:
        return recoil.mounts_of(game.read('WEAPON', PLAYER_CALLS[sgo_name] + '.SGO'), PLAYER_CALLS[sgo_name])
    return None


def _with_player_recoil(game: Game, sgo_name: str, data: bytes) -> bytes:
    """`data` with every mission_setup gun mount's recoil the player call's (pylib/recoil.py), when there is one."""
    mounts = player_mounts(game, sgo_name)
    return data if mounts is None else recoil.align_data(data, mounts, sgo_name)[0]


def _with_player_heli_motion(game: Game, sgo_name: str, data: bytes) -> bytes:
    """Give placed helis their matching request's flight parameters, not the OBJECT template's defaults.

    The Heron template is only 8.39 km/h (k=80, b=.0003, d=.99); its real YG10E request is
    74.94 km/h (k=90, b=.003). Keep the range's durability, fuel and weapons unchanged.
    """
    if sgo_name not in PLAYER_CALLS or '_heli' not in sgo_name:
        return data
    call = sgo.load(data=game.read('WEAPON', PLAYER_CALLS[sgo_name] + '.SGO'))
    delivery = call['Ammo_CustomParameter'][4]
    # The DLC Eros uses the same flight law as the standard Eros whose guns it carries.
    stock = DERIVED[sgo_name].removesuffix('_EDF6BENEFITS').lower()
    if not isinstance(delivery, list) or len(delivery) != 4 or delivery[2].lower() != f'app:/object/{stock}.sgo':
        raise ValueError(f'{sgo_name}: helicopter request targets another vehicle')
    motion = delivery[3][1]
    if not isinstance(motion, list) or len(motion) != 7 or not all(isinstance(v, (int, float)) and math.isfinite(v) for v in motion):
        raise ValueError(f'{sgo_name}: invalid helicopter flight parameters')
    if data[:4] == b'DSGO':
        doc = dsgo.parse(data)
        doc.root.get('mission_setup').items[1] = dsgo.Node(motion)
        return dsgo.write(doc)
    version, members = sgo.read(data)
    members['mission_setup'][1] = motion
    return sgo.write_depth_first(version, members)


class RangeBuilds:
    """The range's generated jet SGOs and collision shapes, keyed by their generator and source bytes.

    The game reader belongs to one range installation. Its immutable stock archive is streamed once per file
    identity, including its member directory; the SHA also covers stock reads made by nested model/geometry caches.
    Each external model group's input hashes are shared across all the jets using it in this installation.
    """

    def __init__(self, root: str) -> None:
        self.root = root
        self.archive = os.path.join(root, 'Root.cpk')
        self.groups: dict[str, dict] = {}
        self.vehicles: dict[tuple, bytes] = {}

    def source(self, group: str) -> dict:
        import derivedcache
        if group not in self.groups:
            key = derivedcache.group_key(self.root, group)
            identity = key['inputs']['archive']

            def stock_sha() -> str:
                with open(self.archive, 'rb') as source:
                    return hashlib.file_digest(source, 'sha256').hexdigest()

            key['stock_sha'] = derivedcache.fetch('range_jet', lambda: {'stock_identity': identity}, stock_sha)
            self.groups[group] = key
        return self.groups[group]

    def fetch(self, file: str | None, artifact: str, build: Callable[[], bytes], **settings) -> bytes:
        import derivedcache

        def key() -> dict:
            group = jet_models.model_group(file)
            return {'range': self.source('range_jet'), 'model': self.source(group) if group else None,
                    'file': file, 'artifact': artifact, 'settings': settings}

        return derivedcache.fetch('range_jet', key, build)


_BUILDS: RangeBuilds | None = None   # only during install; checks and writes share the same game reader


def vehicle_sgo(game: Game, sgo_name: str, jet_model: list[str] | None = None) -> bytes:
    """The SGO bytes the mission will load for this vehicle (generated ones are made here)."""
    if _BUILDS is None:
        return _vehicle_sgo(game, sgo_name, jet_model)
    key = (id(game), sgo_name, tuple(jet_model) if jet_model is not None else None)
    if key not in _BUILDS.vehicles:
        build = partial(_vehicle_sgo, game, sgo_name, jet_model)
        if sgo_name in JETS:
            jet = JETS[sgo_name]
            # A mission may override the default airframe without changing its mark.
            # Include the resolved archive and member in the derived SGO identity.
            _BUILDS.vehicles[key] = _BUILDS.fetch(jet.file or jet.box_model, sgo_name, build,
                                                   model=jet_model, airframe=jet.model)
        else:
            _BUILDS.vehicles[key] = build()
    return _BUILDS.vehicles[key]


def _vehicle_sgo(game: Game, sgo_name: str, jet_model: list[str] | None = None) -> bytes:
    if sgo_name == DREADNOUGHT_JET:   # with its turrets' gunner seats (tools/make_dreadnought.py)
        import make_jets
        return make_jets.with_passenger_seats(jet_sgo(game, sgo_name, jet_model), 0, DREADNOUGHT_TURRETS,
                                              game.read('OBJECT', make_jets.GUNNER_STOCK))
    if sgo_name in JETS:
        return jet_sgo(game, sgo_name, jet_model, jet=JETS[sgo_name])
    row = OPTIONAL_VEHICLES.get(sgo_name) or next(
        (item for item in OPTIONAL_VEHICLES.values() if item.spawn_sgo == sgo_name), None)
    if row:   # a private configured twin when present; the call-in prototype stays untouched
        path = os.path.join(game.root, 'Mods', *row.rel.split('/'))
        if not os.path.isfile(path):
            raise KeyError(row.rel)
        with open(path, 'rb') as f:
            return f.read()
    if sgo_name in PROTEUS_MISSION.values() or sgo_name in OPTIC_MISSION.values():
        return game.read('OBJECT', DERIVED[sgo_name] + '.SGO')   # the stock model (the Proteus's shield is a round of its own)
    if sgo_name in GROUND_MISSION:
        # A tool making two vehicles (make_katyusha: the Katyusha and the Andryusha) is told which (GROUND_VARIANTS).
        data = _GROUND_SGOS[sgo_name] if sgo_name in _GROUND_SGOS else ground_sgo(game, sgo_name)
        # The Freed bike's SGO (the sidecar's) is a script's already: it has its mission_setup next to vehicle_setup.
        data = data if 'mission_setup'.encode('utf-16le') + b'\0\0' in data else as_mission_sgo(data)
        return _with_player_recoil(game, sgo_name, data)
    stock = DERIVED.get(sgo_name)
    if stock:
        data = _with_player_heli_motion(game, sgo_name, as_mission_sgo(game.read('OBJECT', stock + '.SGO')))
        return _with_player_recoil(game, sgo_name, data)
    return game.read('OBJECT', sgo_name.upper() + '.SGO')


# The GROUND_MISSION vehicles' tool SGOs of the install running now (install: made side by side before its checks).
_GROUND_SGOS: dict[str, bytes] = {}


def _installed_ground_sgo(game_root: str, sgo_name: str, led: ledger.Ledger | None = None,
                          cache: Any = None, current_groups: dict[str, bool] | None = None) -> bytes | None:
    """Reuse the installer's verified call-in SGO in Mods/OBJECT/<veh>.SGO (with its LOD table stripped)
    instead of rebuilding the vehicle's full 3D model and Havok collision a second time (~10 min on cold install)."""
    import buildcache
    import model_lod
    import prebuilt
    import wt_tracked
    if not wt_tracked.ENABLED or prebuilt.seeding():
        return None
    kind = sgo_name.removeprefix(DERIVED_PREFIX).removesuffix('_mission')
    veh = GROUND_VEHICLES.get(kind) or WALKERS.get(kind)
    if veh is None:
        return None
    group = kind if kind in buildcache.XMORPH else GROUND_MISSION[sgo_name].removeprefix('make_')
    rel = f'OBJECT/{veh.sgo}.SGO'
    led = led or ledger.Ledger(game_root)
    if ledger.key(rel) not in set(led.owned_by(group)) or led.state(rel) != ledger.CURRENT:
        return None
    if current_groups is not None and group in current_groups:
        ok = current_groups[group]
    else:
        cache = cache or buildcache.Cache(game_root)
        ok = cache.recorded(group) and cache.current(group)
        if current_groups is not None:
            current_groups[group] = ok
    if not ok:
        return None
    with open(led.disk(rel), 'rb') as f:
        return model_lod.strip_table(f.read())


def ground_sgo(game: Game, sgo_name: str) -> bytes:
    """A GROUND_MISSION vehicle's SGO as its tool makes it (vehicle_sgo before the mission setup and the recoil)."""
    reused = _installed_ground_sgo(game.root, sgo_name)
    if reused is not None:
        return reused
    import buildcache
    import derivedcache
    import wt_tracked
    kind = sgo_name.removeprefix(DERIVED_PREFIX).removesuffix('_mission')
    group = kind if kind in buildcache.XMORPH else GROUND_MISSION[sgo_name].removeprefix('make_')
    # One build per distinct key: under the tests for the whole machine, in the installer for its reinstalls
    # (pylib/derivedcache.py INSTALL_NAMESPACES). The variant (GROUND_VARIANTS, this module's) is in the key: the
    # recipe is the generator's code alone.
    variants = GROUND_VARIANTS.get(sgo_name, ())
    extra = {'sgo': sgo_name, 'wt': wt_tracked.ENABLED, 'variants': repr(variants)}
    return derivedcache.fetch_group('ground_sgo', game.root, group,
                                    lambda: _site_or_build(game, sgo_name, group, extra,
                                                           lambda: ground_tool(sgo_name).vehicle_sgo(game, *variants)),
                                    **extra)


def _site_or_build(game: Game, sgo_name: str, group: str, extra: dict, build: Callable[[], bytes]) -> bytes:
    """`build()`, or the test site's copy of it (pylib/prebuilt.py, the asset groups' store; `installer.py seed`
    uploads what it builds): each SGO carries its vehicle's fitted collision, which is the whole tracked build (model,
    textures, fitting: 18 s a vehicle, 38 of them 581 of a cold install's 656 s range step, 2026-12-08), while the SGO
    itself is a few hundred KB. Keyed as the group: the generator's recipe, its portable inputs, `extra`, the build
    environment and the game build."""
    import prebuilt
    if not prebuilt.enabled():
        return build()
    import buildcache
    import derivedcache
    key = derivedcache.group_key(game.root, group)
    name = f'ground_sgo/{sgo_name.upper()}'
    rel = f'OBJECT/{sgo_name.upper()}.SGO'
    k = prebuilt.key(game.root, name, key['recipe'], key['inputs'], extra,
                     prebuilt.environment(buildcache.native_recipe()))
    got = prebuilt.fetch(name, k)
    if got is not None and set(got) == {rel}:
        return got[rel]
    data = build()
    if prebuilt.seeding() and prebuilt.upload(name, k, {rel: data}) is False:
        prebuilt.seed_failed('ground_sgo', sgo_name)
    return data

def _ground_sgo_job(cpk_root: str, sgo_name: str) -> bytes:
    """ground_sgo in a process of its own (model_workers.run_jobs): its game the same Root.cpk, read only."""
    return ground_sgo(Game(cpk_root), sgo_name)


def _make_ground_sgos(game: Game, names: list[str]) -> dict[str, bytes]:
    """ground_sgo of every one of `names`, reusing already-installed current SGOs first, and building only the
    remainder side by side (model_workers.group_workers at a time)."""
    import buildcache
    import model_workers
    out: dict[str, bytes] = {}
    if not names:
        return out
    led = ledger.Ledger(game.root)
    cache = buildcache.Cache(game.root)
    groups = sorted({
        (k if k in buildcache.XMORPH else GROUND_MISSION[n].removeprefix('make_'))
        for n in names
        for k in (n.removeprefix(DERIVED_PREFIX).removesuffix('_mission'),)
    })
    cache.prefetch(groups)
    current_groups: dict[str, bool] = {}
    missing: list[str] = []
    for name in names:
        got = _installed_ground_sgo(game.root, name, led, cache, current_groups)
        if got is not None:
            out[name] = got
        else:
            missing.append(name)
    if not missing:
        return out
    workers = model_workers.group_workers()
    if workers <= 1 or len(missing) <= 1:
        for name in missing:
            out[name] = ground_sgo(game, name)
        return out
    jobs = [(_ground_sgo_job, (game.root, name), name) for name in missing]
    out.update(zip(missing, model_workers.run_jobs(jobs, workers)))
    return out


def has_mission_setup(game: Game, sgo_name: str) -> bool:
    import sgo
    try:
        values = sgo.load(data=vehicle_sgo(game, sgo_name))
    except (KeyError, ValueError):
        return False
    return isinstance(values, dict) and 'mission_setup' in values


def _with_material_dependencies(led: ledger.Ledger, uses: tuple[str, ...]) -> tuple[str, ...]:
    """Close actual installed EDF4.1 shader aliases before recording range needs.

    Registry hashes describe the original model; material aliases are derived at
    install time. Read the installed model, so switching compatibility off also
    releases obsolete range shader references on its next generation.
    """
    import edf41_objects
    import edf41materials
    import mdb
    reg = edf41_objects.registry()
    private = set(reg['files']) - set(reg.get('shared', {}))
    aliases = set()
    for rel in uses:
        if ledger.key(rel) not in private:
            continue
        ext = os.path.splitext(rel)[1].upper()
        if ext not in ('.MDB', '.RAB', '.MRAB'):
            continue
        with open(led.disk(rel), 'rb') as file:
            data = file.read()
        if ext == '.MDB':
            models = [mdb.cmpl_decompress(data)]
        else:
            models = [member.data for member in mdb.rab_read(data).files if member.name.lower().endswith('.mdb')]
        for raw in models:
            for material in mdb.mdb_read(raw).materials:
                if material.shader.upper().startswith(edf41materials.PREFIX):
                    name = edf41materials.source_name(material.shader)
                    if name is not None:
                        aliases.add(edf41materials.shader_path(name))
    for rel in sorted(aliases):
        if not os.path.isfile(led.disk(rel)):
            raise RuntimeError(f'4.1 模型依赖的材质文件不在 Mods 里：{rel}；先重新运行安装器')
    return tuple(dict.fromkeys((*uses, *sorted(aliases))))


def _write_derived(game_root: str, game: Game, wanted: set[str], uses: tuple[str, ...] = ()) -> None:
    """Makes Mods/OBJECT hold exactly the generated vehicles in `wanted` (files with our prefix only), with the
    models and guns they use, and records in the ledger (pylib/ledger.py) every file the range now needs:
    what it wrote and what it uses from tools/make_jets.py (the elevon bomber, `uses`: the Primer creatures'). What it
    needed before and does not now is released, so a model or gun nobody else needs goes with it."""
    led = ledger.Ledger(game_root)
    before = set(led.owned_by(OWNER))
    jets = wanted & JETS.keys()
    held = {ledger.key(f'OBJECT/{name.upper()}.SGO') for name in wanted}
    for rel in _with_material_dependencies(led, uses):
        led.need(OWNER, rel)
        held.add(ledger.key(rel))
    for f in sorted({JETS[n].file for n in jets if JETS[n].file}):
        held.add(_need_model(led, game, f))
        if f in jet_models.ANIMATIONS:
            rel = f'OBJECT/{jet_models.ANIMATIONS[f]}'
            led.put(OWNER, rel, jet_models.animation(game, f))
            held.add(ledger.key(rel))
    if jets:
        for name, data in jet_guns(game).items():
            led.put(OWNER, f'WEAPON/{name}', data)
            held.add(ledger.key(f'WEAPON/{name}'))
    if DREADNOUGHT_JET in jets:
        # Its fighters (the hangar launches them) and every model's airframe: tools/make_dreadnought.py's files, its own
        # SGO aside (the range's is EDF6TR_DREADNOUGHT_MISSION.SGO: vehicle_sgo). The installer's when its build cache
        # says they are what this generator, its model folder and the plugin ini's hangar fitting make now (pylib/
        # buildcache.py Cache.current, the installer's own test: no 3 minute rebuild on every range install now that the
        # map always places it), else built here with that fitting.
        import buildcache
        import make_dreadnought
        made = make_dreadnought.made_files()
        hangars = make_dreadnought.hangars_of(game_root, [])
        installed = buildcache.Cache(game_root).current(make_dreadnought.OWNER, {'hangars': dreadnought_model.hangars_text(hangars)})
        if installed and all(os.path.isfile(led.disk(rel)) for rel in made):
            for rel in made:
                led.need(OWNER, rel)
                held.add(ledger.key(rel))
        else:
            for rel, data in make_dreadnought.build(game.root, hangars).items():
                if rel != f'OBJECT/{make_dreadnought.SGO_FILE}':
                    led.put(OWNER, rel, data)
                    held.add(ledger.key(rel))
    if SAZABI_JET in jets:
        from vcobjects import sazabi_weapons, sazabi_rounds
        # A standalone range needs both the mounted weapons and plugin-fired beams. Register these
        # even after a full install, so removing that install cannot break a range still using them.
        for folder, files in (('WEAPON', sazabi_weapons(game)), ('OBJECT', sazabi_rounds(game))):
            for name, data in files.items():
                rel = f'{folder}/{name}'
                led.put(OWNER, rel, data)
                held.add(ledger.key(rel))
    import texshare
    on_disk = lambda f: os.path.isfile(led.disk(f'OBJECT/{f}'))  # noqa: E731 - a file under Mods/OBJECT there
    # the elevon model is in tools/make_jets.py's merged archive when that is installed (pylib/texshare.py)
    elevon = f'OBJECT/{texshare.installed(JET_ELEVON_FILE, on_disk)}'
    if any(JETS[n].model is None for n in jets) and not os.path.isfile(led.disk(elevon)):
        # The default bomber's shape is measured on the grounded elevon model.
        # A standalone range installation must generate that same model too.
        led.put(OWNER, elevon, jet_models.elevon_archive(game))
    elevons = os.path.isfile(led.disk(elevon))
    if elevons and any(JETS[n].model is None for n in jets):
        led.need(OWNER, elevon)
        held.add(ledger.key(elevon))
    import aircraft_collision
    for name in sorted(jets):
        key = aircraft_collision.model_key(JETS[name], JET_ELEVON_MODEL if elevons else None)
        # the Dreadnought's (its fighters' too) are the block above's: the installer's fitting and DN_GRID, which this
        # generic rebuild (every hangar fitted) had written over
        if key is not False and key not in aircraft_collision.DN_FILES:
            rel = f'OBJECT/{aircraft_collision.file_of(key)}'
            # Rebuild from the same Root.cpk/model recipe, never reuse a stale
            # loose shape with a different mesh or a previous collision version.
            build = partial(aircraft_collision.build, game, key)
            shape = build() if _BUILDS is None else _BUILDS.fetch(key, rel, build, mode=aircraft_collision.MODE,
                                                                  grid=aircraft_collision.grid_of(key))
            led.put(OWNER, rel, shape)
            held.add(ledger.key(rel))
    built = {**TRACKED_MISSION, **WALKER_MISSION}
    built_by: dict[str, dict[str, bytes]] = {}   # a tool building several of these rows (make_emp): built once
    cache = None
    for name in sorted(wanted & built.keys()):
        vehicle = built[name]
        expected = set(range_files(name)[1:])
        # The installer's files when its build cache says they are what this generator and its inputs make now (pylib/
        # buildcache.py Cache.current, as the Dreadnought's above): every one of these was built again here, one after
        # the other, on every install, the installer's cockpits grafted again too (2026-11-10: about 3 of an update's 13
        # minutes, docs/feedback/feedback-2026-11-10-installer-en.md), else built here.
        # its tool's build-cache group and ledger owner: the kind's own, the Dreadnought's three emplacements' one
        # (tools/make_emp.py, which builds all three: what this row needs of it is `expected`)
        kind = name.removeprefix(DERIVED_PREFIX).removesuffix('_mission')
        group = kind if vehicle.tool == 'make_xmorph' else vehicle.tool.removeprefix('make_')
        if cache is None:
            import buildcache
            cache = buildcache.Cache(game_root)
        owned = set(led.owned_by(group))
        if cache.recorded(group) and {ledger.key(rel) for rel in expected} <= owned and cache.current(group):
            for rel in sorted(expected):
                led.need(OWNER, rel)
                held.add(ledger.key(rel))
            continue
        files = built_by.get(group)
        if files is None:
            files = built_by[group] = ground_tool(name).build(game.root)
        dependencies = {rel: data for rel, data in files.items() if rel != f'OBJECT/{vehicle.sgo}.SGO'}
        if group != kind:   # one of the tool's vehicles: its files, the shared archive among them
            dependencies = {rel: data for rel, data in dependencies.items() if rel in expected}
        if set(dependencies) != expected:
            raise ValueError(f'{name}: builder dependencies differ from the range catalog')
        for rel, data in dependencies.items():
            led.put(OWNER, rel, data)
            held.add(ledger.key(rel))
    for name in sorted(wanted):
        rel = f'OBJECT/{name.upper()}.SGO'
        changed_consumer = name in {*PROTEUS_MISSION.values(), *OPTIC_MISSION.values()} and led.changed(rel)
        if changed_consumer:
            # Retain the original ledger fingerprint so a later uninstall still
            # recognizes this file as somebody else's edit.
            with open(led.disk(rel), 'rb') as file:
                data = file.read()
        else:
            # on the archive each model is in on disk: the merged one when installed (pylib/texshare.py)
            data = texshare.redirect(vehicle_sgo(game, name, JET_ELEVON_MODEL if elevons else None), texshare.moved(on_disk))
        if name in RANGE_AIRFRAMES:
            import make_jets
            if tuple(make_jets.model_ref(data)[:2]) != JETS[name].model:
                raise ValueError(f'{name}: incorrect installed airframe, expected {JETS[name].model}')
        if name in PROTEUS_MISSION.values():
            import make_proteus
            held.add(ledger.key(make_proteus.range_shield(led, game, OWNER)))
        if name in OPTIC_MISSION.values():
            import make_optics
            data, needs = make_optics.range_vehicle(led, game, data, OWNER)
            held.update(ledger.key(dep) for dep in needs)
        if not changed_consumer:
            led.put(OWNER, rel, data)
    _release_derived(led, before - held)
    _remove_legacy(game_root, keep=wanted)


def _release_derived(led: ledger.Ledger, rels: set[str]) -> tuple[list[str], list[str]]:
    """An edited Proteus/optic consumer keeps its model schema and ledger record.

    Keeping the record also protects it from the pre-ledger prefix cleanup.
    """
    protected = set()
    for private in PROTEUS_MISSION.values():
        rel = f'OBJECT/{private.upper()}.SGO'
        if rel in rels and led.changed(rel):
            protected.add(rel)
            # An edit may switch between the two models, so retain the resource
            # group rather than assuming it still refers to its original host.
            for source in PROTEUS_MISSION:
                host = source.upper().removesuffix('_MISSION')
                protected.update(f'OBJECT/EDF6VC_{host}.{ext}' for ext in ('MRAB', 'CAS'))
    import make_optics
    for private in OPTIC_MISSION.values():
        rel = f'OBJECT/{private.upper()}.SGO'
        if rel in rels and led.changed(rel):
            protected.add(rel)
            with open(led.disk(rel), 'rb') as file:
                _, needs = make_optics.redirect(file.read())
            protected.update(ledger.key(dep) for dep in needs)
    deleted, kept = led.release(OWNER, sorted(rels - protected))
    return deleted, kept + [led.disk(rel) for rel in sorted(protected) if os.path.isfile(led.disk(rel))]


def _need_model(led: ledger.Ledger, game: Game, file: str) -> str:
    """A jet model archive (pylib/jet_models.py): the one tools/make_jets.py or an earlier install wrote (the merged
    archive it is in, pylib/texshare.py installed), else made now; recorded as the range's either way. Returns its
    ledger key."""
    import texshare
    rel = f'OBJECT/{texshare.installed(file, lambda f: os.path.isfile(led.disk(f"OBJECT/{f}")))}'
    if os.path.isfile(led.disk(rel)):
        led.need(OWNER, rel)
    elif file == jet_models.SAZABI_FILE:   # the installer's (tools/make_sazabi.py), else made from its model folder
        folder = sazabi_model.model_dir()
        if folder is None:
            raise RuntimeError('没有沙扎比模型目录（models/sazabi）：测试场放不了沙扎比')
        led.put(OWNER, rel, sazabi_model.build_archive(game, folder)[0])
    elif file in jet_models.DN_FILES:   # tools/make_dreadnought.py's, else made from its model folder
        folder = dreadnought_model.model_dir()
        if folder is None:
            raise RuntimeError('没有无畏舰模型目录（models/dreadnought）：测试场放不了无畏舰')
        led.put(OWNER, rel, dreadnought_model.build_archive(game, folder, jet_models.DN_FILES[file])[0])
    elif file in jet_models.REALJET_FILES:
        # Standalone range: use the same cockpit and LOD build as the support aircraft.
        import make_real_jets
        files = make_real_jets.build(game.root, models=(jet_models.REALJET_FILES[file],))
        led.put(OWNER, rel, files[rel])
    elif file in jet_models.GENERATED_FILES:
        led.put(OWNER, rel, jet_models.generated(game, file))
    else:
        recipe = {**jet_models.MODELS, **jet_models.SUB_MODELS}[file]
        led.put(OWNER, rel, jet_models.build(game, {file: recipe})[file])
    return ledger.key(rel)


def _remove_legacy(game_root: str, keep: set[str] = frozenset()) -> bool:
    """Our prefixed vehicles a range from before the ledger wrote (the ledger does not know them)."""
    d = object_dir(game_root)
    if not os.path.isdir(d):
        return False
    led = ledger.Ledger(game_root)
    gone = [f for f in os.listdir(d) if f.lower().startswith(DERIVED_PREFIX) and f.lower()[:-4] not in keep
            and not led.owners(f'OBJECT/{f}')]
    for f in gone:
        os.remove(os.path.join(d, f))
    if not os.listdir(d):
        os.rmdir(d)
    return bool(gone)


def mission_dir(game_root: str, mission: str) -> str:
    return os.path.join(game_root, 'Mods', 'MISSION', 'EDF6', mission)


def ours(game_root: str, mission: str) -> bool:
    return os.path.isfile(os.path.join(mission_dir(game_root, mission), MARKER))


def installed(game_root: str) -> bool:
    """The range's missions (the range's and the PvP presets') are written and its pack is in the mode table (both are
    needed to play it)."""
    return all(ours(game_root, m) for m in (RANGE_MISSION, *PVP_MISSIONS)) and packs.range_installed(game_root)


def _set_pack(game_root: str, present: bool) -> list[str]:
    """The range's mission pack in or out of the mode table, the EDF5 packs kept as they are. The pack and the mission
    go together: a pack naming a mission folder that is gone would be a menu entry the game cannot load."""
    if packs.range_installed(game_root) == present:
        return []
    try:
        return packs.set_packs(game_root, packs.enabled(game_root) and packs.wanted(game_root), present)
    except packs.Refused as e:
        raise RuntimeError(f'测试场任务包{"没有注册，测试场进不去" if present else "撤不掉，测试场关卡保留"}：{e}') from e


def register_pack(game_root: str) -> list[str]:
    """The range's pack, when the mode table does not have it yet (the installer writes it first; this is for the
    range's own window). Nothing written when it cannot be."""
    return _set_pack(game_root, True)


def spawned(plan: Plan) -> set[str]:
    """Every object SGO name (no app:/object/, no .sgo) the mission's script creates: the placed vehicles, the air
    waves' enemy jet, the grand battle's sky. The generated ones among them must be written (_write_derived) and the
    placed ones checked for a mission_setup: a script that creates an SGO the game cannot find ends the game (2026-10-05
    10:40, dump EDF6.exe.79680: the grand battle's CreateFriend of the enemy fighter, never written, faulted in the
    game's own error stop)."""
    names = {mission_vehicle(x) for x, _ in placements(plan)}
    if plan.air.enabled:
        names.add(AIR_ENEMY)
    if plan.scenario == GRAND:
        names |= {sgo.removeprefix('app:/object/').removesuffix('.sgo') for sgo in grand_air()}
    return names


def always_spawned() -> set[str]:
    """The generated vehicles the range pack's fixed missions create whatever the plan is: the combined-arms battle's
    (tools/combined_arms_mission.py, a row of the same pack). Written and checked with every install, like the PvP
    presets' (2026-12-10: its enemy jet and 403 tank were only there when the launcher's plan happened to place them,
    and the mission never got past the loading screen)."""
    import combined_arms_mission
    return {name for name in combined_arms_mission.spawned() if name.startswith(DERIVED_PREFIX)}


def install(game_root: str, plan: Plan) -> list[str]:
    global _BUILDS
    try:
        return _install(game_root, plan)
    finally:
        _GROUND_SGOS.clear()
        _BUILDS = None


def _install(game_root: str, plan: Plan) -> list[str]:
    """Writes the range's mission and the PvP presets' (PVP_PLANS; its pack registered last, when missing: a failure leaves a folder no mode names,
    never a mode naming a folder that is not there) and takes a range out of the story's missions it used to replace
    (LEGACY_SLOTS). Refuses to touch a folder another mod put there."""
    # The range's pack names every one of these folders (the range and the PvP presets): all written, or none touched.
    for mission in (RANGE_MISSION, *PVP_MISSIONS):
        out = mission_dir(game_root, mission)
        if os.path.isdir(out) and os.listdir(out) and not ours(game_root, mission):
            raise RuntimeError(f'{out} 已有别的 mod 的文件，不覆盖。请先手动处理。')
    global _BUILDS
    game = Game(game_root)
    _BUILDS = RangeBuilds(game.root)
    plan, skipped = without_missing(game_root, plan)
    presets = {mission: without_missing(game_root, p)[0] for mission, p in PVP_PLANS.items()}
    every = (plan, *presets.values())
    wave = enemy_row(plan.waves.enemy) if plan.waves.enabled else None
    if wave and not catalog.available(game_root, wave):
        raise RuntimeError(f'敌人「{wave.label}」的文件不在 Mods 里（{wave.rel}）：先运行 EDF6VehicleCrew 安装器选「安装」，'
                           '或换一种敌人')
    own = placeable_derived() | always_spawned()
    checked = {sgo_name for p in every
               for sgo_name in (spawned(p) & (DERIVED.keys() | JETS.keys() | {mission_vehicle(x) for x, _ in placements(p)})) | own}
    _GROUND_SGOS.update(_make_ground_sgos(game, sorted(checked & GROUND_MISSION.keys())))
    for sgo_name in sorted(checked):   # each once (the plans share most): a jet's SGO is seconds to make
        if not has_mission_setup(game, sgo_name):
            raise RuntimeError(f'{sgo_name} 没有 mission_setup，不能由脚本放置（会让游戏崩溃）')
    # The installer's files the range's script names (its placed sedan / 4.1 vehicles, a 4.1 wave): needed by the range too
    # (pylib/ledger.py), so taking the installer's part away leaves them while the range uses them.
    uses = sorted({rel for p in every for s, _ in placements(p) if s in OPTIONAL_VEHICLES
                   for rel in catalog.files_of(OPTIONAL_VEHICLES[s])}
                  | (set(catalog.files_of(wave)) if wave else set()))
    text, points_file, placed, primer = _range_files(game_root, game, plan)
    # The presets' scripts before anything is written (one that does not fit its site stops the install here).
    preset_files = {}
    for mission, p in presets.items():
        points = game.read(f'MISSION/EDF6/{p.site}', 'MISSION.RMPA')
        preset_files[mission] = (p.site, script(p, layout(rmpa.points(points), small_count(p), far_reserved(p))), points)
    for mission in LEGACY_SLOTS:   # the story's missions back first, whether or not the pack can be registered
        _remove(game_root, mission)
    import streamworld
    streamworld.install_range(game_root)
    # Every vehicle of ours the M map's 「摆放」 makes (PLACEABLE_DERIVED), whether this plan places it or not.
    _write_derived(game_root, game, {x for p in every for x in spawned(p) if x in DERIVED} | own,
                   (PRIMER_FILES if primer else ()) + tuple(uses))
    _write_mission(game_root, game, RANGE_MISSION, plan.site, text, points_file)
    # A complete install establishes a fresh range baseline. A previous editor
    # snapshot (including an interrupted transaction) must not revert this install.
    backup = os.path.join(game_root, 'Mods', 'Plugins', EDITOR_BACKUP)
    if os.path.isfile(backup):
        os.replace(backup, backup + '.previous')
    for mission, (site, preset, points) in preset_files.items():
        _write_mission(game_root, game, mission, site, preset, points)
    register_pack(game_root)
    return ([f'{p.name}: {s}{"（NPC 驾驶）" if npc else ""}' for s, npc, p in placed] + skipped
            + [f'对战预制关 {mission}：{site_of(p.site).label}，' + ('、'.join(f'{s} ×{n}' for s, n in p.vehicles.items())
                                                              or '不放载具') for mission, p in presets.items()])


def _range_files(game_root: str, game: Game, plan: Plan) -> tuple[str, bytes, list, bool]:
    """The range mission's script and points for `plan`, the placements (name, NPC-driven, point) and whether its waves
    are the Primer creatures (their files then must be in Mods)."""
    points_file = game.read(f'MISSION/EDF6/{plan.site}', 'MISSION.RMPA')
    lay = layout(rmpa.points(points_file), small_count(plan), far_reserved(plan))
    if plan.site == DEFAULT_SITE:
        from streamworld import RANGE_PATH
        # M045's points were sampled on uneven stock ground. Preserve their
        # facing vectors but seat them on the authored, level test apron.
        points_file = rmpa.moved(points_file, {
            p.name: ((p.pos[0], .8, p.pos[2]), (p.face[0], p.face[1]+.8-p.pos[1], p.face[2]))
            for p in rmpa.points(points_file)
        })
        text = script(plan, lay, arena=replace(site_of(plan.site), map=RANGE_PATH))
    else:
        text = script(plan, lay)
    placed = [(s, npc, p) for s, npc, p in
              spots_for(plan, layout(rmpa.points(points_file), small_count(plan), far_reserved(plan)))]
    if plan.scenario == GRAND:   # the ships' points up in the air
        for _, dy, p in grand_points(lay):
            points_file = rmpa.raised(points_file, {p.name}, dy)
    if target_ranged(plan):
        points_file = rmpa.raised(points_file, {p.name for p in air_targets(lay)}, TARGET_AIR)
    if plan.waves.enabled and plan.waves.enemy in PRIMER_KINDS:
        points_file = rmpa.raised(points_file, {p.name for p in lay.enemy_points}, PRIMER_KINDS[plan.waves.enemy][2])
    primer = plan.waves.enabled and plan.waves.enemy in PRIMER_KINDS
    if primer and not all(os.path.isfile(os.path.join(game_root, 'Mods', *rel.split('/'))) for rel in PRIMER_FILES):
        raise RuntimeError('没有星导者生物的机体（Mods/OBJECT/EDF6VC_CENTIPEDE / _DRAGONFLY / _HAWKMOTH / _EMPEROR / _BUTTERFLY.SGO）：先运行 EDF6VehicleCrew 安装器选「安装」')
    return text, points_file, placed, primer


SCENARIO_FILES = ('MISSION.JSON', 'MISSION.AC', 'MISSION.RMPA', MARKER)


def scenario_backup(game_root: str) -> str:
    """Where write_scenario keeps the range mission's original files until restore_scenario: on disk, beside the game
    queue (pylib/gamelease.py), so a run that dies keeps them; never in the game folder."""
    import gamelease
    return os.path.join(gamelease.queue_dir(game_root), 'range-scenario-original')


def write_scenario(game_root: str, plan: Plan) -> list[str]:
    """Only the range mission's own folder rewritten for `plan`, nothing generated: for a measurement that needs a
    scenario on an installed range (tools/perfrun.py), not a fresh install, which regenerates every derived vehicle
    (minutes) and touches the whole Mods tree. Refuses unless the range is installed, the waves' enemy is one the range
    knows (ENEMIES) and every generated SGO the plan spawns is already in Mods, and while an earlier run's originals
    are still kept (restore_scenario first). The originals go to scenario_backup before anything is written, all of
    them or none (the backup is built aside and renamed into place). Returns what without_missing left out of the
    plan."""
    backup = scenario_backup(game_root)
    if installed(game_root) and os.path.exists(backup):
        raise RuntimeError(f'上一次的测试场原件还留在 {backup}：先 python tools/perfrun.py --restore')
    game, plan, skipped, text, points_file = _scenario_files(game_root, plan)
    out = mission_dir(game_root, RANGE_MISSION)
    # The backup is whole or not there: built aside, then renamed into place in one step, so a copy that fails
    # (disk full, a file held) leaves no half backup that refuses every later run and that restore cannot read.
    building = backup + '.tmp'   # never a backup: what a run that died while building left is thrown away
    shutil.rmtree(building, ignore_errors=True)
    try:
        os.makedirs(building)
        absent = []
        for name in SCENARIO_FILES:
            if os.path.exists(os.path.join(out, name)):
                shutil.copy2(os.path.join(out, name), os.path.join(building, name))
            else:
                absent.append(name)
        with open(os.path.join(building, 'absent.json'), 'w', encoding='utf-8') as f:
            json.dump(absent, f)
        os.replace(building, backup)
    except BaseException:
        shutil.rmtree(building, ignore_errors=True)
        raise
    try:
        _write_mission(game_root, game, RANGE_MISSION, plan.site, text, points_file)
    except BaseException:
        restore_scenario(game_root)
        raise
    return skipped


def rewrite_scenario(game_root: str, plan: Plan) -> list[str]:
    """The range mission's files rewritten for `plan` within one measurement whose first write_scenario kept the
    originals (tools/perfrun.py's next leg in the same launch): the same checks as write_scenario, the kept originals
    left as they are (the files found before the run, not the previous leg's), so restore_scenario still puts back
    what was there before the run. Refuses when nothing is kept (write_scenario first). Returns what without_missing
    left out of the plan."""
    if not os.path.isfile(os.path.join(scenario_backup(game_root), 'absent.json')):
        raise RuntimeError('测试场原件没有备份：同一次测量的第一段先用 write_scenario')
    game, plan, skipped, text, points_file = _scenario_files(game_root, plan)
    _write_mission(game_root, game, RANGE_MISSION, plan.site, text, points_file)
    return skipped


def check_scenario(game_root: str, plan: Plan) -> list[str]:
    """write_scenario's checks alone, nothing written (tools/perfrun.py: every range leg before the launch, so a leg
    that would be refused is not found out half way through it). Returns what without_missing would leave out."""
    return _scenario_files(game_root, plan)[2]


def _check_installed_vehicle(game_root: str, name: str) -> None:
    import sgo
    path = os.path.join(game_root, 'Mods', 'OBJECT', name.upper() + '.SGO')
    with open(path, 'rb') as src:
        data = src.read()
    values = sgo.load(data=data)
    if not isinstance(values, dict) or 'mission_setup' not in values:
        raise RuntimeError(f'{name}: missing mission_setup in installed SGO')
    if name in RANGE_AIRFRAMES:
        import make_jets
        archive, member = JETS[name].model
        if tuple(make_jets.model_ref(data)[:2]) != (archive, member):
            raise RuntimeError(f'{name}: wrong installed airframe')
        if not os.path.isfile(os.path.join(game_root, 'Mods', *archive[5:].upper().split('/'))):
            raise RuntimeError(f'{name}: missing installed archive {archive}')


def _scenario_files(game_root: str, plan: Plan) -> tuple:
    """write_scenario's / rewrite_scenario's checks, then what they write: (game, the plan without what is missing,
    what was left out, the script, the points)."""
    if not installed(game_root):
        raise RuntimeError('测试场没有装：先运行 EDF6VehicleCrew 安装器选「安装」')
    if plan.waves.enabled and plan.waves.enemy not in {s for s, _, _ in ENEMIES}:
        raise RuntimeError(f'测试场不认识敌人「{plan.waves.enemy}」（gen.ENEMIES）：脚本创建不存在的 SGO 会让游戏退出')
    game = Game(game_root)
    plan, skipped = without_missing(game_root, plan, installed_only=True)
    wave = enemy_row(plan.waves.enemy) if plan.waves.enabled else None
    if wave and not catalog.available(game_root, wave):
        raise RuntimeError(f'敌人「{wave.label}」的文件不在 Mods 里（{wave.rel}）')
    missing = sorted(x for x in spawned(plan) & (DERIVED.keys() | JETS.keys())
                     if not os.path.isfile(os.path.join(game_root, 'Mods', 'OBJECT', x.upper() + '.SGO')))
    if missing:
        raise RuntimeError(f'{"、".join(missing)} 不在 Mods/OBJECT（测试场只留当前方案要用的生成载具）：'
                           '先在测试场启动器里用这个方案装一次')
    for sgo_name in spawned(plan) & (DERIVED.keys() | JETS.keys() | {mission_vehicle(x) for x, _ in placements(plan)}):
        if sgo_name in DERIVED or sgo_name in JETS:
            _check_installed_vehicle(game_root, sgo_name)
        elif not has_mission_setup(game, sgo_name):
            raise RuntimeError(f'{sgo_name} 没有 mission_setup，不能由脚本放置（会让游戏崩溃）')
    text, points_file, _, _ = _range_files(game_root, game, plan)
    return game, plan, skipped, text, points_file


def restore_scenario(game_root: str) -> bool:
    """The range mission's files as write_scenario found them, byte for byte (mtimes too), and the kept originals
    removed; False when none were kept."""
    backup = scenario_backup(game_root)
    if not os.path.isfile(os.path.join(backup, 'absent.json')):
        return False
    with open(os.path.join(backup, 'absent.json'), encoding='utf-8') as f:
        absent = json.load(f)
    out = mission_dir(game_root, RANGE_MISSION)
    for name in SCENARIO_FILES:
        path = os.path.join(out, name)
        if name in absent:
            with contextlib.suppress(FileNotFoundError):
                os.remove(path)
        else:
            shutil.copy2(os.path.join(backup, name), path)
    shutil.rmtree(backup)
    return True


def _write_mission(game_root: str, game: Game, mission: str, site: str, text: str, points: bytes) -> None:
    """A stock mission folder's three files: the script, the site's points, and the site's MISSION.JSON (no EDF.dll
    string names it; a new folder has no stock one under it, as RM015's had); and the MARKER that makes it ours."""
    out = mission_dir(game_root, mission)
    marker = 'EDF6 测试场（EDF6VehicleCrew/testrange）：「测试场」任务包的关卡。删除本目录即删除测试场关卡。'
    # Claim an empty folder first so a retry after an interrupted install recognizes its own files.
    files = {
        MARKER: (marker + os.linesep).encode('utf-8'),
        'MISSION.JSON': game.read(f'MISSION/EDF6/{site}', 'MISSION.JSON'),
        'MISSION.AC': b'\xef\xbb\xbf' + text.encode('utf-8'),
        'MISSION.RMPA': points,
    }
    for name, data in files.items():
        path = os.path.join(out, name)
        if modfiles.read(path) != data:
            modfiles.atomic_write(path, data)


def without_missing(game_root: str, plan: Plan, *, installed_only: bool = False) -> tuple[Plan, list[str]]:
    """`plan` without the vehicles whose files the installer writes and this game's Mods does not have (the sedan when
    its build failed, EDF4.1's objects before the installer has run: catalog.available), nor the X-Morph units whose
    model folder this machine has not (pylib/xm_units.py: not deployed), and what was left out, said so. Nothing else
    changes: a range without them is the same range."""
    held = {*plan.vehicles, *plan.friends}
    gone = sorted(s for s in held if s in OPTIONAL_VEHICLES and not catalog.available(game_root, OPTIONAL_VEHICLES[s]))
    # A scenario rewrite consumes the installed files. The authoring kit is
    # only needed to generate them during installation.
    undeployed = [] if installed_only else sorted(s for s in held if not makeable(s))
    if not installed_only and plan.air.enabled and not makeable(AIR_ENEMY):
        plan = replace(plan, air=replace(plan.air, enabled=False))
        if AIR_ENEMY not in undeployed:
            undeployed.append(AIR_ENEMY)
    if not gone and not undeployed:
        return plan, []
    left = {*gone, *undeployed}
    kept = replace(plan, vehicles={s: n for s, n in plan.vehicles.items() if s not in left},
                   friends={s: n for s, n in plan.friends.items() if s not in left})
    return kept, [f'跳过 {OPTIONAL_VEHICLES[s].label}：它的文件不在 Mods 里（{OPTIONAL_VEHICLES[s].rel}，先运行安装器）'
                  for s in gone] + [f'跳过 {catalog.short(dict(VEHICLES).get(s, s))}：没有它的模型文件夹（模型包），这个单位不部署'
                                    for s in undeployed]


def uninstall(game_root: str, unregister: bool = True) -> bool:
    """Removes the range's missions and releases its files: generated vehicles, and the models and guns no other
    tool needs (pylib/ledger.py). Its pack goes first (`unregister`; the installer's uninstall removes every pack
    itself right after)."""
    if unregister:
        _set_pack(game_root, False)
    led = ledger.Ledger(game_root)
    deleted, _ = _release_derived(led, set(led.owned_by(OWNER)))
    import streamworld
    removed, _ = led.release(streamworld.OWNER, sorted(led.owned_by(streamworld.OWNER)), writer=True)
    deleted.extend(removed)
    return any([_remove(game_root, x) for x in (RANGE_MISSION, *PVP_MISSIONS, *LEGACY_SLOTS)]
               + [_remove_legacy(game_root), bool(deleted)])


def _remove(game_root: str, mission: str) -> bool:
    out = mission_dir(game_root, mission)
    if not ours(game_root, mission):
        return False
    shutil.rmtree(out)
    parent = os.path.dirname(out)
    for d in (parent, os.path.dirname(parent)):   # Mods/MISSION/EDF6, Mods/MISSION if now empty
        if os.path.isdir(d) and not os.listdir(d):
            os.rmdir(d)
    return True
