"""Enemy attacks for the balance simulator (tools/sim_export.py), from the game's SGOs and the classes' code.

Every number here is either read from the object's SGO (and the weapon / bomb SGOs it names) or a formula of the class
found in EDF.dll, with its source (SGO path or RVA) and confidence in the notes: H = the constant read in the assembly
(or the SGO field whose use is H), M = inferred, L = guessed. An attack we could not decode keeps a stand-in and the
type is marked `placeholder` (the simulator counts and warns about those): its damage is not from the game. A type
whose damage is decoded but some timing (interval, range) is estimated is `estimated` (in the report, not a placeholder).

Level: s = the object's +0x49C / 10 (SetLevel 0x54E740; L = 10 s). The game's enemy damage goes through 0xD7700, which
is the identity: difficulty does not multiply it; it scales only through the level (the difficulty's level range).
The simulator's curves are `k0 + k1·s + k2·s² + k3/s` clamped to [min, max] (sim/src/scenario.rs Curve).
Times: frames at 60 fps. Speeds: m/frame in the game, m/s here.
"""

from __future__ import annotations

FPS = 60.0


def lin(base: float, a: float, cap: float | None = None) -> dict:
    """base · min(1 + a(s − 1), cap): the humanoid weapons' level curve (0x49FCC0)."""
    c = {'k': [round(base * (1 - a), 6), round(base * a, 6)]}
    if cap is not None:
        c['max'] = round(base * cap, 6)
    return c


def lerp_s(x0: float, x1: float, span: float = 29.0) -> dict:
    """lerp(x0, x1, (s − 1)/span) · s, not saturated (the Berserkers' `_damage` blob)."""
    d = (x1 - x0) / span
    return {'k': [0.0, round(x0 - d, 6), round(d, 6)]}


def lerp_frames(f0: float, f1: float, span: float = 29.0) -> dict:
    """lerp(f0, f1, sat((s − 1)/span)) frames, as seconds."""
    d = (f1 - f0) / span
    c = {'k': [round((f0 - d) / FPS, 6), round(d / FPS, 6)]}
    lo, hi = sorted((f0 / FPS, f1 / FPS))
    c['min'], c['max'] = round(lo, 6), round(hi, 6)
    return c


def weapon(name: str, damage: float, interval_f: float, rng: float, *, by_level: dict | None = None, pellets: int = 1,
           magazine: int = 1, reload_f: float = 0.0, speed_mf: float | None = None, spread_deg: float = 2.0,
           blast: float = 0.0) -> dict:
    w = {'name': name, 'damage': round(damage, 4), 'pellets': max(int(pellets), 1), 'magazine': max(int(magazine), 1),
         'interval': round(max(interval_f, 1.0) / FPS, 4), 'reload': round(max(reload_f, 0.0) / FPS, 3),
         'range': round(max(rng, 2.0), 1), 'spread_deg': round(min(max(spread_deg, 0.0), 45.0), 3)}
    if speed_mf:
        w['speed'] = round(speed_mf * FPS, 1)
    if blast > 0:
        w['blast_radius'] = round(blast, 2)
        w['friendly_fire'] = True
    if by_level:
        w['by_level'] = by_level
    return w


def curve_at(c, s: float = 1.0) -> float:
    """A humanoid SGO curve [a, b] / [a] / [] at level s: min((s − 1)a + 1, b) (0x49FCC0, H)."""
    if not isinstance(c, list) or not c:
        return 1.0
    f = (s - 1.0) * float(c[0]) + 1.0
    return min(f, float(c[1])) if len(c) > 1 else f


