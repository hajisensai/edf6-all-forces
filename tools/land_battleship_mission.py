"""Land Battleship Support and Steel Tide in the EDF6 test range."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path

import landship_revision
import modfiles
import rmpa
from combined_arms_mission import ENEMY_ANT, ENEMY_BEE, ENEMY_SPIDER

OBJECT = 'EDF6VC_LAND_BATTLESHIP'
KEY = 'EDF6/AF_LAND_BATTLESHIP'
DIR = f'MISSION/{KEY}'
MANIFEST = f'{DIR}/battleship.json'
OWNER = 'land-battleship'
SOURCE = 'MISSION/EDF6/M045'
MAP = 'ig_Heigen601'
SPAWN = '歩行要塞'
PLAYER = 'プレイヤー'
ROUTE = '歩行要塞ルート1'
DRONE = 'app:/object/edf6vc_jet_drone.sgo'
# Six private names let the plugin resolve the actual moving lift transforms.
UAV_STARTS = [(f'LS_U{i:02}', f'LS_U{i+1:02}') for i in (0, 2, 4)]
TITLE = dict(SC='陆地战舰支援', CN='陸地戰艦支援', EN='Land Battleship Support', JA='陸上戦艦の支援', KR='육상 전함 지원')
BRIEF = {
    'SC': '我方陆地战舰将沿平原推进，以主炮和 EDF 导弹齐射掩护你。与战舰协同，消灭三波入侵者。',
    'CN': '我方陸地戰艦將沿平原推進，以主砲和 EDF 飛彈齊射掩護你。與戰艦協同，消滅三波入侵者。',
    'EN': 'Advance alongside the allied land battleship. Its guns and EDF missile salvos will support you against three waves.',
    'JA': '味方の陸上戦艦が主砲とEDFのミサイル斉射で援護する。平原を進み、敵の三波を撃退せよ。',
    'KR': '아군 육상 전함의 주포와 EDF 미사일 일제 사격 지원을 받아 세 차례의 적 공세를 격퇴하라.',
}
MISSION_FILES = tuple(f'{DIR}/{leaf}' for leaf in ('MISSION.AC', 'MISSION.RMPA', 'MISSION.JSON'))
OBJECT_FILES = tuple(f'OBJECT/{name}.{ext}' for name, extensions in (
    (OBJECT, ('SGO', 'MRAB', 'CAS', 'SHKT')),
    *((f'{OBJECT}_{kind}_{i}', ('SGO', 'MRAB', 'SHKT')) for kind, count in (('GUN', 3), ('TWIN', 4), ('CIWS', 6))
      for i in range(1, count + 1)),
    (f'{OBJECT}_VLS', ('MRAB', 'SHKT')),
    (f'{OBJECT}_EDF_ROUND', ('SHKT',)),
    *((f'{OBJECT}_VLS_{i}', ('SGO',)) for i in range(1, 9)),
) for ext in extensions)
PLUGIN = 'Plugins/EDF6LandBattleship.dll'
EXPECTED = frozenset((*MISSION_FILES, *OBJECT_FILES, PLUGIN))
FLEET = (f'{DIR}/STEELTIDE.AC', f'{DIR}/STEELTIDE.RMPA')
PLAIN = 'AF_STEELTIDE'
PLAIN_FILES = tuple(f'MAP/{PLAIN}.{ext}' for ext in (
    'MAC', 'MAD', 'RAB', 'DESTRUCT', 'NAVMESH.HKT', 'NAVMESH.NVMD', 'NAVMESH_H.HKT', 'NAVMESH_H.NVMD',
)) + (f'MAP/{PLAIN}_CLOUDY.MAE', f'MAP/{PLAIN}_CLOUDY.RAB')
BIRD = 'EDF6VC_STEEL_ARSENAL'
# Dorsal panel centres on the supplied 200 m model, in ab_vls space.
# The twelve matching 66-triangle islands, relative to the ab_vls bone.
BIRD_PORTS = tuple((side*x, y+.10-12.918637, z) for x, y, z in
                   ((4.427, 9.968, 3.319), (12.225, 9.922, 1.850), (15.988, 10.502, 9.192),
                    (26.876, 10.442, -1.932), (46.961, 12.292, -5.171), (72.877, 16.571, -7.797)) for side in (-1, 1))
CELLS = tuple(f'WEAPON/STEEL_VLS_{i}/EDF6VC_SALVO_32.SGO' for i in range(len(BIRD_PORTS)))
# The movable base with its thinned small batteries (steel_tide.outpost): the hull and one private copy per thinned gun.
OUTPOST = 'EDF6VC_STEEL_OUTPOST'
OUTPOST_GUNS = {f'E510_FORTRESS_PARTS_SMALLCANNON{kind}': f'{OUTPOST}_{kind}'
                for kind in ('1', '1_AA', '1_X', '2', '2_AA', '2_X', '3')}
PARKED = {'edf6tr_pjet_fighter_mission': 'EDF6VC_STEEL_J20', 'edf6tr_pjet_strike_mission': 'EDF6VC_STEEL_A10'}


def dig_tiles(wide=False):
    """The terrain records on the playable corridor: the battle block with its edge pieces, then the airfield's and the
    enemy's copies. The wide map has the battle block alone, with its own ground around it."""
    blocks = (0,) if wide else (0, -3500, 3500)
    return (*(('ig_heigen507_2', z) for z in blocks),
            *((f'ig_heigen601_enkei{side}', 0) for side in ('bottom', 'left', 'right', 'up')))


