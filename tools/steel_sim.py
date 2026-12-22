"""Steel Tide runtime data used by the live overlay and the offline battle."""
import math
from pathlib import Path
import random
import struct
import subprocess

import allforces_launch
import dsgo
import land_battleship as ship
import land_battleship_mission as mission
import landship_layout
import make_jets as jets
import sgo
import steel_tide as st
import vcobjects as vc


def launchers(mods):
    """The eight deck controllers with this build's cadence. Each dispatch leaves from the next of the 247 cells."""
    out = {}
    for i in range(len(ship.CONTROLLERS)):
        path = f'OBJECT/EDF6VC_LAND_BATTLESHIP_VLS_{i+1}.SGO'
        version, d = sgo.read((mods / path).read_bytes())
        if d.get('edf6vc_deck_dispatch') != 1 or d[d['battery_config'][1][0]][0] != 'EntityMissileBody':
            raise ValueError(f'{path}: not a deck controller, rebuild the land battleship from source')
        d['attack'], d['battery_config'][3] = ship.deck_cadence(i)
        out[path] = sgo.write_depth_first(version, dict(sorted(d.items())))
    return out


def battery(d, name, friendly):
    cfg = d['battery_config']
    gun = cfg[1]
    raw = d[gun[0]][1][1]
    fields = dict(zip(raw[::2], raw[1::2]))
    speed = float(fields.get(0, 10))
    reach = speed * fields.get(1, 180)
    lo, hi = d.get('attack_target_range', (0, reach))
    count = max(1, int(gun[1]))
    cooldown = (sum(d['attack'][0][:2])/2 + cfg[3])/60
    w = dict(name=gun[0], damage=gun[3], interval=max(1, gun[6])/60,
             magazine=count, reload=cooldown, range=max(lo+1, min(hi, reach)),
             min_range=lo, speed=max(1, speed*60), blast_radius=max(0, fields.get(2, 0)),
             spread_deg=math.degrees(gun[8]) if len(gun)>8 else 1.0,
             targets='air' if name.endswith('_aa') else 'any')
    if d.get('edf6vc_deck_dispatch') == 1:
        # Each of the ship's cells takes 180..188 s to reload (native/landship_deck.h): this controller's share of them.
        cells = len(ship.LAUNCHERS) // len(ship.CONTROLLERS)
        w.update(magazine=cells, interval=cooldown, reload=max(cooldown, 184 - (cells - 1)*cooldown))
    if '_vls_' in name:
        w.update(range=hi, speed=vc.SALVO_CHILD_SPEED*60, spread_deg=0,
                 salvo=dict(children=1, delay=vc.SALVO_DROP[0]/60, burst=count, gap=0))
    return dict(hp=d['game_object_durability'], speed=0, radius=3, sight=w['range'],
                scaling='mission_ally' if friendly else 'enemy', weapons=[w])


def radon(types):
    key = 'e604_radon'
    if key not in types.types:
        return
    root = dsgo.parse(types.game.read('OBJECT', 'E604_RADON.SGO')).root
    data = types._load('OBJECT', key)
    weapons = []
    for field in ('fire_ball_gun_battery', 'flame_gun_battery'):
        cfg = data[field]
        b, fire = cfg['bullet'], cfg['fire']
        blob = root.get(field).get('bullet').get('damage').data
        if len(blob) != 28 or struct.unpack_from('<I', blob)[0] != 1:
            raise ValueError('Unknown Radon damage expression')
        weapons.append(dict(name=field, damage=struct.unpack_from('<d', blob, 4)[0],
                            range=b['speed']*b['alive_time'], speed=b['speed']*60,
                            blast_radius=b.get('explosion_radius', 0), magazine=int(fire['count']),
                            interval=fire['interval']/60, reload=cfg['charge']['time']/60,
                            spread_deg=math.degrees(fire['accuracy'])))
    types.types[key].update(weapons=weapons, placeholder=False, radius=25, sight=1500)
    types.uncertain[key] = ['格劳克斯按第一形态火球和吐息模拟，未还原形态变化和俯冲']