def humanoid_weapon(load, path: str, notes: list[str]) -> dict | None:
    """A HumanoidWeapon_Basic / _Heavy object SGO: bullet_setting / fire_setting (docs/re/gravity-re.md 7.2.2, H)."""
    name = path.rsplit('/', 1)[-1].split('.')[0]
    d = load(name)
    if d is None or 'bullet_setting' not in d:
        notes.append(f'{name}: 武器对象 SGO 没有 / 没有 bullet_setting')
        return None
    b, f = d['bullet_setting'], d.get('fire_setting') or [1, [], 1, [], 1, [], 0.01, [], 60, []]
    dmg, dc = float(b[1]), b[2]
    a, cap = (float(dc[0]), float(dc[1]) if len(dc) > 1 else None) if isinstance(dc, list) and dc else (0.0, None)
    blast = float(b[4]) * curve_at(b[5])
    speed = float(b[10]) * curve_at(b[11])
    life = float(b[16]) * curve_at(b[17])
    pellets, burst, interval, spread, cool = float(f[0]), float(f[2]), float(f[4]), float(f[6]), float(f[8])
    cool /= curve_at(f[9])
    notes.append(f'{name}: 伤害 bullet_setting[1]×曲线[2]（H）；弹速 [10]×[11]、寿命 [16]、爆炸 [4]×[5]、fire_setting 弹丸 [0] / 连射 [2] / '
                 f'间隔 [4] / 散布 [6] / 冷却 [8]÷曲线[9] 都按 s=1 取（下标 H，冷却除以曲线是 M）；联机伤害系数不乘（离线）')
    return weapon(name, dmg, interval, speed * life, by_level={'damage': lin(dmg, a, cap)}, pellets=int(pellets),
                  magazine=int(burst), reload_f=cool, speed_mf=speed, spread_deg=spread * 57.29578, blast=blast)


def placeholder_weapon() -> dict:
    return {'name': 'placeholder', 'damage': 8.0, 'magazine': 20, 'interval': 0.3, 'reload': 3.0, 'range': 120.0,
            'speed': 200.0, 'spread_deg': 2.0}


# Classes that do not attack (they lay eggs, spawn, carry or are scenery): only targets. M: no bullet / weapon key in
# their SGOs; the class code was not read.
PASSIVE = {'GiantAntEgg', 'UfoCarrier508', 'GeneratorPoll', 'AntHill', 'EDF6_TimeShip', 'EDF6_TimeShip_Capsule',
           'DeiroiFallEffect', 'SpiderNet', 'ShootingTarget', 'Transporter_Formation', 'Transporter_Container',
           'Transporter508', 'DropBoat512', 'BigNest'}


