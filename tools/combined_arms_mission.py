"""EDF6 AngelScript mission and RMPA for the combined-arms plain battle (空地联合：平原激战).

Installed as row 8 of the EDF6VehicleCrew test range mission pack (tools/make_edf5_campaign.py RANGE,
Mods/MISSION/EDF6/EDF6TR_COMBINED_ARMS):

  - Rear Airfield (z = -1240 runway, z = -1320 apron): player fighters, strike jets, parked multirole,
    flyable two-seat AC-130 gunship, and an NPC-crewed CSAR rescue helicopter stationed at the east apron.
  - Forward Staging / FARP (z = -390): tanks, APC, AA flak, Eros/Brute helicopters (counted as ground
    forces), and friendly NPC ranger squads.
  - Central Plain Frontline (z = +200..+950): 4 escalating combined-arms waves (vanguard + enemy fighters,
    heavy armor + shield bearers + drones, teleportation ship assault, and giant Erginus + elite escort).

The C++ plugin module (src/combined_arms.cpp, src/combined_arms_logic.h, src/hud_combined_arms.cpp) drives:
  - the pre-deployment tactical minimap (solo and multiplayer role split),
  - Rear Airfield & Forward FARP landing rearm / repair,
  - CSAR rescue helicopter dispatch & Forward FARP shuttle transfer.
"""
from __future__ import annotations

import hashlib
import struct

import formations as order
import rmpa_legacy

FOLDER = 'EDF6TR_COMBINED_ARMS'
KEY = f'EDF6/{FOLDER}'
SCRIPT = f'MISSION/{KEY}/MISSION.AC'
POINTS = f'MISSION/{KEY}/MISSION.RMPA'
MAP = 'app:/Map/ig_Heigen601.mac'
WEATHER = 'cloudy'
THUMB = 'EDF6/M045'

TITLE = {
    'CN': '空地聯合：平原激戰',
    'EN': 'Combined Arms: Plain Assault',
    'JA': '空地合同：平原決戦',
    'KR': '공지합동: 평원 격전',
    'SC': '空地联合：平原激战',
}

BRIEF = {
    'CN': (
        '廣闊平原上的空地聯合激戰。開局在戰術小地圖選擇編隊：\n'
        '• 地面部隊／直升機出生於前線集結地（FARP）；\n'
        '• 戰機／炮艦機出生於後方野戰機場停機坪，自行滑跑起飛。\n'
        '戰機與炮艦機降落後方跑道可維修並重裝彈藥，直升機可於前線 FARP 補給。'
        '跳傘或墜機落地後可由隊友直升機、後方搜救直升機接回，或經前線 FARP 轉運回機場。'
    ),
    'EN': (
        'An intense combined-arms battle across the open plain. Pick your deployment on the opening tactical minimap:\n'
        '• Ground Forces & Helicopters deploy at the Forward Staging / FARP;\n'
        '• Fighters, Strike Jets & the AC-130 Gunship deploy at the Rear Airfield apron for runway takeoff.\n'
        'Land on the rear runway to repair and rearm aircraft (FARP for helicopters). Downed-aircraft survivors '
        'can be rescued by teammate helicopters, the rear CSAR rescue helicopter, or shuttled back from the FARP.'
    ),
    'JA': (
        '広大な平原での空地合同決戦。開始時の戦術ミニマップで部隊を選択：\n'
        '・地上部隊／ヘリは前線集結地（FARP）から出撃；\n'
        '・戦闘機／ガンシップは後方野戦飛行場から滑走離陸。\n'
        '後方滑走路への着陸で修理・再武装（ヘリは前線FARP）。脱出・不時着後は味方ヘリや後方救難ヘリで帰還可能。'
    ),
    'KR': (
        '광활한 평원의 공지합동 격전. 시작 전술 미니맵에서 편대를 선택하세요:\n'
        '• 지상군/헬기는 전선 집결지(FARP)에서 출격;\n'
        '• 전투기/건쉽은 후방 야전 비행장에서 활주 이륙.\n'
        '후방 활주로 착륙 시 수리 및 재무장(헬기는 전선 FARP). 탈출 후 아군 헬기나 후방 구조 헬기로 귀환 가능.'
    ),
    'SC': (
        '广阔平原上的空地联合激战。开局在战术小地图选择编队：\n'
        '• 地面部队 / 直升机出生在前线集结地（FARP）；\n'
        '• 战机 / 炮舰机出生在后方野战机场停机坪，自行滑跑起飞。\n'
        '战机与炮舰机降落后方跑道可维修并重装弹药，直升机可在前线 FARP 补给。'
        '跳伞或坠机落地后可由队友直升机、后方搜救直升机接回，或经前线 FARP 转运回机场。'
    ),
}

