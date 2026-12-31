"""Local map data and a data-only, shareable mission format. Never import scripts."""
from __future__ import annotations

import base64
import functools
import json
import math
from pathlib import Path
import re
import struct
import uuid

import allforces_launch
import catalog
import gen
import modfiles
import rmpa
import rmpa_legacy as codec
import testhub
from i18n import tr

NPC = {'AiArmySoldier_AF': '突击步兵', 'AiArmySoldier_SN': '狙击步兵', 'AiArmySoldier_SG': '霰弹步兵',
       'AiPaleWing_LR': '飞翼小队', 'AiHeavyArmor_SC': '剑兵 · SC', 'AiHeavyArmor_SMC': '剑兵 · SMC',
       'AiHeavyArmor_SP': '剑兵 · SP', 'n605_AiArmySoldier_Blazer': '布雷札小队'}
ENEMIES = {s: label for s, label, _, lift, _ in catalog.STOCK_ENEMIES if lift < gen.WAVE_LIFT_MOST}
SITE = re.compile(r'[a-zA-Z0-9_-]{1,48}')
MAP = re.compile(r'\bMap\s*\(\s*"(app:/map/[\w-]+\.mac)"\s*,\s*"([\w-]*)"', re.I)
START = re.compile(r'\bCreatePlayer\s*\(\s*"([^"]+)"')
FILES = ('MISSION.AC', 'MISSION.JSON', 'MISSION.RMPA')
SPAWN = re.compile(r'(?:(\w+)\s*=\s*)?\bCreate(Enemy2?|Friend|EnemyGroup(?:UG)?(?:_Area)?(?:_Spawn)?|'
                   r'FlyingEnemyGroup_Area|FriendGroup|FriendSquad|EnemySquad|FlyingEnemySquad_Area|'
                   r'LieutenantSquad|EscapeSquad)\s*\(\s*"([^"]+)"\s*,'
                   r'\s*(?:[^,;"()]+\s*,\s*)?"app:/object/([\w-]+)\.sgo"([^;]*);', re.I)
ROUTE = re.compile(r'\.SetAiRoute(?:Navigate|_DeleteWheneDone)?\s*\(\s*"([^"]+)"')
ASSIGNED = re.compile(r'\bSetAiRoute\s*\(\s*(\w+)\s*,\s*"([^"]+)"|'
                      r'\b(\w+)\s*\.SetAiRoute(?:Navigate|_DeleteWheneDone)?\s*\(\s*"([^"]+)"')


@functools.lru_cache(maxsize=2)
def _game(root: str) -> gen.Game:
    return gen.Game(root)


def clean_script(game: gen.Game, source: str) -> str:
    raw = game.read('MISSION/EDF6/' + source, 'MISSION.AC')
    return re.sub(r'//[^\n]*|/\*.*?\*/', '', raw.decode('utf-8-sig', 'replace'), flags=re.S)


@functools.lru_cache(maxsize=2)
def sites(root: str) -> dict[str, gen.Site]:
    game = _game(root)
    found = {s.source: s for s in gen.SITES}
    # One pass over the archive, not a directory listing scanning the full index per mission.
    entries = {(d.upper(), n.upper()) for d, n in game.cpk.index if n.upper() in FILES}
    for d, n in sorted(entries):
        name = d.split('/')[-1].upper()
        if (n != 'MISSION.AC' or d != 'MISSION/EDF6/' + name or (d, 'MISSION.RMPA') not in entries
                or name in found or not SITE.fullmatch(name) or (d, 'MISSION.JSON') not in entries):
            continue
        text = clean_script(game, name)
        match, start = MAP.search(text), START.search(text)
        if not match or not start:
            continue
        tree, _ = codec.decode6(game.read(d, 'MISSION.RMPA'))
        if not any(p['name'] == start[1] for sec in tree['points']['list']
                   for group in sec['items'] for p in group['items']):
            continue
        found[name] = gen.Site(name, match[1], match[2], name + ' · ' + Path(match[1]).stem)
    return found


def catalog_data(root: str) -> dict:
    return {'sites': {k: s.label for k, s in sites(root).items()}, 'enemy': ENEMIES, 'npc': NPC}


