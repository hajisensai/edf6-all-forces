"""Campaign-specific spawn levels shared by the AC generator and the offline simulator."""
import copy
import json
import math
from pathlib import Path
import re

INTERCEPT = 'e605_spinnerufo'
HEAVY = 'e602_berserker_middle_mg'
COVER = ('n605_aiarmysoldier_blazer_leader','n605_aiarmysoldier_blazer')

TABLE = Path(__file__).with_name('campaign_levels.json')
LEVELS = json.loads(TABLE.read_text(encoding='utf8'))
DIFFICULTIES = ('easy', 'normal', 'hard', 'hardest', 'inferno')
BEGIN = '// AllForces levels begin'
END = '// AllForces levels end'


def rates(factor):
    if isinstance(factor,bool) or not 0.12 <= factor <= 4.0 or round(factor, 2) != factor:
        raise ValueError(factor)
    return factor, min(4.0, int(100 / factor + 0.5) / 100)


def unpack(rule):
    if not isinstance(rule,list):
        return rule,0
    factor,extra = rule
    if extra not in (-1,1,2,3,4,5,6,7,8,9):
        raise ValueError(rule)
    return factor,extra


def reinforce(scene,extra):
    """Repeat up to a squad of free reserve teams; keep mission-owned actors unique."""
    if extra<=0:
        return
    point = scene.pop('point',None)
    if extra in (6,8,9):
        scene['placements'].insert(0,dict(name='intercept',at=point,side='enemy',unit=INTERCEPT if extra==6 else HEAVY,
                                          count={6:16,8:18,9:4}[extra],level=1,spread=35,squad='intercept'))
        scene['adjust'].insert(0,1)
        return
    if extra in (4,5,7):
        if extra in (5,7):
            for unit in COVER:
                scene['unit_types'][unit+'_escort'] = dict(scene['unit_types'][unit],speed=8.)
        i = scene['adjust'].index(-1)
        at = scene['placements'][i]['at']
        add = []
        for j in range(9 if extra==7 else 3):
            squad = 'cover'+str(j)
            for unit,count in zip(COVER,(1,3)):
                if extra in (5,7):
                    unit += '_escort'
                add.append(dict(name='cover'+str(len(add)),at=at,side='friend',unit=unit,
                                count=count,level=1,spread=12,squad=squad))
            scene.setdefault('squads',{})[squad] = {'goal':{'kind':'follow'}}
        scene['placements'][i:i] = add
        scene['adjust'][i:i] = [-1]*len(add)
        return
    places,flags = [],[]
    prior = None
    ordinal = 0
    for pl,flag in zip(scene['placements'],scene['adjust'],strict=True):
        if flag == -1 and pl['squad'] != prior:
            prior = pl['squad']
            ordinal += 1
            for i in range(min(extra,2) if ordinal<=3 else 0):
                for src in scene['placements']:
                    if src['squad']==prior:
                        q = copy.deepcopy(src)
                        q['name'] += f'_relief{i}'
                        q['squad'] += f'_relief{i}'
                        if extra==3:
                            scene.setdefault('squads',{})[q['squad']] = {'goal':{'kind':'follow'}}
                        places.append(q)
                        flags.append(-1)
        places.append(pl)
        flags.append(flag)
    scene['placements'],scene['adjust'] = places,flags


def adjust(scene, factor):
    """Only generated reserves and native hostile level arguments participate."""
    factor,extra = unpack(factor)
    reinforce(scene,extra)
    enemy, reserve = rates(factor)
    for pl, kind in zip(scene['placements'], scene.pop('adjust'), strict=True):
        pl['level'] *= {1: enemy, -1: reserve, 0: 1.0}[kind]


def wave_slot(fn,args,slots):
    # Only small native waves. Never duplicate leaders, named actors or bosses.
    if not (fn.startswith(('CreateEnemyGroup','CreateFlyingEnemyGroup')) or fn=='SetEnemyGenerator'):
        return None
    indices = slots.get((fn,len(args)))
    if indices:
        idx = indices[0]-1
        if args[idx].isdigit() and 1<=int(args[idx])<=20:
            return idx
    return None


def functions(rules):
    body = [BEGIN]
    for slot, name in enumerate(('AFEnemyLevel', 'AFReserveLevel','AFReserveCopies')):
        dtype = 'int' if slot==2 else 'float'
        body.extend([f'{dtype} {name}()', '{'])
        for label, factor in sorted(rules.items()):
            mode, diff = label.split('/')
            if diff not in DIFFICULTIES or not re.fullmatch(r'solo|net[1-8]', mode):
                raise ValueError(label)
            cond = '!IsOnlineMode()' if mode == 'solo' else f'IsOnlineMode() && PlayerCount() == {mode[3:]}'
            factor,extra = unpack(factor)
            value = str(extra) if slot==2 else f'{rates(factor)[slot]:.2f}f'
            body.append(f'    if ({cond} && GetDifficulty() == MISSION_DIFFICULTY_{diff.upper()}) return {value};')
        body.extend(['    return 0;' if slot==2 else '    return 1.0f;', '}'])
    if any(unpack(v)[1]==-1 for v in rules.values()):
        body.extend(['int AFWaveMultiplier()', '{', '    if (AFReserveCopies() == -1) return 2;', '    return 1;', '}'])
    return '\n'.join(body+[END])+'\n'