# Coordinates match src/combined_arms_logic.h (IG_HEIGEN601 plain, ±1750 m stock terrain).
# Rear Airfield: runway along z = -1240 (x in [-400, +400]), apron at z = -1320.
# Forward Staging / FARP: z = -390 (ground vehicles on west/center, helicopters on east FARP pad).
# Central Plain Enemy Waves: z = +240 .. +950.
SPAWN_POINTS: dict[str, tuple[tuple[float, float, float], tuple[float, float, float]]] = {
    # Default stock CreatePlayer point (Forward Staging center); plugin moves air players after minimap deploy.
    'player': ((0.0, 4.0, -420.0), (0.0, 4.0, 0.0)),

    # Rear Airfield apron aircraft (facing north toward the runway at z = -1240)
    'air_fighter_1': ((-220.0, 8.0, -1320.0), (-220.0, 8.0, -1240.0)),
    'air_fighter_2': ((-140.0, 8.0, -1320.0), (-140.0, 8.0, -1240.0)),
    'air_strike_1': ((-50.0, 8.0, -1320.0), (-50.0, 8.0, -1240.0)),
    'air_strike_2': ((30.0, 8.0, -1320.0), (30.0, 8.0, -1240.0)),
    'air_gunship_1': ((145.0, 10.0, -1320.0), (145.0, 10.0, -1240.0)),
    # Dedicated Rear Airfield CSAR Rescue Helicopter (NPC-crewed multi-seat Brute)
    'air_csar_heli': ((280.0, 8.0, -1320.0), (280.0, 8.0, -1240.0)),

    # Forward Staging ground vehicles (z = -390, facing north toward the plain)
    'gnd_tank_1': ((-140.0, 6.0, -390.0), (-140.0, 6.0, 0.0)),
    'gnd_tank_2': ((-85.0, 6.0, -390.0), (-85.0, 6.0, 0.0)),
    'gnd_apc_1': ((-30.0, 6.0, -395.0), (-30.0, 6.0, 0.0)),
    'gnd_flak_1': ((35.0, 6.0, -395.0), (35.0, 6.0, 0.0)),
    'gnd_tank_3': ((-195.0, 6.0, -395.0), (-195.0, 6.0, 0.0)),

    # Forward FARP helicopters (counted as ground forces, east side of forward staging)
    'farp_heli_1': ((130.0, 6.0, -390.0), (130.0, 6.0, 0.0)),
    'farp_heli_2': ((180.0, 6.0, -390.0), (180.0, 6.0, 0.0)),
    'farp_heli_3': ((230.0, 6.0, -390.0), (230.0, 6.0, 0.0)),

    # Friendly NPC infantry squads
    'patrol_tank': ((-40., 6., -340.), (-40., 6., 100.)),
    'gnd_squad_1': ((-100.0, 5.0, -340.0), (-100.0, 5.0, 100.0)),
    'gnd_squad_2': ((0.0, 5.0, -340.0), (0.0, 5.0, 100.0)),
    'gnd_squad_3': ((80.0, 5.0, -340.0), (80.0, 5.0, 100.0)),

    # Wave 1: Vanguard + Air Superiority
    'w1_gnd_1': ((-360.0, 8.0, 260.0), (-100.0, 8.0, -350.0)),
    'w1_gnd_2': ((-120.0, 8.0, 320.0), (0.0, 8.0, -350.0)),
    'w1_gnd_3': ((140.0, 8.0, 320.0), (0.0, 8.0, -350.0)),
    'w1_gnd_4': ((360.0, 8.0, 260.0), (100.0, 8.0, -350.0)),
    'w1_air_1': ((-420.0, 140.0, 680.0), (0.0, 140.0, -350.0)),
    'w1_air_2': ((420.0, 140.0, 680.0), (0.0, 140.0, -350.0)),
    'w1_jet_1': ((-600.0, 20.0, 880.0), (0.0, 20.0, -350.0)),
    'w1_jet_2': ((600.0, 20.0, 880.0), (0.0, 20.0, -350.0)),

    # Wave 2: Heavy Assault + Air Defense & Drones
    'w2_heavy_1': ((-420.0, 8.0, 480.0), (-100.0, 8.0, -350.0)),
    'w2_heavy_2': ((-140.0, 8.0, 540.0), (0.0, 8.0, -350.0)),
    'w2_heavy_3': ((140.0, 8.0, 540.0), (0.0, 8.0, -350.0)),
    'w2_heavy_4': ((420.0, 8.0, 480.0), (100.0, 8.0, -350.0)),
    'w2_air_1': ((-300.0, 180.0, 740.0), (0.0, 180.0, -350.0)),
    'w2_air_2': ((300.0, 180.0, 740.0), (0.0, 180.0, -350.0)),

    # Wave 3: Multi-directional Dropships & Combined Push
    'w3_ship_1': ((-460.0, 210.0, 420.0), (-460.0, 0.0, 420.0)),
    'w3_ship_2': ((0.0, 230.0, 600.0), (0.0, 0.0, 600.0)),
    'w3_ship_3': ((460.0, 210.0, 420.0), (460.0, 0.0, 420.0)),
    'w3_gnd_1': ((-280.0, 8.0, 620.0), (0.0, 8.0, -350.0)),
    'w3_gnd_2': ((280.0, 8.0, 620.0), (0.0, 8.0, -350.0)),

    # Wave 4: Climax — Giant Erginus + Elite Escort
    'w4_boss': ((0.0, 10.0, 780.0), (0.0, 10.0, -350.0)),
    'w4_escort_1': ((-320.0, 8.0, 700.0), (0.0, 8.0, -350.0)),
    'w4_escort_2': ((320.0, 8.0, 700.0), (0.0, 8.0, -350.0)),
    'w4_air_1': ((-450.0, 190.0, 820.0), (0.0, 190.0, -350.0)),
    'w4_air_2': ((450.0, 190.0, 820.0), (0.0, 190.0, -350.0)),
}