def attack(load, name: str, cls: str, d: dict) -> dict:
    """{'weapons': [...], 'melee': {...} | None, 'placeholder': bool, 'passive': bool, 'notes': [...]}"""
    n = name.lower()
    notes: list[str] = []
    out = {'weapons': [], 'melee': None, 'placeholder': False, 'estimated': False, 'passive': False, 'notes': notes}
    if cls in PASSIVE:
        out['passive'] = True
        notes.append(f'{cls}: 不攻击（SGO 里没有弹 / 武器键，M），只当靶子')
        return out

    if cls == 'GiantAnt':
        scale = float(d.get('ant_ex_DamageScale', 1.0))
        kind = int((d.get('ant_AiSetting') or [0])[0])
        bullet_type = int(d.get('ant_BulletType', 0))
        queen = int(d.get('insectbase_Type', 0)) == 1
        dmg = {'k': [0.0, 5.0 * scale], 'min': 1.0 * scale}
        interval = {'k': [0.75, 0.0, 0.0, 1.5]}  # mean of U[0, 180·(10/L + 0.5)) frames
        if kind == 0 and bullet_type == 0:
            out['weapons'].append(weapon('acid', 5.0 * scale, 135.0, 0.425 * 180, pellets=3, speed_mf=0.425,
                                         spread_deg=8.0, by_level={'damage': dmg, 'pellets': {'k': [1.0, 2.0], 'max': 16.0},
                                                                   'interval': interval}))
            notes.append('酸液：伤害 max(0.5L,1)×ant_ex_DamageScale（0x40D18D / 0x40D47D，H）；每次 min(int(L/5+1),16) 团（0x40CFF0，H）；'
                         '弹速 L/400+0.4 m/帧按 s=1、寿命 180 帧（0x40D05E / 0x40D1B9，H）；间隔 = 重装计时 U[0,180(10/L+0.5)) 的均值'
                         '（0x40A220，H 公式 / M 取均值）；散布 8° 是猜的（L）')
        else:
            out['melee'] = {'damage': 5.0 * scale, 'interval': 2.25, 'reach': 3.0, 'by_level': {'damage': dmg, 'interval': interval}}
            notes.append('咬：伤害 0.5L×ant_ex_DamageScale（0x40D57B，H 数值 / M 对应关系）；ant_AiSetting[0]=1 走咬（M）；间隔借用酸液的重装计时（M）')
        if queen or bullet_type != 0:
            out['placeholder'] = True
            notes.append('女王（insectbase_Type 1 / ant_BulletType≠0）的攻击没单独查，用普通蚁公式（占位）')
        return out

    if cls == 'GiantSpider':
        ammo = d.get('spd_Ammo') or [1.0, 1.0, 1.0]
        ai = d.get('spd_AiSetting') or [300, 300, 20, 110]
        most = float(d.get('spd_MaxStringCount', 16))
        spd = (1 / 40 + 0.8) * float(ammo[1])
        out['weapons'].append(weapon('string', 3.75 * float(ammo[2]), float(ai[0]) + float(ai[1]) / 2, float(ai[3]), pellets=3,
                                     speed_mf=spd, spread_deg=6.0,
                                     by_level={'damage': {'k': [0.0, 3.75 * float(ammo[2])], 'min': 1.0},
                                               'pellets': {'k': [1.0, 2.0], 'max': min(16.0, most)}}))
        notes.append('吐丝：伤害 3.75s（0x43B3F5，H）× spd_Ammo[2]（M）；每轮 min(int(2s+1),16,spd_MaxStringCount) 根（0x43B2DD，H）；'
                     '弹速 s/40+0.8 × spd_Ammo[1] 按 s=1（H / M）；间隔 spd_AiSetting[0]+U[0,[1]) 取均值（0x435409，M）；'
                     '射程取开火距离上限 spd_AiSetting[3]（0x4353E7，M）；散布 6° 猜的（L）')
        if int(d.get('insectbase_Type', 0)) == 1:
            out['placeholder'] = True
            notes.append('女王的攻击没单独查，用普通蛛公式 × spd_Ammo（占位）')
        return out

    if cls == 'GiantBee':
        out['weapons'].append(weapon('needle', 6.667, 135.0, 100.0, pellets=3, speed_mf=1.575, spread_deg=4.0,
                                     by_level={'damage': {'k': [2.8, 3.8667], 'min': 1.0}, 'pellets': {'k': [1.0, 2.0], 'max': 16.0}}))
        notes.append('针：伤害 6.667+0.58(L/1.5−6.667)（0x422985，H）；每次 min(int(L/5+1),16) 根（0x422947，H）；针速 (L/400+0.5)·3 按 s=1（H）；'
                     '间隔：悬停计时 50% 0 / 50% U[0,300) 帧（M）+ 发射动画时长（没查）→ 135 帧是估的（占位）；射程 100 是 bee_AiSetting 的悬停距离（L）')
        out['estimated'] = True
        return out

    if cls == 'EDF6_Berserker_TypeA':
        ace = 'ace' in n
        if ace:
            dmg, mean0, mean1, speed, burst = lerp_s(20, 30), (150 + 420) / 2, (60 + 90) / 2, 1.6, 2.0
        else:
            dmg, mean0, mean1, speed, burst = lerp_s(10, 15), (300 + 900) / 2, (60 + 90) / 2, 1.5 * 0.7, 1.5
        dmg = {'k': [v * burst for v in dmg['k']]}
        out['weapons'].append(weapon('rocket_punch', dmg['k'][1] + dmg['k'][2], mean0, 180.0, speed_mf=speed, spread_deg=2.0,
                                     by_level={'damage': dmg, 'interval': lerp_frames(mean0, mean1)}))
        notes.append('火箭拳：伤害 BerserkerSettings/_damage = lerp(10,15,(s−1)/29)·s（ace 20→30），连发 1..lerp(2,3) 按均值折进伤害；'
                     '间隔 AiSettings/attack/interval min..max 的均值 lerp(600→75 帧)（公式 H / 单位 M）；射程 attack/range 180（s=1，H）；弹速 M')
        return out

    if cls == 'EDF6_Berserker_TypeGrapple':
        out['weapons'].append(weapon('grapple', 12.0, 600.0, 200.0, speed_mf=0.7, by_level={
            'damage': {'k': [v * 1.5 for v in lerp_s(8, 12)['k']]}, 'interval': lerp_frames(600, 75)}))
        notes.append('抓钩拳：伤害 lerp(8,12,(s−1)/29)·s × 平均连发 1.5；间隔同 TypeA；射程 lerp(200,300) 取 s=1；拉人效果不模拟（H 公式 / M 单位）')
        return out

    if cls == 'EDF6_Berserker_TypeBommer':
        middle = 'middle' in n
        k = 60.0 if middle else 20.0
        out['melee'] = {'damage': k, 'interval': 4.0, 'reach': 20.0 if middle else 10.0,
                        'by_level': {'damage': {'k': [0.0, k]}}}
        out['estimated'] = True
        notes.append(f'背弹：BombSettings/damage = {k:g}·s，点燃半径 3..10（middle 9..20），爆径 lerp(15,30)（H）；'
                     '模拟器没有自爆：按「近战 reach = 点燃半径、4 s 一次」近似（估计）')
        return out

    if cls == 'EDF6_Berserker_Middle':
        if n.endswith('_mg'):
            out['weapons'].append(weapon('mg', 3.0, 1.0, 360.0, magazine=300, reload_f=630.0, speed_mf=2.0,
                                         by_level={'damage': {'k': [0.0, 3.0]}}))
            notes.append('机枪：3·s/发、射程 360、每帧 1 发 300 发、间隔 lerp(300..900) 均值 600 + 蓄力 30 帧、弹速 2 m/帧（gun_battery_settings，H）')
            return out
        out['weapons'].append(placeholder_weapon())
        out['placeholder'] = True
        notes.append('中型（非 mg）的武器没解（占位）')
        return out

    if cls == 'EDF6_ShellFish':
        out['weapons'].append(weapon('needles', 2.8, 2.0, 60.0, magazine=30, reload_f=112.5 + 180.0, speed_mf=1.25, spread_deg=3.0,
                                     by_level={'damage': {'k': [0.0, 2.8]}}))
        notes.append('贝：2.8·s/发、30 发每 2 帧、射程 lerp(60,90) 取 s=1、间隔均值 112.5 帧 + 蓄力 lerp(180,60) 取 180、弹速 1.25 m/帧（ShellFishSettings，H/M）；穿透不模拟')
        return out

    if cls == 'EDF6_SquidSmall':
        out['weapons'].append(weapon('shot', 17.5, 240.0, 80.0, pellets=2, speed_mf=0.9,
                                     by_level={'damage': {'k': [15.0, 2.5]}, 'pellets': {'k': [2.0, 0.5], 'max': 6.0}}))
        notes.append('乌贼：伤害 15+2.5s、连发 min(2+0.5s,6) 按同时发近似、间隔 60..600 帧（pow 2）均值 240、射程 80、弹速 min(0.5+0.4s,12) 按 s=1'
                     '（EDF6_SquidSmallSettings/attack，H）')
        return out

    if cls == 'Humanoid_Basic' and d.get('weapon'):
        paths = d['weapon'] if isinstance(d['weapon'], list) else [d['weapon']]
        for p in paths:
            if isinstance(p, str):
                w = humanoid_weapon(load, p, notes)
                if w:
                    out['weapons'].append(w)
        if not out['weapons']:
            out['weapons'].append(placeholder_weapon())
            out['placeholder'] = True
        return out

    if cls == 'EDF6_Martian':
        out['weapons'].append(weapon('e601_rifle', 0.44, 1.0, 1.65 * 240, magazine=60, reload_f=120.0, speed_mf=1.65,
                                     by_level={'damage': {'k': [0.0, 0.44]}}))
        notes.append('火星人步枪（e601_rifle）：0.44·s/发、60 连、冷却 120 帧、弹速 1.65 m/帧、寿命 240（H）')
        if not n.startswith('e601_martian_gs'):
            out['placeholder'] = True
            notes.append(f'{name}: 只查了 gs 的武器，其它装备组合按 gs 算（占位）')
        return out

    if cls == 'UfoSmall507':
        if 'ace' in n:
            out['weapons'].append(weapon('laser', (6 + 4) / 21, 1.0, 450.0, magazine=30, reload_f=120.0, speed_mf=30.0,
                                         by_level={'damage': {'k': [4 / 21, 6 / 21]}}))
            notes.append('金 UFO ace 激光：(6s+4)/21 × 30 帧、等 100–140 帧、弹速 30、寿命 15（0x52AE10 / bullet_info，M）')
        else:
            out['weapons'].append(weapon('beam', 1.7, 5.0, 195.0, pellets=5, magazine=5, reload_f=255.0, speed_mf=0.65, spread_deg=1.7,
                                         by_level={'damage': {'k': [1.0, 0.7]}}))
            notes.append('金 UFO 光束：1+0.7s、5 轮 × 5 发、轮间 5 帧、开火前 150–210 帧 + 收招 60–89 帧、弹速 0.015L+0.5、寿命 300（M）')
        return out

    if cls == 'EDF6_SpinnerUfo':
        ace = 'ace' in n
        dmg = {'k': [0.0, 3.0 + 2 / 29, -2 / 29]} if not ace else {'k': [0.0, 1.0 + 0.8 / 29, -0.8 / 29]}
        out['weapons'].append(weapon('spin_beam', 3.0 if not ace else 1.0, 1.0, 300.0, magazine=100 if not ace else 50,
                                     reload_f=60.0 if not ace else 180.0, speed_mf=100.0, by_level={'damage': dmg}))
        out['estimated'] = True
        notes.append('旋转 UFO：伤害 (3−2t)·s（ace (1−0.8t)·s）、t=sat((s−1)/29)、一次 100−70t 发每帧 1 发、蓄力 60 帧（公式 M）；'
                     '两轮之间的等待没查到，射程 300 是猜的（估计）')
        return out

    if cls == 'DragonSmall':
        yellow = n.startswith('yerrow')
        k = 10 / 3 if yellow else 2.5
        out['weapons'].append(weapon('fire', k, 16.0, 100.0, pellets=2, magazine=4, reload_f=300.0,
                                     speed_mf=0.9 if yellow else 0.65, spread_deg=4.0,
                                     by_level={'damage': {'k': [0.0, k], 'min': 0.75}, 'pellets': {'k': [1.0, 1.0], 'max': 8.0}}))
        out['estimated'] = True
        notes.append('小龙：伤害 0.75·max(L/3,1)（黄龙 1.0·…）、每波 min(int(s+1),8) 发、4 波隔 16 帧、弹速 0.6+L/200 按 s=1（0x339180 / 0x330FD0，H/M）；'
                     '触发距离 20..100（M）；两次接近之间的间隔没查到，按 5 s（估计）')
        return out

    if cls == 'EDF6_TimeShip_Anchor':
        out['weapons'].append(weapon('anchor_cannon', 1.0, 5.0, 300.0, magazine=60, reload_f=300.0, speed_mf=1.5,
                                     by_level={'damage': {'k': [0.0, 1.0]}}))
        notes.append('锚炮：1·s/发、蓄力 300 帧、60 发隔 5 帧、弹速 1.5、寿命 500（SGO，M）；射程取 300')
        return out

    if cls == 'EDF6_Merman':
        out['weapons'].append(weapon('acid', 1.0, 1.0, 120.0, magazine=30, reload_f=300.0, speed_mf=1.2,
                                     by_level={'damage': {'k': [0.0, 1.0]}}))
        out['estimated'] = True
        notes.append('人鱼酸弹：1·s、30 发隔 1 帧、弹速 1.2（SGO，M）；两轮之间的冷却没查到按 300 帧（估计）')
        return out

    # Not decoded (UFO 515, Venus, Dango, Deiroi, monsters, motherships, fortresses...): a stand-in.
    if cls in ('GiantDango',):
        out['melee'] = {'damage': 15.0, 'interval': 51 / FPS, 'reach': 4.0, 'by_level': {'damage': {'k': [0.0, 15.0]}}}
        notes.append('团子：旧格式 SGO 没核对，伤害 15·s、间隔 attack_time 51 帧是猜的（L，占位）')
    else:
        out['weapons'].append(placeholder_weapon())
        notes.append(f'{cls}: 攻击没解出来（占位）')
    out['placeholder'] = True
    return out
