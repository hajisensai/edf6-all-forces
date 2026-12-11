"""The optional, local Land Battleship mission in the test-range pack."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path

import modfiles
import rmpa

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
TITLE = dict(SC='陆地战舰', CN='陸地戰艦', EN='Land Battleship', JA='陸上戦艦', KR='육상 전함')
BRIEF = {
    'SC': '拦截横穿平原的陆地战舰。躲避三座主炮与舰首、舰尾的垂发齐射，摧毁舰桥中央的核心。',
    'CN': '攔截橫越平原的陸地戰艦。躲避三座主砲與艦首、艦尾的垂直發射齊射，摧毀艦橋中央的核心。',
    'EN': 'Intercept the land battleship crossing the plain. Survive its three main turrets and deck-launched missile '
          'salvos, then destroy the core in the superstructure.',
    'JA': '平原を進む陸上戦艦を迎撃せよ。主砲と艦首・艦尾のミサイルを避け、艦橋の中枢を破壊する。',
    'KR': '평원을 가로지르는 육상 전함을 저지하라. 주포와 수직 발사 미사일을 피하고 함교의 코어를 파괴하라.',
}
MISSION_FILES = tuple(f'{DIR}/{leaf}' for leaf in ('MISSION.AC', 'MISSION.RMPA', 'MISSION.JSON'))
OBJECT_FILES = tuple(f'OBJECT/{name}.{ext}' for name, extensions in (
    (OBJECT, ('SGO', 'MRAB', 'CAS', 'SHKT')),
    *((f'{OBJECT}_GUN_{i}', ('SGO', 'MRAB', 'SHKT')) for i in range(1, 4)),
    (f'{OBJECT}_VLS', ('MRAB', 'SHKT')),
    *((f'{OBJECT}_VLS_{i}', ('SGO',)) for i in range(1, 9)),
) for ext in extensions)
EXPECTED = frozenset((*MISSION_FILES, *OBJECT_FILES))


def mission_script() -> bytes:
    return f'''#include "app:/Mission/AsCommon.h"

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
    PreloadPlayerResource();
    WaitPreload();
    Online_WaitStart();
    EndLoading();

    Map(map, "cloudy");
    CreatePlayer("{PLAYER}");
    Object battleship = CreateEnemy("{SPAWN}", shipResource, 1.0f, true);
    if (!battleship.IsAlive()) {{
        MissionGameOverEvent();
        return;
    }}
    battleship.Action(MOVINGFORTRESS_ACTION_MOVING);
    battleship.SetAiRoute("{ROUTE}");
    battleship.Action(3);
    while (battleship.IsAlive()) yield();
    Wait(5.0f);
    MissionClear();
}}
'''.encode('utf-8-sig')


def mission_files(game) -> dict[str, bytes]:
    source = game.read(SOURCE, 'MISSION.RMPA')
    points = {p.name: p for p in rmpa.points(source)}
    player, ship = points[PLAYER], points[SPAWN]
    # On the outside of the route's first turn, with room to see the bow and
    # stern together from the first player spawn.
    overlook = (-940.0, 6.0, -365.0)
    face = (ship.pos[0], overlook[1], ship.pos[2])
    other = points.get('プレイヤー2')
    starts = {player.name: (overlook, face)}
    if other:
        starts[other.name] = ((overlook[0] - 3.0, overlook[1], overlook[2] + 3.0), face)
    first = rmpa.moved(source, starts)
    return {
        MISSION_FILES[0]: mission_script(),
        MISSION_FILES[1]: first,
        MISSION_FILES[2]: game.read(SOURCE, 'MISSION.JSON'),
    }


def manifest(files: dict[str, bytes]) -> bytes:
    if set(files) != EXPECTED:
        raise ValueError(f'{KEY}: mismatching files: {sorted(set(files) ^ EXPECTED)}')
    values = {path: hashlib.sha256(data).hexdigest() for path, data in sorted(files.items())}
    return (json.dumps({'files': values}, indent=2) + '\n').encode()


def read_bundle(folder: Path) -> dict[str, bytes]:
    record = (folder / MANIFEST).read_bytes()
    hashes = json.loads(record)['files']
    if set(hashes) != EXPECTED:
        raise ValueError(f'{MANIFEST}: unexpected resource manifest')
    files = {path: (folder / path).read_bytes() for path in hashes}
    if manifest(files) != record:
        raise ValueError(f'{MANIFEST}: a resource does not match the build')
    return {**files, MANIFEST: record}


def row(root: str) -> dict | None:
    mods = Path(root) / 'Mods'
    record = mods / MANIFEST
    if not record.is_file():
        return None
    raw = record.read_bytes()
    hashes = json.loads(raw)['files']
    if set(hashes) != EXPECTED:
        raise ValueError(f'{record}: unexpected resource manifest')
    if any(modfiles.sha256_file(str(mods / path)) != digest for path, digest in hashes.items()):
        return None
    return {'group': 'range', 'key': KEY, 'map': MAP, 'thumb': 'EDF6/M045',
            'title': TITLE, 'brief': BRIEF, 'sha': {'ASSETS': hashlib.sha256(raw).hexdigest()}}
