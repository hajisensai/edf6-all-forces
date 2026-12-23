"""The big-world missions: one battle per real place there is data of (docs/streamworld-re.md §12), rows of the range's pack
after every row it had (tools/make_edf5_campaign.py), each under a key of its own (worldmap.place_key), so its pin on the
world map is the place's.

What a battle is made of is written once, on the developer's machine (tools/bigworld_plan.py: where each point stands on the
place's own ground, which enemies), into PLANS, and is in the repository: every machine makes the same script and the same
points of it, and the room's pack digest holds both.

A battle: a start, four sites round it, 450-1500 m off, all of them within reach of the ground that stays laid (placenav.HALF).
Site a, then b and c at once, then transports over c, then the leaders at d. The enemies of a site keep it until somebody comes
or ALERT_S have gone; the ones from the air come at once. It is won when the last is dead and lost when every player is."""
from __future__ import annotations

import hashlib
import json
import os
import sys

import formations as order
import streamworld
import worldmap
from combined_arms_mission import asset, mission_rmpa

FOLDER = (os.path.join(sys._MEIPASS, 'edf5campaign') if getattr(sys, 'frozen', False)  # type: ignore[attr-defined]
          else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'edf5campaign'))
PLANS = os.path.join(FOLDER, 'places.json')
THUMBS = os.path.join(FOLDER, 'places.rab')     # 440 x 220 DXT1 by the row's key (make_edf5_campaign.thumb_name)
VERSION = 1
WEATHER = 'cloudy'
LANGS = ('CN', 'EN', 'JA', 'KR', 'SC')
SITES = 'abcd'
ALERT_S = 100                                   # a site's enemies come to the players after this long
LEFT = 6                                        # this many of a wave may be left when the next begins

# The start's points: name -> the open ground it needs round it, m.
START = {'player': 9.0, 'tank_1': 8.0, 'tank_2': 8.0, 'apc': 8.0, 'heli': 10.0, 'patrol': 8.0, 'squad_1': 7.0, 'squad_2': 7.0, 'squad_3': 7.0}
VEHICLES = (('tank_1', 'edf6tr_vehicle403_tank_mission'), ('tank_2', 'v505_tank_mission'), ('apc', 'edf6tr_vehicle401_striker_mission'),
            ('heli', 'edf6tr_v506_heli_mission'))    # empty, the players'; all of them combined_arms_mission's, which the range always writes
GROUPS = 3                                      # ground points of a site: a1 a2 a3
GROUP_CLEAR = 10.0
AIR = 110.0                                     # m over the highest ground round it


class Theme:
    """Who holds a place: the kinds of its ground groups in the order they come, of its flyers, of its leaders."""

    def __init__(self, ground: tuple[str, ...], air: tuple[str, ...], brood: str, boss: tuple[tuple[str, int], ...]) -> None:
        self.ground, self.air, self.brood, self.boss = ground, air, brood, boss

    def enemies(self) -> set[str]:
        return {*self.ground, *self.air, self.brood, 'e508_carrier', *(k for k, _ in self.boss)}