def equipment(types, read):
    def gun(name, damage, reach, speed, interval, magazine, reload, blast=0):
        return dict(name=name, damage=damage, range=reach, speed=speed, interval=interval,
                    magazine=magazine, reload=reload, blast_radius=blast)

    units = types.types
    # jet_bay.cpp GunShot: the gunship's side batteries replace the generic
    # strike loadout. Use separate cooldowns for each weapon.
    units['edf6vc_jet_gunship']['weapons'] = [
        gun('25mm', 12, jets.GATLING_REACH, jets.GATLING_SPEED*60, .1, 10000, 0, jets.GATLING_RADIUS),
        gun('40mm', 60, jets.CANNON_REACH, jets.CANNON_SPEED*60, .5, 2000, 0, jets.CANNON_RADIUS),
        gun('105mm', 300, 1800, 600, 2.5, 400, 0, 10)]
    types.uncertain['edf6vc_jet_gunship'] = ['侧炮按 jet_bay.cpp，105 mm 弹速和散布为估算']
    medic = units['edf6vc_heli_medic']
    stock = types._load('WEAPON', jets.MEDIC_GUN_STOCK[:-4])
    medic.update(speed=45, medic=dict(heal=jets.MEDIC_GUN_HEAL, ammo=int(jets.MEDIC_GUN_AMMO)*2,
                  interval=stock['FireInterval']/120, radius=jets.MEDIC_GUN_BLAST,
                  range=stock['AmmoSpeed']*stock['AmmoAlive']))
    types.uncertain['edf6vc_heli_medic'] = ['双门炮交替治疗范围内受伤友军，不模拟登机']
    # The generic mission exporter cannot associate the ported bodies with
    # their native weapons. Use the mission's actual attack definitions.
    units[st.ARGO].update(flying=True, sight=1800, weapons=[
        gun('small', .5, 360, 120, 5/60, 60, 3), gun('middle', 30, 1200, 120, .5, 10, 5, 10),
        gun('buster', 40, 1800, 600, 31/60, 19, 5, 40)])
    heavy = read('e602_berserker_large')
    b = heavy['gun_battery_bullet_settings']
    f = heavy['gun_battery_fire_settings']
    for key in ('hector301cc', 'e602_berserker_large'):
        units[key]['weapons'] = [gun('pulse', 2, b['speed']*b['alive_time'], b['speed']*60,
                                    f['interval']/60, int(f['count']), heavy['gun_battery_charge']['time']/60,
                                    b['explosion_radius'] if isinstance(b['explosion_radius'], (int, float)) else 6)]
    plasma = read('deiroi401')['deiroi_battery_config'][0]
    units['deiroi401']['weapons'] = [gun('plasma', plasma[1][3], 900, 30, 1, 1, plasma[3]/60, 12)]
    if 'e601_martian_ggss' in units:
        units['e601_martian_ggss']['weapons'] = units[st.MARS]['weapons'] * 2
    units['e513_shieldbearer'].update(weapons=[], passive=True)
    for key, damage, interval in (
            ('monster501', read('monster501')['attack_setting'][0][2], 2),
            ('v515_retrobalam_army_aggressive_ai', read('v515_retrobalam_army_aggressive_ai')['attack_list'][0][5][0], 85/60)):
        units[key].update(weapons=[], melee=dict(damage=damage, interval=interval, reach=70), speed=16)
    for key in (st.ARGO, 'hector301cc', 'e602_berserker_large', 'deiroi401', 'e601_martian_ggss',
                'monster501', 'v515_retrobalam_army_aggressive_ai', 'e513_shieldbearer'):
        if key in units:
            units[key].pop('placeholder', None)
            types.uncertain[key] = ['估算攻击循环。巨神船按炮组，赫克托按重型脉冲炮，巨兽按近战，盾兵只计本体']