def private_ground_files(wide=False):
    import map_clone
    counts = {}
    for name, _ in dig_tiles(wide):
        counts[name] = counts.get(name, 0) + 1
        yield f'MAP/{map_clone.clone_name(name, counts[name]).upper()}.FMB'


WITH_FLEET = EXPECTED.union(FLEET, PLAIN_FILES, CELLS, private_ground_files(),
                            {f'OBJECT/{name}.SGO' for name in (*PARKED.values(), OUTPOST, *OUTPOST_GUNS.values(), BIRD)})


def mission_script(airlift=True) -> bytes:
    launches = '\n    Wait(0.8f);\n    '.join(
        'if (battleship.IsAlive()) {\n' +
        '\n'.join(f'        CreateFriend("{point}", "{DRONE}", 1.0f, false);' for point in pair)
        + '\n    }'
        for pair in UAV_STARTS)
    arrival = '''Wait(62.0f);
    Quake("歩行要塞", 0.65f, 800.0f);
    Wait(0.35f);''' if airlift else ''
    departure = f'''Wait(2.0f);
    {launches}
    Wait(1.05f);''' if airlift else ''
    return f'''#include "app:/Mission/AsCommon.h"

void SupportWave(Object ship, ObjectGroup targets)
{{
    // MovingFortress looks up a child by its group bit, then the index within that group.
    ObjectGroup mounts;
    for (int i = 0; i < 3; ++i) mounts += ship.GetPartsObject(1, i);
    for (int i = 0; i < 8; ++i) mounts += ship.GetPartsObject(2, i);
    for (uint i = 0; i < mounts.Count(); ++i) {{
        if (mounts[i].IsAlive()) mounts[i].SetTeamID(TEAM_ID_FRIEND);
    }}
    // The secondary guns only need a side. They pick their own targets.
    for (int i = 0; i < 10; ++i) {{
        Object mount = ship.GetPartsObject(4, i);
        if (mount.IsAlive()) mount.SetTeamID(TEAM_ID_FRIEND);
    }}
    while (GetTeamObjectCount(TEAM_ID_ENEMY) > 0) {{
        if (ship.IsAlive()) {{
            for (uint i = 0; i < mounts.Count(); ++i) {{
                if (!mounts[i].IsAlive()) continue;
                for (uint j = 0; j < targets.Count(); ++j) {{
                    Object target = targets[(i * 5 + j) % targets.Count()];
                    if (target.IsAlive()) {{
                        mounts[i].LockAttackTarget(target);
                        break;
                    }}
                }}
            }}
        }}
        Wait(0.5f);
    }}
}}

void Main()
{{
    internal_Initialize(1);
    internal_GetEventState(0).SetName("Land Battleship");
    internal_InitEventThread(0, 1, "Main", "Land Battleship");
    const string shipResource = "app:/Object/{OBJECT.lower()}.sgo";
    const string map = "app:/Map/{MAP}.mac";
    BeginLoading();
    PreloadMap(map, "cloudy", -1);
    Preload("app:/ui/UiResourceGroup_InMission.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionCleared.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionFailed.sgo", -1);
    Preload(shipResource, -1);
    {f'Preload("{DRONE}", -1);' if airlift else ''}
    Preload("{ENEMY_ANT}", -1);
    Preload("{ENEMY_SPIDER}", -1);
    Preload("{ENEMY_BEE}", -1);
    PreloadPlayerResource();
    WaitPreload();
    Online_WaitStart();
    EndLoading();

    Map(map, "cloudy");
    CreatePlayer("{PLAYER}");
    Object battleship = CreateFriend("{SPAWN}", shipResource, 1.0f, false);
    if (!battleship.IsAlive()) {{
        MissionGameOverEvent();
        return;
    }}
    {arrival}
    battleship.Action(MOVINGFORTRESS_ACTION_MOVING);
    battleship.SetAiRoute("{ROUTE}");
    battleship.Action(3);
    {departure}
    ObjectGroup first = CreateEnemyGroup("ヘビータンク2", 90, "{ENEMY_ANT}", 24, 1.0f, true);
    SupportWave(battleship, first);
    Wait(4.0f);
    ObjectGroup second = CreateEnemyGroup("ヘビータンク1", 100, "{ENEMY_SPIDER}", 18, 1.0f, true);
    second += CreateEnemyGroup("ヘビータンク3", 80, "{ENEMY_BEE}", 12, 1.0f, true);
    SupportWave(battleship, second);
    Wait(4.0f);
    ObjectGroup third = CreateEnemyGroup("撤退部隊4", 95, "{ENEMY_ANT}", 30, 1.0f, true);
    third += CreateEnemyGroup("撤退部隊2", 90, "{ENEMY_SPIDER}", 18, 1.0f, true);
    third += CreateEnemyGroup("撤退部隊3", 70, "{ENEMY_BEE}", 15, 1.0f, true);
    SupportWave(battleship, third);
    Wait(5.0f);
    MissionClear();
}}
'''.encode('utf-8-sig')