# All vehicle / soldier / enemy SGOs referenced by mission_script().
FRIENDLY_VEHICLES = (
    ('air_fighter_1', 'app:/object/edf6tr_pjet_fighter_mission.sgo', False),
    ('air_fighter_2', 'app:/object/edf6tr_pjet_fighter_mission.sgo', False),
    ('air_strike_1', 'app:/object/edf6tr_pjet_strike_mission.sgo', False),
    ('air_strike_2', 'app:/object/edf6tr_pjet_strike_mission.sgo', False),
    ('air_gunship_1', 'app:/object/edf6vc_c130_gunship.sgo', False),
    ('air_csar_heli', 'app:/object/edf6tr_vehicle410_heli_mission.sgo', True),
    ('gnd_tank_1', 'app:/object/edf6tr_vehicle403_tank_mission.sgo', False),
    ('gnd_tank_2', 'app:/object/edf6tr_vehicle403_tank_mission.sgo', False),
    ('gnd_tank_3', 'app:/object/v505_tank_mission.sgo', False),
    ('gnd_apc_1', 'app:/object/edf6tr_vehicle401_striker_mission.sgo', False),
    ('gnd_flak_1', 'app:/object/v603_flak_mission.sgo', False),
    ('farp_heli_1', 'app:/object/edf6tr_v506_heli_mission.sgo', False),
    ('farp_heli_2', 'app:/object/edf6tr_v506_heli_mission.sgo', False),
    ('farp_heli_3', 'app:/object/edf6tr_vehicle410_heli_mission.sgo', False),
)