def expand(types, placements, points, notes, src, lines, routes, commands, fleet=None):
    """`fleet`: a land battleship bundle that is not installed. The ship and its guns are read from it."""
    game = types.game
    mods = Path(allforces_launch.plugins_dir(game.root)).parent
    fleet = Path(fleet) if fleet else mods
    mission.require_current(fleet)   # an old pack has no secondary guns
    overlay = {**launchers(fleet), **st.mission_units(game)}   # this source tree, not the installed pack
    cache = {}

    def read(name):
        path = 'OBJECT/' + name.upper() + '.SGO'
        if name not in cache:
            cache[name] = (sgo.load(data=overlay[path]) if path in overlay else
                           sgo.load(data=(fleet/path).read_bytes()) if (fleet/path).is_file() else
                           sgo.load(data=(mods/path).read_bytes()) if (mods/path).is_file() else
                           types._load('OBJECT', name))
        return cache[name]

    radon(types)
    equipment(types, read)
    for p in list(placements):
        name, key = p['name'], p['unit']
        if name.endswith('_gen'):
            p['parent'] = name[:-4]
            p['repeat']['times'] = int(900/p['repeat']['interval'])
        if key not in (st.HULL, st.WALKER, st.BASE):
            continue
        friendly = key == st.HULL
        base = types.types[key]
        base.update(weapons=[], passive=True, placeholder=False, radius=24 if friendly else 38)
        base.pop('melee', None)
        types.uncertain[key] = ['炮位独立结算，炮位随母舰移动。舰体半径为估值']
        x, z = points[p['at']]
        t = p['trigger']['time']
        if friendly:
            # The hull is airborne until Launch(), with its guns inactive.
            t = next(c['time'] for c in commands if c['squad'] == name)
        else:
            route = name + '_march_0'
            routes[route] = lines[route]
            commands.append(dict(time=t, squad=name, set_base=dict(kind='advance', route=route, radius=60)))
            for kind, count, gap in ([(st.UFO, 6, 38)] if key == st.WALKER else
                                     [(st.UFO, 6, 46), (st.SPIDER, 8, 35)]):
                group = name + '_' + kind
                placements.append(dict(name=group, unit=types.get(kind, 'enemy'), side='enemy',
                                       parent=name, at=p['at'], spread=40, count=count, groups=[group],
                                       trigger=dict(time=t+1, group_below=dict(group=group, count=1), skip_if_full=True),
                                       repeat=dict(interval=gap, times=int(900/gap))))
        parts = read(key)['parts_setting']
        guns = landship_layout.header_guns()
        for j, part in enumerate(parts):
            gun = part[-1].split('/')[-1].split('.')[0].lower()
            if gun not in types.types:
                types.types[gun] = battery(read(gun), gun, friendly)
                types.uncertain[gun] = ['炮位耐久和武器取自 SGO，攻击间隔按等待区间平均值加蓄力估算']
            if friendly:
                family, number = gun.removeprefix('edf6vc_land_battleship_').rsplit('_', 1)
                dx, _, dz = ship.CONTROLLERS[int(number)-1] if family == 'vls' else guns[f'{family}_{number}'.upper()]
            else:
                angle = j * 2.399963
                radius = 65 if key == st.WALKER else 90 + (j % 4)*18
                dx, dz = radius*math.cos(angle), radius*math.sin(angle)
            label = f'{name}_mount{j}'
            points[label] = [x+dx, z+dz]
            mount = dict(name=label, at=label, unit=gun, side=p['side'], parent=name, mounted=True,
                         spread=0, squad=name, trigger=dict(time=t))
            if friendly:
                mount['level'] = 1.0
                if family == 'vls':
                    mount['prefer_group'] = 'screen' + name[-1]
            placements.append(mount)
    notes.append('要塞炮位按实际数量和耐久独立射击、损毁，敌方挂点按环形估算。生成器随母体停止。')
    return fire_plan(types, points, placements, src)


def fire_plan(types, points, placements, src):
    exe = Path(__file__).resolve().parents[1] / 'build/steel_fire_plan.exe'
    rows = subprocess.check_output([exe], text=True).splitlines()
    strikes = []

    def add(source, time, point, radius, damage, target=None):
        types.types.setdefault(source, dict(hp=1, speed=0, passive=True, scaling='mission_ally'))
        strikes.append(dict(source=source, time=round(time, 4), point=point, blast=radius,
                            damage=damage, target=target))

    for row in rows:
        kind, time, x, z, blast, damage = row.split()
        add(kind, float(time), [float(x), float(z)], float(blast), float(damage))
    rng = random.Random(42)
    t = 0.
    for statement in src.split('void Counterattack()')[1].split('void Main()')[0].split(';'):
        line = statement.strip()
        if line.startswith('Run('):
            t += float(line[4:-2])
        if line.startswith('PointAirStrike('):
            name, area, path, scale, count, gap = line[15:-1].replace('"', '').split(', ')
            key = path.split('/')[-1].split('.')[0]
            d = types._load('OBJECT', key)
            params = d['indirect_fire_param']
            x, z = points[name]
            for j in range(int(count)):
                r, a = float(area[:-1])*math.sqrt(rng.random()), rng.random()*math.tau
                arrival = t + j*float(gap[:-1]) + params[0][0] + params[1][0]/(params[5]*60)
                add(key, arrival, [x+r*math.cos(a), z+r*math.sin(a)], params[7],
                    d['indirect_fire_damage']*float(scale[:-1]))
        if line == 'Finale()':
            for delay, key in ((0, 'demomissile_vsringmissile'), (5, 'demosatellitelaser_vsradon')):
                d = types._load('OBJECT', key)
                params = d['indirect_fire_param']
                for p in placements:
                    if 'priority' in p.get('groups', []):
                        for j in range(int(params[2])):
                            add(key, t+delay+params[0][0]+j*params[3]/60, points[p['at']],
                                params[7], d['indirect_fire_damage'], p['name'])
    return sorted(strikes, key=lambda s: s['time'])