THEMES = {
    'swarm': Theme(('e650_giantant01', 'e651_spider01_light', 'e650_giantant02b'), ('giantbee01charge', 'giantbee01charge'),
                   'e650_giantant01', (('monster501', 1),)),
    'primer': Theme(('e503_frog_af', 'e503_armorfrog_af', 'e503_frog_lc'), ('e507_goldufo', 'e507_goldufo'),
                    'e503_frog_af', (('e503_armorfrog_lc_leader', 3), ('e513_shieldbearer', 1))),
    'siege': Theme(('e650_giantant02b', 'e601_martian_gs', 'e503_armorfrog_af'), ('e507_goldufo', 'giantbee01charge'),
                   'e651_spider01_light', (('e602_berserker_large', 3), ('e601_martian_ggss', 2))),
}
MUSIC = ('BGM_E5M01_MainBGM_BeforeHalf', 'BGM_E5M07_Totsugekiseyo', 'BGM_E5M04_RansenGekisen', 'BGM_E5M10_Daikaiju')
_BRIEF = {
    'CN': '真實地形上的大範圍作戰，地點：{0}。{1}乘載具推進，先奪回第一處陣地，再應付兩處同時交戰與敵方運輸船，最後擊破盤踞在{2}的主力。全員陣亡即告失敗。\n{3}',
    'EN': 'A battle over real terrain: {0}. {1} Take a vehicle, clear the first position, then two at once and the transports, and break '
          'the main force to the {2}. You fail if every player falls.\n{3}',
    'JA': '実在の地形での広域作戦、場所は{0}。{1}ビークルで前進して第一の陣地を奪回し、二か所同時の戦闘と輸送船に対処、最後に{2}の主力を撃破せよ。全員が倒れると失敗。\n{3}',
    'KR': '실제 지형에서의 광역 작전, 장소는 {0}. {1} 탈것으로 전진해 첫 진지를 탈환하고, 동시에 벌어지는 두 곳의 교전과 수송선에 대처한 뒤, {2}의 주력을 격파하라. 전원 쓰러지면 실패.\n{3}',
    'SC': '真实地形上的大范围作战，地点：{0}。{1}乘载具推进，先夺回第一处阵地，再应付两处同时交战与敌方运输船，最后击破盘踞在{2}的主力。全员阵亡即告失败。\n{3}',
}
_FOE = {
    'swarm': {'CN': '巨大生物湧入此地。', 'EN': 'Giant creatures have swarmed in.', 'JA': '巨大生物が押し寄せた。', 'KR': '거대 생물이 몰려들었다.',
              'SC': '巨大生物涌入此地。'},
    'primer': {'CN': '外星步兵佔領了這裡。', 'EN': 'Alien infantry holds it.', 'JA': 'エイリアン歩兵が占拠している。', 'KR': '외계 보병이 점령했다.',
               'SC': '外星步兵占领了这里。'},
    'siege': {'CN': '外星重裝部隊與巨大生物正在圍攻。', 'EN': 'Alien heavies and giant creatures besiege it.', 'JA': 'エイリアン重装部隊と巨大生物が包囲している。',
              'KR': '외계 중장 부대와 거대 생물이 포위했다.', 'SC': '外星重装部队与巨大生物正在围攻。'},
}
_SIDES = {'CN': ('北側', '東北側', '東側', '東南側', '南側', '西南側', '西側', '西北側'),
          'EN': ('north', 'north-east', 'east', 'south-east', 'south', 'south-west', 'west', 'north-west'),
          'JA': ('北側', '北東側', '東側', '南東側', '南側', '南西側', '西側', '北西側'),
          'KR': ('북쪽', '북동쪽', '동쪽', '남동쪽', '남쪽', '남서쪽', '서쪽', '북서쪽'),
          'SC': ('北侧', '东北侧', '东侧', '东南侧', '南侧', '西南侧', '西侧', '西北侧')}
_CREDIT = {'CN': '地圖資料：', 'EN': 'Map data: ', 'JA': '地図データ：', 'KR': '지도 데이터: ', 'SC': '地图数据：'}
SOURCES = '© OpenStreetMap contributors (ODbL), ESA WorldCover, Copernicus DEM / Sentinel-2'
SOURCES_JP = SOURCES + ', PLATEAU'


def plans() -> dict[str, dict]:
    """place id -> {'data', 'theme', 'plateau', 'points': {name: [x, y, z, clear radius]}} in the rows' order."""
    with open(PLANS, encoding='utf-8') as f:
        doc = json.load(f)
    if doc['version'] != VERSION:
        raise ValueError(f'{PLANS}: version {doc["version"]}')
    return doc['places']


def folder(place: str) -> str:
    return f'MISSION/{worldmap.place_key(place)}'


def spots(p: dict) -> dict[str, tuple[tuple[float, float, float], tuple[float, float, float]]]:
    """name -> (position, a point it faces): the start looks at site a, the sites at the start."""
    q = p['points']
    out = {}
    for name, (x, y, z, _) in q.items():
        t = q['a1'] if name in START else q['player']
        out[name] = ((x, y, z), (t[0], y, t[2]))
    return out


def side(p: dict) -> int:
    """Which of the eight sides of the start the last site lies on (0 north, clockwise). x runs west."""
    import math
    s, d = p['points']['player'], p['points']['d1']
    return round(math.degrees(math.atan2(-(d[0] - s[0]), d[2] - s[2])) / 45.0) % 8