def xyz(raw: tuple) -> list[float]:
    return [round(struct.unpack('>f', x)[0], 2) for x in raw[:3]]


def terrain(root: str, site: gen.Site, player: list) -> dict:
    """Top-down coverage and approximate floor from the local navigation polygons."""
    import hkfile
    import numpy as np
    from PIL import Image, ImageDraw

    # The player and route guide query world 0, i.e. the human mesh.
    path = Path(allforces_launch.plugins_dir(root)).parent / 'MAP' / (Path(site.map).stem.upper() + '.NAVMESH_H.HKT')
    blob = path.read_bytes() if path.is_file() else _archives(root).read_stock(path.name)
    if not blob:
        return {}
    variants = hkfile.read(blob).root.value['namedVariants'].target
    parts = []
    for i in range(variants.count):
        if not variants[i]['name'].target.text().startswith('NavMesh'):
            continue
        nav = variants[i]['variant'].target.value
        if not nav['faces'].target or not nav['faces'].target.count:
            continue
        vs = np.frombuffer(nav['vertices'].target.data, '<f4').reshape(-1, 4)
        faces = np.frombuffer(nav['faces'].target.data, '<i4').reshape(-1, 4)
        edges = np.frombuffer(nav['edges'].target.data, '<i4').reshape(-1, 5)
        parts.append((vs[edges[:, 0], :3], faces[:, 0], faces[:, 2] & 65535))
    if not parts:
        return {}
    low = np.min([v.min(axis=0) for v, _, _ in parts], axis=0)
    high = np.max([v.max(axis=0) for v, _, _ in parts], axis=0)
    width = 448
    step = float(max(high[0] - low[0], high[2] - low[2], 1)) / (width - 1)
    grid = Image.new('I', (width, width), -32768)
    draw = ImageDraw.Draw(grid)
    polygons = []
    for vertices, starts, counts in parts:
        pixels = np.rint((vertices[:, [0, 2]] - low[[0, 2]]) / step).astype('i4').tolist()
        heights = np.add.reduceat(vertices[:, 1], starts) / counts
        for pos, size, y in zip(starts.tolist(), counts.tolist(), heights.tolist()):
            if size >= 3 and math.isfinite(y):
                polygons.append((abs(y - player[1]), y, pos, size, pixels))
    # At overlapping levels choose the one closest to the player's starting floor.
    for _, y, pos, size, pixels in sorted(polygons, key=lambda x: -x[0]):
        draw.polygon([tuple(p) for p in pixels[pos:pos + size]], fill=max(-32767, min(32767, round(y * 10))))
    return {'x': float(low[0]), 'z': float(low[2]), 'step': step, 'width': width,
            'data': base64.b64encode(np.asarray(grid, dtype='<i2').tobytes()).decode('ascii')}


@functools.lru_cache(maxsize=1)
def _archives(root: str):
    import make_map_underlay
    return make_map_underlay.Maps(root)


def _paths(tree: dict) -> tuple[dict, list]:
    """Both Object and ObjectGroup SetAiRoute use a waypoint name, not a route group
    (EDF+1C2320 / 1C6210 call 6F7E60, which checks each waypoint's +14 string).
    Only draw real edges. One route group can contain many disconnected paths."""
    paths, edges = {}, []
    for sec in tree['routes']['list']:
        nodes = sec['wps']
        positions = [xyz(n['pos']) for n in nodes]
        seen = set()
        for route in sec['routes']:
            for i in route['idx']:
                if not 0 <= i < len(nodes):
                    continue
                for j in nodes[i]['links']:
                    key = min(i, j), max(i, j)
                    if 0 <= j < len(nodes) and key not in seen:
                        edges.append([positions[i], positions[j]])
                        seen.add(key)
                name = nodes[i]['name']
                if not name or name in paths:
                    continue
                # For the coloured reference trace only the unambiguous connected
                # segment, never choose a random fork or follow a cycle indefinitely.
                path, visited, current = [], set(), i
                while current not in visited:
                    visited.add(current)
                    path.append(positions[current])
                    options = [j for j in nodes[current]['links'] if 0 <= j < len(nodes) and j not in visited]
                    if len(options) != 1:
                        break
                    current = options[0]
                paths[name] = path
    return paths, edges


