"""Steel Tide. Compile the test-range combined-arms slot and its waypoint graph together."""
from __future__ import annotations

import hashlib
import re
from pathlib import Path

import combined_arms_mission as ca
import steel_airfield
import rmpa_legacy
from land_battleship_mission import PLAIN, BIRD, BIRD_PORTS, CELLS, PARKED

TITLE = dict(SC='空地联合：钢铁洪流', CN='空地聯合：鋼鐵洪流', EN='Combined Arms: Steel Tide',
             JA='空地合同：鋼鉄の奔流', KR='공지합동: 강철의 물결')
BRIEF = {
    'SC': '接应两翼撤军，等待三艘陆舰空降后反攻。拦截空中的巨神船，趁四足步行要塞和移动基地投兵时摧毁核心。'
          '所有友舰均可损失。消灭敌军获胜，全员阵亡失败。战机在后方机场出发，沿黄线进入 36 跑道向北起飞。地面部队和直升机在前沿集结。',
    'CN': '接應兩翼撤軍，在三艘陸艦空降後反攻。攔截空中的巨神船，趁四足步行要塞和移動基地投兵時摧毀核心。'
          '所有友艦均可損失。消滅敵軍獲勝，全員陣亡失敗。',
    'EN': 'Cover the retreat, then counterattack with three airlifted battleships. Intercept Argo and destroy the '
          'walking fortresses and mobile bases when their hatches open. Wipe out the enemy. Only a squad wipe ends the fight.',
    'JA': '両翼の撤退を援護し、陸上戦艦３隻と反撃せよ。アルゴを迎撃し、四足歩行要塞と前哨基地のハッチを狙え。'
          '全艦を失っても続行可能。敵の全滅で勝利、隊員の全滅で敗北。',
    'KR': '철수를 엄호하고 공수된 육상 전함 3척과 반격하라. 아르고를 요격하고 사족 보행 요새와 이동 기지의 해치가 열릴 때 코어를 파괴하라. 전함을 모두 잃어도 임무는 계속된다.',
}
# Lane order is the order of arrival, not creation order in the native engine.
LANES = (0, -940, 940)
HULL = 'edf6vc_land_battleship'
ARGO = 'uforobo401'
BASE = 'edf6vc_steel_outpost'
TADPOLE, DRAGON = 'dragonsmall401', 'edf41_dragonsmall401'
WALKER = 'alien4legtank301'
JET = 'edf6vc_jet_fighter'
ENEMY_JET = 'edf6vc_jet_enemy_fighter'
ANT, RED, SPIDER = 'e650_giantant01', 'e650_giantant02b', 'e651_spider01_light'
UFO, FROG, MARS = 'e507_goldufo', 'e503_armorfrog_af', 'e601_martian_gs'
# The original nine opening groups, three heavy groups and four escort groups.
# The four shield bearers, bosses and independent generator spawns are separate.
NORMAL = ((SPIDER, 32, 0), (ANT, 32, -940), (RED, 32, 940),
          (UFO, 14, 0), (UFO, 14, -940), (UFO, 14, 940),
          (FROG, 9, -230), (FROG, 9, -1170), (FROG, 9, 710),
          ('hector301cc', 8, -1120), ('deiroi401', 6, 1110), ('e602_berserker_large', 5, 270),
          (FROG, 14, -1330), (MARS, 14, 1330), (FROG, 14, -470), (MARS, 14, 470))

SQUADS = (('aiarmysoldier_s_af_leader', 'aiarmysoldier_s_follower1'),
          ('aipalewing_lance_leader', 'aipalewing_lance'), ('aiheavyarmor_sc_leader', 'aiheavyarmor_sc'))


def front_lane(x):
    # Keep offsets inside a three-ship frontage, including the old gaps at +/-470.
    middle = min(LANES, key=lambda c: abs(x - c))
    return middle + round((x - middle) * .30)


def landing(i):
    return -690 if i == 0 else -585


def asset(name):
    return f'app:/object/{name}.sgo'


class Field:
    """Positions use X,Z on the plain. Ground is sampled by the bundle builder."""
    def __init__(self, floor):
        self.floor = floor
        self.points = {}
        self.nodes = []
        self.routes = []

    def point(self, name, x, z, altitude=None, north=True):
        if name in self.points:
            raise ValueError(f'Duplicate start {name}')
        y = self.floor(x, z) + (3.0 if name.startswith('armor') else 1.5) if altitude is None else altitude
        z += steel_airfield.REAR if name in steel_airfield.STANDS else steel_airfield.FRONT
        self.points[name] = ((x, y, z), (x, y, z + (100 if north else -100)))
        return name

    def route(self, name, x, start, end):
        indices = list(range(len(self.nodes), len(self.nodes) + 5))
        self.routes.append(dict(i0=-1, name=name, namelen=len(name), idx=indices))
        for j, idx in enumerate(indices):
            z = start + (end - start) * j / 4
            label = f'{name}_{j}'
            links = indices[max(0, j - 1):j] + indices[j + 1:j + 2]
            self.nodes.append(dict(index=idx, links=links, id=10000 + idx, name=label, namelen=len(label),
                                   pos=ca._vec((x, self.floor(x, z), z + steel_airfield.FRONT)),
                                   props={'items': [('rmpa_float_WayPointWidth', '-1')]}))
        return name + '_0'

    def encode(self):
        return ca.mission_rmpa(self.points, self.routes, self.nodes)


