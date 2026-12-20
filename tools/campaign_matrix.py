"""Independent, budgeted campaign screening. Never writes game files."""
import argparse
import collections
from concurrent.futures import ThreadPoolExecutor
import csv
import hashlib
import json
import math
from pathlib import Path
import random
import re
import subprocess
import tempfile
from types import SimpleNamespace

import campaign_rework as cr
import campaign_report
import campaign_levels

ROOT = cr.sim.OUT / 'campaign'
OUT = ROOT / 'matrix'
DIFF = cr.sim.DIFFICULTIES
# EDF6Coop multislot/src/spawn.cpp. Fixed objectives, ships and individual bosses never scale.
MOBILE = set("""GiantAnt GiantAntEX GiantSpider GiantSpiderEX GiantBee GiantBeeEX GiantDango
EDF6_GiantDangoLarge Humanoid_Basic EDF6_Martian EDF6_Merman EDF6_ShellFish EDF6_SpinnerUfo
EDF6_Venus EDF6_SquidSmall EDF6_Berserker_TypeA EDF6_Berserker_Middle EDF6_Berserker_TypeBommer
EDF6_Berserker_Large EDF6_Berserker_TypeGrapple EDF6_Berserker_TypeShooter UfoSmall507 UfoSmall515
DragonSmall Nephila Monster501 Monster504 EDF6_FlyingDyno Deiroi""".split())
SKILLS = {'novice': (.65, 1.8), 'regular': (1., 1.), 'veteran': (1.25, .7), 'expert': (1.55, .45)}
# hp, burst DPS, range, speed, blast radius, policy
ROLES = {
    'ranger': (1., 1., 220, 6, 0, 'sweep'),
    'wing': (.65, 1.4, 130, 12, 0, 'sweep'),
    'raider': (.9, 1.1, 360, 5, 9, 'focus_threat'),
    'fencer': (1.5, 1.2, 180, 5, 0, 'sweep'),
    'medic': (1., .7, 160, 7, 0, 'follow_main'),
}


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def prepare():
    game = cr.sim.open_game()
    profile = Path(game.root) / 'Mods-AllForces'
    cfg = profile / 'DEFAULTPACKAGE/CONFIG.SGO'
    modes = cr.sgo.load(data=cfg.read_bytes() if cfg.exists() else game.read('DEFAULTPACKAGE','CONFIG.SGO'))['ModeList']
    ini = profile / 'Plugins/EDF6Coop.ini'
    settings = ini.read_text(encoding='utf-8-sig',errors='replace') if ini.exists() else ''
    extra = not re.search(r'(?im)^\s*ExtraEnemies\s*=\s*0\b',settings)
    report = read(ROOT/'report.json')
    helpers = cr.sim.script_functions(cr.clean(game.read('MISSION','ASCOMMON.H').decode('utf-8-sig')))
    types = cr.sim.Types(game)
    types.get(campaign_levels.INTERCEPT,'enemy')
    types.get(campaign_levels.HEAVY,'enemy')
    for unit in campaign_levels.COVER:
        if not types.get(unit,'friend'):
            raise ValueError(unit)
    cr.write_json(OUT/'specialists.json',{unit:types.types[unit] for unit in (*campaign_levels.COVER,campaign_levels.INTERCEPT,campaign_levels.HEAVY)})
    classes = {}
    index = {}
    for i,(key,progress) in enumerate(cr.catalog(game)):
        meta = report['missions'][key]
        if meta.get('protected'):
            continue
        pack = 0 if i < 147 else 1 if i < 166 else 2
        name = key.replace('/','_')
        index[key] = dict(pack=pack, progress=progress, name=name, number=i-[0,147,166][pack]+1)
        folder = 'MISSION/'+key
        geo = cr.geography(game.read(folder,'MISSION.RMPA'))
        data = (ROOT/'Mods'/folder/'MISSION.AC').read_bytes()
        if hashlib.sha256(data).hexdigest()!=meta['sha256']:
            raise ValueError(key)
        # Rebuild unscaled calls for parsing; reject any drift between the actual
        # game script, difficulty table and generated scenario.
        base,_ = cr.remake(key,game.read(folder,'MISSION.AC').decode('utf-8-sig'),geo[0],meta['map_visit']-1)
        script = campaign_levels.apply(base,campaign_levels.LEVELS.get(key,{}),cr,geo[0])
        if data != script.encode('utf-8-sig'):
            raise ValueError(f'{key}: regenerate the campaign before preparing the matrix')
        data = base.encode('utf-8-sig')
        # Only these branches currently have difficulty-specific placement decoding.
        levels = ['hard']
        if key in ('EDF6/M203','EDF6/M204'):
            levels.append('hardest')
        if key=='EDF6/M052':
            levels.append('inferno')
        for diff in levels:
            args = SimpleNamespace(**{**report['player'],'difficulty':diff,'scale_sites':{},'adjust':[],'waves':[]})
            scene,_ = cr.scenario(key,data.decode('utf-8-sig'),geo,progress,types,helpers,args)
            scale = []
            for pl in scene['placements']:
                kind = args.scale_sites.get(pl['name'])
                if not kind:
                    continue
                unit = pl['unit']
                if unit not in classes:
                    classes[unit] = (types._load('OBJECT',unit) or {}).get('xgs_scene_object_class')
                if kind=='generator' or classes[unit] in MOBILE:
                    scale.append(pl['name'])
            scene['map']['obstacles'] = read(ROOT/'rework'/(name+'.json'))['map']['obstacles']
            index[key]['intercept'] = geo[0][campaign_levels.intercept_point(geo[0],scene['map']['points']['start'])]
            scene['sites'] = scale
            scene['adjust'] = args.adjust
            scene['waves'] = args.waves
            cr.write_json(OUT/'rework'/(name+'_'+diff+'.json'),scene)
    cr.write_json(OUT/'index.json',dict(missions=index, modes=[m[7] for m in modes[:6]], extra=extra))
    print('prepared',len(index),'ExtraEnemies',extra,flush=True)