def _references(text: str, points: dict, areas: dict, paths: dict) -> list:
    refs, bindings = [], {}
    for match in SPAWN.finditer(text):
        var, kind, point, unit, tail = match.groups()
        lower = kind.lower()
        area = '_area' in lower
        pos = (areas if area else points).get(point)
        if pos is None:
            continue
        count = 1
        if 'group' in lower or 'squad' in lower:
            # Squad count is followers only. The separately created leader adds one.
            index = 3 if lower == 'enemysquad' else 2 if 'squad' in lower else 1
            fields = tail.partition(')')[0].split(',')
            raw = fields[index].strip() if index < len(fields) else ''
            count = int(raw) + int('squad' in lower) if raw.isdecimal() else None
        direct = ROUTE.search(tail)
        ref = {'pos': pos, 'side': 'enemy' if 'enemy' in lower else 'npc', 'unit': unit,
               'count': count, 'area': area, 'route': paths.get(direct[1], []) if direct else []}
        refs.append(ref)
        if var:
            bindings.setdefault(var, []).append(ref)
    for m in ASSIGNED.finditer(text):
        objects = bindings.get(m[1] or m[3], [])
        if len(objects) == 1 and not objects[0]['route']:
            objects[0]['route'] = paths.get(m[2] or m[4], [])
    return refs


def scene(root: str, source: str) -> dict:
    site = sites(root)[source]
    game = _game(root)
    text = clean_script(game, source)
    tree, _ = codec.decode6(game.read('MISSION/EDF6/' + source, 'MISSION.RMPA'))
    points = {p['name']: xyz(p['pos']) for sec in tree['points']['list'] for group in sec['items'] for p in group['items']}
    player = points[START.search(text)[1]]
    areas = {s['name']: xyz(s['data'][0]['v0']) for sec in tree['shapes']['list']
             for group in sec['items'] for s in group['items'] if s['data']}
    paths, edges = _paths(tree)
    refs = _references(text, points, areas, paths)
    return {'player': player, 'points': list(points.values()), 'refs': refs, 'routes': edges,
            'terrain': terrain(root, site, player)}


def validate(plan: dict) -> dict:
    def require(ok: bool) -> None:
        if not ok:
            raise ValueError(tr('方案格式、坐标、单位或波次数量不合法', 'Invalid plan, position, unit or wave count.'))

    def point(p: list) -> None:
        require(type(p) is list and len(p) == 3 and all(type(v) in (int, float) and -20000 <= v <= 20000 for v in p))

    require(type(plan) is dict and set(plan) == {'v', 'title', 'site', 'player', 'waves'}
            and type(plan['v']) is int and plan['v'] == 1)
    require(type(plan['title']) is str and plan['title'].strip() and len(plan['title']) <= 60 and plan['title'].isprintable())
    require(type(plan['site']) is str and SITE.fullmatch(plan['site']) is not None)
    point(plan['player'])
    require(type(plan['waves']) is list and len(plan['waves']) <= 64)
    total = 0
    for w in plan['waves']:
        require(type(w) is dict and set(w) == {'side', 'unit', 'pos', 'route', 'at', 'count', 'radius', 'speed', 'repeat', 'gap'})
        require(w['side'] in ('enemy', 'npc') and type(w['unit']) is str and w['unit'] in (NPC if w['side'] == 'npc' else ENEMIES))
        point(w['pos'])
        require(type(w['route']) is list and len(w['route']) <= 32)
        for p in w['route']:
            point(p)
        for key, lo, hi in [('at', 0, 3600), ('count', 1, 12 if w['side'] == 'npc' else 64),
                            ('radius', 0, 150), ('repeat', 1, 20), ('gap', 1, 600)]:
            require(type(w[key]) is int and lo <= w[key] <= hi)
        require(type(w['speed']) in (int, float) and .1 <= w['speed'] <= 3)
        total += w['count'] * w['repeat']
    require(total <= 512)
    return plan


def vector(p: list) -> tuple:
    return tuple(struct.pack('>f', x) for x in (*p, 0))