# The transports' wave, over c and over b: what each one's SetEnemyGenerator is given (how many a round, s between two, s before the
# next round). It drops round after round until it is gone (EDF.dll 0x6E1630, 0x6E1D60; a place still held by a living one is skipped).
GENERATORS = ((6, 12.0, 18.0), (6, 14.0, 20.0))
CARRIERS = len(GENERATORS)
_Group = tuple[str, str, int, bool]             # point, kind, weight, comes at once


def waves(theme: Theme) -> dict[str, tuple[str, list[_Group], int, int]]:
    """The battle's waves in their order: name -> (tier, groups, the threat of the single ones that come with them, how many those are)."""
    g, air = theme.ground, theme.air
    return {
        'a': ('标准', [('a1', g[0], 12, False), ('a2', g[1], 8, False), ('a3', g[0], 10, False)], 0, 0),
        'a_air': ('小关', [('a_air', air[0], 8, True)], 0, 0),
        'bc': ('标准', [('b1', g[1], 10, False), ('b2', g[2], 6, False), ('c1', g[0], 12, False), ('c2', g[1], 8, False), ('b_air', air[1], 8, True)], 0, 0),
        'carriers': ('标准', [('c1', g[2], 6, False), ('c3', g[1], 8, False), ('a_air', air[0], 8, True)], CARRIERS * order.THREAT['e508_carrier'], CARRIERS),
        'boss': ('标准', [('d2', g[2], 6, False), ('d3', g[1], 8, False), ('d_air', air[1], 8, True)],
                 sum(order.THREAT[k] * n for k, n in theme.boss), sum(n for _, n in theme.boss)),
    }


def wave_sizes(theme: str, players: int, difficulty: int) -> dict[str, int]:
    """How many enemies each wave of a place of this theme is when it comes."""
    return {name: singles + sum(order.group_size(*t, players, difficulty) for t in order.wave_terms(tier, [(k, w) for _, k, w, _ in groups], cost))
            for name, (tier, groups, cost, singles) in waves(THEMES[theme]).items()}


def generator(k: int) -> str:
    """Transport `k`'s SetEnemyGenerator arguments after what it drops."""
    count, gap, again = GENERATORS[k]
    return f'{count}, 1.0, {gap}, {again}'