def intercept_point(points, start):
    return min(points, key=lambda key: abs(math.dist(points[key],start)-320))


def apply(text, rules, cr, points=None):
    if not rules:
        return text
    src = cr.clean(text)
    if BEGIN in text or 'AFEnemyLevel' in src or 'AFReserveLevel' in src:
        raise ValueError('already adjusted')
    edits = []
    kinds = {unpack(value)[1] for value in rules.values()}
    cover = kinds.intersection((4,5,7))
    assets = list(COVER) if cover else []
    if 6 in kinds:
        assets.append(INTERCEPT)
    if kinds.intersection((8,9)):
        assets.append(HEAVY)
    if assets:
        wait = re.search(r'\bWaitPreload\s*\(',src).start()
        edits.append((wait,wait,''.join(f'Preload("app:/object/{unit}.sgo", -1);\n' for unit in assets)))
    ordinal = 0
    copies = min(2,max((unpack(v)[1] for v in rules.values() if unpack(v)[1]<4),default=0))
    for fn, args, pos in cr.sim.calls(src, cr.sim.CREATE+'|DropBoat_SetCrew|EDF6_TimeShip_CreatePodCrue'):
        if cr.sim.is_definition(args):
            continue
        reserve = cr.reserve(fn, args)
        slots = (5,) if reserve else cr.LEVEL_SLOTS.get((fn,len(args)),())
        if not slots:
            continue
        spans = list(cr.arguments(src,pos))
        count = wave_slot(fn,args,cr.LEVEL_SLOTS)
        if count is not None and any(unpack(v)[1]==-1 for v in rules.values()):
            a,b = spans[count]
            edits.append((a,b,'('+text[a:b]+') * AFWaveMultiplier()'))
        if reserve:
            ordinal += 1
            if kinds.intersection((6,8,9)) and ordinal==1:
                start = next(a[0].strip('"') for _,a,_ in cr.sim.calls(src,'CreatePlayer'))
                point = intercept_point(points,points[start])
                if '"' in point or '\\' in point:
                    raise ValueError('invalid point name')
                for kind in sorted(kinds.intersection((6,8,9))):
                    unit,count = {6:(INTERCEPT,16),8:(HEAVY,18),9:(HEAVY,4)}[kind]
                    edits.append((pos,pos,f'if (AFReserveCopies() == {kind}) {{ CreateEnemyGroup("{point}", 35.0f, "app:/object/{unit}.sgo", {count}, AFEnemyLevel(), true); }}\n'))
            if cover and ordinal==1:
                squad = (f'CreateFriendSquad({args[0]}, 12.0f, "app:/object/{COVER[0]}.sgo", '
                         f'"app:/object/{COVER[1]}.sgo", 3, AFReserveLevel(), false).SetAiFollow(GetPlayerObject(0));')
                for kind in sorted(cover):
                    call = squad if kind==4 else squad.replace('.SetAiFollow(','.SetAiMoveSpeed(2.0f).SetAiFollow(')
                    edits.append((pos,pos,f'if (AFReserveCopies() == {kind}) {{\n'+(call+'\n')*(9 if kind==7 else 3)+'}\n'))
            if copies and ordinal<=3:
                left,right = spans[5]
                tail = src.index(';',right)+1
                call = text[pos:left]+'('+text[left:right]+') * AFReserveLevel()'+text[right:tail]
                code = []
                for i in range(copies):
                    if any(unpack(value)[1]==3 for value in rules.values()):
                        code.append('if (AFReserveCopies() == 3) { '+call[:-1]+'.SetAiFollow(GetPlayerObject(0)); } else ')
                    code.append(f'if (AFReserveCopies() < 4 && AFReserveCopies() >= {i+1}) {{ {call} }}\n')
                edits.append((pos,pos,''.join(code)))
        for idx in slots:
            begin, end = spans[idx]
            arg = args[idx]
            if not arg or arg.lower() in ('true','false') or '"' in arg:
                raise ValueError((fn,idx,arg))
            # Keep all comments and expressions, including casts, in their original locations.
            helper = 'AFReserveLevel' if reserve else 'AFEnemyLevel'
            edits.append((begin,end,'('+text[begin:end]+') * '+helper+'()'))
    for start,end,value in sorted(edits,reverse=True):
        text = text[:start]+value+text[end:]
    if not edits:
        raise ValueError('no matching spawns')
    return text.rstrip('\r\n')+'\n'+functions(rules)