PATROL, = order.formation('巡逻队')


def asset(name):
    return f'app:/object/{name}.sgo'


ENEMY_ANT = 'app:/object/e650_giantant01.sgo'
ENEMY_RED_ANT = 'app:/object/e650_giantant02b.sgo'
ENEMY_SPIDER = 'app:/object/e651_spider01_light.sgo'
ENEMY_FROG = 'app:/object/e503_frog_af.sgo'
ENEMY_FROG_LC = 'app:/object/e503_frog_lc.sgo'
ENEMY_ARMOR_FROG = 'app:/object/e503_armorfrog_af.sgo'
ENEMY_MARTIAN = 'app:/object/e601_martian_gs.sgo'
ENEMY_SHIELD = 'app:/object/e513_shieldbearer.sgo'
ENEMY_BEE = 'app:/object/giantbee01charge.sgo'
ENEMY_UFO = 'app:/object/e507_goldufo.sgo'
ENEMY_CARRIER = 'app:/object/e508_carrier.sgo'
ENEMY_ERGINUS = 'app:/object/monster501.sgo'
ENEMY_JET = 'app:/object/edf6tr_jet_enemy_fighter_mission.sgo'


def _airfield() -> tuple[list[tuple[str, str, bool]], bool]:
    """Only reference aircraft from installed model packs, in both the script and the range's manifest."""
    import c130_model
    import real_jet_model
    jets = bool(real_jet_model.model_dir())
    gunship = bool(c130_model.model_dir())
    vehicles = [v for v in FRIENDLY_VEHICLES if (jets or '/edf6tr_pjet_' not in v[1])
                and (gunship or v[0] != 'air_gunship_1')]
    return vehicles, jets


def spawned() -> set[str]:
    """Every object SGO name (no app:/object/, no .sgo) the script creates that is not a stock enemy or soldier: the
    vehicles and the enemy jet. The edf6tr_ ones are the test range's generated vehicles, which testrange/gen.py only
    writes when something it installs creates them (gen.always_spawned): a script that creates an SGO the game cannot
    find never gets past the loading screen."""
    vehicles, jets = _airfield()
    paths = {sgo for _, sgo, _ in vehicles}
    if jets:
        paths.add(ENEMY_JET)
    return {sgo.removeprefix('app:/object/').removesuffix('.sgo') for sgo in paths}



def _vec(p: tuple[float, float, float]) -> tuple[bytes, bytes, bytes, bytes]:
    return (
        struct.pack('>f', float(p[0])),
        struct.pack('>f', float(p[1])),
        struct.pack('>f', float(p[2])),
        struct.pack('>f', 0.0),
    )


def mission_rmpa(points=None, routes=(), nodes=()) -> bytes:
    """Build the EDF6 MISSION.RMPA (version 1) for EDF6TR_COMBINED_ARMS."""
    ids = iter(range(1, 1 << 30))
    sets = [
        {
            'i0': -1,
            'namelen': len(name),
            'name': name,
            'items': [
                {
                    'id': next(ids),
                    'pos': _vec(pos),
                    'face': _vec(face),
                    'namelen': len(name),
                    'name': name,
                    'props': {'items': []},
                }
            ],
        }
        for name, (pos, face) in (SPAWN_POINTS if points is None else points).items()
    ]
    empty = {'i0': -1, 'namelen': 0, 'name': '', 'items': []}
    tree = {
        'version': 1,
        'h28': 0,
        'h2c': 0,
        'routes': {'list': [{'i0': -1, 'namelen': 0, 'name': '', 'routes': list(routes), 'wps': list(nodes)}]},
        'shapes': {'list': [dict(empty)]},
        'cameras': {'list': [dict(empty)]},
        'points': {'list': [dict(empty, items=sets)]},
    }
    return rmpa_legacy.encode6(tree)