def compile_plan(site: gen.Site, original: bytes, plan: dict) -> tuple[str, bytes]:
    validate(plan)
    tree, _ = codec.decode6(original)
    points, routes, nodes, events, resources = [], [], [], [], set()

    def add(name: str, pos: list) -> None:
        x, y, z = pos
        points.append(dict(id=len(points), name=name, namelen=len(name), pos=vector(pos),
                           face=vector([x, y, z + 10]), props={'items': []}))

    add('AF_Player', plan['player'])
    for i, w in enumerate(plan['waves']):
        name, unit = f'AF_{i}', w['unit']
        add(name, w['pos'])
        route = ''
        if w['route']:
            path = [w['pos'], *w['route']]
            ids = list(range(len(nodes), len(nodes) + len(path)))
            routes.append(dict(i0=-1, name=name + '_R', namelen=len(name) + 2, idx=ids))
            for j, p in enumerate(path):
                label = f'{name}_W{j}'
                # Stock routes link each adjacent pair both ways. Indices are
                # section-wide, but links must stop at this wave's endpoints.
                neighbors = ids[max(0, j - 1):j] + ids[j + 1:j + 2]
                nodes.append(dict(index=ids[j], links=neighbors, id=1000 + ids[j], name=label,
                                  namelen=len(label), pos=vector(p), props={'items': [('rmpa_float_WayPointWidth', '-1')]}))
            route = f'.SetAiRoute("{name}_W0").SetAiMoveSpeed({w["speed"]:.2f})'
        body = f'app:/object/{unit}.sgo'
        radius, count = w['radius'], w['count']
        resources.add(body)
        if w['side'] == 'npc' and count == 1:
            call = f'CreateFriend("{name}", "{body}", 1.0, false)'
        elif w['side'] == 'npc':
            leader = f'app:/object/{unit}_Leader.sgo'
            resources.add(leader)
            call = f'CreateFriendSquad("{name}", {radius}, "{leader}", "{body}", {count - 1}, 1.0, false)'
        else:
            call = f'CreateEnemyGroup("{name}", {radius}, "{body}", {count}, 1.0, true)'
        for j in range(w['repeat']):
            events.append((w['at'] + j * w['gap'], f'\t{call}{route};'))
    lines, previous = [], 0
    for at, call in sorted(events, key=lambda e: e[0]):
        if at > previous:
            lines.append(f'\tWait({at - previous}.0);')
        lines.append(call)
        previous = at
    tree['routes']['list'] = [dict(i0=-1, name='', namelen=0, routes=routes, wps=nodes)]
    tree['points']['list'] = [dict(i0=-1, name='', namelen=0, items=[dict(i0=-1, name='AF', namelen=2, items=points)])]
    data = codec.encode6(tree)
    layout = gen.Layout(rmpa.Point('AF_Player', tuple(plan['player']), (0, 0, 1)), [], [])
    blank = gen.Plan(site=site.source, vehicles={}, waves=gen.Waves(enabled=False))
    return gen.script(blank, layout, arena=site, resources=tuple(resources), events=tuple(lines)), data


def _destinations(root: str) -> tuple[Path, Path]:
    plugins = Path(allforces_launch.plugins_dir(root))
    folder = plugins.parent / 'MISSION' / 'EDF6' / gen.RANGE_MISSION
    return folder, plugins / gen.EDITOR_BACKUP


def _hashes(data: dict) -> dict:
    return {n: modfiles.sha256(data[n]) for n in FILES}


def _snapshot(data: dict) -> dict:
    return {n: base64.b64encode(data[n]).decode('ascii') for n in FILES}


def _read(snapshot: dict, hashes: dict) -> dict:
    data = {n: base64.b64decode(snapshot[n], validate=True) for n in FILES}
    if _hashes(data) != hashes:
        raise ValueError(tr('地图备份校验失败', 'Map backup checksum mismatch'))
    return data


def _changed() -> ValueError:
    return ValueError(tr('测试场已被其他程序修改，保留原文件和备份。请先核对测试场。',
                         'Test Range changed externally. Original files and backup were kept. Check the range first.'))


def _range(folder: Path) -> dict:
    if not (folder / gen.MARKER).is_file():
        raise ValueError(tr('先安装全军出击的测试场', 'Install the All Forces test range first.'))
    return {n: (folder / n).read_bytes() for n in FILES}