def scale_count(n, players):
    return n if players<=4 else (n*(players+1)+2)//5


def preset(index, key, mode, diff, skill, roles, source_dir=None, calibrate=False, override=None):
    meta = index['missions'][key]
    source = 'hard'
    if key in ('EDF6/M203','EDF6/M204') and diff in ('hardest','inferno'):
        source = 'hardest'
    if key=='EDF6/M052' and diff=='inferno':
        source = 'inferno'
    scene = read((source_dir or OUT/'rework')/(meta['name']+'_'+source+'.json'))
    double = False
    if not calibrate:
        # NPC-only simulations share the offline branch, without a player proxy.
        branch = ('solo' if mode=='npc' else mode)+'/'+diff
        rate = campaign_levels.LEVELS.get(key,{}).get(branch,1.) if override is None else override
        double = campaign_levels.unpack(rate)[1] == -1
        if campaign_levels.unpack(rate)[1] in (6,8,9):
            scene['point']=meta['intercept']
            unit=campaign_levels.INTERCEPT if campaign_levels.unpack(rate)[1]==6 else campaign_levels.HEAVY
            scene['unit_types'][unit]=read(OUT/'specialists.json')[unit]
            scene['sites'].append('intercept')
        if campaign_levels.unpack(rate)[1] in (4,5,7):
            types = read(OUT/'specialists.json')
            scene['unit_types'].update({unit:types[unit] for unit in campaign_levels.COVER})
        campaign_levels.adjust(scene,rate)
        if mode=='npc':
            for name, squad in list(scene.get('squads',{}).items()):
                if squad['goal']['kind']=='follow' and (name.startswith('cover') or '_relief' in name):
                    del scene['squads'][name]
    waves = set(scene.pop('waves',[]))
    if double:
        for pl in scene['placements']:
            if pl['name'] in waves:
                pl['count'] *= 2
    scene['sim'].update(spawn_snap=20.0, campaign_clearance=True, followup_seconds=2700)
    if key in ('EDF6/RM090B','EDF6_DLC/M503'):
        # Resolve narrow passages at the street entrances in these dense layouts.
        scene['sim']['grid_cell'] = 3
    online = mode.startswith('net')
    n = int(mode[3:]) if online else int(mode=='solo')
    row = index['modes'][2*meta['pack']+int(online)][DIFF.index(diff)]
    factor = row[1][min(4,max(1,n))-1]
    scene['level'].update(difficulty=diff, level_range=row[0], enemy_durability_factor=row[3][0],
                          online_factor=factor, ally_durability_factor=row[4][0], ally_attack_factor=row[4][1])
    if isinstance(row[6],list):
        scene['level']['support_ui_table'] = row[6]
    scene['knobs'] = dict(enemy_damage=row[3][1]*factor)
    # Use a conservative exposed target radius rather than a human-sized hitbox
    # for structures and giant enemies without an explicit SGO radius.
    for unit, spec in scene['unit_types'].items():
        if spec.get('scaling') != 'enemy' or 'radius' in spec:
            continue
        if re.search('carrier|timeship|transport|grandmother|monster[a0-9]|radon|mothership',unit):
            spec['radius'] = 5.
        elif re.search('nest|generator|anchor|anthill|capsule|spidernet',unit):
            spec['radius'] = 2.
    sites = set(scene.pop('sites'))
    for pl in scene['placements']:
        if index['extra'] and pl['name'] in sites:
            pl['count'] = scale_count(pl['count'],n)
    # Approximate progression and proficiency independently. A role is a proxy, not a loadout export.
    t = meta['progress']
    lv = row[0][0]*(1-t)+row[0][1]*t
    power = (lv/40)**.83
    dmg, error = SKILLS[skill]
    scene['players'] = []
    scene['unit_types'].pop('operator')
    x,z = scene['map']['points']['start']
    for i in range(n):
        role = roles[i%len(roles)]
        hp,dps,r,speed,blast,policy = ROLES[role]
        name = f'player_{i+1}_{role}'
        interval = 1.5 if blast else .1
        weapon = dict(name=role,damage=600*power*dmg*dps*interval,magazine=4 if blast else 60,
                      interval=interval,reload=2,range=r,speed=200 if blast else 550,
                      spread_deg=.8*error,blast_radius=blast,friendly_fire=bool(blast))
        scene['unit_types'][name] = dict(hp=2000*hp*power,speed=speed,sight=r,scaling='player',
            weapons=[weapon],flying=role=='wing',altitude=6 if role=='wing' else 0,
            revives=n>1,down=dict(bleedout=45,max_downs=2) if n>1 else None)
        scene['players'].append(dict(name=name,unit=name,at=[x+3*(i%3),z-3*(i//3)],policy=policy,retreat_hp=.3))
    if n:
        scene['victory']['enemy'] = [dict(kind='players_dead')]
    return scene


def interval(wins,n):
    # Descriptive Wilson range for triage, not a sequential hypothesis test.
    z = 1.96
    p = wins/n
    center = (p+z*z/(2*n))/(1+z*z/n)
    radius = z*math.sqrt(p*(1-p)/n+z*z/(4*n*n))/(1+z*z/n)
    return max(0,center-radius), min(1,center+radius)


# Each act has a release after a peak. These are design choices, not measured outcomes.
ACTS = ('rssshtsshp', 'rsshtshshp', 'rsshtshhhp')
BANDS = {'r':('relief',.85,1.), 's':('standard',.55,.85), 't':('relief',.85,1.),
         'h':('hard',.30,.60), 'p':('peak',.10,.40)}


def pacing(meta):
    pack, number = meta['pack'], meta['number']
    count = cr.PACKS[pack][1]
    if number==count:
        return BANDS['p']
    if number==2 and pack==0:
        return BANDS['r']
    if count-number==1:
        return BANDS['h']
    return BANDS[ACTS[pack][(number-1)%10]]


def band(meta, mode, diff, skill):
    name,lo,hi = pacing(meta)
    if mode=='npc':
        return (0.,1.)
    shift = (.14,.07,0.,-.08,-.15)[DIFF.index(diff)] + dict(novice=-.12,regular=0,veteran=.08,expert=.14)[skill]
    return round(min(.90,max(.03,lo+shift)),3),round(max(.20,min(1.,hi+shift)),3)


def judge(mod,n,target):
    if mod.get('unresolved', mod['draw'])/n >= .4:
        return 'timeout'
    if target==(0.,1.):
        return 'diagnostic'
    if n<6:
        return 'uncertain'
    lo,hi = target
    c,d = interval(mod['friend'],n)
    if c>hi:
        return 'easier'
    if d<lo:
        return 'harder'
    if lo<=c and d<=hi:
        return 'in_band'
    return 'uncertain'


def run(scene, seed, runs, exe, digest):
    data = json.dumps(scene,ensure_ascii=False,separators=(',',':')).encode()
    token = hashlib.sha256(digest+f'{seed}/{runs}/'.encode()+data).hexdigest()
    path = OUT/'cache'/(token+'.json')
    if path.exists():
        return read(path)
    with tempfile.TemporaryDirectory(dir=OUT) as temp:
        src = Path(temp)/'case.json'
        dest = Path(temp)/'result.json'
        src.write_bytes(data)
        proc = subprocess.run([exe,'run',src,'--players','on' if scene['players'] else 'off',
                               '--runs',str(runs),'--jobs','1','--seed',str(seed),'--json',dest],
                              stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
        if proc.returncode:
            raise ValueError(scene['name']+proc.stderr.decode(errors='replace'))
        result = read(dest)['summaries'][0]
        values = {k:round(result['win'][k]*runs) for k in ['friend','enemy','draw']}
        for k in ('over_window','unresolved','duration','player_damage_share','lost.friend.total','survivors.friend','first_contact'):
            v = result['metrics'].get(k,{}).get('mean')
            if v is not None:
                values[k] = v*runs
        if result['hotspots']:
            values['hotspot'] = result['hotspots'][0]
        cache = Path(temp)/'entry.json'
        cr.write_json(cache,values)
        cache.replace(path)
        return values


def plan(keys, full):
    modes = ['npc','solo']+[f'net{i}' for i in range(1,9)]
    for i,key in enumerate(keys):
        if full:
            for diff in DIFF:
                for mode in modes:
                    for skill in (['regular'] if mode=='npc' else SKILLS):
                        yield key,mode,diff,skill
        else:
            yield key,'solo','hard','regular'
            yield key,f'net{1+i%8}',DIFF[i%5],list(SKILLS)[(i//8)%4]
            if i%5==0:
                yield key,'npc','hard','regular'


def analyze(args):
    index = read(OUT/'index.json')
    rules = read(args.intents) if args.intents else {}
    keys = args.mission or list(index['missions'])
    for key in [*keys,*rules]:
        if key not in index['missions']:
            raise ValueError(key)
    roles = args.roles.split(',')
    if set(roles)-ROLES.keys():
        raise ValueError(roles)
    exe = cr.sim.REPO/'sim/target/release/edf6sim.exe'
    digest = hashlib.sha256(exe.read_bytes()).digest()
    (OUT/'cache').mkdir(exist_ok=True)
    tasks = list(plan(keys,args.full))
    if args.mode or args.difficulty or args.skill:
        tasks = [(k,m,d,s) for k in keys for m in (args.mode or ['solo'])
                 for d in (args.difficulty or ['hard']) for s in (args.skill or ['regular'])
                 if m!='npc' or s=='regular']
    replay = {}
    if args.replay:
        with args.replay.open(encoding='utf-8-sig') as f:
            for r in csv.DictReader(f):
                task = tuple(r[k] for k in ('mission','mode','difficulty','skill'))
                if int(r['seed']) != args.seed or r['roles'] != args.roles:
                    raise ValueError('Replay requires matching seed and roles')
                replay[task] = int(r['runs'])
        if sum(replay.values()) > args.budget:
            raise ValueError('Increase budget to cover the replay')
        tasks = [t for t,n in replay.items() if n]
    tasks = list(dict.fromkeys(tasks))
    if not tasks:
        raise ValueError('No applicable scenarios')
    random.Random(args.seed).shuffle(tasks)
    def target(task):
        key,mode,diff,skill = task
        rule = rules.get(key,{})
        for name in [f'{mode}/{diff}/{skill}', f'{mode}/{diff}',mode,diff,'default']:
            if name in rule:
                lo,hi = rule[name]
                if not 0<=lo<=hi<=1:
                    raise ValueError(rule)
                return lo,hi
        return band(index['missions'][key],mode,diff,skill)

    def work(item):
        task,offset,count = item
        key,mode,diff,skill = task
        scene = preset(index,key,mode,diff,skill,roles)
        if mode=='npc' and not any(p['side']=='friend' for p in scene['placements']):
            return task,None
        return task,run(scene,args.seed+offset,count,exe,digest)
    results = {}
    skipped = set()
    spent = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        queue = tasks
        while queue and spent+1<=args.budget:
            batch = []
            available = args.budget-spent
            for task in queue:
                n = results.get(task,{}).get('runs',0)
                chunk = min(max(args.pilot,n),replay.get(task,args.max_runs)-n,available)
                if chunk:
                    batch.append((task,n,chunk))
                    available -= chunk
                if not available:
                    break
            if not batch:
                break
            for (_,_,chunk),(task,values) in zip(batch,pool.map(work,batch)):
                if values is None:
                    skipped.add(task)
                    continue
                spent += chunk
                state = results.setdefault(task,dict(runs=0,rework=collections.Counter()))
                state['runs'] += chunk
                if 'hotspot' in values:
                    state['rework_peak'] = values.pop('hotspot')
                state['rework'].update(values)
                state['status'] = judge(state['rework'],state['runs'],target(task))
            def priority(task):
                v = results[task]
                lo,hi = target(task)
                rate = v['rework']['friend']/v['runs']
                return (v['runs'], -max(lo-rate,rate-hi))
            queue = sorted([t for t,v in results.items() if (replay or v['status']=='uncertain') and v['runs']<replay.get(t,args.max_runs)],
                           key=priority)
            print('simulations',spent,'cases',len(results),flush=True)
    rows = []
    for task in sorted(tasks,key=lambda t:(index['missions'][t[0]]['pack'], index['missions'][t[0]]['number'],t[1:])):
        key,mode,diff,skill = task
        row = dict(pack=index['missions'][key]['pack'],number=index['missions'][key]['number'],mission=key,mode=mode,difficulty=diff,skill=skill,intent=pacing(index['missions'][key])[0],target=target(task),
                   status='no_allies' if task in skipped else 'not_sampled',runs=0,seed=args.seed,roles=args.roles)
        if task in results:
            state = results[task]
            n = state['runs']
            row.update(status=state['status'],runs=n)
            for name,value in state['rework'].items():
                row['rework_'+name] = round(value/n,4)
            row['rework_peak'] = state.get('rework_peak','')
            row['rework_ci'] = tuple(round(x,3) for x in interval(state['rework']['friend'],n))
        rows.append(row)
    with (OUT/(args.output+'.csv')).open('w',encoding='utf-8-sig',newline='') as f:
        writer = csv.DictWriter(f,fieldnames=list(dict.fromkeys(k for row in rows for k in row)))
        writer.writeheader()
        writer.writerows(rows)
    campaign_report.render(OUT/(args.output+'.csv'))
    print(collections.Counter(row['status'] for row in rows))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--replay',type=Path)
    parser.add_argument('--prepare',action='store_true')
    parser.add_argument('--mission',action='append')
    parser.add_argument('--full',action='store_true')
    parser.add_argument('--mode',action='append',choices=['npc','solo']+[f'net{i}' for i in range(1,9)])
    parser.add_argument('--difficulty',action='append',choices=DIFF)
    parser.add_argument('--skill',action='append',choices=SKILLS)
    parser.add_argument('--roles',default=','.join(ROLES))
    parser.add_argument('--intents',type=Path)
    parser.add_argument('--output',default='independent')
    for name,value in [('jobs',6),('seed',1),('budget',2400),('pilot',2),('max-runs',32)]:
        parser.add_argument('--'+name,type=int,default=value)
    opts = parser.parse_args()
    if min(opts.jobs,opts.pilot,opts.max_runs,opts.seed)<1 or opts.budget<2 or not re.fullmatch(r'[\w-]+',opts.output):
        parser.error('invalid budget, output or run settings')
    if opts.prepare:
        prepare()
    else:
        analyze(opts)