def mission_script() -> bytes:
    """EDF6 AngelScript for the 4-wave combined-arms plain battle."""
    vehicles, jets = _airfield()
    enemy_pair = '\n'.join(f'    CreateFriend("w1_jet_{i}", "{ENEMY_JET}", 1.0, false);' for i in (1, 2)) if jets else ''
    weights = (
        ((ENEMY_ANT, 12), (ENEMY_SPIDER, 8), (ENEMY_FROG, 5), (ENEMY_ANT, 12), (ENEMY_BEE, 8), (ENEMY_UFO, 10)),
        ((ENEMY_ARMOR_FROG, 5), (ENEMY_MARTIAN, 4), (ENEMY_FROG_LC, 5), (ENEMY_RED_ANT, 12), (ENEMY_UFO, 12), (ENEMY_BEE, 10)),
        ((ENEMY_ARMOR_FROG, 6), (ENEMY_MARTIAN, 5), (ENEMY_UFO, 10)),
        ((ENEMY_MARTIAN, 5), (ENEMY_ARMOR_FROG, 6), (ENEMY_UFO, 12), (ENEMY_BEE, 10)),
    )
    counts = [order.wave_counts('标准', [(path.split('/')[-1][:-4], w) for path, w in wave]) for wave in weights]
    squad_lines = '\n'.join(
        f'    CreateFriendSquad("gnd_squad_{i}", 18, "{asset(team.leader)}", "{asset(team.member)}", '
        f'{team.size-1}, 1.0, false);' for i, team in enumerate(PATROL.teams, 1))
    preloads = sorted({
        *(sgo for _, sgo, _ in vehicles),
        asset(PATROL.vehicles[0]),
        *(asset(k) for team in PATROL.teams for k in (team.leader, team.member)),
        ENEMY_ANT,
        ENEMY_RED_ANT,
        ENEMY_SPIDER,
        ENEMY_FROG,
        ENEMY_FROG_LC,
        ENEMY_ARMOR_FROG,
        ENEMY_MARTIAN,
        ENEMY_SHIELD,
        ENEMY_BEE,
        ENEMY_UFO,
        ENEMY_CARRIER,
        ENEMY_ERGINUS,
        *((ENEMY_JET,) if jets else ()),
    })
    preload_lines = '\n'.join(f'    Preload("{p}", -1);' for p in preloads)
    vehicle_lines = '\n'.join(
        f'    CreateFriend("{pt}", "{sgo}", 1.0, false);' if crewed
        else f'    CreateVehicle2("{pt}", "{sgo}", 1.0);'
        for pt, sgo, crewed in vehicles
    )

    script = f'''#include "app:/Mission/AsCommon.h"

{order.SCRIPT}
void SpawnGroup(const string& in pt, const string& in sgo, int count, float lv)
{{
    CreateEnemyGroup_Area(pt, sgo, count, lv, false);
}}

void WaitEnemiesAtMost(int n)
{{
    while (GetTeamObjectCount(TEAM_ID_ENEMY) > n) {{
        yield();
    }}
}}

void Main()
{{
    internal_Initialize(1);
    internal_GetEventState(0).SetName("Combined Arms Plain Assault");
    internal_InitEventThread(0, 1, "Main", "Combined Arms Plain Assault");

    const string map = "{MAP}";
    BeginLoading();
    PreloadMap(map, "{WEATHER}", -1);
    Preload("app:/ui/UiResourceGroup_InMission.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionCleared.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionFailed.sgo", -1);
{preload_lines}
    PreloadPlayerResource();
    WaitPreload();
    Online_WaitStart();
    EndLoading();

    Map(map, "{WEATHER}");
    CreatePlayer("player");

    // Rear Airfield + Forward Staging / FARP vehicles
{vehicle_lines}

    // Friendly NPC ground platoons
{squad_lines}
    CreateFriend("patrol_tank", "{asset(PATROL.vehicles[0])}", 1.0, false).Vehicle_SetAiAttack(true);

    // Brief staging window while players pick roles on the pre-deployment minimap and taxi/take off.
    Wait(8.0);

    // === Wave 1: Vanguard Clash & Air Superiority ===
    SpawnGroup("w1_gnd_1", "{ENEMY_ANT}", {counts[0][0]}, 1.0);
    SpawnGroup("w1_gnd_2", "{ENEMY_SPIDER}", {counts[0][1]}, 1.0);
    SpawnGroup("w1_gnd_3", "{ENEMY_FROG}", {counts[0][2]}, 1.0);
    SpawnGroup("w1_gnd_4", "{ENEMY_ANT}", {counts[0][3]}, 1.0);
    SpawnGroup("w1_air_1", "{ENEMY_BEE}", {counts[0][4]}, 1.0);
    SpawnGroup("w1_air_2", "{ENEMY_UFO}", {counts[0][5]}, 1.0);
{enemy_pair}
    WaitEnemiesAtMost(8);

    // === Wave 2: Armored Assault & Air Defense ===
    Wait(3.0);
    SpawnGroup("w2_heavy_1", "{ENEMY_ARMOR_FROG}", {counts[1][0]}, 1.0);
    SpawnGroup("w2_heavy_2", "{ENEMY_MARTIAN}", {counts[1][1]}, 1.0);
    CreateEnemy("w2_heavy_2", "{ENEMY_SHIELD}", 1.0, false);
    SpawnGroup("w2_heavy_3", "{ENEMY_FROG_LC}", {counts[1][2]}, 1.0);
    CreateEnemy("w2_heavy_3", "{ENEMY_SHIELD}", 1.0, false);
    SpawnGroup("w2_heavy_4", "{ENEMY_RED_ANT}", {counts[1][3]}, 1.0);
    SpawnGroup("w2_air_1", "{ENEMY_UFO}", {counts[1][4]}, 1.0);
    SpawnGroup("w2_air_2", "{ENEMY_BEE}", {counts[1][5]}, 1.0);
{enemy_pair}
    WaitEnemiesAtMost(8);

    // === Wave 3: Multi-directional Dropships & Combined Push ===
    Wait(3.5);
    CreateEnemy("w3_ship_1", "{ENEMY_CARRIER}", 1.0, false).SetEnemyGenerator(0, "{ENEMY_ANT}", 8, 1.0, 12.0, 18.0, true);
    CreateEnemy("w3_ship_2", "{ENEMY_CARRIER}", 1.0, false).SetEnemyGenerator(0, "{ENEMY_SPIDER}", 6, 1.0, 14.0, 20.0, true);
    CreateEnemy("w3_ship_3", "{ENEMY_CARRIER}", 1.0, false).SetEnemyGenerator(0, "{ENEMY_FROG}", 4, 1.0, 16.0, 22.0, true);
    SpawnGroup("w3_gnd_1", "{ENEMY_ARMOR_FROG}", {counts[2][0]}, 1.0);
    SpawnGroup("w3_gnd_2", "{ENEMY_MARTIAN}", {counts[2][1]}, 1.0);
    SpawnGroup("w2_air_1", "{ENEMY_UFO}", {counts[2][2]}, 1.0);
{enemy_pair}
    WaitEnemiesAtMost(6);

    // === Wave 4: Climax — Giant Erginus & Elite Escort ===
    Wait(4.0);
    CreateEnemy("w4_boss", "{ENEMY_ERGINUS}", 1.0, false);
    SpawnGroup("w4_escort_1", "{ENEMY_MARTIAN}", {counts[3][0]}, 1.0);
    SpawnGroup("w4_escort_2", "{ENEMY_ARMOR_FROG}", {counts[3][1]}, 1.0);
    SpawnGroup("w4_air_1", "{ENEMY_UFO}", {counts[3][2]}, 1.0);
    SpawnGroup("w4_air_2", "{ENEMY_BEE}", {counts[3][3]}, 1.0);
{enemy_pair}
    WaitEnemiesAtMost(0);

    MissionClear();
}}
'''
    return script.encode('utf-8-sig')