def recover(root: str) -> None:
    """Rollback interrupted multi-file writes before loading the range. Every write
    and deletion targets a fixed local filename, independent of a shared plan."""
    folder, backup = _destinations(root)
    saved = modfiles.load_json(str(backup), {})
    if 'pending' not in saved:
        return
    pending = saved.pop('pending')
    previous = _read(pending['previous'], saved['active'])
    live = _range(folder)
    for n, digest in _hashes(live).items():
        if digest not in (saved['active'][n], pending['target'][n]):
            raise _changed()
    for n in FILES:
        if live[n] != previous[n]:
            modfiles.atomic_write(str(folder / n), previous[n])
    if pending['first']:
        backup.unlink()
    else:
        modfiles.save_json(str(backup), saved)


def apply(root: str, plan: dict | None) -> dict:
    """One original per range, never overwrite a newer installation or external edit."""
    folder, backup = _destinations(root)
    recover(root)
    saved = modfiles.load_json(str(backup), {})
    current = _range(folder)
    if saved and _hashes(current) != saved['active']:
        raise _changed()
    original = _read(saved['before'], saved['original']) if saved else current
    if plan is None:
        if not saved:
            raise ValueError(tr('没有应用过地图方案', 'There is no editor backup.'))
        files = original
    else:
        validate(plan)
        game = _game(root)
        site = sites(root)[plan['site']]
        mission = 'MISSION/EDF6/' + site.source
        script, points = compile_plan(site, game.read(mission, 'MISSION.RMPA'), plan)
        files = {'MISSION.AC': b'\xef\xbb\xbf' + script.encode(), 'MISSION.JSON': game.read(mission, 'MISSION.JSON'),
                 'MISSION.RMPA': points}
    # Prepare the original and previous versions atomically before the first write.
    # Recovery is idempotent even after a second interruption while rolling back.
    if _range(folder) != current:
        raise _changed()
    target = _hashes(files)
    record = {'before': _snapshot(original), 'original': _hashes(original), 'active': _hashes(current)}
    pending = {'previous': _snapshot(current), 'target': target, 'first': not saved}
    modfiles.save_json(str(backup), dict(record, pending=pending))
    try:
        for name in FILES:
            if current[name] != files[name]:
                if (folder / name).read_bytes() != current[name]:
                    raise _changed()
                modfiles.atomic_write(str(folder / name), files[name])
        if _range(folder) != files:
            raise _changed()
        if plan is None:
            backup.unlink()
        else:
            modfiles.save_json(str(backup), dict(record, active=target))
    except OSError:
        recover(root)
        raise
    return {'ok': True}


def library(action: str, data: dict) -> dict:
    path = Path(testhub.CONFIG).parent / 'maps'
    if action == 'list':
        result = []
        for file in sorted(path.glob('*.json'), key=lambda p: p.stat().st_mtime, reverse=True):
            try:
                p = validate(json.loads(file.read_text(encoding='utf-8')))
                result.append({'id': file.stem, 'title': p['title'], 'site': p['site']})
            except (ValueError, TypeError, KeyError):
                continue
        return {'maps': result}
    if action == 'save':
        key = uuid.uuid4().hex
        modfiles.save_json(str(path / (key + '.json')), validate(data['plan']))
        return {'id': key}
    if action == 'open' and re.fullmatch('[a-f0-9]{32}', data['id']):
        return {'plan': validate(json.loads((path / (data['id'] + '.json')).read_text(encoding='utf-8')))}
    if action == 'import':
        if len(data['text']) > 200000:
            raise ValueError('Plan too large')
        return {'plan': validate(json.loads(data['text']))}
    hub = testhub.saved_hub()
    if not hub:
        raise ValueError(tr('请先在「反馈问题」页登录测试员账号', 'Log in as a tester on the Feedback page first.'))
    if action == 'publish':
        return hub.post_json('/api/maps', validate(data['plan']))
    if action == 'shared':
        return hub.get_json('/api/maps')
    if action == 'download' and type(data['id']) is int:
        return {'plan': validate(hub.get_json('/api/maps/' + str(data['id']))['plan'])}
    raise ValueError('Unknown map action')