def mission_files(game, airlift=True) -> dict[str, bytes]:
    source = game.read(SOURCE, 'MISSION.RMPA')
    points = {p.name: p for p in rmpa.points(source)}
    player, ship = points[PLAYER], points[SPAWN]
    # On the outside of the route's first turn, with room to see the bow and
    # stern together from the first player spawn.
    overlook = (-1020.0, 15.1, -190.0) if airlift else (-940.0, 6.0, -365.0)
    face = (ship.pos[0] - (62 if airlift else 0), overlook[1], ship.pos[2] - (118 if airlift else 0))
    other = points.get('プレイヤー2')
    # The initial placement precedes the first fortress update. Start at the
    # fitted M045 tread plane, so the hull never drops from the old walking
    # fortress's elevated spawn while its parts are being attached.
    initial_y = -9.57
    starts = {
        player.name: (overlook, face),
        ship.name: ((ship.pos[0], initial_y, ship.pos[2]), (ship.face[0], initial_y, ship.face[2])),
    }
    if other:
        starts[other.name] = ((overlook[0] - 3.0, overlook[1], overlook[2] + 3.0), face)
    if airlift:
        # Reuse unused M045 points with equal-length names. Keep a fallback
        # position above the deck for installations without the pose plugin.
        for i, pair in enumerate(UAV_STARTS, 1):
            for j, name in enumerate(pair, 1):
                old = f'タンク{i}-{j}'.encode('utf-16-be') + b'\0\0'
                new = name.encode('utf-16-be') + b'\0\0'
                if len(new) != len(old) or source.count(old) != 1:
                    raise ValueError('M045 drone point layout changed')
                source = source.replace(old, new)
        for pair, along in zip(UAV_STARTS, (3.67, -2.49, -8.64)):
            for point, side in zip(pair, (-1, 1)):
                x = ship.pos[0] + .46427*along + .88569*side*18
                z = ship.pos[2] + .88569*along - .46427*side*18
                y = initial_y + 39.0 - side*.51
                starts[point] = ((x,y,z), (x+side*8.857,y+4,z-side*4.643))
    first = rmpa.moved(source, starts)
    return {
        MISSION_FILES[0]: mission_script(airlift),
        MISSION_FILES[1]: first,
        MISSION_FILES[2]: game.read(SOURCE, 'MISSION.JSON'),
    }