def compile_battle(floor):
    # North staging area crosses onto the next copy of the same ground.
    def ground(x, z):
        return floor(x, z - 3500 if z > 1750 else z)
    field = Field(ground)
    point, route = field.point, field.route
    events = []

    def at(t, line):
        events.append((round(t * 100), line))

    def radio(t, text):
        at(t, f'Report("{text}");')

    def unit(t, name, kind, x, z, y=None, *, ally=False, level='level', cmd='', keep='', north=None):
        point(name, x, z, y, ally if north is None else north)
        call = 'CreateFriend' if ally else 'CreateEnemy'
        args = f'{level}, false' if ally else f'{level}, true'
        at(t, f'{keep}{call}("{name}", "{asset(kind)}", {args}){cmd};')

    def air(t, name, kind, count, x, z, y, hostile=False):
        # Both aircraft types use CreateFriend. The plugin owns their pilots and
        # assigns the opposing team from the enemy aircraft's body marker.
        for j in range(count):
            side = -1 if j % 2 else 1
            keep = ''
            if kind in (JET, ENEMY_JET):
                group = 'raiders' if hostile else 'fighters'
                limit = 6 if hostile else 8
                keep = f'if (Survivors({group}).Count() < {limit}) {group} += '
            unit(t + .16 * j, f'{name}_{j}', kind, x + side * (65 + 115 * (j // 2)),
                 z + (1 if hostile else -1) * (j // 2) * 75, y + 12 * (j % 3),
                 ally=True, north=not hostile, level='level' if hostile else '1.0f', keep=keep)

    def swarm(t, name, kind, count, x, z, y=None):
        point(name, x, z, y, False)
        at(t, f'contacts += CreateEnemyGroup("{name}", 68.0f, "{asset(kind)}", {count}, level, true);')

    def major(t, name, kind, x, z, y=None, cmd=''):
        unit(t, name, kind, x, z, y, cmd=cmd, keep=f'Object {name} = ')
        at(t, f'priority += {name};')

    # CommitDeploy puts the neutral rescue crew on duty after the player's
    # controller warp. No countdown and no unreliable player-distance event.
    point('player', 0, -845)
    vehicles = []
    for name, sgo, crewed in ca.FRIENDLY_VEHICLES:
        (x, _, z), _ = ca.SPAWN_POINTS[name]
        if name in steel_airfield.STANDS:
            x, z = steel_airfield.STANDS[name]
            original = Path(sgo).stem.lower()
            if original in PARKED:
                sgo = asset(PARKED[original].lower())
            point(name, x, z, steel_airfield.HEIGHT + 1.5)
        else:
            point(name, x, z)
        vehicles.append(f'Object rescue = CreateFriend("{name}", "{sgo}", 1.0f, false).SetTeamID(TEAM_ID_NEUTRAL);' if crewed else
                        f'CreateVehicle2("{name}", "{sgo}", 1.0f);')

    radio(0, '东部方面军正在撤退。掩护左右两翼，保住撤回来的部队！')
    for i, center in enumerate(LANES):
        # First echelon and two relief columns. The latter only replace losses
        # in their own lane. The 54 vehicle budget includes their reserves.
        at(0, f'ObjectGroup column{i};')
        at(0, f'ObjectGroup foot{i};')
        for j in range(18):
            side = -1 if j % 2 else 1
            # Route ends are the formation stations read by fleet_escort.h.
            row = (j % 9) // 2
            x = center + side * (166 + 29 * row)
            station = landing(i) + (164 if j < 9 else -80) - 47 * row
            z = 120 + 96 * (j // 6) + 22 * (j % 3)
            key = f'armor{i}_{j}'
            kind = ('vehicle404_bigtank_ai' if j % 9 < 3 else 'v505_tank_ai' if j % 9 < 7 else 'v504_begaruta_ai')
            if j >= 9:
                relief = route('relief_' + key, x, -1380, station)
                unit((111 if j < 14 else 187) + .25 * j, key, kind, x, -1490 - 36 * (j % 3), ally=True,
                     level='1.0f', cmd=f'.Vehicle_SetAiAttack(true).SetAiRoute("{relief}").SetAiEncountRouteCancel(false)',
                     keep=f'if (Survivors(column{i}).Count() < 8) column{i} += ')
                continue
            retreat = route('out_' + key, x, z, station)
            unit(.1 * j, key, kind, x, z, ally=True, north=False, level='1.0f',
                 cmd=f'.Vehicle_SetAiAttack(true).SetAiRoute("{retreat}").SetAiEncountRouteCancel(false)',
                 keep=f'Object {key} = ')
            at(.1 * j, f'column{i} += {key};')
        for j in range(6):
            x = center + (-1 if j % 2 else 1) * 126
            station = landing(i) + 120 - 113 * (j // 2)
            lead, member = SQUADS[j % len(SQUADS)]
            key = point(f'squad{i}_{j}', x, 40 + j * 50 if j < 3 else -1440, north=j >= 3)
            if j >= 3:
                relief = route('relief_' + key, x, -1350, station)
                at(121 + .5 * j, f'if (Survivors(foot{i}).Count() < 3) foot{i} += CreateFriendSquad('
                   f'"{key}", 15.0f, "{asset(lead)}", "{asset(member)}", 5, 1.0f, false).SetAiRoute("{relief}").SetAiEncountRouteCancel(false);')
                continue
            retreat = route('out_' + key, x, 40 + j * 50, station)
            at(.22 * j, f'Object {key} = CreateFriendSquad("{key}", 15.0f, "{asset(lead)}", "{asset(member)}", '
               f'5, 1.0f, false).SetAiRoute("{retreat}").SetAiEncountRouteCancel(false);')
            at(.22 * j, f'foot{i} += {key};')
        major(7 + i, f'carrier{i}', 'e508_carrier', center + 115, 1510, 325 + i * 60,
              f'.SetEnemyGenerator(0, "{asset((SPIDER, ANT, RED)[i])}", 4, level, 1.25f, 60.0f, true)')

    relief = []
    # Split each opening column in two. At most one section crosses a
    # lane at once. Keep all 1,200 troops and the original fleet timeline.
    approaches = {x: route(f'push{i}', x, 1780, 680) for i, x in enumerate(LANES)}
    for wave in range(5):
        for n, (kind, count, x) in enumerate(NORMAL):
            when = (2, 4, 6, 9, 12, 15, 19, 22, 25, 39, 42, 45, 144, 146, 148, 150)[n]
            parts = (count // 2, count - count // 2) if wave == 0 else (count,)
            for part, size in enumerate(parts):
                # The first echelon follows the fixed timeline. Other groups
                # enter the independent reinforcement queue.
                t = (when if not part else 175 + n * 6) if not wave else 275 + (wave-1)*110 + n*6
                z = (1330 + 75 * (n % 4)) if not (part or wave) else 1950 + 55 * ((n + wave) % 3)
                key = f'line{wave}_{n}_{part}'
                lane = front_lane(-x if wave % 2 else x)
                altitude = 260 if kind == UFO else None
                if wave or part:
                    point(key, lane, z, altitude, False)
                    axis = min(LANES, key=lambda c: abs(lane - c))
                    path = approaches[axis] if kind in (SPIDER, ANT, RED, FROG, MARS) else ''
                    relief.append(f'if (columnIndex == {len(relief)}) {{\n'
                                  f'        if (battleClock < {t}.0f || contacts.Count() + {size} > capacity) return;\n'
                                  f'        JoinFront(CreateEnemyGroup("{key}", 68.0f, "{asset(kind)}", {size}, reliefLevel, true), "{path}");\n'
                                  f'        ++columnIndex; nextColumn = battleClock + 6.0f; return;\n    }}')
                else:
                    swarm(t, key, kind, size, lane, z, altitude)

    for n, (kind, x) in enumerate(((TADPOLE, -1100), (DRAGON, 1100), ('edf41_redsmalldragon', 0),
                                    (TADPOLE, 1110), (DRAGON, -1100), ('edf41_yerrowsmalldragon', 0))):
        swarm(57 + n * 53, f'wings{n}', kind, 12, front_lane(x), 2070, 340 + 38 * (n % 3))
    for i, (ship, payload, x) in enumerate((('ufocarrier301', ANT, -760), ('ufocarrier401', SPIDER, 760))):
        major(105 + 18 * i, f'transport41_{i}', ship, x, 1910, 370 + i * 95,
              f'.SetEnemyGenerator(0, "{asset(payload)}", 5, level, 1.2f, 64.0f, true)')
    major(262, 'king', 'monster501_king', -1030, 2040)
    major(298, 'archelus', 'e504_monstera', 1030, 2010)
    major(365, 'elder_dragon', 'dragonbig401', 0, 2040, 385)
    radio(259, '西翼发现艾尔基努斯之王，东翼注意亚凯鲁斯！')

    air(3, 'cover', JET, 8, 0, -1190, 195)
    air(12, 'raiders', ENEMY_JET, 6, -750, 1290, 325, True)
    radio(24, '空袭警报！巨神船越过中线，战斗机拦截高空编队！')
    # The same actor transforms. Two wing ships get no transform command.
    for i, x in enumerate((0, -1190, 1190, 580)):
        major(25 + i * 2, f'argo{i}', ARGO, x, 1520 + 40 * i, 350 + i * 95)
    at(48, 'if (argo0.IsAlive()) argo0.Action(0);')
    at(49, 'Quake("argo0", 0.45f, 1250.0f);')
    for i, x in enumerate((-1280, -420, 420, 1280)):
        unit(47 + i, f'shield{i}', 'e513_shieldbearer', x, 1490, keep='contacts += ',
             cmd=f'.SetAiRoute("{route(f"shield_line{i}", x, 1420, 580 + 100 * (i % 2))}").SetAiEncountRouteCancel(false)')
    air(53, 'intercept', JET, 8, -640, -1190, 255)
    air(54, 'raiders2', ENEMY_JET, 6, 810, 1320, 360, True)
    radio(60, '联合舰队即将抵达。让出三处着陆区，准备接应！')

    for i, x in enumerate(LANES):
        t = 66 + 5 * i
        z = landing(i)
        height = floor(x, z)
        # A clear 468 m hull lane. Keep the central drop aft of the FARP.
        unit(t - 44, f'ls{i}', HULL, x, z, height, ally=True, level='1.0f', keep=f'Object hull{i} = ')
        at(t + 18, f'Quake("ls{i}", 0.65f, 900.0f);')
        drive = route(f'fleet{i}', x, z, -115)
        at(t + 18.35, f'Launch(hull{i}, "{drive}");')
        for j in range(6):
            bay = point(f'LS_U{i}{j}', x + (18 if j % 2 else -18), z + 3.67 - 6.16 * (j // 2), height + 39)
            at(t + 20.35 + .8 * (j // 2), f'if (hull{i}.IsAlive()) CreateFriend("{bay}", "{asset("edf6vc_jet_drone")}", 1.0f, false);')
    unit(91, 'birdL', BIRD.lower(), -820, -1580, 470, ally=True, level='1.0f')
    radio(89, '全体部队停止撤退。装甲群掉头，跟随舰队反攻！')
    for i, x in enumerate(LANES):
        air(96 + 2 * i, f'close{i}', 'edf6vc_heli_506', 2, x, -1410, 85)
    for i, x in enumerate((-470, 470)):
        air(102 + 2 * i, f'heavy{i}', 'edf6vc_heli_410', 2, x, -1510, 110)
    air(113, 'rescue', 'edf6vc_heli_medic', 2, 0, -950, 75)
    air(118, 'gunships', 'edf6vc_jet_gunship', 2, 0, -1060, 350)
    at(123, 'if (argo3.IsAlive()) argo3.Action(0);')
    radio(130, '两座移动基地正在展开。两翼发现四足步行要塞，注意它们腹部的舱门！')
    for i, x in enumerate((-1430, 1430, -940, 940)):
        key = f'citadel{i}'
        advance = route(key + '_march', x, 1550, 530)
        major(131 + i * 3, key, WALKER if i < 2 else BASE, x, 1570)
        at(131 + i * 3, f'Fortress({key}, "{advance}", {"true" if i < 2 else "false"}, level);')
    unit(154, 'birdR', BIRD.lower(), 820, -1580, 530, ally=True, level='1.0f')
    air(158, 'escort', JET, 8, 680, -1130, 335)
    for i, x in enumerate(LANES):
        major(164 + i * 3, f'anchor{i}', 'e505_generator', x, 1610,
              cmd=f'.SetEnemyGenerator(0, "{asset((ANT, SPIDER, RED)[i])}", 4, level, 1.25f, 60.0f, true)')
    radio(181, '两翼出现艾尔基努斯！巴尔加部队，进入战场！')
    for j, x in enumerate((-760, 760)):
        major(182 + j * 7, f'giant{j}', 'monster501', x, 1550)
        unit(193 + j * 4, f'barga{j}', 'v515_retrobalam_army_aggressive_ai', x, -1470, ally=True,
             level='1.0f', cmd=f'.Vehicle_SetAiAttack(true).SetAiRoute("{route(f"barga_road{j}", x, -1470, 930)}")')
    point('giant2', 0, 1470, north=False)
    at(200, 'if (PlayerCount() >= 3) priority += CreateEnemy("giant2", "app:/object/monster501.sgo", level, true);')
    radio(215, '各机注意，掩护轰炸编队。先拔掉增援源头，别让敌人重新集结！')
    air(216, 'strike', 'edf6vc_jet_strike', 8, 0, -1180, 440)
    at(705, 'Finale();')
    body, last = [], 0
    for tick, statement in sorted(events, key=lambda e: e[0]):
        if tick > last:
            body.append(f'Run({(tick-last)/100:.2f}f);')
        body.append(statement)
        last = tick
    source = SCRIPT.replace('@vehicles', '\n    '.join(vehicles)).replace('@events', '\n    '.join(body))
    source = source.replace('@columns', '\n    '.join(relief)).replace('@count', str(len(relief)))
    paths = sorted(set(re.findall(r'"(app:/object/[^"]+\.sgo)"', source, flags=re.I)))
    loads = '\n    '.join(f'Preload("{sgo}", -1);' for sgo in paths)
    ac = source.replace('@preload', loads).replace('@map', PLAIN).encode('utf-8-sig')
    return {ca.SCRIPT: ac, ca.POINTS: field.encode()}


# Use the native event scheduler for the deployment boundary. The existing
# combined-arms plugin only teleports a player once the host commits the roster.
SCRIPT = '''#include "app:/Mission/AsCommon.h"

ObjectGroup ships, priority, contacts, fighters, raiders, forts;
float fireClock = 0.0f;
bool fleetLost = false;

void Report(const string &in text)
{
    DebugMessage(text, 6.0f);
}

void Launch(Object hull, const string &in path)
{
    if (!hull.IsAlive()) return;
    hull.Action(MOVINGFORTRESS_ACTION_MOVING).SetAiRoute(path).Action(MOVINGFORTRESS_ACTION_ACTIVATE_ALL);
    ships += hull;
}

void Fortress(Object fort, const string &in path, bool fourLeg, float level)
{
    if (!fort.IsAlive()) return;
    if (fourLeg) {
        // Alien4LegTank301 has a different action table. 0/2/4 enable its
        // three battery groups. Its single generator routes to the core.
        fort.Action(0).Action(2).Action(4);
        fort.SetEnemyGenerator(0, "app:/object/e507_goldufo.sgo", 3, level, 0.8f, 38.0f, true);
    } else {
        fort.Action(MOVINGFORTRESS_ACTION_MOVING).Action(MOVINGFORTRESS_ACTION_ACTIVATE_ALL);
        fort.SetEnemyGenerator(MOVINGFORTRESS_GENERATOR, "app:/object/e507_goldufo.sgo", 3, level, 0.7f, 46.0f, true);
        fort.SetEnemyGenerator(MOVINGFORTRESS_CORE, "app:/object/e651_spider01_light.sgo", 4, level, 0.7f, 35.0f, true);
    }
    forts += fort;
    fort.SetAiRoute(path).SetAiEncountRouteCancel(false).SetEncount();
}

ObjectGroup Survivors(ObjectGroup units)
{
    ObjectGroup live;
    for (uint i = 0; i < units.Count(); ++i) {
        if (units[i].IsAlive()) live += units[i];
    }
    return live;
}

void Battery(Object ship, int mask, int slots, ObjectGroup targets, uint offset)
{
    if (targets.Count() == 0) return;
    for (int i = 0; i < slots; ++i) {
        Object mount = ship.GetPartsObject(mask, i);
        if (!mount.IsAlive()) continue;
        mount.SetTeamID(TEAM_ID_FRIEND);
        Object target = targets[(offset + uint(i)) % targets.Count()];
        if (target.IsAlive()) mount.LockAttackTarget(target);
    }
}

void UpdateFleet()
{
    forts = Survivors(forts);
    priority = Survivors(priority);
    contacts = Survivors(contacts);
    uint alive = 0;
    for (uint i = 0; i < ships.Count(); ++i) {
        Object hull = ships[i];
        if (!hull.IsAlive()) continue;
        ++alive;
        if (forts.Count() > 0) Battery(hull, 1, 3, forts, i * 3);
        else if (priority.Count() > 0) Battery(hull, 1, 3, priority, i * 3);
        else Battery(hull, 1, 3, contacts, i * 3);
        if (forts.Count() > 0) Battery(hull, 2, 8, forts, i * 8);
        else if (contacts.Count() > 0) Battery(hull, 2, 8, contacts, i * 8);
        else Battery(hull, 2, 8, priority, i * 8);
    }
    if (!fleetLost && ships.Count() > 0 && alive == 0) {
        fleetLost = true;
        Report("舰队失去联系。各部队独立作战，继续摧毁敌方核心！");
    }
}

// Only the finite march columns count towards admission. A blocked
// column never blocks the carriers, bosses, radio or fleet AI.
int columnIndex = 0;
float battleClock = 0.0f, nextColumn = 175.0f, reliefLevel = 1.0f;
void JoinFront(ObjectGroup column, const string &in path)
{
    contacts += column;
    if (path == "") return;
    for (uint i = 0; i < column.Count(); ++i) {
        if (column[i].IsAlive()) column[i].SetAiRoute(path).SetAiEncountRouteCancel(true);
    }
}

void Reinforce()
{
    if (battleClock < nextColumn || columnIndex >= @count) return;
    // Scripted generators and multipart bosses also take simulation time.
    // Leave room for them, but always admit finite columns after enough losses.
    int capacity = 128;
    int population = GetTeamObjectCount(TEAM_ID_ENEMY);
    if (population > 160) capacity = 88;
    if (population > 200) capacity = 48;
    @columns
}

void Run(float seconds)
{
    while (seconds > 0.001f) {
        float dt = seconds < 0.5f ? seconds : 0.5f;
        Wait(dt);
        seconds -= dt;
        battleClock += dt;
        fireClock += dt;
        if (fireClock >= 0.5f) {
            fireClock -= 0.5f;
            UpdateFleet();
            Reinforce();
        }
    }
}

void Finale()
{
    while (columnIndex < @count || GetTeamObjectCount(TEAM_ID_ENEMY) > 0 || priority.Count() > 0) Run(1.0f);
    Run(4.0f);
    while (GetTeamObjectCount(TEAM_ID_ENEMY) > 0) Run(1.0f);
    if (internal_BeginFinishing()) MissionClear();
}

void Counterattack()
{
    float level = 1.0f;
    if (PlayerCount() > 1) level += 0.1f * float(PlayerCount() - 1);
    reliefLevel = level;
    @events
}

void Main()
{
    internal_Initialize(1);
    internal_GetEventState(0).SetName("Deploy");
    internal_InitEventThread(0, 1, "Main", "Deploy");
    const string map = "app:/Map/@map.mac";
    BeginLoading();
    PreloadMap(map, "cloudy", -1);
    Preload("app:/ui/UiResourceGroup_InMission.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionCleared.sgo", -1);
    Preload("app:/ui/UiResourceGroup_MissionFailed.sgo", -1);
    @preload
    PreloadPlayerResource();
    WaitPreload();
    Online_WaitStart();
    EndLoading();
    Map(map, "cloudy");
    CreatePlayer("player");
    @vehicles
    while (rescue.IsAlive() && GetTeamObjectCount(TEAM_ID_FRIEND) == 0) Wait(0.1f);
    Counterattack();
}
'''


def row(files):
    return {'group': 'range', 'key': ca.KEY, 'map': PLAIN, 'thumb': ca.THUMB, 'title': TITLE, 'brief': BRIEF,
            'sha': {path.rsplit('/', 1)[1]: hashlib.sha256(data).hexdigest() for path, data in files.items()}}


def verify_resources(game, mods: Path, script: bytes, bundle):
    names = set(re.findall(r'"app:/object/([^"]+\.sgo)"', script.decode('utf-8-sig'), re.I))
    stock = {name.upper() for name in game.names('OBJECT')}
    missing = [n for n in sorted(names) if n.upper() not in stock and f'OBJECT/{n.upper()}' not in bundle
               and not (mods / 'OBJECT' / n).is_file()]
    for model in ('J20', 'A10'):
        for suffix in ('.MRAB', '_AIRFRAME.SHKT'):
            file = f'EDF6VC_REALJET_{model}{suffix}'
            if not (mods / 'OBJECT' / file).is_file():
                missing.append(file)
    if not (mods / 'OBJECT' / 'MONSTER501_KING.RAB').is_file():
        missing.append('MONSTER501_KING.RAB (EDF4.1)')
    if missing:
        raise ValueError('Steel Tide missing required units: ' + ', '.join(missing))


def build(game):
    """Sample vertical intersections with the physical terrain. Navigation
    polygons can span hills and leave vehicles metres below collision."""
    import bigmap
    import make_map_underlay
    import map_underlay
    import numpy as np
    from functools import lru_cache

    maps = make_map_underlay.Maps(game.root)
    stem = Path(ca.MAP).stem.upper()
    lookup = map_underlay.MapLookup.from_mac(maps.read_stock(stem + '.MAC'))
    mad = maps.read_stock(stem + '.MAD')
    bodies = map_underlay.Shapes(bigmap.Marc.parse(mad).get('collision.hkt'))
    terrain = []
    for idx, (name, *_) in enumerate(bodies.bodies):
        model = name.split('.', 1)[0].lower()
        if model not in lookup.terrain:
            continue
        for pos, rot in lookup.placements[model]:
            if any(rot):
                raise ValueError('Unexpected rotation on the plain')
            terrain.append(bodies.body(idx)[0] + np.asarray(pos))
    triangles = np.concatenate(terrain)
    origin, b, c = triangles.transpose(1, 0, 2)
    u, v = b - origin, c - origin
    det = u[:, 0] * v[:, 2] - u[:, 2] * v[:, 0]
    good = abs(det) > 1e-6
    det[~good] = 1.0

    @lru_cache(maxsize=None)
    def floor(x, z):
        dx, dz = x - origin[:, 0], z - origin[:, 2]
        a = (dx * v[:, 2] - dz * v[:, 0]) / det
        b = (dz * u[:, 0] - dx * u[:, 2]) / det
        inside = good & (a >= -1e-5) & (b >= -1e-5) & (a + b <= 1.00001)
        if not inside.any():
            raise ValueError(f'Outside ground collision at {x},{z}')
        return float((origin[:, 1] + a * u[:, 1] + b * v[:, 1])[inside].max())

    return compile_battle(floor)


def airfield_jets(game):
    """Regenerate both player aircraft from the range recipes. An installed
    range can still have the legacy bomber under the same mission name."""
    import gen
    import vcobjects as vc
    return {f'OBJECT/{private}.SGO': vc.jet_sgo(game, key, jet=gen.JETS[key])
            for key, private in PARKED.items()}


def arsenal(game):
    """Six independently locked holders, each attached to its own dorsal cell."""
    import dsgo
    import sgo
    import struct
    import vcobjects as vc

    jet = vc.ARSENAL_CARRIER_JET
    version, body = sgo.read(vc.jet_sgo(game, jet))
    arms = body['mission_setup'][3]
    mounts = body['vehicle_weapon_setting']
    if len(arms) != 5 or mounts[2] != [vc.ARSENAL_VLS_BONE, 0] or mounts[3][1] != -1:
        raise ValueError('Unexpected carrier hardpoints')
    source = vc.store_sgo(game, vc.store_file('SALVO', vc.ARSENAL_VLS_ROUNDS))
    files = {}
    for i, (path, pos) in enumerate(zip(CELLS, BIRD_PORTS)):
        # Keep the fuel tank in its original fourth slot. FileOf resolves
        # the store by leaf name, each directory owns a different emitter.
        arm = ['app:/' + path.lower(), arms[2][1]]
        if i == 0:
            arms[2] = arm
        else:
            arms.append(arm)
            mounts.append([vc.ARSENAL_VLS_BONE, 0])
        doc = dsgo.parse(source)
        r = doc.root
        for k, v in (('AmmoCount', 32.), ('FireBurstCount', 1.), ('FireBurstInterval', 1.),
                     ('FireInterval', 10800.), ('LockonTime', 24.)):
            r.set(k, v)
        model = r.get('animation_model')
        block = bytearray(model.items[2].data)
        # EDF cycles the indexed muzzle list on each holder. Every index on
        # this holder must resolve to that same opening, even after reload.
        offsets = vc.mab_muzzles(bytes(block))
        if len(offsets) != 4:
            raise ValueError('Unexpected dorsal launcher layout')
        for _, _, offset in offsets:
            struct.pack_into('<3f', block, offset, *pos)
        model.items[2] = dsgo.Blob(bytes(block), model.items[2].kind)
        files[path] = dsgo.write(doc)
    files[f'OBJECT/{BIRD}.SGO'] = sgo.write_depth_first(version, body)
    return files


def outpost(game):
    """Mission-only variant. Keep all main, medium and core defences.
    Sample the many repeated small mounts separately by type and bank.
    Both hulls retain their original hatches, generators and collision.
    """
    import sgo
    version, data = sgo.read(game.read('OBJECT', 'E510_FORTRESS.SGO'))
    mounts = data['parts_setting']
    if len(mounts) != 125 or set(row[2] for row in mounts) != set(range(6)):
        raise ValueError('Unexpected E510 battery layout')
    banks = {}
    for i, row in enumerate(mounts):
        if row[2] in (2, 3, 4):
            banks.setdefault((row[1], row[2], row[4]), []).append(i)
    keep = {i for indices in banks.values() for i in indices[1::5] or indices[:1]}
    data['parts_setting'] = [row for i, row in enumerate(mounts) if row[2] not in (2, 3, 4) or i in keep]
    data['ai_move_random_route'] = 0
    return sgo.write_depth_first(version, data)


def isolate_ground(scene, read_map):
    """Provide private near meshes and height fields along the playable corridor.
    Other tiles keep TerrainShare's single read-only mesh and collision.
    """
    import bigmap
    import map_clone
    import map_underlay
    from land_battleship_mission import DIG_TILES

    mac_key, mad_key = f'MAP/{PLAIN}.MAC', f'MAP/{PLAIN}.MAD'
    mac = bigmap.Marc.parse(scene[mac_key])
    table = bigmap.MapB(mac.get('map.mapb'))
    changed, counts = {}, {}
    for stem, z in DIG_TILES:
        matches = [i for i in range(table.rec_n) if table.pos(i) == (0., 0., float(z))
                   and table.def_name(table.def_index(i)).lower() == stem + '.fmep']
        if len(matches) != 1:
            raise ValueError(f'{stem}: {len(matches)} ground tiles at {z}')
        counts[stem] = counts.get(stem, 0) + 1
        private = map_clone.clone_name(stem, counts[stem])
        changed[matches[0]] = private + '.fmep'
        scene[f'MAP/{private.upper()}.FMB'] = read_map(stem.upper() + '.FMB')
    # Map loading resolves every .fmep from the MAC's external table.
    # A loose FMB alone leaves the native loader without a resource.
    import sgo
    version, external = sgo.read(mac.get('externals.sgo'))
    external['resource'].extend(Path(name).with_suffix('.fmb').name for name in changed.values())
    mac.put('externals.sgo', sgo.write_depth_first(version, external))
    mac.put('map.mapb', map_clone.clone_mapb(table.raw, changed))
    scene[mac_key] = mac.build()
    # Clone before computing the height fields: never alias a writable field
    # between the battle, the airfield and the background copies.
    old = scene[mad_key]
    stripped = map_underlay.strip(old) if map_underlay.underlaid(old) else old
    mad = map_clone.clone_mad(stripped, counts)
    lookup = map_underlay.MapLookup.from_mac(scene[mac_key])
    scene[mad_key] = map_underlay.underlay(mad, lookup)


def private_map(game, source: Path):
    """Bake the two AI sizes as one connected section each. Work on the
    installed custom plain without modifying the global map or its routing."""
    import import_navmesh
    import make_bigmap
    import make_destruct_data
    import make_map_underlay
    import mdb
    import numpy as np
    import nvmd

    name = Path(ca.MAP).stem.upper()
    maps = make_map_underlay.Maps(game.root)
    scene = {f'MAP/{PLAIN}.MAD': (source / f'{name}.MAD').read_bytes()}
    # Terrain looks up colour and normals by container stem, including both
    # LODs. The global RAB on disk can be stripped by the shared texture pool.
    # Start from the same seamless builder before pooling and rekey the layers.
    raw, _ = make_bigmap.seamless_far(maps.read_stock(name + '.RAB'))
    rab = mdb.rab_read(raw)
    # Heigen's folder IDs are TEXTURE, HD, MODEL while its member order
    # is TEXTURE, MODEL, HD. Align the IDs before inserting new models.
    old_folders = rab.folders
    rab.folders = ['TEXTURE', 'MODEL', 'HD-TEXTURE']
    for member in rab.files:
        member.folder = rab.folders.index(old_folders[member.folder])
        if member.name.lower() in {name.lower() + suffix for suffix in
                                   ('_color.dds', '_normal.dds', '_color.lod.dds', '_normal.lod.dds')}:
            member.name = PLAIN.lower() + member.name[len(name):]
    layers = {m.name.lower() for m in rab.files}
    if not {PLAIN.lower() + suffix for suffix in ('_color.dds', '_normal.dds')} <= layers:
        raise ValueError('Missing colour or normal map for the plain')
    scene[f'MAP/{PLAIN}.RAB'] = mdb.rab_write(rab)
    steel_airfield.overlay(scene, maps, PLAIN)

    def read_map(leaf):
        if f'MAP/{leaf}' in scene:
            return scene[f'MAP/{leaf}']
        local = source / leaf
        return local.read_bytes() if local.is_file() else maps.read_stock(leaf)

    isolate_ground(scene, read_map)
    # The installed source map may have been produced by an older plugin.
    # Derive destruction data from our own terrain, with this build's schema.
    data, _ = make_destruct_data.build(PLAIN, read_map, make_destruct_data.KIND_MOD,
                                       make_destruct_data.load_overrides())
    make_destruct_data.unpack(data)
    scene[f'MAP/{PLAIN}.DESTRUCT'] = data
    for ext in ('MAE', 'RAB'):
        scene[f'MAP/{PLAIN}_CLOUDY.{ext}'] = maps.read_stock(f'{name}_CLOUDY.{ext}')
    v, t = import_navmesh.map_triangles(scene[f'MAP/{PLAIN}.MAC'], scene[f'MAP/{PLAIN}.MAD'])
    soup = v[t]
    # Discard the far tiles, keeping collision well beyond the movement box.
    within = (abs(soup[:, :, 0]) < 2570) & (soup[:, :, 2] > -5820) & (soup[:, :, 2] < 5820)
    verts = soup[within.all(axis=1)].reshape(-1, 3).copy()
    tris = np.arange(len(verts), dtype=np.int32).reshape(-1, 3)
    for suffix, large in (('NAVMESH', False), ('NAVMESH_H', True)):
        # Keep the single tile below Recast's 24-bit compact span index.
        cfg = import_navmesh.BakeConfig(large=large, cell_size=2.4 if large else 2.1,
                                       tile_size_m=11800, edge_max_len=45, max_threads=1)
        nav = import_navmesh.bake_triangles(verts, tris, large=large, config=cfg)
        if len(nav.sections) != 1 or not nav.total_faces:
            raise ValueError(f'Invalid {suffix} for Steel Tide')
        data = import_navmesh.hkt(maps.read_stock(f'{name}.{suffix}.HKT'), nav)
        meta = nvmd.one_section()
        nvmd.verify_pair(data, meta)
        scene[f'MAP/{PLAIN}.{suffix}.HKT'] = data
        scene[f'MAP/{PLAIN}.{suffix}.NVMD'] = meta
    scene.update(airfield_jets(game))
    scene.update(arsenal(game))
    scene[f'OBJECT/{BASE.upper()}.SGO'] = outpost(game)
    return scene
