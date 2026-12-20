"""Build private stock campaign overlays and paired edf6sim scenarios from local Root.cpk."""
import argparse
import hashlib
import collections
import json
import math
from pathlib import Path
import re
import struct
import sys

import sim_export as sim
import campaign_geometry
import campaign_levels
import formations as order
import rmpa_legacy
import rootcpk
import sgo

PACKS = [('', 147), ('_DLC1', 19), ('_DLC2', 40)]
# No combat in the interludes. Tutorial shooting targets are not hostile units.
PROTECTED = {'EDF6/M000B', 'EDF6/M031D', 'EDF6/M031E'}
MARK = '// AllForces campaign v1'
TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|//[^\n]*|/\*.*?\*/', re.S)


def clean(text):
    return TOKEN.sub(lambda m: m[0] if m[0].startswith('"') else re.sub('[^\r\n]', ' ', m[0]), text)


def catalog(game):
    seen = set()
    for suffix, size in PACKS:
        def keys(mode):
            table = sgo.load(data=game.read('MISSION', f'MISSIONLIST{suffix}.{mode}.LIST.SGO'))['table']
            return [str(row[2]).upper() for row in table]
        offline = keys('OFFLINE')
        if len(offline) != size or set(offline) != set(keys('ONLINE')):
            raise ValueError(f'Unexpected mission list {suffix}')
        for i, key in enumerate(offline):
            if key in seen or not re.fullmatch(r'EDF6(?:_DLC)?/[A-Z0-9_]+', key):
                raise ValueError(key)
            seen.add(key)
            yield key, i / (size - 1)


def arguments(src, pos):
    start = src.index('(', pos) + 1
    left = start
    depth = 0
    for m in re.finditer(r'"(?:\\.|[^"\\])*"|[(),]', src[start:]):
        t = m[0]
        if depth == 0 and t in (',', ')'):
            end = start + m.start()  # offsets are relative to the initial opening parenthesis
            if left != start or t != ')' or src[left:end].strip():
                yield left, end
            if t == ')':
                return
            left = end + 1
        depth += int(t == '(') - int(t == ')')
    raise ValueError('unterminated creation call')


def story_calls(text):
    """Extract event conditions, mission outcomes and story commands, ignoring parentheses in dialogue."""
    src = clean(text)
    protected = r'Factor_\w+|Mission\w+|PlayVoice\w*|SetAiRoute\w*|internal_CreateEvent|SetPlayerControlMaskFlags|CreatePlayer\w*|Map'
    for m in re.finditer(r'\b(' + protected + r')\s*\(', src):
        yield m[1], tuple(src[a:b].strip() for a,b in arguments(src, m.start()))


# Only overrides that passed a second simulation with the corrected navigation.
TUNING = {
    'EDF6/M004': 'relief',
    'EDF6/M022_5': 'reinforce',
    'EDF6/M049_5': 'relief',
    'EDF6/M095B': 'reinforce',
    'EDF6/M097': 'reinforce',
    'EDF6/M049_8': 'reinforce',
    'EDF6/M081B': 'reinforce',
    'EDF6_DLC/RM013B': 'relief',
    'EDF6_DLC/M314': 'relief',
    'EDF6_DLC/M315': 'relief',
}


# Native overload signature -> level argument(s), after the original spawn edits.
LEVEL_SLOTS = {
    ('CreateEnemy',4):(2,), ('CreateEnemy2',4):(2,),
    ('CreateEnemyGroup',6):(4,), ('CreateEnemyGroupUG',6):(4,),
    ('CreateEnemyGroup_Area',5):(3,), ('CreateFlyingEnemyGroup_Area',5):(3,),
    ('CreateEnemyGroup_Area_Spawn',6):(3,), ('CreateEnemyGroup_Spawn',7):(4,),
    ('CreateFlyingEnemyGroup_OnRoute',6):(4,), ('CreateFlyingEnemyGroup_Area_Route',6):(4,),
    ('CreateEnemy_FollowerGroup',7):(5,), ('CreateEnemySquad',8):(3,6),
    ('CreateFlyingEnemySquad_Area',7):(2,5), ('DropBoat_SetCrew',6):(1,4),
    ('EDF6_TimeShip_CreatePodCrue',5):(3,), ('SetEnemyGenerator',7):(3,), ('SetEnemyGenerator',8):(4,),
}