WIDE_FLEET = WITH_FLEET.difference(private_ground_files()).union(private_ground_files(True))
FLEETS = (WITH_FLEET, WIDE_FLEET)


def manifest(files: dict[str, bytes]) -> bytes:
    if set(files) not in (EXPECTED, *FLEETS):
        raise ValueError(f'{KEY}: mismatching files: {sorted(set(files) ^ EXPECTED)}')
    values = {path: hashlib.sha256(data).hexdigest() for path, data in sorted(files.items())}
    return (json.dumps({'revision': landship_revision.REVISION, 'files': values}, indent=2) + '\n').encode()


def _hashes(raw: bytes, where) -> dict[str, str]:
    """The files a manifest lists. The revision comes first: an earlier build has another list."""
    record = json.loads(raw)
    landship_revision.require(record.get('revision'), where)
    if set(record['files']) not in (EXPECTED, *FLEETS):
        raise landship_revision.StalePack(f'{where}: the battle files of another build. Remake them: python '
                                          'tools/make_land_battleship.py fleet <this pack> --out <empty dir>, then install it')
    return record['files']


def read_bundle(folder: Path) -> dict[str, bytes]:
    record = (folder / MANIFEST).read_bytes()
    files = {path: (folder / path).read_bytes() for path in _hashes(record, folder / MANIFEST)}
    if manifest(files) != record:
        raise ValueError(f'{MANIFEST}: a resource does not match the build')
    return {**files, MANIFEST: record}


def read_ship(folder: Path) -> dict[str, bytes]:
    """The ship's own files of a pack, whatever battle files came with it: `fleet` makes those anew."""
    record = json.loads((folder / MANIFEST).read_bytes())
    landship_revision.require(record.get('revision'), folder / MANIFEST)
    files = {path: (folder / path).read_bytes() for path in sorted(EXPECTED)}
    for path, data in files.items():
        if hashlib.sha256(data).hexdigest() != record['files'].get(path):
            raise ValueError(f'{path}: does not match the build')
    return files


def require_current(mods) -> None:
    """Raise StalePack for an installed pack of another build. No pack at all is fine."""
    record = Path(mods) / MANIFEST
    if record.is_file():
        landship_revision.require(json.loads(record.read_bytes()).get('revision'), record)


def row(root: str) -> dict | None:
    mods = Path(root) / 'Mods'
    record = mods / MANIFEST
    if not record.is_file():
        return None
    raw = record.read_bytes()
    try:
        hashes = _hashes(raw, record)
    except landship_revision.StalePack as e:
        # The rest of the range installs without it. Neither its row nor its battle is mounted.
        print(f'NOT MOUNTED {e}')
        return None
    if any(modfiles.sha256_file(str(mods / path)) != digest for path, digest in hashes.items()):
        if set(hashes) in FLEETS:
            # The installer can recreate missing generated files. A foreign
            # edit is refused in preflight and remains protected here.
            import install_landship
            if install_landship.supplied() and any(not (mods / path).is_file() for path in hashes):
                install_landship.preflight(root)
                return None
            raise ValueError(f'{record}: Steel Tide installation damaged')
        return None
    return {'group': 'range', 'key': KEY, 'map': MAP, 'thumb': 'EDF6/M045',
            'title': TITLE, 'brief': BRIEF, 'sha': {'ASSETS': hashlib.sha256(raw).hexdigest()}}


def fleet_files(root, battleship):
    """The landship package owns the compiled source pair, the campaign
    installer alone owns the two files mounted in the combined-arms slot."""
    if not battleship:
        return None
    import combined_arms_mission as ca
    mods = Path(root) / 'Mods'
    if set(json.loads((mods / MANIFEST).read_bytes())['files']) not in FLEETS:
        return None
    import steel_airfield
    mac = (mods / f'MAP/{PLAIN}.MAC').read_bytes()
    if not any(steel_airfield.aligned(mac, wide) for wide in (False, True)):
        # The plugin places the players and starts the script by this airfield. Never mount a pack made for another one.
        print(f'{KEY}: Steel Tide was built for another airfield layout, not mounted. Rebuild it with '
              'make_land_battleship.py fleet, then install it')
        return None
    return {dst: (mods / src).read_bytes() for src, dst in zip(FLEET, (ca.SCRIPT, ca.POINTS))}
