"""Steel Tide. Compile the test-range combined-arms slot and its waypoint graph together."""
from __future__ import annotations

import collections
import dataclasses
import hashlib
import re
from pathlib import Path

import combined_arms_mission as ca
import formations as order
import steel_airfield
import rmpa_legacy
from land_battleship_mission import BIRD, BIRD_PORTS, CELLS, OBJECT_FILES, OUTPOST, OUTPOST_GUNS, PARKED, PLAIN

TITLE = dict(SC='空地联合：钢铁洪流', CN='空地聯合：鋼鐵洪流', EN='Combined Arms: Steel Tide',
             JA='空地合同：鋼鉄の奔流', KR='공지합동: 강철의 물결')
BRIEF = {
    'SC': '接应两翼撤军，等待三艘陆舰空降后反攻。拦截空中的巨神船，趁四足步行要塞和移动基地投兵时摧毁核心。'
          '所有友舰均可损失。消灭敌军获胜，全员阵亡失败。战机在前线机场出发，沿黄线进入 36 跑道向北起飞。地面部队和直升机在前沿集结。',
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
BASE = OUTPOST.lower()
WALKER = 'alien4legtank301'
JET = 'edf6vc_jet_fighter'
ENEMY_JET = 'edf6vc_jet_enemy_fighter'
ANT, RED, SPIDER = 'e650_giantant01', 'e650_giantant02b', 'e651_spider01_light'
UFO, FROG, MARS = 'e507_goldufo', 'e503_armorfrog_af', 'e601_martian_gs'
BEE = 'giantbee01charge'
PRIMERS = {'edf6vc_' + name for name in ('dragonfly', 'hawkmoth', 'butterfly', 'emperor', 'centipede')}
LEADERS = {FROG: 'e503_armorfrog_lc_leader', MARS: 'e601_martian_ggss'}
COLUMN = order.formation('撤退纵队')
ARMOR_CAP, TEAM_CAP = 10, 4
PAIR = len(order.formation('双机')[0].aircraft)
FLIGHT = len(order.formation('小队')[0].aircraft)


def landing(i):
    """The touchdown point of lane i. fleet_escort.h keeps the same."""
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
        self.points[name] = ((x, y, z), (x, y, z + (100 if north else -100)))
        return name

    def route(self, name, x, start, end, *, patrol=None):
        indices = list(range(len(self.nodes), len(self.nodes) + 5))
        self.routes.append(dict(i0=-1, name=name, namelen=len(name), idx=indices))
        for j, idx in enumerate(indices):
            z = start + (end - start) * j / 4
            label = f'{name}_{j}'
            links = indices[max(0, j - 1):j] + indices[j + 1:j + 2]
            if patrol is not None:
                height, width = patrol
                x_at = x + (-width, width, width, -width, -width)[j]
                z = (start, start, end, end, start)[j]
            else:
                x_at, height = x, self.floor(x, z)
            self.nodes.append(dict(index=idx, links=links, id=10000 + idx, name=label, namelen=len(label),
                                   pos=ca._vec((x_at, height, z)),
                                   props={'items': [('rmpa_float_WayPointWidth', '-1')]}))
        return name + '_0'

    def encode(self):
        return ca.mission_rmpa(self.points, self.routes, self.nodes)


def compile_battle(floor, wide=False, *, heavy_squads=True, drone_screen=True, bee_patrol=True):
    field = Field(floor)
    point, route = field.point, field.route
    events = []
    reserve_checks, declarations, groups = [], [], []

    def reserve(t, lane, wave, unit_group, capacity, lines):
        # The whole platoon stays pending until it fits. Never stall the event clock.
        flag = f'pending{lane}_{wave}_{unit_group}'
        declarations.append(f'bool {flag} = false;')
        at(t, f'{flag} = true;')
        reserve_checks.append(f'if ({flag} && Survivors({unit_group}).Count() <= {capacity-len(lines)}) {{')
        reserve_checks.extend('    ' + line for line in lines)
        reserve_checks.append(f'    {flag} = false;')
        reserve_checks.append(f'    Report("第1营-{lane+1}连-第{wave}排增援抵达！");')
        reserve_checks.append('}')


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
                limit = 3 * PAIR if hostile else 2 * FLIGHT
                keep = f'if (Survivors({group}).Count() < {limit}) {group} += '
            unit(t + .16 * j, f'{name}_{j}', kind, x + side * (65 + 87 * (j // 2)),
                 z + (1 if hostile else -1) * (j // 2) * 75, y + 16 * (j % 3),
                 ally=True, north=not hostile, level='level' if hostile else '1.0f', keep=keep)

    def swarm(t, name, kind, weight, x, z, y=None):
        point(name, x, z, y, False)
        count = f'@group{len(groups)}@'
        groups.append((kind, weight))
        if heavy_squads and kind in LEADERS:
            at(t, f'contacts += CreateEnemySquad("{name}", 70.0f, "{asset(LEADERS[kind])}", level, '
                  f'"{asset(kind)}", {count} - 1, level, true);')
            return
        if (drone_screen and kind == UFO) or (bee_patrol and kind == BEE):
            path = route(name + '_patrol', x, z-120, z+120, patrol=(y, 210))
            at(t, f'Patrol(CreateEnemyGroup("{name}", 105.0f, "{asset(kind)}", {count}, level, true), "{path}");')
            return
        at(t, f'contacts += CreateEnemyGroup("{name}", 105.0f, "{asset(kind)}", {count}, level, true);')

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
            if wide:
                z += steel_airfield.REAR_SHIFT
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
        first, *reserves = COLUMN
        declarations.append(f'ObjectGroup column{i}, foot{i};')
        for j, kind in enumerate(first.vehicles):
            side = -1 if j % 2 else 1
            # The retreat ends at the formation stations read by fleet_escort.h:
            # the survivors then screen the landed hull all the way forward.
            row = (j % 9) // 2
            x = center + side * (166 + 29 * row)
            station = landing(i) + (164 if j < 9 else -80) - 47 * row
            z = 120 + 96 * (j // 6) + 22 * (j % 3)
            key = f'armor{i}_{j}'
            retreat = route('out_' + key, x, z, station)
            advance = route('in_' + key, x, -380, 1200)
            unit(.1 * j, key, kind, x, z, ally=True, north=False, level='1.0f',
                 cmd=f'.Vehicle_SetAiAttack(true).SetAiRoute("{retreat}").SetAiEncountRouteCancel(false)',
                 keep=f'Object {key} = ')
            # Only a lane without its hull goes forward on its own.
            at(108 + .08 * j, f'if (!hull{i}.IsAlive()) Advance({key}, "{advance}");')
            at(.1 * j, f'column{i} += {key};')
        for j, team in enumerate(first.teams):
            x = center + (-1 if j % 2 else 1) * 126
            station = landing(i) + 120 - 113 * (j // 2)
            key = point(f'squad{i}_{j}', x, 40 + j * 50, north=False)
            retreat = route('out_' + key, x, 40 + j * 50, station)
            advance = route('in_' + key, x, -285, 1160)
            at(.22 * j, f'Object {key} = CreateFriendSquad("{key}", 15.0f, "{asset(team.leader)}", '
               f'"{asset(team.member)}", {team.size-1}, 1.0f, false).SetAiRoute("{retreat}").SetAiEncountRouteCancel(false);')
            at(109 + .1 * j, f'if (!hull{i}.IsAlive()) Advance({key}, "{advance}");')
            at(.22 * j, f'foot{i} += {key};')
        for wave, echelon in enumerate(reserves, 1):
            vehicles_in_wave = []
            for j, kind in enumerate(echelon.vehicles):
                x = center + (-1 if j % 2 else 1) * (255 + (j // 2) * 62)
                key = point(f'armor{i}_r{wave}_{j}', x, -830 - 36 * (j % 3))
                relief = route('relief_' + key, x, -760, 1100)
                vehicles_in_wave.append(f'column{i} += CreateFriend("{key}", "{asset(kind)}", 1.0f, false)'
                                        f'.Vehicle_SetAiAttack(true).SetAiRoute("{relief}");')
            reserve(111 + 76 * (wave-1) + i*6, i, wave+2, f'column{i}', ARMOR_CAP, vehicles_in_wave)
            if echelon.teams:
                teams = []
                for j, team in enumerate(echelon.teams):
                    x = center + (-1 if j % 2 else 1) * (165 + j // 2 * 38)
                    key = point(f'squad{i}_r{wave}_{j}', x, -670)
                    relief = route('relief_' + key, x, -670, 1120)
                    teams.append(f'foot{i} += CreateFriendSquad("{key}", 15.0f, "{asset(team.leader)}", '
                                 f'"{asset(team.member)}", {team.size-1}, 1.0f, false).SetAiRoute("{relief}");')
                reserve(133 + i*6, i, wave+4, f'foot{i}', TEAM_CAP, teams)
        swarm(2 + i, f'pursuit{i}', (SPIDER, ANT, RED)[i], 32, center, 530)
        swarm(5 + i, f'sky{i}', UFO, 14, center + 225, 745, 415 + i*60)
        if bee_patrol:
            swarm(20 + i, f'stings{i}', BEE, 8, center, 510, 125)
        major(7 + i, f'carrier{i}', 'e508_carrier', center + 225, 745, 325 + i * 60,
              f'.SetEnemyGenerator(0, "{asset((SPIDER, ANT, RED)[i])}", 10, level, 0.65f, 38.0f, true)')
        swarm(17 + i, f'platoon{i}', FROG, 9, center - 230, 610)

    air(3, 'cover', JET, 2 * FLIGHT, 0, -1190, 195)
    air(12, 'raiders', ENEMY_JET, PAIR, -750, 1290, 325, True)
    radio(24, '空袭警报！巨神船越过中线，战斗机拦截高空编队！')
    # The same actor transforms. Two wing ships get no transform command.
    for i, x in enumerate((0, -1190, 1190, 580)):
        major(25 + i * 2, f'argo{i}', ARGO, x, 350 + 210 * i, 350 + i * 95)
    at(48, 'if (argo0.IsAlive()) argo0.Action(0);')
    at(49, 'Quake("argo0", 0.45f, 1250.0f);')
    swarm(39, 'west_walkers', 'hector301cc', 8, -1120, 420)
    swarm(42, 'east_walkers', 'deiroi401', 6, 1110, 575)
    swarm(45, 'guards', 'e602_berserker_large', 5, 270, 665)
    swarm(47, 'shields', 'e513_shieldbearer', 4, -220, 580)
    air(53, 'intercept', JET, 2 * FLIGHT, -640, -1190, 255)
    air(54, 'raiders2', ENEMY_JET, PAIR, 810, 1320, 360, True)
    radio(60, '联合舰队即将抵达。让出三处着陆区，准备接应！')

    for i, x in enumerate(LANES):
        t = 66 + 5 * i
        z = landing(i)
        height = floor(x, z)
        # A clear 468 m hull lane. Keep the central drop aft of the FARP.
        # The carrier brings it in from beyond the view distance: 44 s of flight
        # (landship_flight.h approach) before the original descent.
        unit(t - 44, f'ls{i}', HULL, x, z, height, ally=True, level='1.0f', keep=f'Object hull{i} = ')
        at(t + 18, f'Quake("ls{i}", 0.65f, 900.0f);')
        drive = route(f'fleet{i}', x, z, 935)
        at(t + 18.35, f'Launch(hull{i}, "{drive}");')
        for j in range(6):
            bay = point(f'LS_U{i}{j}', x + (18 if j % 2 else -18), z + 3.67 - 6.16 * (j // 2), height + 39)
            at(t + 20.35 + .8 * (j // 2), f'if (hull{i}.IsAlive()) CreateFriend("{bay}", "{asset("edf6vc_jet_drone")}", 1.0f, false);')
    unit(91, 'birdL', BIRD.lower(), -660, -1010, 550, ally=True, level='1.0f')
    radio(104, '全体部队停止撤退。装甲群掉头，跟随舰队反攻！')
    air(108, 'close', 'edf6vc_heli_506', 6, -520, -940, 115)
    air(110, 'east', 'edf6vc_heli_410', 4, 575, -1010, 125)
    air(113, 'rescue', 'edf6vc_heli_medic', 2, 0, -950, 75)
    air(118, 'gunships', 'edf6vc_jet_gunship', 2, 0, -1060, 350)
    at(123, 'if (argo3.IsAlive()) argo3.Action(0);')
    radio(130, '移动基地正在展开。两翼发现四足步行要塞，注意它们腹部的舱门！')
    radio(178, '第二座移动基地越过东侧防线！')
    for i, x in enumerate((-1330, 1330, -470, 470)):
        key = f'citadel{i}'
        advance = route(key + '_march', x, 1410, 255)
        arrival = 181 if i == 3 else 131 + i * 3
        major(arrival, key, WALKER if i < 2 else BASE, x, 1410)
        at(arrival, f'Fortress({key}, "{advance}", {"true" if i < 2 else "false"}, level);')
        if drone_screen:
            swarm(arrival + 4, f'canopy{i}', UFO, 8, x, 1220, 365)
        swarm(arrival + 13 - i, f'guard{i}', MARS if i % 2 else FROG, 14, x, 1110)
    unit(154, 'birdR', BIRD.lower(), 655, -1090, 625, ally=True, level='1.0f')
    air(158, 'escort', JET, 2 * FLIGHT, 680, -1130, 335)
    for i, x in enumerate(LANES):
        major(164 + i * 3, f'anchor{i}', 'e505_generator', x, 1320,
              cmd=f'.SetEnemyGenerator(0, "{asset((ANT, SPIDER, RED)[i])}", 12, level, 0.55f, 36.0f, true)')
    radio(181, '两翼出现艾尔基努斯！巴尔加部队，进入战场！')
    for j, x in enumerate((-760, 760)):
        major(182 + j * 7, f'giant{j}', 'monster501', x, 1150)
        unit(193 + j * 4, f'barga{j}', 'v515_retrobalam_army_aggressive_ai', x, -780, ally=True,
             level='1.0f', cmd=f'.Vehicle_SetAiAttack(true).SetAiRoute("{route(f"barga_road{j}", x, -780, 930)}")')
    point('giant2', 0, 1470, north=False)
    at(200, 'if (PlayerCount() >= 3) priority += CreateEnemy("giant2", "app:/object/monster501.sgo", level, true);')
    # Keep the 4.1 port IDs separate from EDF6 tadpoles, which use the
    # same native class. Their formations cross the incoming missile lanes.
    radio(56, '低空出现蝌蚪群！两翼发现飞龙，战斗机掩护舰队降落！')
    for wave, (t, kind, count, z, height) in enumerate((
            (57, 'dragonsmall401', 10, 810, 160),
            (89, 'edf41_dragonsmall401', 8, 960, 245),
            (119, 'yerrowsmalldragon', 6, 1080, 190),
            (149, 'edf41_redsmalldragon', 3, 1190, 255),
            (188, 'redsmalldragon', 4, 1300, 170),
            (213, 'edf41_yerrowsmalldragon', 7, 1420, 290))):
        for i, x in enumerate(LANES):
            key = point(f'dragon{wave}_{i}', x + (270 if wave % 2 else -270), z, height + 35*i, False)
            at(t + 2*i, f'if (Survivors(screen{i}).Count() < {25-count}) screen{i} += '
               f'CreateEnemyGroup("{key}", 120.0f, "{asset(kind)}", {count}, level, true);')
    major(115, 'dragonWest', 'dragonbig401', -1180, 1220, 350)
    major(162, 'dragonEast', 'dragonbig401', 1180, 1320, 380)
    radio(172, '格劳克斯正从正面突破！防空部队集中火力！')
    major(174, 'glaukos', 'e604_radon', 0, 1540, 410)

    # Counterattacks are independent of the missile screens. A full screen
    # must not cancel the assault, and the finale only targets objectives.
    radio(58, '三路发现红龙和重装步兵！注意远程炮火！')
    radio(116, '巨兽从两翼切入！装甲部队掩护舰队侧面！')
    radio(146, '后方高空发现第二批巨神船，防空部队回防！')
    for i, x in enumerate(LANES):
        for wave, t in enumerate((60, 124, 175, 218)):
            z = 800 + (t - 60)*3
            for tag, kind, dx, dz, y, delay in (
                    ('redwing', 'edf41_redsmalldragon', 0, 0, 230 + 40*i, 0),
                    ('lancer', LEADERS[FROG], -170, -60, None, 2)):
                key = point(f'{tag}{wave}_{i}', x + dx, z + dz, y, False)
                at(t + i + delay, f'contacts += CreateEnemyGroup("{key}", 90.0f, "{asset(kind)}", 6, level, true);')
        for wave, dx in enumerate((320, -320)):
            unit(120 + wave*40 + i*2, f'flank{wave}_{i}', 'monster501', x + dx, 200 + wave*60,
                 keep='contacts += ')
        unit(150 + i*2, f'rearguard{i}', ARGO, x, -250, 560 + 95*i, keep='contacts += ', north=True)

    radio(212, '后方出现移动基地！突击编队沿中线进场，两翼警戒飞龙！')
    major(219, 'citadel4', BASE, 0, 1570)
    rear = route('citadel4_march', 0, 1570, 815)
    at(219, f'Fortress(citadel4, "{rear}", false, level);')
    # Additional targets have their own budget. Sharing wave_counts would
    # shrink the original pursuit and guards. Skip a full lane, never queue it.
    for i, x in enumerate(LANES):
        lane = f'screen{i}'
        declarations.append(f'ObjectGroup {lane};')
        reserve_checks.append(f'{lane} = Survivors({lane});')
        for w, (t, z) in enumerate(((68, 690), (97, 840), (124, 990), (151, 1060),
                                    (169, 1140), (184, 1190), (198, 1240), (210, 1300),
                                    (220, 1350), (230, 1410), (237, 1490))):
            for j, kind in enumerate((UFO if w % 2 == 0 else BEE, RED)):
                name = f'veil{w}_{i}_{j}'
                point(name, x + (175 if j else -175), z + j * 115, None if j else 185 + 35*i, False)
                size = 12 if t >= 169 else 8
                at(t + i*2 + j*(3 if t>=230 else 5), f'if (Survivors({lane}).Count() < {25-size}) {lane} += '
                   f'CreateEnemyGroup("{name}", 105.0f, "{asset(kind)}", {size}, level, true);')

    # Like the test range, spawn the plugin bodies crewed. Their markers
    # switch teams on the plugin tick. Keep them out of friendly formations.
    for t, kind, n, x, z, lift in (
            (51, 'dragonfly', 4, -740, 850, 90), (79, 'hawkmoth', 4, 840, 970, 65),
            (117, 'butterfly', 2, 0, 1080, 85), (147, 'emperor', 2, -850, 1310, 145),
            (194, 'butterfly', 2, 890, 1400, 95), (211, 'hawkmoth', 4, 0, 1500, 110)):
        air(t, f'{kind}{t}', 'edf6vc_' + kind, n, x, z, floor(x, z) + lift, True)
    for i, x in enumerate(LANES):
        for j in range(12):
            z = 950 + 9*j
            unit(109 + 31*i + .12*j, f'chain{i}_{j}', 'edf6vc_centipede', x+100, z,
                 floor(x+100, z)+4, ally=True, north=False)

    for wave, (t, z, message) in enumerate((
            (84, 980, '舰队着陆！第一攻击队低空突入，火箭炮覆盖三路前沿！'),
            (143, 1250, '要塞前方出现虫群！第二攻击队跟进，炮火向纵深延伸！'),
            (215, 1500, '各机掩护轰炸编队，三路集中火力切断增援！'))):
        radio(t, message)
        air(t+1, f'strike{wave}', 'edf6vc_jet_strike', (4, 6, 8)[wave], 0, -1180, 360 + 40*wave)
        air(t+3, f'support{wave}', 'edf6vc_jet_multirole', 2, (-720, 720, -720)[wave], -1140, 290)
        for i, x in enumerate(LANES):
            target = point(f'bomb{wave}_{i}', x, z)
            # The native count loop yields the event thread. Schedule single
            # shells on the mission clock so it keeps updating the fleet.
            for shot in range(24):
                at(t + 12 + i*3 + shot*.2, f'PointAirStrike("{target}", 210.0f, "{asset("demoindirectfiree50")}", 1.0f, 1, 0.20f);')
    at(255, 'Finale();')
    body, last = [], 0
    for tick, statement in sorted(events, key=lambda e: e[0]):
        if tick > last:
            body.append(f'Run({(tick-last)/100:.2f}f);')
        body.append(statement)
        last = tick
    source = SCRIPT.replace('@vehicles', '\n    '.join(vehicles)).replace('@events', '\n    '.join(body))
    source = source.replace('@declarations', '\n'.join(declarations)).replace('@reserves', '\n    '.join(reserve_checks))
    source = source.replace('@budget', order.SCRIPT)
    extra = sum(order.THREAT[LEADERS[k]] - order.THREAT[k] for k, _ in groups if k in LEADERS) if heavy_squads else 0
    for idx, count in enumerate(order.wave_counts('会战', groups, extra)):
        source = source.replace(f'@group{idx}@', count)
    paths = sorted(set(re.findall(r'"(app:/object/[^"]+\.sgo)"', source, flags=re.I)))
    # MovingFortress lazily loads the child SGOs and their models on
    # first activation. Include those dependencies in the loading screen.
    paths.extend('app:/' + p.lower() for p in OBJECT_FILES if p.endswith('.SGO') and p.lower() != f'object/{HULL}.sgo')
    paths.extend(asset(WALKER + '_' + part) for part in ('cannon', 'gatling', 'bit'))
    paths.extend(asset(gun.lower()) for gun in OUTPOST_GUNS.values())
    loads = '\n    '.join(f'Preload("{sgo}", -1);' for sgo in paths)
    if wide:
        source = '// AF_STEELTIDE_WIDE\n' + source
    ac = source.replace('@preload', loads).replace('@map', PLAIN).encode('utf-8-sig')
    return {ca.SCRIPT: ac, ca.POINTS: field.encode()}


# Use the native event scheduler for the deployment boundary. The existing
# combined-arms plugin only teleports a player once the host commits the roster.
HEADER = '''#include "app:/Mission/AsCommon.h"

'''
FLEET_SCRIPT = '''@budget
@declarations
ObjectGroup ships, priority, contacts, fighters, raiders;
float fireClock = 0.0f;
uint salvoOffset = 0;
bool fleetLost = false;

void Report(const string &in text)
{
    DebugMessage(text, 6.0f);
}

void Patrol(ObjectGroup units, const string &in path)
{
    for (uint i = 0; i < units.Count(); ++i) {
        units[i].SetAiRoute(path).SetAiEncountRouteCancel(false);
    }
    contacts += units;
}

void Advance(Object leader, const string &in path)
{
    if (!leader.IsAlive()) return;
    leader.CancelAiRoute().SetAiRoute(path).SetAiEncountRouteCancel(false);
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
        fort.SetEnemyGenerator(0, "app:/object/e507_goldufo.sgo", 6, level, 0.8f, 38.0f, true);
    } else {
        fort.Action(MOVINGFORTRESS_ACTION_MOVING).Action(MOVINGFORTRESS_ACTION_ACTIVATE_ALL);
        fort.SetEnemyGenerator(MOVINGFORTRESS_GENERATOR, "app:/object/e507_goldufo.sgo", 6, level, 0.7f, 46.0f, true);
        fort.SetEnemyGenerator(MOVINGFORTRESS_CORE, "app:/object/e651_spider01_light.sgo", 8, level, 0.7f, 35.0f, true);
    }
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
    @reserves
    priority = Survivors(priority);
    contacts = Survivors(contacts);
    uint alive = 0;
    for (uint i = 0; i < ships.Count(); ++i) {
        Object hull = ships[i];
        if (!hull.IsAlive()) continue;
        ++alive;
        // The secondary guns only need a side. They pick their own targets.
        for (int j = 0; j < 10; ++j) {
            Object mount = hull.GetPartsObject(4, j);
            if (mount.IsAlive()) mount.SetTeamID(TEAM_ID_FRIEND);
        }
        if (priority.Count() > 0) Battery(hull, 1, 3, priority, i * 3);
        else Battery(hull, 1, 3, contacts, i * 3);
        if (i == 0 && screen0.Count() > 0) Battery(hull, 2, 8, screen0, salvoOffset);
        else if (i == 1 && screen1.Count() > 0) Battery(hull, 2, 8, screen1, salvoOffset);
        else if (i == 2 && screen2.Count() > 0) Battery(hull, 2, 8, screen2, salvoOffset);
        else if (contacts.Count() > 0) Battery(hull, 2, 8, contacts, i * 8);
        else Battery(hull, 2, 8, priority, i * 8);
    }
    salvoOffset += 8;
    if (!fleetLost && ships.Count() > 0 && alive == 0) {
        fleetLost = true;
        Report("舰队失去联系。各部队独立作战，继续摧毁敌方核心！");
    }
}

void Run(float seconds)
{
    while (seconds > 0.001f) {
        float dt = seconds < 0.5f ? seconds : 0.5f;
        Wait(dt);
        seconds -= dt;
        fireClock += dt;
        if (fireClock >= 0.5f) {
            fireClock -= 0.5f;
            UpdateFleet();
        }
    }
}

void Finale()
{
    // Surviving objectives get the barrage. Destruction before the scheduled
    // strike never respawns a target and cannot strand the victory condition.
    for (uint i = 0; i < priority.Count(); ++i) {
        if (priority[i].IsAlive()) AirStrike2(priority[i], 25.0f, "app:/object/demomissile_vsringmissile.sgo", 0.0f);
    }
    Run(5.0f);
    if (priority.Count() > 0) {
        Report("联合舰队发起最终打击，摧毁剩余的敌方核心！");
        for (uint j = 0; j < priority.Count(); ++j) {
            if (priority[j].IsAlive()) AirStrike2(priority[j], 0.0f, "app:/object/demosatellitelaser_vsradon.sgo", 0.0f);
        }
    }
    while (GetTeamObjectCount(TEAM_ID_ENEMY) > 0 || priority.Count() > 0) Run(1.0f);
    Run(4.0f);
    while (GetTeamObjectCount(TEAM_ID_ENEMY) > 0) Run(1.0f);
    if (internal_BeginFinishing()) MissionClear();
}
'''
DEPLOYMENT_SCRIPT = '''
void Counterattack()
{
    float level = 1.0f;
    if (PlayerCount() > 1) level += 0.1f * float(PlayerCount() - 1);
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

SCRIPT = HEADER + FLEET_SCRIPT + DEPLOYMENT_SCRIPT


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
    if missing:
        raise ValueError('Steel Tide missing required units: ' + ', '.join(missing))


def build(game, wide=False):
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

    return compile_battle(floor, wide)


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


# A flak mount left on the movable base fires a burst: rounds, damage each, steps between two. The rest of its cadence is
# fortress_aa's. The 60 single-shot mounts of three stock bases put up as many rounds. Each hits harder, 80
# for 24, because the thinned base also lost targets: the friendly missiles spread over what they see (docs/notes/steel-tide.md).
FLAK_ROUNDS, FLAK_DAMAGE, FLAK_INTERVAL = 6, 80., 6


def outpost(game):
    """The movable base of this mission: the hull and the guns of its thinned batteries.
    Keep all main, medium and core defences. Sample the many repeated small mounts separately by type and bank, and
    give the ones that stay the durability and fire of the ones they stand for.
    Both hulls retain their original hatches, generators and collision.
    """
    import fortress_aa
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
    left = [row for i, row in enumerate(mounts) if row[2] not in (2, 3, 4) or i in keep]
    stock, kept = (collections.Counter(row[4] for row in rows) for rows in (mounts, left))
    private = {asset(old.lower()): asset(new.lower()) for old, new in OUTPOST_GUNS.items()}
    if set(private) != {path for path in stock if stock[path] != kept[path]}:
        raise ValueError('Unexpected E510 small batteries')
    data['parts_setting'] = [[*row[:4], private.get(row[4], row[4])] for row in left]
    data['resource'] = [private.get(path, path) for path in data['resource']]
    data['ai_move_random_route'] = 0
    files = {f'OBJECT/{OUTPOST}.SGO': sgo.write_depth_first(version, data)}
    for old, new in OUTPOST_GUNS.items():
        path = f'OBJECT/{old}.SGO'
        raw, spec = game.read('OBJECT', f'{old}.SGO'), fortress_aa.STOCK.get(path)
        share = stock[asset(old.lower())] / kept[asset(old.lower())]
        flak = spec is fortress_aa.OUTER
        if flak:
            spec = dataclasses.replace(spec, damage=FLAK_DAMAGE, interval=FLAK_INTERVAL)
        gun_version, gun = sgo.read(fortress_aa.tune(raw, spec) if spec else raw)
        fire = gun['battery_config'][1]
        if flak:
            fire[1] = FLAK_ROUNDS
        else:
            fire[3] = _number(fire[3]) * share
        gun['game_object_durability'] = _number(gun['game_object_durability']) * share
        files[f'OBJECT/{new}.SGO'] = sgo.write_depth_first(gun_version, gun)
    return files


def _number(value):
    return float(getattr(value, 'value', value))


def isolate_ground(scene, read_map, wide=False):
    """Provide private near meshes and height fields along the playable corridor.
    Other tiles keep TerrainShare's single read-only mesh and collision.
    """
    import bigmap
    import map_clone
    import map_underlay
    from land_battleship_mission import dig_tiles

    mac_key, mad_key = f'MAP/{PLAIN}.MAC', f'MAP/{PLAIN}.MAD'
    mac = bigmap.Marc.parse(scene[mac_key])
    table = bigmap.MapB(mac.get('map.mapb'))
    changed, counts = {}, {}
    for stem, z in dig_tiles(wide):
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
    # The wide map's 20 km surround is one coarse mesh with its own collision, not ground to dig: a height field and
    # 25 m cells over all of it would be a hundred times the battle's.
    lookup.blocks = [block for block in lookup.blocks if block != steel_airfield.OUTER]
    scene[mad_key] = map_underlay.underlay(mad, lookup)


def mission_units(game):
    """The object and weapon variants only this mission uses."""
    return {**airfield_jets(game), **arsenal(game), **outpost(game)}


def private_map(game, source: Path, wide=False):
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
    field = steel_airfield.overlay(scene, maps, PLAIN, wide)

    def read_map(leaf):
        if f'MAP/{leaf}' in scene:
            return scene[f'MAP/{leaf}']
        local = source / leaf
        return local.read_bytes() if local.is_file() else maps.read_stock(leaf)

    isolate_ground(scene, read_map, wide)
    # After the copies: the field's tile must not share its plants with the open grassland's.
    cleared = steel_airfield.clear_plants(scene, PLAIN, field)
    print(f'{PLAIN}: plants under the airfield removed: {sum(cleared.values())}')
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
    within = (abs(soup[:, :, 0]) < 2570) & (soup[:, :, 2] > -3880) & (soup[:, :, 2] < 2570)
    if wide:
        # The aviation apron and outer mesh do not belong to the ground AI's one-section navmesh.
        within = (abs(soup[:, :, 0]) <= 1751) & (abs(soup[:, :, 2]) <= 1751)
    verts = soup[within.all(axis=1)].reshape(-1, 3).copy()
    tris = np.arange(len(verts), dtype=np.int32).reshape(-1, 3)
    for suffix, large in import_navmesh.AGENT_MESHES:
        # Keep the single tile below Recast's 24-bit compact span index.
        cfg = import_navmesh.BakeConfig(large=large, cell_size=1.9 if large else 1.7,
                                       tile_size_m=6500, edge_max_len=45, max_threads=1)
        nav = import_navmesh.bake_triangles(verts, tris, large=large, config=cfg)
        if len(nav.sections) != 1 or not nav.total_faces:
            raise ValueError(f'Invalid {suffix} for Steel Tide')
        data = import_navmesh.hkt(maps.read_stock(f'{name}.{suffix}.HKT'), nav)
        meta = nvmd.one_section()
        nvmd.verify_pair(data, meta)
        scene[f'MAP/{PLAIN}.{suffix}.HKT'] = data
        scene[f'MAP/{PLAIN}.{suffix}.NVMD'] = meta
    scene.update(mission_units(game))
    return scene
