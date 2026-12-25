"""Export balance-simulator scenarios (sim/, docs/plans/feature-2026-12-14-balance-sim.md) from the game and our generators.

    python tools/sim_export.py types e650_giantant01 n601_common_ranger_af ...   unit types read from the game's SGOs
    python tools/sim_export.py steel-tide                                         Steel Tide (tools/steel_tide.py)
    python tools/sim_export.py plan PLAN.json                                     a test-range plan (testrange/gen.py)
    python tools/sim_export.py missions [--only EDF6/M0] [--scenarios]            every stock EDF6 mission's roster

Everything read from the game (durability, weapons, mission rosters) is game data: the output goes to build/sim/
(untracked) and is never committed. Fields the SGOs do not give (enemy attacks, move speeds of most classes, what
FireAccuracy means in degrees) are estimates; each export writes <name>.report.json listing them per type, and the
scenario's note says so. Read-only: the game directory is never written.
"""
from __future__ import annotations

import argparse
import ast
import collections
import json
import math
import re
import struct
import sys
from pathlib import Path

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import rootcpk
import sim_enemy_attacks  # noqa: E402
import sgo  # noqa: E402

REPO = Path(__file__).resolve().parents[1]
OUT = REPO / 'build' / 'sim'
FPS = 60.0
JET_STEMS = ('edf6vc_jet_', 'edf6vc_steel_arsenal')
DIFFICULTIES = ('easy', 'normal', 'hard', 'hardest', 'inferno')


def dump(path: Path, data) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(data, f, ensure_ascii=False, indent=2)
        f.write('\n')
    print(f'wrote {path}')


def stem(path: str) -> str:
    """app:/object/X.sgo -> x (the type name used in scenarios)."""
    return path.replace('\\', '/').split('/')[-1].rsplit('.', 1)[0].lower()


# ---------------------------------------------------------------------------------------------------------------
# Unit types from SGOs