def reserve(fn,a):
    return fn == 'CreateFriendSquad' and len(a)==7 and a[1]=='12.0f' and a[4:]==['3','1.0f','false']


def remake(key, text, points, repeat, tuning=None):
    tuning = TUNING.get(key) if tuning is None else tuning
    if MARK in text:
        raise ValueError('expected stock script')
    if key in PROTECTED:
        # Keep target count, camera, voice timing and clear script intact.
        limit = re.search(r'\bSetPlayerMoveSpeedLimit\s*\(\s*(1\.5)\b', clean(text))
        text = text[:limit.start(1)] + ('2.5' if key.endswith('E') else '2.0') + text[limit.end(1):]
        return MARK + '\n' + text, {'protected': True, 'assets': []}
    src = clean(text)
    edits, assets, groups, allies, singles = [], set(), [], [], []
    player = None
    for fn, a, pos in sim.calls(src, sim.CREATE + '|EDF6_TimeShip_CreatePodCrue|DropBoat_SetCrew'):
        if not a or sim.is_definition(a):
            continue
        pt = a[0].strip('"')
        if fn == 'CreatePlayer' and pt in points:
            player = (pos, pt)
        if fn == 'CreateFriendSquad' and len(a) >= 7 and pt in points and re.match(
                r'"app:/object/ai(?:armysoldier|heavyarmor|palewing)', a[2], re.I) and a[4].isdigit():
            allies.append((pos, a))
        if fn in ('CreateEnemy', 'CreateEnemy2') and pt in points and len(a) >= 2 and '.sgo' in a[1].lower():
            singles.append((pos, pt, a))
        if (key, fn) in [('EDF6/M047', 'EDF6_TimeShip_CreatePodCrue'),('EDF6/RM019_5','DropBoat_SetCrew')]:
            idx = 2 if key == 'EDF6/M047' else 3
            if a[idx].isdigit():
                groups.append((pos, idx, int(a[idx]), fn))
        if not (re.fullmatch(r'Create(?:Flying)?Enemy(?:Group|Squad)\w*', fn) or fn == 'SetEnemyGenerator'):
            continue
        idx = max((j + 1 for j, arg in enumerate(a) if '.sgo' in arg.lower()), default=0)
        if idx and idx < len(a) and a[idx].isdigit() and int(a[idx]) > 0:
            groups.append((pos, idx, int(a[idx]), fn))
    pressure = sum(n for _, _, n, _ in groups) + len(singles)
    # Keep original objects, route chains and group references. Only change ordinary infantry slots.
    line = order.SQUAD
    roster = collections.Counter()
    delta = 0
    for i, (pos, a) in enumerate(allies):
        team = order.WING if 'palewing' in a[2].lower() else line[(i + repeat) % len(line)]
        if 'heavyarmor' in a[2].lower():
            team = order.HEAVY
        spans = list(arguments(src, pos))
        for idx, name in [(2, team.leader), (3, team.member)]:
            assets.add(name)
            edits.append((*spans[idx], f' "app:/object/{name}.sgo"'))
        edits.append((*spans[4], f' {team.size - 1}'))
        delta += team.size - 1 - int(a[4])
        roster[team.leader] += 1
    added = 0
    for i, (pos, idx, count, fn) in enumerate(groups):
        # Preserve branch, area, spawn schedule, encounter state and generator interval.
        ratio = .15 if pressure >= 200 else .25 if pressure >= 60 else .35
        if repeat:
            ratio *= (1.5 if (i + repeat) % 3 == 0 else .85)
        extra = min(12, max(1, round(count * ratio)))
        if tuning == 'pressure':
            extra += min(10, max(1, round(count * .2)))
        edits.append((*list(arguments(src, pos))[idx], f' {count + extra}'))
        added += extra

    def after(pos, code):
        # Do not splice a reinforcement into a script-owned group (indexing and death triggers).
        if src.rfind('AddGroupObjectBegin',0,pos) > src.rfind('AddGroupObjectEnd',0,pos):
            pos = src.index('AddGroupObjectEnd',pos)
        end = src.index(';', pos) + 1
        edits.append((end, end, '\n\t' + code))

    if player:
        # Reserve at the actual deployment point. Keep scripted escorts separate from free squads.
        pos, pt = player
        reserve = order.formation('班')[0].teams if pressure >= 75 else (order.HEAVY if repeat % 2 else order.RIFLE,)
        reserve = list(reserve)
        while delta + sum(t.size for t in reserve) <= 0:
            reserve.append(order.RIFLE)
        if repeat and len(reserve) >= 3:
            reserve[-1] = order.WING if repeat % 2 else order.HEAVY
        # On revisiting a battlefield, split off a flanking element at an existing
        # friendly deployment. Never borrow an enemy, late reinforcement or cutscene point.
        nearby = []
        for slot, a in allies:
            at = a[0].strip('"')
            if slot < pos or re.search(r'\bvoid\s+\w+\s*\(',src[pos:slot]):
                continue
            if 20 <= math.dist(points[pt],points[at]) <= 95:
                nearby.append(at)
        if tuning == 'relief':
            reserve.extend(order.SQUAD)
        if tuning == 'reinforce':
            reserve.append(order.WING)
        for index, team in enumerate(reserve):
            start = nearby[(repeat+index)%len(nearby)] if nearby and repeat and index%2==0 else pt
            assets.update((team.leader, team.member))
            roster[team.leader] += 1
            delta += team.size
            after(pos, f'CreateFriendSquad("{start}", 12.0f, "app:/object/{team.leader}.sgo", '
                       f'"app:/object/{team.member}.sgo", {team.size - 1}, 1.0f, false);')
    if key == 'EDF6/M029_2':
        for match in re.finditer(r'\b30\s*\*\s*ratio\b',src):
            edits.append((match.start(),match.end(),'36*ratio'))
    if key == 'EDF6/M204':
        at = re.search(r'\bCreateEnemy\s*\(\s*points\[i\]', src).start()
        after(at, '\n\tif (i % 4 == 0) CreateEnemyGroup(points[i], 8.0f, "app:/object/e606_shellfish_ace.sgo", 1, 1, false);')
        added = 3
    if not added and singles:
        # Small escort on a boss / single-unit wave. Never duplicate a boss or its script handle.
        pos, pt, a = singles[0]
        escort = 'e667_spider_medium' if repeat % 2 else 'e650_giantant01'
        assets.add(escort)
        added = min(8, 3 + len(singles) // 4)
        after(pos, f'CreateEnemyGroup("{pt}", 15.0f, "app:/object/{escort}.sgo", {added}, 1.0f, false);')
    wait = re.search(r'\bWaitPreload\s*\(', src).start()
    edits.append((wait, wait, ''.join(f'Preload("app:/object/{x}.sgo", -1);\n\t' for x in sorted(assets)
                                      if f'app:/object/{x}.sgo' not in src[:wait].lower())))
    for start, end, replacement in sorted(edits, reverse=True):
        text = text[:start] + replacement + text[end:]
    return MARK + '\n' + text, dict(ally_delta=delta, enemy_delta=added, teams=roster, assets=sorted(assets),
                                    map_visit=repeat + 1, groups=len(groups), converted=len(allies))



def coords(v):
    return [round(struct.unpack('>f', v[i])[0], 3) for i in (0, 2)]


def geography(raw):
    tree, _ = rmpa_legacy.decode6(raw)
    points, areas, routes, elevations = {}, {}, {}, {}
    for section in tree['points']['list']:
        for group in section['items']:
            for p in group['items']:
                points.setdefault(p['name'], coords(p['pos']))
                elevations.setdefault(p['name'],struct.unpack('>f',p['pos'][1])[0])
    for sec in tree['shapes']['list']:
        for group in sec['items']:
            for shape in group['items']:
                for data in shape['data']:
                    xy = coords(data['v0'])
                    radius = abs(struct.unpack('>f', data['f30'])[0])
                    for name in (shape['name'], group['name']):
                        if name:
                            areas.setdefault(name, []).append((xy, min(radius, 300)))
    for sec in tree['routes']['list']:
        for wp in sec['wps']:
            if wp['name']:
                areas.setdefault(wp['name'], [(coords(wp['pos']),0)])
        # Script SetAiRoute references a named entry waypoint, not necessarily
        # the name of the container shared by several disjoint paths.
        for i, wp in enumerate(sec['wps']):
            if not wp['name'] or wp['name']=='名無し':
                continue
            path, seen = [], set()
            while i not in seen and 0 <= i < len(sec['wps']):
                seen.add(i)
                node = sec['wps'][i]
                path.append(coords(node['pos']))
                if not node['links']:
                    break
                i = node['links'][0]
            routes.setdefault(wp['name'],path)
        for route in sec['routes']:
            if route['idx']:
                routes.setdefault(route['name'],[coords(sec['wps'][i]['pos']) for i in route['idx']])
                areas.setdefault(route['name'], [(coords(sec['wps'][route['idx'][0]]['pos']), 0)])
    return points, areas, routes, elevations


def phases(src):
    """Follow editor event registrations, retaining waits and enemy survival predicates."""
    starts = list(re.finditer(r'\bvoid\s+(__\w+_game_event_usercode|Main_usercode)\s*\(', src))
    edges = collections.defaultdict(list)
    issues = collections.Counter()
    for i, m in enumerate(starts):
        body = src[m.end():starts[i+1].start() if i+1 < len(starts) else len(src)]
        links = list(re.finditer(r'internal_CreateEvent\s*\(\s*"([^"]+)"', body))
        for j, link in enumerate(links):
            block = body[link.end():links[j+1].start() if j+1 < len(links) else len(body)]
            waits = re.findall(r'Factor_Wait(?:NC)?\s*\(\s*([\d.]+)', block)
            threshold = re.search(r'Factor_TeamObjectCount\s*\(\s*TEAM_ID_ENEMY\s*,\s*(\d+)', block)
            limit = int(threshold[1])+1 if threshold else None
            if 'Factor_AllEnemyDestroy' in block:
                limit = 1
            unknown = set(re.findall(r'Factor_(\w+)', block)) - {'Wait', 'WaitNC', 'AllEnemyDestroy'}
            if threshold:
                unknown.discard('TeamObjectCount')
            issues.update(unknown)
            wait = max([float(t) for t in waits] + [5 if unknown else 0])
            edges[m[1]].append((link[1] + '_usercode', wait, limit))
    times = {'Main_usercode': (0, None), '__0000_game_event_usercode': (0, None)}
    todo = collections.deque(times)
    while todo:
        parent = todo.popleft()
        for child, delay, limit in edges[parent]:
            t, inherited = times[parent]
            t += delay
            if child not in times or times[child][0] > t:
                times[child] = (t, limit if limit else inherited)
                todo.append(child)
    return starts, times, issues


def inline_spawns(src):
    """Expand known non-recursive wrappers at their call sites for simulation only."""
    edits = []
    for name, (params, body, span) in sim.script_functions(src).items():
        if name not in {'SetAnchorGenerator','TimeshipIncoming','AnkerIncoming','startingAnker','HiveSetUp','CREATE_TANK'}:
            continue
        edits.append((*span,''))
        for _, args, pos in sim.calls(src,name):
            if span[0] <= pos < span[1] or len(args) != len(params):
                continue
            bind = dict(zip(params,args))
            value = re.sub(r'"[^"]*"|\b\w+\b', lambda m: bind.get(m[0],m[0]),body)
            edits.append((pos,list(arguments(src,pos))[-1][1]+1,value))
    for lo,hi,value in sorted(edits,reverse=True):
        src = src[:lo]+value+src[hi:]
    return src


def scenario(key, text, geo, progress, types, helpers, args):
    src = inline_spawns(clean(text))
    points, areas, routes, elevations = geo
    starts, times, issues = phases(src)
    own = {k: v for k, v in sim.script_functions(src).items() if re.fullmatch(sim.CREATE, k)}
    known = {**helpers, **own}
    constants, strings = sim.constants(src), sim.string_constants(src)
    if key == 'EDF6/M029_2':
        constants['ratio'] = .25  # first UpdateEnemyGenerator call
        issues['later_generator_updates_omitted'] += 1
    player = None
    places, units, used = [], {}, {}
    # These carriers enter from outside the combat area. Without a moving
    # transport model, use their closest authored waypoint to the player.
    if key in ('EDF6/M013_5','EDF6/M070'):
        points = points.copy()
        start = re.search(r'CreatePlayer\s*\(\s*"([^"]+)"',src)
        paths = dict(re.findall(r'(\w+)\.SetAiRoute\s*\(\s*"([^"]+)"',src))
        for var,pt in re.findall(r'(\w+)\s*=\s*CreateEnemy\s*\(\s*"([^"]+)"\s*,\s*"[^"]*carrier[^"]*"',src,re.I):
            path = routes.get(paths.get(var))
            if path and pt in points and start and start[1] in points:
                anchor = points[start[1]]
                candidates = list(path)
                for a,b in zip(path,path[1:]):
                    dx,dz = b[0]-a[0], b[1]-a[1]
                    t = ((anchor[0]-a[0])*dx+(anchor[1]-a[1])*dz)/max(dx*dx+dz*dz,1e-9)
                    t = max(0.,min(1.,t))
                    candidates.append([a[0]+t*dx,a[1]+t*dz])
                points[pt] = min(candidates,key=lambda xy: math.dist(xy,anchor))
                issues['carrier_route_projection'] += 1
    positions = {}
    for m in re.finditer(r'(\w+)\s*=\s*Create(?:Enemy2?|Neutral)\s*\(\s*"([^"]+)"', src):
        if m[2] in points:
            positions[m[1]] = [(points[m[2]],0)]
    for m in re.finditer(r'(\w+)\s*=\s*(\w+)\.GetPartsObject', src):
        if m[2] in positions:
            positions[m[1]] = positions[m[2]]
    for m in re.finditer(r'AddGroupObjectBegin\(\);((?:(?!AddGroupObjectBegin).)*?)\b(\w+)\s*=\s*AddGroupObjectEnd',src,re.S):
        for i,pt in enumerate(re.findall(r'CreateEnemy2?\s*\(\s*"([^"]+)"',m[1])):
            if pt in points:
                positions[f'{m[2]}[{i}]'] = [(points[pt],0)]
    indexes = collections.Counter()
    for m in re.finditer(r'(\w+)\s*\+=\s*CreateEnemy2?\s*\(\s*"([^"]+)"',src):
        if m[2] in points:
            positions[f'{m[1]}[{indexes[m[1]]}]'] = [(points[m[2]],0)]
        indexes[m[1]] += 1
    for m in re.finditer(r'Object\s+(\w+)\s*=\s*(\w+\[\d+\])\s*;',src):
        if m[2] in positions:
            positions[m[1]] = positions[m[2]]
    for m in re.finditer(r'(\w+)\s*=\s*\w+\.EDF6_GrandMother_EnemyWarpOut\s*\(\s*(-?\d+)\s*,\s*(-?\d+)',src):
        positions[m[1]] = [([int(m[2]),int(m[3])],0)]
        issues['warp_projected'] += 1
    arrays = {m[1]:re.findall(r'"([^"]+)"',m[2]) for m in re.finditer(r'array<string>\s*(\w+)\s*=\s*\{([^}]+)\}',src)}
    drop = None
    previous = None
    generator_site = None
    for fn, a, pos in sim.calls(src, sim.CREATE+'|EDF6_TimeShip_CreatePodCrue|DropBoat_SetCrew'):
        # Transporter and its cargo are mission props, not hostile combatants.
        # The surrogate remains on foot; vehicle possession is script-controlled.
        if fn == 'CreateTransporter':
            issues['player_transport_not_piloted'] += 1
            continue
        if fn == 'CreateEnemy' and any('e611_timeship_light.sgo' in arg.lower() for arg in a):
            statement = re.sub(r'\s+', '', src[pos:src.index(';',pos)]).lower()
            if all(t in statement for t in ('.setinvincible(true)','.setacceptencount(false)')):
                issues['cinematic_flyby'] += 1
                continue
        adj = -1 if reserve(fn,a) else int((fn,len(a)) in LEVEL_SLOTS)
        if fn == 'CreateDropship' and len(a)>1:
            drop = a[1]
        if fn == 'DropBoat_SetCrew' and drop:
            fn, a = 'CreateEnemySquad', [drop,'8',*a]
        if fn == 'EDF6_TimeShip_CreatePodCrue':
            fn = 'SetEnemyGenerator'
        if not a or any(lo <= pos < hi for _, _, (lo, hi) in own.values()):
            continue
        if fn.startswith('CreatePlayer') and a[0].strip('"') in points:
            player = player or a[0].strip('"')
        phase = next((m[1] for m in reversed(starts) if m.start() < pos), 'Main_usercode')
        tm, limit = times.get(phase, (0, None))
        for f, b, via in sim.expand(fn, a, known, sim.CREATE):
            row = sim.roster_entry(f, b, constants, strings)
            if not row or not b:
                continue
            if row['estimated']:
                issues['estimated_roster_calls'] += 1
            if phase not in times:
                issues['unresolved_event'] += 1
            name = b[0].strip('"')
            if f == 'CreateEnemy_FollowerGroup':
                b = b[1:]
                name = b[0].strip('"')
            if name == 'area_name' and key == 'EDF6/M052':
                names = re.findall(r'area_name\s*=\s*"([^"]+)"',src[:pos])
                name = names[-1 if args.difficulty == 'inferno' else -2]
            refs = []
            if f.startswith('SetEnemyGenerator'):
                handle = re.search(r'(\w+(?:\[(?:\d+|i)\])?)\s*\.\s*$', src[max(0,pos-100):pos])
                if handle and handle[1].endswith('[i]'):
                    generator_site = [v[0] for k,v in positions.items() if k.startswith(handle[1][:-2])]
                    row['units'] = [(u,n*len(generator_site)) for u,n in row['units']]
                    issues['conditional_group_activation'] += 1
                elif key == 'EDF6/M029_6' and (handle and handle[1]=='generator1_01' or
                        not handle and 'generator1_01.' in src[src.rfind(';',0,pos)+1:pos]):
                    # The only assignment to that object is commented out in stock.
                    issues['unassigned_generator'] += 1
                    continue
                elif name in positions:
                    generator_site = positions[name]
                elif handle:
                    generator_site = positions.get(handle[1], [])
                elif re.search(r'CreateEnemy2?\s*\(',src[src.rfind(';',0,pos)+1:pos]):
                    generator_site = previous
                refs = generator_site or []
                issues['generator_one_wave'] += 1
            elif name in areas and ('Area' in f or name not in points):
                refs = areas[name]
            elif name in points:
                spread = sim.value(b[1], constants) if len(b)>1 and re.search('Group|Squad', f) else 0
                refs = [(points[name], abs(spread or 0))]
            elif key in ('EDF6/M203','EDF6/M204') and name == 'points[i]':
                array = re.search(r'array<string>\s*points\s*=\s*\{([^}]+)\}',src)
                names = re.findall(r'"([^"]+)"',array[1])
                if args.difficulty not in ('hardest','inferno'):
                    names = names[:int(re.search(r'int count\s*=\s*(\d+)',src[array.end():])[1])]
                if key == 'EDF6/M204' and f == 'CreateEnemyGroup':
                    names = names[::4]
                refs = [(points[n],0) if n in points else areas[n][0] for n in names]
                row['units'] = [(u, n*len(refs)) for u,n in row['units']]
            elif name.endswith('[i]') and name[:-3] in arrays:
                names = arrays[name[:-3]]
                if name == 'tank_list[i]':
                    names = names[0 if 'v505' in b[1].lower() else 1::2]
                refs = [(points[n],0) for n in names if n in points]
                row['units'] = [(u,n*len(refs)) for u,n in row['units']]
            elif name == 'm_create_point':
                names = re.findall(r'FlyingGeneratorControl\s+\w+\([^,]+,\s*"([^"]+)"',src)
                if not names:
                    issues['unused_generator_class'] += 1
                    continue
                refs = [(points[n],0) for n in names if n in points]
                row['units'] = [(u,n*len(refs)) for u,n in row['units']]
            if not refs:
                issues['missing_location:' + f] += 1
                continue
            if not f.startswith('SetEnemyGenerator'):
                previous = refs
                var = re.search(r'(\w+)\s*=\s*$', src[max(0,pos-100):pos])
                if var:
                    positions[var[1]] = refs
            for path, n in row['units']:
                t = types.get(path, row['side'])
                if n <= 0:
                    issues['nonpositive_count'] += 1
                    continue
                if not t:
                    issues['missing_unit:' + sim.stem(path)] += 1
                    continue
                spec = types.types[t]
                # An airborne carrier's eye was previously embedded inside taller buildings.
                # Keep actual placement height above the player's starting ground plane.
                if (spec.get('flying') and spec.get('passive') and name in elevations and player in elevations
                        and re.search('carrier|timeship|transport', t)):
                    height = round(elevations[name]-elevations[player],1)
                    if height > spec.get('altitude',0):
                        t = f'{t}_alt{height:g}'
                        spec = dict(spec,altitude=height)
                        issues['airborne_height'] += 1
                units[t] = spec
                for j, (xy, spread) in enumerate(refs):
                    count = (int(n) + len(refs)-1-j)//len(refs)
                    if not count:
                        continue
                    label = 'u' + str(len(places))
                    used[label] = xy
                    if hasattr(args,'adjust'):
                        args.adjust.append(adj)
                        if campaign_levels.wave_slot(fn,a,LEVEL_SLOTS) is not None:
                            args.waves.append(label)
                    trigger = {'time': tm}
                    if limit and any(p['side']=='enemy' and p['trigger']['time'] < tm for p in places):
                        trigger['group_below'] = {'group': 'prior' + str(tm), 'count': limit}
                        for p in places:
                            if p['side']=='enemy' and p['trigger']['time'] < tm and trigger['group_below']['group'] not in p['groups']:
                                p['groups'].append(trigger['group_below']['group'])
                    if hasattr(args, 'scale_sites') and row['side'] == 'enemy':
                        # Preserve native spawn category for MultiSlot before dropping AC details.
                        if f.startswith('SetEnemyGenerator'):
                            args.scale_sites[label] = 'generator'
                        elif ('Group' in f or 'Squad' in f) and not (len(row['units']) > 1 and path == row['units'][0][0]):
                            args.scale_sites[label] = 'group'
                    places.append(dict(name=label, at=label, side=row['side'], unit=t, count=count,
                                       level=max(.01,row['level']), spread=spread, trigger=trigger,
                                       squad=f's{pos}_{j}', groups=[]))
    if not player:
        raise ValueError(key + ' no player position')
    used['start'] = points[player]
    x,z = zip(*used.values())
    pad = max([p['spread'] for p in places]+[100])+40
    bounds = [min(x)-pad,min(z)-pad,max(x)+pad,max(z)+pad]
    units['operator'] = dict(hp=args.armor, speed=6, radius=.5, sight=args.range, scaling='player',
                             weapons=[dict(name='rifle', damage=args.dps/10, magazine=60, interval=.1,
                                           reload=2, range=args.range, speed=550, spread_deg=args.spread)])
    scene = dict(version=1, name=key, level=dict(difficulty=args.difficulty, progress=progress),
                 map=dict(bounds=bounds, points=used), unit_types=units, placements=places,
                 sim=dict(grid_cell=max(5,math.ceil(max(bounds[2]-bounds[0],bounds[3]-bounds[1])/800))),
                 players=[dict(name='operator', unit='operator', at='start', policy=args.policy, retreat_hp=.3)],
                 victory=dict(time_limit=900, on_timeout='draw'),
                 note='RMPA XZ projection. Estimated timing and weapons. Combat only. See report.json.')
    return scene, dict(issues=issues, delayed=sum(p['trigger']['time']>0 for p in places),
                       forces={side:sum(p['count'] for p in places if p['side']==side) for side in ('enemy','friend')})



def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False), encoding='utf8')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--game', default=rootcpk.DEFAULT_GAME)
    p.add_argument('--policy',choices=('sweep','focus_threat','follow_main','hold'),default='sweep')
    p.add_argument('--difficulty', choices=sim.DIFFICULTIES, default='hard')
    for k,v in [('armor',2000),('dps',600),('range',220),('spread',.8)]:
        p.add_argument('--'+k, type=float, default=v)
    args = p.parse_args()
    if not all(math.isfinite(v) and v > 0 for v in [args.armor,args.dps,args.range,args.spread]):
        p.error('positive finite player parameters required')
    game = rootcpk.Game(args.game)
    types = sim.Types(game)
    out = sim.OUT / 'campaign'
    helpers = sim.script_functions(clean(game.read('MISSION','ASCOMMON.H').decode('utf-8-sig')))
    visits = collections.Counter()
    archives = [game]+[rootcpk.Game(game.root,n+'.cpk') for n in ('Chunk01','Chunk02')]
    geometry = {}
    report = {}
    for key,progress in catalog(game):
        folder = 'MISSION/'+key
        stock = game.read(folder, 'MISSION.AC').decode('utf-8-sig')
        geo = geography(game.read(folder,'MISSION.RMPA'))
        m = re.search(r'\bMap\s*\(\s*"([^"]+)"',clean(stock))
        mac = m[1].lower() if m else key
        changed, info = remake(key, stock, geo[0], visits[mac])
        if list(story_calls(stock)) != list(story_calls(changed)):
            raise ValueError(f'{key}: protected story calls changed')
        visits[mac] += 1
        info['map'] = mac
        report[key] = info

        for asset in info['assets']:
            game.read('OBJECT', asset.upper()+'.SGO')
        if mac not in geometry:
            archive = next(h for h in archives if ('MAP',mac.split('/')[-1].upper()) in h._keys)
            geometry[mac] = campaign_geometry.buildings(archive,mac)
        for version, source in [('stock',stock), ('rework',changed)]:
            scene, info[version] = scenario(key,source,geo,progress,types,helpers,args)
            x,z,X,Z = scene['map']['bounds']
            scene['map']['obstacles'] = [b for b in geometry[mac] if x<=b['center'][0]<=X and z<=b['center'][1]<=Z]
            info['buildings'] = len(scene['map']['obstacles'])
            write_json(out/version/(key.replace('/','_')+'.json'),scene)
        if not info.get('protected'):
            info['enemy_delta'] = info['rework']['forces']['enemy'] - info['stock']['forces']['enemy']
            info['ally_delta'] = info['rework']['forces']['friend'] - info['stock']['forces']['friend']
            for side in ('friend','enemy'):
                if info['rework']['forces'][side] <= info['stock']['forces'][side]:
                    raise ValueError(f'{key}: no increase for {side}')
        rules = campaign_levels.LEVELS.get(key,{})
        changed = campaign_levels.apply(changed,rules,sys.modules[__name__],geo[0])
        if list(story_calls(stock)) != list(story_calls(changed)):
            raise ValueError(f'{key}: protected story calls changed during calibration')
        info['level_rules'] = rules
        dest = out/'Mods'/folder/'MISSION.AC'
        dest.parent.mkdir(parents=True,exist_ok=True)
        dest.write_bytes(changed.encode('utf-8-sig'))
        info['sha256'] = hashlib.sha256(dest.read_bytes()).hexdigest()
        print(key,info.get('ally_delta'),info.get('enemy_delta'),info['rework']['forces'], flush=True)
    write_json(out/'report.json', dict(missions=report, estimates=types.uncertain, player=vars(args)))


if __name__ == '__main__':
    main()