def row() -> dict:
    """Mission pack row descriptor for tools/make_edf5_campaign.py RANGE pack."""
    script_bytes = mission_script()
    rmpa_bytes = mission_rmpa()
    return {
        'group': 'range',
        'key': KEY,
        'map': None,
        'thumb': THUMB,
        'title': TITLE,
        'brief': BRIEF,
        'sha': {
            'MISSION.AC': hashlib.sha256(script_bytes).hexdigest(),
            'MISSION.RMPA': hashlib.sha256(rmpa_bytes).hexdigest(),
        },
    }


# Independent empty range. Keep this appended after optional scenarios so their save slots stay put.
LAB_KEY = 'EDF6/EDF6TR_UNIT_LAB'
LAB_SCRIPT = f'MISSION/{LAB_KEY}/MISSION.AC'
LAB_POINTS = f'MISSION/{LAB_KEY}/MISSION.RMPA'


def lab_files() -> dict[str, bytes]:
    from streamworld import RANGE_PATH
    script = f"""#include "app:/Mission/AsCommon.h"

void Main()
{{
    internal_Initialize(1);
    internal_GetEventState(0).SetName("Unit Lab");
    internal_InitEventThread(0, 1, "Main", "Unit Lab");
    const string map = "{RANGE_PATH}";
    BeginLoading();
    PreloadMap(map, "{WEATHER}", -1);
    Preload("app:/ui/UiResourceGroup_InMission.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionCleared.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionFailed.sgo", -1);
    PreloadPlayerResource();
    WaitPreload();
    Online_WaitStart();
    EndLoading();
    Map(map, "{WEATHER}");
    CreatePlayer("player");
    while (true) {{ Wait(1.0); }}
}}
"""
    return {LAB_SCRIPT: script.encode('utf-8'), LAB_POINTS: mission_rmpa({'player': ((-252., 1., 225.), (-252., 1., 325.))})}


