"""Thunder Reef, appended to the EDF6TR pack after the existing missions."""
from __future__ import annotations

import hashlib
from pathlib import Path

import mushroom_mission
import obj_model
import rmpa_legacy

KEY = 'EDF6/AF_TIDE_REEF'
SCRIPT = f'MISSION/{KEY}/MISSION.AC'
POINTS = f'MISSION/{KEY}/MISSION.RMPA'
MAP = 'MI_TIDE_REEF'
WEATHER = 'sunset'
ENEMY = 'AF_TIDE_EEL'
CENTER = (-270., 28., -893.)
HALF = (310., 198.)
# X, Z in metres about the reef centre. The player faces out to sea.
SITES = {'player': (0, 106), 'inlet': (0, -68), 'west': (-193, -22), 'east': (189, -42),
         'channel': (42, -94), 'flank': (-136, 45), 'shoal': (161, 64)}
WAVES = (('inlet',), ('west','east'), ('channel','flank','shoal'))
TITLE = dict(SC='鸣潮礁', CN='鳴潮礁', EN='Thunder Reef', JA='鳴潮礁', KR='우레 암초')
BRIEF = {
    'SC': '灯塔以南的浅海出现了巨型电鳗状生物「雷脊鳗」。守住礁盘，消灭三波来袭的巨鳗。留意两翼，沿露出水面的沙脊转移。',
    'CN': '燈塔以南的淺海出現了巨型電鰻狀生物「雷脊鰻」。守住礁盤，消滅三波來襲的巨鰻。留意兩翼，沿露出水面的沙脊轉移。',
    'EN': 'Giant voltage eels have entered the shallows beyond the lighthouse. Survive three waves. Watch your flanks and use the sandbars to move between reefs.',
    'JA': '灯台沖の浅瀬に巨大生物「雷脊ウナギ」が現れた。砂州を渡り、側面に注意しながら三波の襲撃を退けろ。',
    'KR': '등대 앞 얕은 바다에 거대한 전기뱀장어가 나타났다. 모래톱을 따라 이동하며 세 차례의 습격을 막아라. 양옆을 경계하라.',
}


def mission_script():
    return mushroom_mission.wave_script(MAP, WEATHER, ENEMY, WAVES, 'Thunder Reef')


def thumbnail():
    folder = obj_model.model_dir('tide_reef')
    if folder is None:
        raise FileNotFoundError('models/tide_reef/mission.dds')
    return (Path(folder)/'mission.dds').read_bytes()


def row(root, *, keep_installed_terrain=False):
    import make_tide_reef
    signature = make_tide_reef.installed_signature(root, keep_installed_terrain=keep_installed_terrain)
    if not signature:
        return None
    data = (Path(root)/'Mods'/POINTS).read_bytes()
    decoded, _ = rmpa_legacy.decode6(data)
    points = {p['name'] for section in decoded['points']['list'] for group in section['items']
              for p in group['items'] if group['name'] == p['name']}
    if not {'player', *(p for wave in WAVES for p in wave)} <= points:
        raise ValueError(f'{POINTS}: missing reef spawns')
    return {'group':'range', 'key':KEY, 'map':MAP, 'thumb':KEY, 'title':TITLE, 'brief':BRIEF,
            'sha':{'ASSETS':signature, 'MISSION.AC':hashlib.sha256(mission_script()).hexdigest(),
                   'MISSION.RMPA':hashlib.sha256(data).hexdigest()}}