def most_dropped(seconds: float) -> int:
    """The most the transports can have dropped `seconds` after they came: the first at once, then one every gap."""
    n = 0
    for count, gap, again in GENERATORS:
        rounds, left = divmod(seconds, count * gap + again)
        n += int(rounds) * count + min(count, 1 + int(left // gap))
    return n


def script(place: str, p: dict) -> bytes:
    theme = THEMES[p['theme']]
    team, = order.formation('巡逻队')
    g, path = theme.ground, asset
    used = sorted({*theme.enemies(), *(v for _, v in VEHICLES), team.vehicles[0], *(k for t in team.teams for k in (t.leader, t.member))})
    preload = '\n'.join(f'    Preload("{path(k)}", -1);' for k in used)
    vehicles = '\n'.join(f'    CreateVehicle2("{pt}", "{path(k)}", 1.0);' for pt, k in VEHICLES)
    squads = '\n'.join(f'    CreateFriendSquad("squad_{i}", {p["points"][f"squad_{i}"][3]:.1f}, "{path(t.leader)}", "{path(t.member)}", '
                       f'{t.size - 1}, 1.0, true);' for i, t in enumerate(team.teams, 1))

    def wave(name: str) -> str:
        tier, groups, cost, _ = waves(theme)[name]
        counts = order.wave_counts(tier, [(k, w) for _, k, w, _ in groups], cost)
        return '\n'.join(f'    CreateEnemyGroup("{pt}", {p["points"][pt][3]:.1f}, "{path(k)}", {n}, 1.0, {"true" if at_once else "false"});'
                         for (pt, k, _, at_once), n in zip(groups, counts))

    boss = '\n'.join(f'    CreateEnemy("d{1 + (i + sum(m for _, m in theme.boss[:j])) % GROUPS}", "{path(k)}", 1.0, false);'
                     for j, (k, n) in enumerate(theme.boss) for i in range(n))
    text = f'''#include "app:/Mission/AsCommon.h"

{order.SCRIPT}
// The site's enemies keep to it; {ALERT_S} s on, whatever is left of them comes to the players.
void Fight(int left)
{{
    float t = 0.0;
    bool sent = false;
    while (GetTeamObjectCount(TEAM_ID_ENEMY) > left) {{
        Wait(1.0);
        t += 1.0;
        if (!sent && t >= {ALERT_S}.0) {{
            SendTeamEncount(TEAM_ID_ENEMY);
            sent = true;
        }}
    }}
}}

void Main()
{{
    internal_Initialize(1);
    internal_GetEventState(0).SetName("Big World");
    internal_InitEventThread(0, 1, "Main", "Big World");
    const string map = "app:/Map/{streamworld.place_map(place)}.mac";
    BeginLoading();
    PreloadMap(map, "{WEATHER}", -1);
    Preload("app:/ui/UiResourceGroup_InMission.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionCleared.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionFailed.sgo", -1);
{preload}
    PreloadPlayerResource();
    WaitPreload();
    Online_WaitStart();
    EndLoading();

    Map(map, "{WEATHER}");
    CreatePlayer("player");
{vehicles}
{squads}
    CreateFriend("patrol", "{path(team.vehicles[0])}", 1.0, false).Vehicle_SetAiAttack(true);
    Bgm("{MUSIC[0]}");

    // Site a: the first position.
{wave('a')}
    Wait(20.0);
{wave('a_air')}
    Fight({LEFT});

    // Sites b and c at once.
    CrossFadeBgm("{MUSIC[1]}", 5.0);
{wave('bc')}
    Fight({LEFT});

    // The transports over c, and what holds it meanwhile.
    CrossFadeBgm("{MUSIC[2]}", 5.0);
    CreateEnemy("c_air", "{path('e508_carrier')}", 1.0, false).SetEnemyGenerator(0, "{path(theme.brood)}", {generator(0)}, true);
    CreateEnemy("b_air", "{path('e508_carrier')}", 1.0, false).SetEnemyGenerator(0, "{path(g[0])}", {generator(1)}, true);
{wave('carriers')}
    Fight(0);

    // Site d: the leaders and their escort.
    CrossFadeBgm("{MUSIC[3]}", 5.0);
{boss}
{wave('boss')}
    Fight(0);
    Wait(3.0);
    MissionClear();
}}
'''
    return text.encode('utf-8-sig')


def files(place: str, p: dict) -> dict[str, bytes]:
    at = folder(place)
    return {f'{at}/MISSION.AC': script(place, p), f'{at}/MISSION.RMPA': mission_rmpa(spots(p))}


def missing(root: str, place: str, p: dict) -> str | None:
    """Why this machine cannot play it: the place's data is neither installed nor about to be (tools/worldhires_pack.py)."""
    import obj_model
    import worldhires_pack as wp
    name = f'{streamworld.place_map(place)}.STREAM'
    for path in (os.path.join(obj_model.model_dir(wp.MODEL_DIR) or '', name), os.path.join(root, 'Mods', 'MAP', name)):
        if os.path.isfile(path):
            with open(path, 'rb') as f:
                if streamworld.parse_place(f.read()).data_hash == int(p['data'], 16):
                    return None
            return f'{name}: other data than the mission was made on'
    return f'{name}: not there'


def rows() -> list[dict]:
    out = []
    for place, p in plans().items():
        at, names = worldmap.PLACES[place], {}
        for lang in LANGS:
            names[lang] = {'CN': at.tc, 'EN': at.en, 'JA': at.ja, 'KR': at.kr, 'SC': at.sc}[lang]
        credit = SOURCES_JP if p['plateau'] else SOURCES
        out.append({'group': 'range', 'key': worldmap.place_key(place), 'map': None, 'thumb': worldmap.place_key(place), 'title': names,
                    'brief': {lang: _BRIEF[lang].format(names[lang], _FOE[p['theme']][lang], _SIDES[lang][side(p)], _CREDIT[lang] + credit)
                              for lang in LANGS},
                    'sha': {'DATA': p['data'], **{n.rsplit('/', 1)[1]: hashlib.sha256(d).hexdigest() for n, d in files(place, p).items()}},
                    'place': place})
    return out