def lab_row() -> dict:
    titles = {'SC': '新品测试场', 'CN': '新品測試場', 'EN': 'Unit Lab', 'JA': '新ユニット試験場', 'KR': '신규 유닛 시험장'}
    brief = {
        'SC': '空白平原，不会自动刷怪。F8 打开面板，F5 / F6 切换，F9 放置，F7 切换类别。也可按 M 选择摆放 → 新品测试。测试结束后从暂停菜单撤退。',
        'CN': '空白平原。F8 開啟面板，F5 / F6 選擇，F9 放置，F7 切換類別。也可按 M 開啟擺放。結束時請撤退。',
        'EN': 'Empty plain. F8 opens the panel, F5 / F6 select a unit, F7 changes category and F9 places it. Or use Place on the M map. Withdraw when done.',
        'JA': '空の平原。F8 でパネル、F5 / F6 で選択、F7 で分類変更、F9 で配置。M のマップでも配置できます。終了時は撤退してください。',
        'KR': '빈 평원입니다. F8 패널, F5 / F6 선택, F7 분류, F9 배치. M 지도에서도 배치할 수 있습니다. 완료 후 철수하세요.',
    }
    return {'group': 'range', 'key': LAB_KEY, 'map': None, 'thumb': THUMB, 'title': titles, 'brief': brief,
            'sha': {path.rsplit('/', 1)[1]: hashlib.sha256(data).hexdigest() for path, data in lab_files().items()}}