class Types:
    """Builds scenario unit types from the game's object and weapon SGOs, recording every estimated field."""

    def __init__(self, game: rootcpk.Game):
        self.game = game
        self.types: dict[str, dict] = {}
        self.uncertain: dict[str, list[str]] = {}
        self.missing: list[str] = []
        self.mod_notes: dict[str, list[str]] = {}
        self._mod_weapons: dict[str, bytes] | None = None

    def _load(self, folder: str, name: str) -> dict | None:
        try:
            return sgo.load(data=self.game.read(folder, name.upper() + '.SGO'))
        except KeyError:
            return self._mod(folder, name.upper())

    def _mod(self, folder: str, name: str) -> dict | None:
        """The SGO of a model the plugin or a port ships (not in Root.cpk), built the way the installer builds it, in
        memory: the EDF4.1 ports' committed files (edf41port/objects), the jets' and helicopters' (tools/make_jets.py,
        pylib/vcobjects.py JETS / jet_guns), the land battleship's (pylib/land_battleship.py). None when not one."""
        import vcobjects as vc
        notes = self.mod_notes.setdefault(name.lower(), [])
        if folder == 'WEAPON':
            if self._mod_weapons is None:
                self._mod_weapons = {k.removesuffix('.SGO'): v for k, v in vc.jet_guns(self.game).items()}
            data = self._mod_weapons.get(name)
            return sgo.load(data=data) if data else None
        port = REPO / 'edf41port' / 'objects' / 'OBJECT' / f'{name}.SGO'
        if port.exists():
            notes.append(f'{name}: EDF4.1 移植，SGO 取仓库 edf41port/objects（H）')
            return sgo.load(data=port.read_bytes())
        import make_jets
        if name + '.SGO' in make_jets.HELIS:
            notes.append(f'{name}: 插件把原版 {make_jets.HELIS[name + ".SGO"]} 改成脚本可放（make_jets.HELIS），血量武器沿用原版（H）')
            return self._load('OBJECT', make_jets.HELIS[name + '.SGO'])
        if name + '.SGO' == make_jets.MEDIC_HELI_FILE:
            d = self._load('OBJECT', 'VEHICLE410_HELI')
            if d is not None:
                d = {k: v for k, v in d.items() if k not in ('mission_setup', 'vehicle_setup')}
                d['_sim_passive'] = True
                notes.append(f'{name}: 原版 410 直升机，门炮换成回血弹（make_jets.medic_heli）；模拟器不模拟回血，只当靶子（H 血量 / 回血未模拟）')
            return d
        jets = dict(make_jets.FILES)
        jets[vc.ARSENAL_CARRIER_OBJECT] = vc.ARSENAL_CARRIER_JET
        jets['EDF6VC_STEEL_ARSENAL.SGO'] = vc.ARSENAL_CARRIER_JET   # steel_tide.arsenal: the same airframe
        jets[make_jets.GUNSHIP_FILE] = 'edf6tr_jet_strike_mission'
        key = jets.get(name + '.SGO')
        if key in vc.JETS:
            jet = vc.JETS[key]
            notes.append(f'{name}: 插件战机，血量 / 武器取 vcobjects.JETS[{key!r}]，武器 SGO 由 vcobjects.jet_guns 生成（H）')
            if name + '.SGO' == make_jets.GUNSHIP_FILE:
                notes.append(f'{name}: 炮舰的侧炮（make_jets 的 GUNSHIP_CANNON / GATLING）没接，按攻击机的挂载算（占位）')
            return {'xgs_scene_object_class': 'EDF6VC_Jet', 'game_object_durability': jet.durability,
                    'mission_setup': [None, None, [[w] for w in jet.weapons]], 'ai_character_radius': 6.0}
        import steel_tide
        if name == steel_tide.BASE.upper():
            notes.append(f'{name}: 原版 E510_FORTRESS 精简小炮位（steel_tide.outpost）（H）')
            return sgo.load(data=steel_tide.outpost(self.game)[f'OBJECT/{name}.SGO'])
        import land_battleship as lb
        if name == lb.KEY:
            d = self._load('OBJECT', lb.STOCK_HULL)
            if d is not None:
                d = dict(d)
                d['game_object_durability'] = 6500.0
                d['mission_setup'] = [None, None, [['app:/weapon/V_403TANK_CANNON02.sgo']] * 3 +
                                      [[f'app:/weapon/edf6vc_salvo_{vc.SALVO_ROUNDS}.sgo']]]
                notes.append(f'{name}: 陆上战舰，船体血量 6500（land_battleship.build），三座主炮按原版 V_403TANK_CANNON02、'
                             'VLS 按 SALVO 齐射近似，十座副炮未计入（M）')
            return d
        return None

    @staticmethod
    def _num(v, field: str, notes: list[str]) -> float | None:
        if isinstance(v, bool):
            return float(v)
        if isinstance(v, (int, float)):
            return float(v)
        if isinstance(v, list) and v and isinstance(v[0], (int, float)):
            notes.append(f'{field}: 星级曲线 / 数组，取第 1 个值')
            return float(v[0])
        return None

    def weapon(self, path: str, notes: list[str]) -> dict | None:
        name = stem(path)
        d = self._load('WEAPON', name)
        if d is None:
            notes.append(f'武器 {name}: 游戏里没有这个 SGO')
            return None
        n = lambda k, default=0.0: self._num(d.get(k), f'{name}.{k}', notes) if k in d else default  # noqa: E731
        damage = n('AmmoDamage') or 0.0
        speed = (n('AmmoSpeed') or 0.0) * FPS
        alive = n('AmmoAlive') or 0.0
        rng = speed / FPS * alive
        magazine = int(n('AmmoCount', 1.0) or 1)
        reload_frames = n('ReloadTime', 0.0) or 0.0
        if reload_frames < 0:
            # -1: never reloads (a vehicle's magazine is all it has); the sim reloads, so make it very long
            notes.append(f'{name}: ReloadTime < 0（打完不装填），按 600 s 装填近似')
            reload_frames = 600 * FPS
        interval = max(n('FireInterval', 1.0) or 1.0, 1.0) / FPS
        pellets = max(int(n('FireCount', 1.0) or 1), 1)
        accuracy = n('FireAccuracy', 0.0) or 0.0
        blast = n('AmmoExplosion', 0.0) or 0.0
        if name.startswith('edf6vc_salvo_'):
            import vcobjects as vc
            # A trigger releases one volley. The simulator schedules individual splits.
            rng = vc.STORES['SALVO'].weapon.lock_range
            speed = vc.SALVO_CHILD_SPEED * FPS
            pellets = vc.SALVO_VOLLEY
            magazine //= pellets
            interval = vc.SALVO_VOLLEY_GAP / FPS
            accuracy = 0.0
            notes.append('SALVO 分锁、延迟分裂，末段追踪按锁定位置近似')
        notes.append(f'{name}: FireAccuracy {accuracy:g} 按弧度近似成散布角；爆炸伤害按距离线性衰减到边缘 50%（未核对）')
        w = {'name': name, 'damage': round(damage, 4), 'pellets': pellets, 'magazine': max(magazine, 1),
             'interval': round(interval, 4), 'reload': round(reload_frames / FPS, 3),
             'range': round(max(rng, 1.0), 1), 'spread_deg': round(min(math.degrees(accuracy), 45.0), 3)}
        if speed > 0:
            w['speed'] = round(speed, 1)
        if blast > 0:
            w['blast_radius'] = round(blast, 2)
            w['friendly_fire'] = True
        if name.startswith('edf6vc_salvo_'):
            w['salvo'] = dict(children=vc.SALVO_CHILDREN, delay=(vc.SALVO_DROP[0]+vc.SALVO_SPLIT_AFTER)/FPS,
                              burst=vc.SALVO_ROUNDS//vc.SALVO_VOLLEY, gap=12.0)
            w['reload'] = 3600.0
        return w

    def get(self, path: str, side: str) -> str | None:
        """The type name of object `path` (adding it on first use), or None when the game has no such SGO."""
        name = stem(path)
        if name in self.types:
            return name
        d = self._load('OBJECT', name)
        if d is None:
            self.missing.append(name)
            return None
        notes: list[str] = list(self.mod_notes.get(name.lower(), []))
        cls = str(d.get('xgs_scene_object_class', ''))
        hp = self._num(d.get('game_object_durability'), 'game_object_durability', notes) or 1.0
        t: dict = {'hp': round(hp, 3)}
        weapons: list[dict] = []
        soldier = 'soldier_load_weapon' in d
        vehicle = 'mission_setup' in d or 'vehicle_setup' in d
        for p in d.get('soldier_load_weapon') or []:
            w = self.weapon(str(p), notes)
            if w:
                weapons.append(w)
        if vehicle:
            setup = d.get('mission_setup') or d.get('vehicle_setup')
            # the weapon list: the element whose entries are weapon slots, `[path, ...]` or an empty slot `[0]` (index 2
            # for ground vehicles, 3 for helicopters, 4 for the Begaruta); a fuel tank (v_fuel*) is not a weapon
            def is_slot(x) -> bool:
                return isinstance(x, list) and bool(x) and (
                    isinstance(x[0], str) and x[0].lower().startswith('app:/weapon') or x == [0])
            lists = [e for e in (setup if isinstance(setup, list) else [])
                     if isinstance(e, list) and e and all(is_slot(x) for x in e) and any(x != [0] for x in e)]
            if not lists:
                notes.append('mission_setup 里没有武器表（武器可能挂在部件 SGO 上），载具没有武器')
            for entry in lists[0] if lists else []:
                if entry == [0] or stem(str(entry[0])).startswith('v_fuel'):
                    continue
                w = self.weapon(str(entry[0]), notes)
                if w:
                    weapons.append(w)
            t['vehicle'] = True
            t['radius'] = round(float(d.get('ai_character_radius', 2.0)), 2)
        flying = bool(re.search(r'ufo|dragon|fly|bee|drone|squid|ship|jet|heli', cls + name, re.I))
        if flying and name not in ('edf6vc_centipede', 'edf6vc_land_battleship'):
            t['flying'] = True
            t['altitude'] = 30.0
            notes.append('flying / altitude: 按类名猜的')
        if 'insectbase_MoveSpeed' in d:
            v = self._num(d['insectbase_MoveSpeed'], 'insectbase_MoveSpeed', notes) or 0.4
            scale = self._num(d.get('insectbase_MoveSpeedScale', 1.0), 'insectbase_MoveSpeedScale', notes) or 1.0
            t['speed'] = round(v * scale * FPS * 0.25, 2)
            notes.append('speed: insectbase_MoveSpeed × 60 × 0.25（单位换算未核对）')
        else:
            t['speed'] = 4.0 if soldier else 8.0 if vehicle else 3.0 if not flying else 10.0
            notes.append('speed: SGO 没有统一字段，按兵种给的默认值')
        if side == 'enemy':
            t['scaling'] = 'enemy'
            adjust = d.get('game_object_level_adjust')
            if isinstance(adjust, (int, float)) and adjust > 0 and adjust != 1:
                t['level_adjust'] = round(float(adjust), 4)
                notes.append(f'level_adjust {adjust:g}: SGO game_object_level_adjust，原始等级 × 它（0x54E79C，H）')
            if not weapons:
                a = sim_enemy_attacks.attack(lambda n: self._load('OBJECT', n), name, cls, d)
                notes.extend(a['notes'])
                weapons.extend(a['weapons'])
                if a['melee']:
                    t['melee'] = a['melee']
                if a['placeholder']:
                    t['placeholder'] = True
                elif a['estimated']:
                    notes.insert(0, '攻击：伤害从游戏数据解出，部分时序是估的（estimated）')
                if a['passive']:
                    t['passive'] = True
        else:
            t['scaling'] = 'mission_ally'
            if soldier:
                t['revives'] = True
                t['down'] = {'bleedout': 60, 'revive_time': 3, 'revive_hp': 0.3, 'max_downs': 3}
                notes.append('down: 倒地 / 救援规则是模拟器默认值')
            if d.get('_sim_passive'):
                t['passive'] = True
            elif not weapons:
                weapons.append({'name': 'placeholder', 'damage': 5.0, 'magazine': 30, 'interval': 0.1,
                                'reload': 3.0, 'range': 120.0, 'speed': 300.0, 'spread_deg': 2.0})
                t['placeholder'] = True
                notes.append('weapons: 没读到武器，占位值（占位）')
        if weapons:
            t['weapons'] = weapons
        if cls:
            notes.insert(0, f'class {cls}')
        self.types[name] = t
        self.uncertain[name] = notes
        return name


def open_game() -> rootcpk.Game:
    return rootcpk.default()


def level_block(args) -> dict:
    lv: dict = {'difficulty': args.difficulty}
    if args.mission_level is not None:
        lv['mission_level'] = args.mission_level
    else:
        lv['progress'] = args.progress
    return lv


def support_curve(game: rootcpk.Game) -> list[list[float]] | None:
    """[UI level, damage multiplier] of the stock vehicle requests (tools/call_weapons.py request_curve)."""
    try:
        import call_weapons
        return [[lv, dmg] for lv, _dur, dmg in call_weapons.request_curve(game.root)]
    except Exception as e:  # the curve is a nice-to-have of an export, not a reason to fail it
        print(f'support_damage_curve not exported: {e}', file=sys.stderr)
        return None


# ---------------------------------------------------------------------------------------------------------------
# Script parsing (AC text: the shipped EDF6 missions and our generated ones)


def strip_comments(src: str) -> str:
    src = re.sub(r'/\*.*?\*/', ' ', src, flags=re.S)
    return re.sub(r'//[^\n]*', ' ', src)


def split_args(s: str) -> list[str]:
    out, depth, cur, quote = [], 0, '', False
    for ch in s:
        if ch == '"':
            quote = not quote
        if not quote:
            if ch in '([{':
                depth += 1
            elif ch in ')]}':
                depth -= 1
            elif ch == ',' and depth == 0:
                out.append(cur.strip())
                cur = ''
                continue
        cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def calls(src: str, names: str):
    """(function, [args], start offset) of every call of a function matching regex `names` (balanced parentheses)."""
    for m in re.finditer(r'\b(' + names + r')\s*\(', src):
        i, depth = m.end(), 1
        while i < len(src) and depth:
            depth += {'(': 1, ')': -1}.get(src[i], 0)
            i += 1
        yield m.group(1), split_args(src[m.end():i - 1]), m.start()


NUM = re.compile(r'^[-+]?(\d+\.?\d*|\.\d+)f?$', re.I)


def script_functions(src: str) -> dict[str, tuple[list[str], str, tuple[int, int]]]:
    """name -> ([parameter names], body, (start, end) of the whole definition) of every `Type Name(typed params) { ... }`
    defined in a script / header."""
    out: dict[str, tuple[list[str], str, tuple[int, int]]] = {}
    for m in re.finditer(r'\b(?:Object|void|ObjectGroup|int|float|bool|string)\s+([A-Za-z_]\w*)\s*\(([^()]*)\)\s*\{', src):
        params = split_args(m.group(2)) if m.group(2).strip() else []
        if params and not is_definition(params):
            continue
        i, depth = m.end(), 1
        while i < len(src) and depth:
            depth += {'{': 1, '}': -1}.get(src[i], 0)
            i += 1
        out.setdefault(m.group(1), ([p.split()[-1] for p in params], src[m.end():i - 1], (m.start(), i)))
    return out


def expand(func: str, args: list[str], helpers: dict[str, tuple[list[str], str, tuple[int, int]]], names: str,
           depth: int = 0):
    """A creation call, with calls of the common header's helpers (CreateSergentSquad, CreateColonel...: MISSION/ASCOMMON.H)
    replaced by the creation calls in their bodies, parameters substituted. Yields (function, args, via helper or None)."""
    if func not in helpers or depth > 4:
        yield func, args, None
        return
    params, body, _span = helpers[func]
    bind = dict(zip(params, args))
    for f, a, _ in calls(body, names):
        a = [bind.get(x.strip(), x) for x in a]
        for g, b, via in expand(f, a, helpers, names, depth + 1):
            yield g, b, via or func


def value(arg: str, consts: dict[str, float]) -> float | None:
    """A number, a constant's name, or simple arithmetic of those with C casts (`int (0.9*count_adjust)`)."""
    a = arg.strip()
    if NUM.match(a):
        return float(a.rstrip('fF'))
    if a in consts:
        return consts[a]
    if not re.fullmatch(r'[\w\s.+\-*/()]+', a) or not re.search(r'[+\-*/]', a):
        return None
    cast_int = bool(re.match(r'^\(?\s*int\b', a))
    expr = re.sub(r'\(\s*(int|float)\s*\)|\b(int|float)\b', '', a)
    expr = re.sub(r'(\d+\.?\d*|\.\d+)[fF]\b', r'\1', expr)
    try:
        tree = ast.parse(expr.strip(), mode='eval')
    except SyntaxError:
        return None

    def ev(n):
        if isinstance(n, ast.Expression):
            return ev(n.body)
        if isinstance(n, ast.Constant) and isinstance(n.value, (int, float)):
            return float(n.value)
        if isinstance(n, ast.Name) and n.id in consts:
            return consts[n.id]
        if isinstance(n, ast.UnaryOp) and isinstance(n.op, (ast.USub, ast.UAdd)):
            v = ev(n.operand)
            return -v if isinstance(n.op, ast.USub) else v
        if isinstance(n, ast.BinOp) and isinstance(n.op, (ast.Add, ast.Sub, ast.Mult, ast.Div)):
            x, y = ev(n.left), ev(n.right)
            if isinstance(n.op, ast.Div):
                return x / y if y else None
            return x + y if isinstance(n.op, ast.Add) else x - y if isinstance(n.op, ast.Sub) else x * y
        raise ValueError(n)

    try:
        v = ev(tree)
    except (ValueError, TypeError):
        return None
    return None if v is None else float(int(v)) if cast_int else v


def constants(src: str) -> dict[str, float]:
    """name = number assignments (the first of each name): `level`, `friend_level`, counts kept in variables."""
    out: dict[str, float] = {}
    for m in re.finditer(r'\b([A-Za-z_]\w*)\s*=\s*([-+]?(?:\d+\.?\d*|\.\d+)f?)\s*;', src):
        out.setdefault(m.group(1), float(m.group(2).rstrip('fF')))
    return out


def string_constants(src: str) -> dict[str, str]:
    """name = "....sgo" assignments (the first of each name): models kept in variables."""
    out: dict[str, str] = {}
    for m in re.finditer(r'\b([A-Za-z_]\w*)\s*=\s*("[^"]*\.sgo")\s*;', src, re.I):
        out.setdefault(m.group(1), m.group(2))
    return out


SKIP = re.compile(r'^Create(Neutral|Player\w*|Mob\w*|Ui\w*|UI\w*|Efs|EventObject\w*|Vehicle2?)$')
FRIEND = re.compile(r'^Create(Friend\w*|Colonel\w*|Sergent\w*|Lieutenant\w*|Corporal\w*|Professor\w*|Escape\w*|Barga\w*)$')
ENEMY = re.compile(r'^(Create(Enemy\w*|FlyingEnemy\w*|Rash\w*|Rush\w*|Monster\w*|LastAnchor\w*|Dropship\w*|'
                   r'Bomber\w*|Transporter\w*|MobTimeShip)|SetEnemyGenerator\w*)$')


CREATE = r'Create\w+|SetEnemyGenerator\w*'


def is_definition(args: list[str]) -> bool:
    """`CreateRush(float adjust)`: a script-local function's own definition (typed parameters), not a call."""
    return bool(args) and all(re.fullmatch(r'(const\s+)?(string|float|int|uint|bool|Object)\s+[A-Za-z_]\w*', a.strip())
                              for a in args)


def roster_entry(func: str, args: list[str], consts: dict[str, float], sconsts: dict[str, str] | None = None) -> dict | None:
    """What one creation call adds: side, [(type sgo or named NPC, count)], level, estimated fields."""
    args = [(sconsts or {}).get(a, a) for a in args]
    multi = [i for i, a in enumerate(args) if re.match(r'^"[^"]*\.sgo(;[^"]*\.sgo)+"$', a, re.I)]
    if SKIP.match(func) or is_definition(args):
        return None   # a definition, not a call; or something that is not a combatant
    side = 'friend' if FRIEND.match(func) else 'enemy' if ENEMY.match(func) else None
    if side is None:
        return None
    est: list[str] = []
    sgos = [i for i, a in enumerate(args) if re.match(r'^"[^"]*\.sgo"$', a, re.I)]
    # numeric slots after an argument: numbers, constants' names and expressions (not strings / booleans)
    nums = lambda after: [i for i in range(after + 1, len(args)) if not args[i].startswith('"')  # noqa: E731
                          and args[i].strip().lower() not in ('true', 'false')]

    def num(i: int | None, what: str, default: float) -> float:
        if i is None:
            est.append(f'{what}: 没有这个参数，按 {default:g}')
            return default
        v = value(args[i], consts)
        if v is None:
            # runtime multipliers (count_adjust, small_count_adjust: player count / difficulty) taken as 1
            names = set(re.findall(r'[A-Za-z_]\w*', args[i])) - {'int', 'float'}
            if names and all(re.search(r'adjust|scale|rate', n, re.I) for n in names):
                v = value(args[i], {**consts, **{n: 1.0 for n in names}})
                if v is not None:
                    est.append(f'{what}: {args[i]!r} 里的 {"、".join(sorted(names))} 运行时才定，按 1 计')
                    return v
            est.append(f'{what}: {args[i]!r} 解不出常量，按 {default:g}')
            return default
        return v

    units: list[tuple[str, float]] = []
    group = bool(re.search(r'Group|Generator|_Area', func))
    if func.startswith('SetEnemyGenerator'):
        if not sgos:
            est.append(f'{func}: 模型参数 {args[1] if len(args) > 1 else "?"!r} 解不出，跳过')
            return {'func': func, 'side': side, 'units': [], 'level': 1.0, 'estimated': est}
        after = nums(sgos[0])
        count = num(after[0] if after else None, 'count', 1)
        level = num(after[1] if len(after) > 1 else None, 'level', 1.0)
        units.append((args[sgos[0]].strip('"'), count))
        est.append('generator: 每波数量；总量取决于发生间隔和存活时间，按 1 波计')
    elif multi:
        # CreateFriendGroup(pt, r, "a.sgo;b.sgo;c.sgo", count, level, ...): the models taken in turn
        after = nums(multi[0])
        count = num(after[0] if after else None, 'count', 1)
        level = num(after[1] if len(after) > 1 else None, 'level', 1.0)
        models = args[multi[0]].strip('"').split(';')
        for k, m in enumerate(models):
            units.append((m, float(len(range(k, int(count), len(models))))))
    elif len(sgos) >= 2:
        # leader + members: CreateFriendSquad(pt, r, leader, member, count, level, ...) /
        # CreateEnemySquad(pt, r, leader, leader level, member, count, level, ...)
        after = nums(sgos[1])
        count = num(after[0] if after else None, 'count', 1)
        level = num(after[1] if len(after) > 1 else None, 'level', 1.0)
        between = nums(sgos[0])
        if between and between[0] < sgos[1]:
            level = num(between[0], 'leader level', level)
        units += [(args[sgos[0]].strip('"'), 1), (args[sgos[1]].strip('"'), count)]
    elif len(sgos) == 1:
        after = nums(sgos[0])
        if group or 'Squad' in func:
            count = num(after[0] if after else None, 'count', 1)
            level = num(after[1] if len(after) > 1 else None, 'level', 1.0)
        else:
            count = 1
            level = num(after[0] if after else None, 'level', 1.0)
        if 'Squad' in func and not func.startswith(('CreateEnemySquad', 'CreateFlyingEnemySquad', 'CreateFriendSquad')):
            units.append((func[len('Create'):].split('Squad')[0].lower() + '_leader', 1))
            est.append(f'{func}: 队长是固定角色，类型按名字记')
        units.append((args[sgos[0]].strip('"'), count))
    else:
        # named characters: CreateColonel(pt, level, join) / CreateSergentSquad(pt, r, level, join)
        numeric = nums(0)
        if 'Squad' in func:
            level = num(numeric[1] if len(numeric) > 1 else None, 'level', 1.0)
            units.append((func[len('Create'):].lower(), 4))
            est.append(f'{func}: 固定角色小队，人数按 4（队长 + 3）估计')
        else:
            level = num(numeric[0] if numeric else None, 'level', 1.0)
            units.append((func[len('Create'):].lower(), 1))
        est.append(f'{func}: 固定角色，SGO 在引擎里写死，类型只按名字记')
    return {'func': func, 'side': side, 'units': units, 'level': level, 'estimated': est}


# ---------------------------------------------------------------------------------------------------------------
# missions


def mission_list(game: rootcpk.Game) -> list[str]:
    lst = sgo.load(data=game.read('MISSION', 'MISSIONLIST.OFFLINE.LIST.SGO'))
    return [str(row[2]) for row in lst['table']]


def cmd_missions(args) -> None:
    game = open_game()
    keys = mission_list(game)
    if args.only:
        keys = [k for k in keys if k.upper().startswith(args.only.upper())]
    types = Types(game)
    helpers = {k: v for k, v in script_functions(strip_comments(game.read('MISSION', 'ASCOMMON.H').decode('utf-8-sig', 'replace'))).items()
               if re.fullmatch(CREATE, k)}
    total = len(mission_list(game))
    index_of = {k: i for i, k in enumerate(mission_list(game))}
    rows, coverage = [], collections.Counter()
    unknown_funcs = collections.Counter()
    out_dir = Path(args.out) if args.out else OUT / 'missions'
    for key in keys:
        try:
            raw = game.read('MISSION/' + key.upper(), 'MISSION.AC')
        except KeyError:
            coverage['no_ac'] += 1
            rows.append({'mission': key, 'error': 'MISSION.AC 不在 Root.cpk（BVM 关卡还没接）'})
            continue
        src = strip_comments(raw.decode('utf-8-sig', 'replace'))
        consts = constants(src)
        sconsts = string_constants(src)
        friends: dict[str, float] = collections.Counter()
        enemies: dict[str, float] = collections.Counter()
        levels: dict[str, set] = collections.defaultdict(set)
        est: list[str] = []
        n_calls = 0
        # Creation helpers: the common header's (CreateSergentSquad, CreateColonel...: MISSION/ASCOMMON.H) and the
        # script's own (CreateRush, CreateDropship...): each call is replaced by the creation calls of the body with
        # the arguments put in; the bodies themselves are not read as calls. Every call statement counts once.
        own = {k: v for k, v in script_functions(src).items() if re.fullmatch(CREATE, k)}
        known = {**helpers, **own}
        spans = [d[2] for d in own.values()]
        expanded = []
        for func, a, pos in calls(src, CREATE):
            if any(b0 <= pos < b1 for b0, b1 in spans):
                continue
            expanded.extend(expand(func, a, known, CREATE))
        for func, a, via in expanded:
            if via:
                where = '脚本自己定义的' if via in own else '公共头 MISSION/ASCOMMON.H 的'
                est.append(f'{via}: {where}函数，按函数体里的创建调用展开')
            e = roster_entry(func, a, consts, sconsts)
            if e is None:
                if not SKIP.match(func):
                    unknown_funcs[func] += 1
                continue
            n_calls += 1
            for t, n in e['units']:
                name = stem(t)
                (friends if e['side'] == 'friend' else enemies)[name] += n
                levels[name].add(round(e['level'], 3))
            est += e['estimated']
        loops = len(re.findall(r'\b(for|while)\s*\(', src))
        if loops:
            est.append(f'脚本有 {loops} 处循环 / 条件刷怪，数量按静态出现次数计，没有展开')
        coverage['parsed'] += 1
        i = index_of.get(key, 0)
        rows.append({'mission': key, 'index': i, 'progress': round(i / max(total - 1, 1), 4),
                     'friends': dict(sorted(friends.items())), 'enemies': dict(sorted(enemies.items())),
                     'levels': {k: sorted(v) for k, v in sorted(levels.items())}, 'calls': n_calls,
                     'estimated': sorted(set(est))})
        if args.scenarios and (friends or enemies):
            scen = mission_scenario(key, rows[-1], types, args)
            dump(out_dir / 'scenarios' / f'{i:03d}_{key.replace("/", "_")}.json', scen)
    report = {'missions': len(keys), 'coverage': dict(coverage), 'unrecognized_calls': dict(unknown_funcs.most_common()),
              'missing_sgos': sorted(set(types.missing)), 'types_estimated': types.uncertain,
              'note': '数量是脚本里的静态出现次数：循环、条件、生成器只按出现一次计；固定角色（大佐、军曹等）的类型只按名字记。'}
    dump(out_dir / 'missions.json', rows)
    dump(out_dir / 'missions.report.json', report)
    print(f'{coverage["parsed"]}/{len(keys)} missions parsed; {sum(unknown_funcs.values())} calls not recognized')


def mission_scenario(key: str, row: dict, types: Types, args) -> dict:
    """A skeleton scenario: every friend at the south point, every enemy at the north one, all at t = 0. No map,
    no timeline: only for force ratios and suite tables, never for positional conclusions."""
    placements, unit_types = [], {}
    for side, at in (('friend', 'south'), ('enemy', 'north')):
        for name, count in row['friends' if side == 'friend' else 'enemies'].items():
            t = types.get(f'app:/object/{name}.sgo', side)
            if t is None:
                continue
            unit_types[t] = types.types[t]
            lv = row['levels'].get(name, [1.0])[0]
            placements.append({'name': f'{side}_{name}', 'side': side, 'unit': t, 'count': max(int(round(count)), 1),
                               'at': at, 'spread': 40, 'level': lv if lv > 0 else 1.0})
    level = level_block(args)
    level['progress'] = row['progress']
    level.pop('mission_level', None)
    return {
        'version': 1, 'name': key,
        'note': '从原版任务脚本导出的骨架（游戏数据，不入库）：友军全在南点、敌军全在北点、全部 t=0；敌人攻击是占位值。'
                '只能看兵力对比和总表，不能拿来下位置相关的结论。估计字段见 missions.report.json。',
        'level': level,
        'map': {'bounds': [-600, -600, 600, 600], 'points': {'south': [0, -300], 'north': [0, 300]}},
        'unit_types': unit_types,
        'placements': placements,
        'victory': {'time_limit': 900, 'on_timeout': 'draw'},
    }


# ---------------------------------------------------------------------------------------------------------------
# Steel Tide


def cmd_steel_tide(args) -> None:
    import steel_tide
    import combined_arms_mission as ca
    fields: list = []

    class Recording(steel_tide.Field):
        def __init__(self, floor):
            super().__init__(floor)
            self.route_lines: dict[str, list[list[float]]] = {}
            fields.append(self)

        def route(self, name, x, start, end, *, patrol=None):
            first = super().route(name, x, start, end, patrol=patrol)
            self.route_lines[first] = [[struct.unpack('>f', self.nodes[i]['pos'][axis])[0] for axis in (0, 2)]
                                       for i in self.routes[-1]['idx']]
            return first

    original = steel_tide.Field
    try:
        steel_tide.Field = Recording
        built = steel_tide.compile_battle(lambda x, z: 0.0)
    finally:
        steel_tide.Field = original
    field = fields[0]
    src = strip_comments(built[ca.SCRIPT].decode('utf-8-sig'))
    # steel_tide.SCRIPT puts the timeline (@events) in Counterattack(); Main() only adds the rescue vehicles.
    start = src.index('void Counterattack()')
    main = src[start:src.index('\n}', start)]
    # Resolve the mission's single-player budget before parsing group calls.
    def group_size(match):
        base, reserved, weight, divisor = map(int, match.groups())
        points = base * (9 + DIFFICULTIES.index(args.difficulty)) * 10 // 100
        return str(max(1, min(steel_tide.order.SWARM, 1 + (points - reserved) * weight // divisor)))

    main = re.sub(r'GroupSize\((\d+), (\d+), (\d+), (\d+)\)', group_size, main)
    main = re.sub(r'if \(PlayerCount\(\) >= 3\)[^;]*;', '', main)
    for flag, group, limit, body in re.findall(
            r'if \((pending\w+) && Survivors\((\w+)\).Count\(\) <= (\d+)\) \{([^}]+)\}', src):
        lines = [f'if (Survivors({group}).Count() < {int(limit)+1}) {line.strip()}'
                 for line in body.splitlines() if ' += Create' in line]
        main = main.replace(flag + ' = true;', '\n'.join(lines))
    game = open_game()
    types = Types(game)
    points = {name: [p[0][0], p[0][2]] for name, p in field.points.items()}
    xs = [p[0] for p in points.values()] + [x for r in field.route_lines.values() for x, _ in r]
    zs = [p[1] for p in points.values()] + [z for r in field.route_lines.values() for _, z in r]
    bounds = [min(xs) - 100, min(zs) - 100, max(xs) + 100, max(zs) + 100]
    placements, squads, commands, notes = [], {}, [], []
    objects: dict[str, str] = {}      # script variable -> placement name
    groups_of: dict[str, list[str]] = collections.defaultdict(list)
    t = 0.0
    # Walk statements in order: Run(dt) advances the clock.
    for stmt in re.split(r';\s*', main):
        stmt = stmt.strip()
        m = re.match(r'Run\(\s*([\d.]+)f?\s*\)$', stmt)
        if m:
            t += float(m.group(1))
            continue
        trig = re.match(r'if \(Survivors\((\w+)\)\.Count\(\) < (\d+)\) (\w+) \+= (.*)$', stmt, re.S)
        cond = None
        if trig:
            cond = {'group': trig.group(1), 'count': int(trig.group(2))}
            stmt = f'{trig.group(3)} += {trig.group(4)}'
        var = None
        m = re.match(r'(?:Object (\w+) = |(\w+) \+= )(Create.*)$', stmt, re.S)
        groups_of_name = None
        if m:
            var, groups_of_name, stmt = m.group(1), m.group(2), m.group(3)
        else:
            m = re.match(r'(\w+) \+= (\w+)$', stmt)
            if m and m.group(2) in objects:
                groups_of[objects[m.group(2)]].append(m.group(1))
                continue
            # A lane without its hull advances by the order, the others with the hull (src/fleet_escort.h): the same run here.
            m = re.match(r'(?:if \(!\w+\.IsAlive\(\)\) )?(?:Advance|Launch)\((\w+), "(\w+)"\)$', stmt)
            if m and m.group(1) in objects:
                commands.append({'time': round(t, 2), 'squad': objects[m.group(1)],
                                 'set_base': {'kind': 'advance', 'route': m.group(2), 'radius': 60}})
                continue
        for func, a, _ in calls(stmt, r'CreateFriendSquad|CreateFriend|CreateEnemyGroup|CreateEnemySquad|CreateEnemy'):
            point = a[0].strip('"')
            if point not in points:
                notes.append(f'{func} at {point}: 点位没记录到，跳过')
                continue
            side = 'friend' if func.startswith('CreateFriend') else 'enemy'
            sg = [x.strip('"') for x in a if x.endswith('.sgo"')]
            if func == 'CreateFriendSquad':
                spec = [(sg[0], 1), (sg[1], int(float(a[4].rstrip('f'))))]
            elif func == 'CreateEnemySquad':
                spec = [(sg[0], 1)]
                members = int(a[5].split('-')[0]) - 1
                if members:
                    spec.append((sg[1], members))
            elif func == 'CreateEnemyGroup':
                spec = [(sg[0], int(float(a[3].rstrip('f'))))]
            else:
                spec = [(sg[0], 1)]
            if 'edf6vc_jet_enemy' in sg[0] or stem(sg[0]) in steel_tide.PRIMERS:
                side = 'enemy'   # the plugin turns these CreateFriend jets hostile (steel_tide.air)
            base = point
            route_m = re.search(r'SetAiRoute\("(\w+)"\)', stmt)
            for k, (path, count) in enumerate(spec):
                tname = types.get(path, side)
                if tname is None:
                    notes.append(f'{path}: 游戏里没有这个 SGO（插件自带模型？），跳过')
                    continue
                name = base if k == 0 else f'{base}_m'
                p = {'name': name, 'side': side, 'unit': tname, 'count': count, 'at': point,
                     'spread': float(a[1].rstrip('f')) if func == 'CreateEnemyGroup' else 15 if count > 1 else 2,
                     'squad': base}
                lvl = a[{'CreateFriend': 2, 'CreateEnemy': 2, 'CreateFriendSquad': 5,
                         'CreateEnemySquad': 3, 'CreateEnemyGroup': 4}[func]]
                if 'level' not in lvl:
                    p['level'] = float(lvl.rstrip('fF'))
                if t > 0 or cond:
                    p['trigger'] = {'time': round(t, 2)}
                    if cond:
                        p['trigger']['group_below'] = cond
                        if cond['group'].startswith('screen') or cond['group'] in ('fighters', 'raiders'):
                            p['trigger']['skip_if_full'] = True
                if groups_of_name:
                    p.setdefault('groups', []).append(groups_of_name)
                placements.append(p)
            if side == 'friend' and stem(sg[0]).startswith((*JET_STEMS, 'edf6vc_heli_')):
                # A stationary hold at the airfield leaves even the last
                # attack wave outside the battle for the entire simulation.
                x, z = points[point]
                field.route_lines[base + '_run'] = [[x, z], [x, 650], [x, 1250]]
                squads[base] = {'goal': {'kind': 'advance', 'route': base + '_run', 'radius': 60}}
            elif side == 'friend' and any(p['squad'] == base for p in placements if 'squad' in p):
                squads[base] = {'goal': {'kind': 'advance', 'route': route_m.group(1), 'radius': 60}} if route_m else \
                    {'goal': {'kind': 'hold', 'point': point, 'radius': 60}}
            if var:
                objects[var] = base
            gen = re.search(r'SetEnemyGenerator\(0, "([^"]+)", (\d+), level, ([\d.]+)f, ([\d.]+)f', stmt)
            if gen:
                gt = types.get(gen.group(1), 'enemy')
                if gt:
                    placements.append({'name': base + '_gen', 'side': 'enemy', 'unit': gt, 'count': int(gen.group(2)),
                                       'at': point, 'spread': 30, 'trigger': {'time': round(t + 10, 2)},
                                       'repeat': {'interval': float(gen.group(4)), 'times': 8}})
                    notes.append(f'{base}: 生成器按 {gen.group(4)} 秒间隔估算，母体阵亡后停止')
    for p in placements:
        for g in groups_of.get(p.get('squad', p['name']), []):
            p.setdefault('groups', []).append(g)
    # Field.route returns the first node's name (<route>_0): the name SetAiRoute and Advance pass.
    used = {g['goal'].get('route') for g in squads.values()} | {c['set_base']['route'] for c in commands}
    routes = {k: v for k, v in field.route_lines.items() if k in used}
    for name, unit in types.types.items():
        if name.startswith(JET_STEMS):
            unit.update(speed=100, sight=4200)
            for w in unit.get('weapons', ()):
                if w['name'].startswith('edf6vc_mk82_'):
                    altitudes = [field.points[p['at']][0][1] for p in placements if p['unit'] == name]
                    unit['altitude'] = sum(altitudes)/len(altitudes)
                    w.update(free_fall=True, targets='ground', interval=.4, reload=3600)
            types.uncertain.setdefault(name, []).append('固定翼按 100 m/s、视野 4200 m 估算，友机按直线突入近似')
    import steel_sim
    strikes = steel_sim.expand(types, placements, points, notes, src, field.route_lines, routes, commands, args.fleet)
    for x, z in points.values():
        bounds = [min(bounds[0], x-10), min(bounds[1], z-10), max(bounds[2], x+10), max(bounds[3], z+10)]
    level = level_block(args)
    curve = support_curve(game)
    if curve:
        level['support_damage_curve'] = curve
    scen = {
        'version': 1, 'name': 'Steel Tide（导出）', 'strikes': strikes,
        'note': '从 tools/steel_tide.py 导出（游戏数据，不入库）。估计字段见同名 .report.json。' + '；'.join(notes[:6]),
        'level': level,
        'intent': {'stance': 'ally_advantage'},
        'map': {'bounds': bounds, 'points': points, 'routes': routes},
        'unit_types': types.types,
        'squads': squads,
        'placements': placements,
        'commands': sorted(commands, key=lambda c: c['time']),
        'victory': {'time_limit': 900, 'on_timeout': 'draw'},
    }
    out = Path(args.out) if args.out else OUT / 'steel_tide.json'
    dump(out, scen)
    dump(out.with_suffix('.report.json'), {'types_estimated': types.uncertain, 'missing_sgos': sorted(set(types.missing)),
                                           'notes': sorted(set(notes))})
    print(f'{len(placements)} placements, {len(types.types)} types; not in Root.cpk (mod / ported models, skipped): '
          f'{", ".join(sorted(set(types.missing)))}')


# ---------------------------------------------------------------------------------------------------------------
# test-range plan


def cmd_plan(args) -> None:
    import gen
    plan = gen.load_plan(args.plan)
    game = open_game()
    types = Types(game)
    placements, notes = [], []
    points = {'player': [0.0, 0.0], 'enemies': [0.0, 400.0], 'vehicles': [0.0, -40.0]}
    for i in range(plan.squads):
        lead, member = gen.GRAND_SOLDIERS
        for k, (path, n) in enumerate(((lead, 1), (member, 5))):
            t = types.get(path, 'friend')
            if t:
                placements.append({'name': f'squad{i}{"_m" if k else ""}', 'side': 'friend', 'unit': t, 'count': n,
                                   'at': [-40.0 + 20 * i, -20.0], 'spread': 8, 'squad': f'squad{i}'})
    for name, n in plan.friends.items():
        t = types.get(f'app:/object/{name}.sgo', 'friend')
        if t:
            placements.append({'name': f'friend_{name}', 'side': 'friend', 'unit': t, 'count': n, 'at': 'vehicles',
                               'spread': 20, 'level': plan.vehicle_level})
    if plan.vehicles:
        notes.append(f'空载具 {sorted(plan.vehicles)} 没有模拟（玩家自己开）')
    w = plan.waves
    if w.enabled:
        t = types.get(f'app:/object/{w.enemy}.sgo', 'enemy')
        if t:
            placements.append({'name': 'waves', 'side': 'enemy', 'unit': t, 'count': w.per_wave, 'at': 'enemies',
                               'spread': 60, 'level': w.level, 'groups': ['waves'],
                               'trigger': {'time': w.first_delay, 'group_below': {'group': 'waves', 'count': w.max_alive}},
                               'repeat': {'interval': w.interval, 'times': 40}})
    for name, n in plan.enemies.items():
        t = types.get(f'app:/object/{name}.sgo', 'enemy')
        if t:
            placements.append({'name': f'enemy_{name}', 'side': 'enemy', 'unit': t, 'count': n, 'at': 'enemies', 'spread': 80})
    if plan.air.enabled:
        notes.append('空战波次没有模拟')
    if plan.scenario:
        notes.append(f'scenario {plan.scenario!r}（大会战）只导出了上面这些，剧本部分没有模拟')
    if not any(p['side'] == 'friend' for p in placements):
        notes.append('这个配置没有友军 NPC：只能配 players 跑「有玩家」')
    scen = {
        'version': 1, 'name': f'测试场 {Path(args.plan).stem}',
        'note': '从测试场配置导出（游戏数据，不入库）：用于和实机同配置对照校准。' + '；'.join(notes),
        'level': level_block(args),
        'map': {'bounds': [-600, -600, 600, 600], 'points': points},
        'unit_types': types.types,
        'placements': placements,
        'victory': {'time_limit': args.time_limit, 'on_timeout': 'draw'},
    }
    out = Path(args.out) if args.out else OUT / f'plan_{Path(args.plan).stem}.json'
    dump(out, scen)
    dump(out.with_suffix('.report.json'), {'types_estimated': types.uncertain, 'missing_sgos': sorted(set(types.missing)),
                                           'notes': notes})


# ---------------------------------------------------------------------------------------------------------------


def cmd_types(args) -> None:
    game = open_game()
    types = Types(game)
    for n in args.names:
        side = 'enemy' if re.match(r'^e\d|giant|ufo|frog|dragon|monster', n, re.I) and not args.friend else 'friend'
        if types.get(f'app:/object/{n}.sgo', 'friend' if args.friend else side) is None:
            print(f'{n}: 游戏里没有这个 SGO', file=sys.stderr)
    out = Path(args.out) if args.out else OUT / 'types.json'
    data = {'unit_types': types.types}
    curve = support_curve(game)
    if curve:
        data['support_damage_curve'] = curve
    dump(out, data)
    dump(out.with_suffix('.report.json'), {'types_estimated': types.uncertain, 'missing_sgos': types.missing})


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)

    def common(p):
        p.add_argument('--out', help='output file (default under build/sim/, untracked)')
        p.add_argument('--difficulty', choices=DIFFICULTIES, default='normal')
        p.add_argument('--progress', type=float, default=0.0, help='0..1: first..last mission')
        p.add_argument('--mission-level', type=float, help='the mission level directly (instead of --progress)')

    p = sub.add_parser('types')
    common(p)
    p.add_argument('names', nargs='+')
    p.add_argument('--friend', action='store_true', help='treat every name as a friend')
    p = sub.add_parser('steel-tide')
    p.add_argument('--fleet', help='a built land battleship bundle, instead of the installed one')
    common(p)
    p = sub.add_parser('plan')
    common(p)
    p.add_argument('plan')
    p.add_argument('--time-limit', type=float, default=600.0)
    p = sub.add_parser('missions')
    common(p)
    p.add_argument('--only', help='mission key prefix, e.g. EDF6/M0')
    p.add_argument('--scenarios', action='store_true', help='also write a skeleton scenario per mission')
    args = ap.parse_args(argv)
    {'types': cmd_types, 'steel-tide': cmd_steel_tide, 'plan': cmd_plan, 'missions': cmd_missions}[args.cmd](args)
    return 0


if __name__ == '__main__':
    sys.exit(main())
