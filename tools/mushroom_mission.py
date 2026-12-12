"""EDF6 AngelScript mission for the installed mushroom district, an optional row after the test range presets."""
from __future__ import annotations

import hashlib
import os

import obj_model
import rmpa_legacy

KEY = 'EDF6/AF_MUSHROOM_DISTRICT'
SCRIPT = f'MISSION/{KEY}/MISSION.AC'
POINTS = f'MISSION/{KEY}/MISSION.RMPA'
MAP = 'MI_MUSHROOM_DISTRICT'
WEATHER = 'cloudy'
ENEMY = 'AF_MUSHROOM_ENEMY'
WAVES = (('plaza_1', 'plaza_2'), ('station_1', 'station_2'), ('tower_1', 'tower_2'))
TITLE = {'CN': '巨菇城區', 'EN': 'Mushroom District', 'JA': '巨茸の市街地', 'KR': '거대 버섯 시가지', 'SC': '巨菇城区'}
BRIEF = {
    'CN': '廣場與車站遭巨菇佔據。沿街推進，清除三批巨菇。小心兩側傘瓣投出的孢子。',
    'EN': 'Giant fungi have overrun the plaza and station. Advance through the district and eliminate three groups. '
          'Watch for spores flung from both sides of their caps.',
    'JA': '広場と駅前が巨大なキノコに占拠された。市街地を進み、三つの群れを排除せよ。傘の両側から放つ胞子に注意。',
    'KR': '광장과 역을 거대 버섯이 점령했다. 시가지를 돌파하며 세 무리를 제거하라. 갓 양쪽에서 날아오는 포자를 조심하라.',
    'SC': '广场与车站遭巨菇占据。沿街推进，清除三批巨菇。小心两侧伞瓣投出的孢子。',
}


def mission_script() -> bytes:
    """Stock squad defeat and the result UI use AsCommon.h's MissionGameOverEvent and MissionClear."""
    return wave_script(MAP, WEATHER, ENEMY, WAVES, "Mushroom District")


def wave_script(map_name, weather, enemy, groups, title):
    waves = []
    for i, points in enumerate(groups):
        if i:
            waves.append('    Wait(1.5);')
        for point in points:
            waves.append(f'    CreateEnemy("{point}", enemy, 1.0, false);')
        waves.extend(('    if (GetTeamObjectCount(TEAM_ID_ENEMY) == 0) {',
                      '        MissionGameOverEvent();',
                      '        return;',
                      '    }',
                      '    while (GetTeamObjectCount(TEAM_ID_ENEMY) > 0) yield();'))
    body = '\n'.join(waves)
    return f'''#include "app:/Mission/AsCommon.h"

void Main()
{{
    internal_Initialize(1);
    internal_GetEventState(0).SetName("{title}");
    internal_InitEventThread(0, 1, "Main", "{title}");
    const string map = "app:/Map/{map_name}.mac";
    const string enemy = "app:/Object/{enemy}.sgo";
    BeginLoading();
    PreloadMap(map, "{weather}", -1);
    Preload("app:/ui/UiResourceGroup_InMission.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionCleared.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionFailed.sgo", -1);
    Preload(enemy, -1);
    PreloadPlayerResource();
    WaitPreload();
    Online_WaitStart();
    EndLoading();

    Map(map, "{weather}");
    CreatePlayer("player");
{body}
    MissionClear();
}}
'''.encode('utf-8-sig')


def thumbnail() -> bytes:
    # Authored map and creature rendered together in the plaza, 440 x 220 DXT1 like the stock menu.
    for root in obj_model.model_roots():
        path = os.path.join(root, 'mushroom_district', 'mission.dds')
        if os.path.isfile(path):
            with open(path, 'rb') as file:
                return file.read()
    raise FileNotFoundError('models/mushroom_district/mission.dds')


def row(root: str, *, keep_installed_terrain: bool = False) -> dict | None:
    """Publish the mission only when the installer can authenticate the actual installed assets and points."""
    import make_mushroom_district
    signature = (make_mushroom_district.installed_signature(root, keep_installed_terrain=True)
                 if keep_installed_terrain else make_mushroom_district.installed_signature(root))
    if not signature:
        return None
    with open(os.path.join(root, 'Mods', POINTS), 'rb') as file:
        data = file.read()
    decoded, _ = rmpa_legacy.decode6(data)
    points = {p['name'] for section in decoded['points']['list'] for point_set in section['items']
              for p in point_set['items'] if point_set['name'] == p['name']}
    required = {'player', *(p for wave in WAVES for p in wave)}
    if not required <= points:
        raise ValueError(f'{POINTS}: missing mission spawn points {sorted(required - points)}')
    return {'group': 'range', 'key': KEY, 'map': MAP, 'thumb': KEY, 'title': TITLE, 'brief': BRIEF,
            'sha': {'ASSETS': signature, 'MISSION.AC': hashlib.sha256(mission_script()).hexdigest(),
                    'MISSION.RMPA': hashlib.sha256(data).hexdigest()}}
