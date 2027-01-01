"""Offline, muted map-transition and streaming checks on the installed mission lists.

python tests/autopilot/streamworld_fringe_run.py build/fringe-tour --installed --rows 14,63,range:8,33,31,44,range:0
python tests/autopilot/streamworld_fringe_run.py build/round-trip --installed --rows 14 --excursion --shots
python tests/autopilot/streamworld_fringe_run.py --list --rows 14,edf41:1,range:8,place:shinjuku
python tests/autopilot/streamworld_fringe_run.py build/fuji --crew build/Mods/Plugins/EDF6VehicleCrew.dll --rows range:0 --worldcover build/geo-local/EDF6VehicleCrew.worldcover.bin --ini EarthRange=1 --ini EarthLatitude=35.3606 --ini EarthLongitude=138.7274
python tests/autopilot/streamworld_fringe_run.py build/place --crew build/Mods/Plugins/EDF6VehicleCrew.dll --rows place:shinjuku
python tests/autopilot/streamworld_fringe_run.py build/rear --crew build/Mods/Plugins/EDF6VehicleCrew.dll --rows place:shinjuku --battle-engagement

A place:ID first looks for an installed mission. A standalone place:ID with
no installed mission can temporarily use the project's range fixture and
local model pack, explicitly marked in the report. A numbered row never
falls back to another mission.
"""
from __future__ import annotations

from contextlib import contextmanager, nullcontext
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import time
import tempfile

import _paths_autopilot  # noqa: F401
import drive
import gamedir
import gamelease
import perfrun
import live_place
import rootcpk
import sgo
import streamworld as sw
import streamworld_manifest as manifest
from streamworld_fringe_analyze import FAULT, analyze, crossing_stats, lifecycle, ready

DEFAULT = '14,63,range:8,33,31,44,range:0'
LISTS = {'': '', 'range': '_EDF6TR', 'edf41': '_EDF41', 'edf41mp01': '_EDF41MP01',
         'edf41mp02': '_EDF41MP02', 'edf5': '_EDF5'}
MAP_PATH = re.compile(rb'app:/map/([a-z0-9_-]+)\.mac', re.I)
ROW = re.compile(r'(?:(range|edf41|edf41mp01|edf41mp02|edf5):)?([0-9]{1,5})')
PLACE = re.compile(r'place:([a-z0-9_]{1,31})')
KEY = re.compile(r'[A-Za-z0-9_-]+/[A-Za-z0-9_-]+')
WORLDCOVER = 'Plugins/EDF6VehicleCrew.worldcover.bin'
WORLDDEM = 'Plugins/EDF6VehicleCrew.worlddem.bin'
FLEET = 'Plugins/EDF6LandBattleship.dll'
LOCAL_MISSION = 'MISSION/EDF6/EDF6TR_RANGE/MISSION.AC'
LOCAL_POINTS = 'MISSION/EDF6/EDF6TR_RANGE/MISSION.RMPA'
COVER_LOG = re.compile(r'STREAMWORLD WorldCover ready=([01]) class=(-?\d+) lat=([-\d.]+) lon=([-\d.]+) '
                       r'resolved=(-?\d+) rgb=\((\d+),(\d+),(\d+)\)')


def digest(path: Path) -> str | None:
    if not path.is_file():
        return None
    sha = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b''):
            sha.update(chunk)
    return sha.hexdigest()


def stage_render_assets(receipt: Path, mods: Path, targets: list[dict], files: list[str]) -> dict:
    """Verify temporary assets against the installed profile inside the lease."""
    home = receipt.resolve(strict=True).parent
    rows = json.loads(receipt.read_bytes())
    if not isinstance(rows,list) or not rows:
        raise ValueError('empty render receipt')
    active, changed = {}, []
    names = {entry['map'] for entry in targets}
    collisions = {s.split('=',1)[1].replace('\\','/').upper() for s in files}
    places = {n[len(sw.PLACE_PREFIX):] for n in names if n.startswith(sw.PLACE_PREFIX)}
    for row in rows:
        dest = row['dest']
        if not re.fullmatch(r'MAP/[A-Za-z0-9_]+\.(?:NAVMESH(?:_H)?\.)?[A-Z0-9_]+',dest) or dest.upper() in collisions:
            raise ValueError('invalid or duplicate fixture asset')
        collisions.add(dest.upper())
        name, ext = dest[4:].split('.',1)
        district = (name in names and name.startswith(sw.PLACE_PREFIX) and
                    ext in ('PACKS','NAVMESH.HKT','NAVMESH.NVMD','NAVMESH_H.HKT','NAVMESH_H.NVMD'))
        baked = (ext in ('MAC','MAD','IDX','RAB') and
                 any(re.fullmatch(r'EDF6BLD_'+re.escape(place)+r'_(?:far_)?m?[0-9]+_m?[0-9]+',name) for place in places))
        common = (dest in ('MAP/VOXEL_STOCK.VXST','MAP/AF_FRINGE.PROPS') or
                  name in ('AF_FRINGE_HOUSES','AF_FRINGE_DISTANT','AF_FRINGE_TREES','VOXEL_FRACTURE') and
                  ext in ('MAC','MAD','RAB','IDX'))
        if not (common or district or baked) and not (name in names and ext in ('PROPS','FRINGE','STREAM')):
            raise ValueError('asset outside the requested maps '+dest)
        path=(home/dest).resolve(strict=True)
        if (path!=home/dest or path!=Path(row['source']).resolve(strict=True) or '=' in str(path) or
                not path.is_file() or not 0<path.stat().st_size==row['size'] or digest(path)!=row['sha256']):
            raise ValueError('render asset changed '+dest)
        installed=mods/dest
        if (installed.resolve()!=mods.resolve()/dest or installed.is_symlink() or
                digest(installed)!=row['before_sha256']):
            raise ValueError('render fixture built against a different install '+dest)
        active[dest]=row['sha256']
        changed.append(f'{path}={dest}')
    for target in targets:
        name=target['map']
        if name.startswith(sw.PLACE_PREFIX) or name==sw.RANGE_MAP:
            if 'MAP/'+name+'.STREAM' in active:
                raise ValueError('range layout may not be replaced')
            continue
        if 'MAP/AF_FRINGE.PROPS' in active or 'MAP/'+name+'.FRINGE' in active:
            if not all('MAP/'+name+'.'+ext in active for ext in ('FRINGE','STREAM')):
                raise ValueError('both map and stream descriptors are required')
            evidence=manifest_for(home/'MAP',name)
            source=home if 'MAP/AF_FRINGE.PROPS' in active else mods
            verify_props((source/'MAP/AF_FRINGE.PROPS').read_bytes(), [dict(map=name, **evidence)])
            target.update(evidence)
    files.extend(changed)
    return dict(receipt=digest(receipt),files=active,active=False,restored=False)


def stage_worldcover(source: Path, mods: Path, files: list[str]) -> dict:
    """Queue the optional sidecar in the same reversible transaction as the DLL."""
    import worldcover_cache as wc
    source = source.resolve(strict=True)
    if '=' in str(source):
        raise ValueError('WorldCover source path contains the placement separator')
    with source.open('rb') as src:
        raw = src.read(wc.HEADER.size)
    if len(raw) != wc.HEADER.size:
        raise ValueError('truncated WorldCover header')
    head = wc.HEADER.unpack(raw)
    if (head[:5] != (b'EDWC', 1, wc.SIDE, wc.DENSITY, wc.SHEET) or not head[5] or
            head[6] != wc.ENTRY.size or head[8] != wc.HEADER.size or head[9] != source.stat().st_size or
            head[12:] != (2021,200)):
        raise ValueError('unexpected WorldCover archive')
    target = mods / WORLDCOVER
    if any(item.partition('=')[2].replace(chr(92), '/').casefold()==WORLDCOVER.casefold() for item in files):
        raise ValueError('the requested fixture already supplies a WorldCover archive')
    info = dict(sha256=digest(source), tiles=head[5], before_sha256=digest(target))
    if info['sha256'] is None:
        raise FileNotFoundError(source)
    if info['sha256'] != info['before_sha256']:
        files.append(f'{source}={WORLDCOVER}')
    return info


def stage_dem(source: Path, mods: Path, files: list[str], settings: list[str]) -> dict:
    import worlddem_fetch as dem
    values = {k.strip().lower():v for item in settings for k,_,v in (item.partition('='),)}
    if values.get('earthrange') != '1' or not {'earthlatitude','earthlongitude'} <= values.keys():
        raise ValueError('DEM verification requires an explicit EarthRange coordinate')
    source = source.resolve(strict=True)
    if '=' in str(source) or any(item.partition('=')[2].replace(chr(92),'/').casefold() == WORLDDEM.casefold()
                                 for item in files):
        raise ValueError('invalid or repeated elevation fixture')
    info = dem.read_center(source,float(values['earthlatitude']),float(values['earthlongitude']))
    info.update(sha256=digest(source),before_sha256=digest(mods / WORLDDEM))
    if not info['sha256']:
        raise FileNotFoundError(source)
    if info['sha256'] != info['before_sha256']:
        files.append(f'{source}={WORLDDEM}')
    return info


def observe_local(text: str, observed: dict, info: dict) -> None:
    """An opened height layer alone cannot prove the vector or building package was accepted."""
    roads = re.findall(r'STREAMWORLD OSM roads=(\d+) wet=(\d+) hash=([A-F0-9]{16})',text)
    expected = [(str(info['roads']),str(info['wet']),info['hash'])]
    if roads != expected:
        observed['problems'].append('requested local roads and water do not match the mounted grid')
    groups = re.findall(r'SWPROP Earth survey=AF_PLACE_EARTHLOCAL buildings=(\d+) props=(\d+) fars=(\d+) blocks=(\d+)',text)
    if info['buildings'] and (not groups or any((int(b),int(p),int(f)) !=
            (info['buildings'],info['buildings'],info['groups']) or int(k)<=0 for b,p,f,k in groups)):
        observed['problems'].append('missing or incomplete native urban models')
    observed['local'] = dict(coverage=roads,models=groups)


def stage_local(folder: Path, dem: Path, coordinates: dict, files: list[str]) -> dict:
    from earth_local_files import validate
    paths,stats = validate(folder,dem,coordinates['lat'],coordinates['lon'])
    targets = {s.partition('=')[2].replace(chr(92),'/').casefold() for s in files}
    hashes = {}
    for name,source in paths.items():
        src = source.resolve(strict=True)
        if '=' in str(src) or name.casefold() in targets or not src.is_file():
            raise ValueError('invalid local urban fixture path')
        targets.add(name.casefold())
        files.append(f'{src}={name}')
        hashes[name] = digest(src)
    keys = ('buildings','groups','wet','roads','terrain_key','hash','source_roads')
    return dict(files=hashes,**{k:stats[k] for k in keys if k in stats})


def clear_spawns(path: Path, mods: Path, folder: Path, height: Path, files: list[str], temp: Path) -> dict:
    """Recompute the reference collision fit against the actual mission. Stage only the translated point records."""
    import earth_local_spawn as layout
    import rmpa
    receipt = json.loads(path.read_bytes())
    source = (mods / LOCAL_POINTS).read_bytes()
    mission = (mods / LOCAL_MISSION).read_bytes()
    if any(entry.partition('=')[2].replace(chr(92),'/').casefold()==LOCAL_POINTS.casefold() for entry in files):
        raise ValueError('duplicate local RMPA fixture')
    raw = layout.apply(source,receipt,mission=mission,folder=folder,dem=height,mods=mods)
    if not receipt.get('moves') or raw==source:
        raise ValueError('spawn verification needs an actual intersecting vehicle')
    points = {p.name:p for p in rmpa.points(raw)}
    moved = {str(m['slot']):list(points[m['name']].pos) for m in receipt['moves']}
    stage = temp/'MISSION.RMPA'
    if '=' in str(stage):
        raise ValueError('unsupported staging folder')
    stage.write_bytes(raw)
    files.append(f'{stage}={LOCAL_POINTS}')
    return dict(sha256=receipt['active'],original=receipt['original'],mission=receipt['mission'],
                receipt=digest(path),moves=moved,examined=receipt['examined'],unresolved=receipt['unresolved'])


def check_clearance(text: str, observed: dict, trial: dict) -> None:
    initial = text.partition('STREAMWORLD start:')[0]
    seats = {k:(float(x),float(y),float(z),int(clear)) for k,clear,x,z,y in re.findall(
        r'SWSEAT placed=(\d+) kind=[123] live=[01] cleared=([01]) x=([-\d.]+) z=([-\d.]+) offset=([-\d.]+)',initial)}
    early = re.findall(r'SWPROP (?:fell id=\d+|state id=\d+ kind=3\b)',initial)
    failures = []
    for k,target in trial['moves'].items():
        if k not in seats or seats[k][-1] or any(abs(a-b)>.0001 for a,b in zip(seats[k],target)):
            failures.append(k)
    observed['clearance'] = dict(checked=len(trial['moves']),failures=failures,early_damage=len(early))
    if failures or early or not text.count('STREAMWORLD start:'):
        observed['problems'].append('vehicle not placed at its clear position or an early building collapse')


def actor_heights(text: str) -> dict:
    """Check standalone range spawns against their actual collision surface.

    A successful player ray can coincide with vehicles stranded underground.
    The initial test range contains a player and script-created single actors.
    Later reinforcements do not count towards this initial census.
    """
    problems = []
    start = re.search(r'STREAMWORLD start:[^\n]* units=(\d+) sunk=(\d+) lowest=(-?[\d.]+) put=(\d+)',text)
    if not start:
        return dict(problems=['missing original geographic actor census'])
    units,sunk,low = int(start[1]),int(start[2]),float(start[3])
    if units < 2 or not int(start[4]) or sunk or not math.isfinite(low) or low < -50.:
        problems.append('geographic mission started with missing or buried actors')
    receipts = re.findall(r'SWSEAT placed=(\d+) kind=([123]) live=([01]) cleared=[01] x=[-\d.]+ z=[-\d.]+ '
                          r'offset=([-\d.]+) ground=([-\d.]+) world_y=([-\d.]+)',text[:start.start()])
    if len(receipts) < units-1 or 'SWSEAT refused' in text:
        problems.append('not all initial geographic creations have verified poses')
    worst = 0.
    for index,(n,kind,live,offset,ground,y) in enumerate(receipts,1):
        gap = abs(float(y)-float(ground)-float(offset))
        if int(n)!=index or not math.isfinite(gap) or gap > .002:
            problems.append('invalid actor pose sequence or authored height offset')
            break
        worst = max(worst,gap)
    return dict(problems=problems,units=units,sunk=sunk,lowest=low,placed=len(receipts),max_offset_error=worst)


def observe_dem(text: str, observed: dict, archive: dict) -> None:
    """Compare with the staged bytes at the actual float32 configuration coordinate."""
    rows = re.findall(r'STREAMWORLD EDWG ([^\r\n]+)', text)
    earth = re.findall(r'STREAMWORLD Earth range lat=([-\d.]+) lon=([-\d.]+) ground=([-\d.]+)',text)
    signals = ('ready','tiles','loaded','bad','covered','full','etopo','raw','original','ground','weight','effective')
    samples = []
    if len(rows) == 1 and len(earth) == 1:
        row = {k:float(v) for k,v in re.findall(r'\b(\w+)=(-?\d+(?:\.\d+)?)(?=\s|$)',rows[0])}
        if all(k in row and math.isfinite(row[k]) for k in signals):
            lat,lon,h = map(float,earth[0])
            samples.append(row)
            if (abs(lat-archive['lat']) > 0.000001 or abs(lon-archive['lon']) > 0.000001 or
                    abs(row['ground']-h) > .002 or abs(archive['raw_m']-row['raw']) > .002 or
                    row['tiles'] != archive['tiles'] or not 1 <= row['loaded'] <= row['tiles'] or row['bad'] != 0 or
                    any(row[k] != 1 for k in ('ready','full','covered','weight','effective')) or
                    abs(row['ground']-row['raw']) > .002):
                observed['problems'].append('elevation did not match the requested full-resolution grid')
    if not samples:
        observed['problems'].append('missing or ambiguous elevation or origin measurement')
    floors = [tuple(map(float,v)) for v in re.findall(
        r'STREAMWORLD under the player .*?ray ([-\d.]+) \(a pool block\).*? surface ([-\d.]+).*?feet ([-\d.]+)',text)]
    grounded = [p for p in floors if abs(p[1]-p[0]) <= .035 and abs(p[1]-p[2]) <= .15]
    if not grounded:
        observed['problems'].append('no verified native ground contact at the geographic spawn')
    actors = actor_heights(text)
    observed['problems'].extend(actors['problems'])
    observed['worlddem'] = dict(samples=samples,actors=actors,ground_hits=len(grounded),landing=grounded[-1] if grounded else None,
                                dry_map='WATER no water here: 0 water area(s) on the map' in text)


def observe_worldcover(text: str, observed: dict, required: bool) -> None:
    found = COVER_LOG.search(text)
    if found:
        observed['worldcover'] = dict(ready=bool(int(found[1])), raw_class=int(found[2]),
                                      lat=float(found[3]), lon=float(found[4]), resolved=int(found[5]),
                                      rgb=list(map(int,found.groups()[5:])))
    if required and (not found or found[1] != '1'):
        observed['problems'].append('the requested WorldCover archive was not opened by the Earth range')


def names(data: bytes) -> list[str]:
    # BVM strings are UTF-16. AC source uses the same ASCII map paths.
    return list(dict.fromkeys(m.decode('ascii').upper() for m in MAP_PATH.findall(data.replace(b'\0', b''))))


def verify_props(data: bytes, targets: list[dict]) -> None:
    """A matching checksum alone cannot qualify a library from an older SWPR schema."""
    import streamworld_props
    problems = streamworld_props.problems(data)
    if problems:
        raise ValueError(f'AF_FRINGE.PROPS requires SWPR {streamworld_props.VERSION}: {problems[0]}')
    fingerprint = manifest.fnv(data)
    for target in targets:
        profile = target.get('profile')
        if profile and profile['kind'] != 5 and profile['props_hash'] != fingerprint:
            raise ValueError(f"{target['map']}: unmatched prop library")


def manifest_for(directory: Path, name: str) -> dict:
    """Cross-check the header, profile and trailer before starting the game."""
    if name == sw.RANGE_MAP or name.startswith(sw.PLACE_PREFIX):
        if name.startswith(sw.PLACE_PREFIX):
            place = sw.parse_place((directory / (name + '.STREAM')).read_bytes())
            if place.base != sw.RANGE_MAP or sw.place_map(place.place) != name:
                raise ValueError(f'{name}: wrong real-world binding')
        pool = sw.parse_stream((directory / (sw.RANGE_MAP + '.STREAM')).read_bytes())
        if pool != sw.default_stream():
            raise ValueError(f'{name}: base range has an unexpected pool layout')
        return {'pool': pool.count, 'ring': pool.ring}
    raw = (directory / (name + '.FRINGE')).read_bytes()
    meta = manifest.inspect(name, raw)
    path = directory / (name + '.STREAM')
    if meta['kind'] == 5:
        if path.exists():
            raise ValueError(f'{name}: underground map has a surface pool')
        return {'profile': meta}
    data = path.read_bytes()
    original = data[:-manifest.TRAILER.size]
    pool = sw.parse_stream(original)
    if pool.count != sw.pool_count(name) or manifest.bind_pool(original, raw) != data:
        raise ValueError(f'{name}: pool and profile disagree')
    return {'profile': meta, 'pool': pool.count, 'ring': pool.ring}


class Catalog:
    def __init__(self, game: str, mods: Path):
        self.mods = mods
        self.game = rootcpk.Game(game)
        self.lists = {}

    def read(self, directory: str, file: str) -> bytes:
        path = self.mods / directory / file
        if path.is_file():
            return path.read_bytes()
        try:
            return self.game.read(directory, file)
        except KeyError:
            return b''

    def table(self, pack: str):
        if pack not in self.lists:
            leaf = 'MISSIONLIST' + LISTS[pack] + '.OFFLINE.LIST.SGO'
            data = self.read('MISSION', leaf)
            if not data:
                raise ValueError(f'no installed mission list {leaf}')
            self.lists[pack] = sgo.load(data=data)['table']
        return self.lists[pack]

    def resolve(self, row: str) -> dict:
        requested = row
        if row == 'range':
            row = 'range:0'
        if place := PLACE.fullmatch(row):
            name = sw.place_map(place[1])
            table = self.table('range')
            match = next((i for i, r in enumerate(table) if r[2].upper() == f'EDF6/{name}'), None)
            if match is None:
                raise ValueError(f'{name}: unknown place in the installed range pack')
            if not (self.mods / 'MAP' / (name + '.STREAM')).is_file() or not self.read(f'MISSION/EDF6/{name}', 'MISSION.AC'):
                return {'requested': row, 'mission': 'range:0', 'map': name, 'fixture': place[1],
                        'key': table[0][2], 'slot': match}
            row = f'range:{match}'
        m = ROW.fullmatch(row)
        if not m:
            raise ValueError(f'invalid mission row {row!r}')
        pack, index = m[1] or '', int(m[2])
        table = self.table(pack)
        if index >= len(table):
            raise ValueError(f'{row}: only {len(table)} entries in this pack')
        item = table[index]
        path = item[1]
        if not path.lower().startswith('app:/mission/') or not KEY.fullmatch(path[13:]):
            raise ValueError(f'{row}: invalid mission path {path!r}')
        folder = path[5:].upper()
        for file in ('MISSION.AC', 'MISSION.BVM'):
            script = self.read(folder, file)
            found = names(script)
            if found:
                break
        if len(found) != 1:
            raise ValueError(f'{row} {item[2]}: expected a playable mission with one map, found {found}')
        return {'requested': requested, 'mission': row, 'key': item[2], 'file': file, 'map': found[0]}


def prepare(game: str, mods: Path, rows: list[str], out: Path | None) -> tuple[list[dict], list[str]]:
    catalog = Catalog(game, mods)
    targets, files = [], []
    for row in rows:
        spec = catalog.resolve(row)
        if place := spec.get('fixture'):
            if out is not None:
                if len(rows) != 1:
                    raise ValueError('run an uninstalled place fixture alone, so no other mission is replaced')
                import streamworld_place
                files = streamworld_place.scenario(game, place, str(out / 'place'))
            spec.update(manifest_for(mods / 'MAP', sw.RANGE_MAP))
        else:
            try:
                spec.update(manifest_for(mods / 'MAP', spec['map']))
            except (OSError, ValueError) as e:
                if out is not None:
                    raise
                spec['unavailable'] = str(e)
        if out is not None:
            index, content = drive.mission_target(game, spec['mission'])
            if ':' in spec['mission'] and not content:
                raise ValueError(f'{row}: pack has no configured content id')
            spec.update(index=index, content=content)
        targets.append(spec)
    if out is not None:
        # An external FMB is dereferenced by the map loader itself, before
        # runtime diagnostics can report a failed pool. Catch omissions here.
        count = max(t.get('pool', 0) for t in targets)
        reference = digest(mods / 'MAP' / sw.file_name(0)) if count > sw.POOL else None
        for k in range(count):
            fmb = mods / 'MAP' / sw.file_name(k)
            if not fmb.is_file() or not fmb.stat().st_size:
                raise ValueError(f'missing streamed terrain piece {fmb.name}')
            if k >= sw.POOL and digest(fmb) != reference:
                raise ValueError(f'Steel Tide block differs from shared FMB: {fmb.name}')
    return targets, files


def report(out: Path) -> int:
    """Review an existing launch without replacing the original measurements."""
    result = json.loads((out / 'measurements.json').read_bytes())
    text = (out / 'vehiclecrew.log').read_text(encoding='utf-8', errors='replace')
    for i, row in enumerate(result['entries']):
        target = row['target']
        file = out / f'{i:02d}-{target["map"]}.log'
        previous = row['problems']
        if result.get('earth_excursion') is not None:
            import streamworld_earth_trip
            result['earth_excursion'] = streamworld_earth_trip.analyze_trip(
                file.read_text(encoding='utf-8', errors='replace'), result.get('earth_damage',False))
            previous = previous + result['earth_excursion']['problems']
        if result.get('journey'):
            from streamworld_journey_analyze import analyze as review_journey
            result['journey'] = review_journey(file.read_text(encoding='utf-8',errors='replace'),result['distance'],
                                               result['journey_angle'],result.get('require_standby',False))
            previous = previous + result['journey']['problems']
        if result.get('crossing'):
            result['crossing'] = crossing_stats(file.read_text(encoding='utf-8', errors='replace'),target['map'] == sw.RANGE_MAP,
                                                result.get('distance',96000 if target['map'].startswith('AF_PLACE_') else 54000),
                                                result.get('battle_hit',False), result.get('battle_engagement',False), result.get('reserve_floor',False), result.get('pressure_floor',False), result.get('floor_projectiles',False), result.get('floor_seam',False),
                                                result.get('battle_angle',0), result.get('battle_return',False), result.get('battle_round_sync',False))
            previous = previous + result['crossing']['problems']
        row.update(analyze(file.read_text(encoding='utf-8', errors='replace'), target))
        if result.get('local_spawn'):
            check_clearance(file.read_text(encoding='utf8',errors='replace'),row,result['local_spawn'])
        if result.get('local_return') is not None:
            import streamworld_local_trip
            result['local_return'] = streamworld_local_trip.analyze_trip(file.read_text(encoding='utf8',errors='replace'),result['local'])
            previous = previous + result['local_return']['problems']
        if result.get('local'):
            observe_local(file.read_text(encoding='utf-8',errors='replace'),row,result['local'])
        if result.get('worlddem'):
            observe_dem(file.read_text(encoding='utf-8', errors='replace'),row,result['worlddem'])
        row['problems'] = list(dict.fromkeys(previous + row['problems']))
    lifecycle(result, text)
    for i, span in enumerate(result['atlas_lifetimes']):
        print(i, span, flush=True)
    path = out / 'review.json'
    path.write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(path, 'verified' if result['ok'] else 'failed', result['lifecycle_problems'])
    return int(not result['ok'])


def excursion(game, gate, read, timeout: float) -> dict:
    """The built-in offline departure, quick return and terrain replay probe.

    The check never holds the input queue while waiting for a map or a ray.
    Only this launch's log is used. The probe edits one disposable world
    cell before the second visit, not a resource or save file.
    """
    def send(text):
        drive.command(game, 'probe streamworld ' + text, gate)

    def wait(expr, start=0, seconds=timeout):
        until = time.monotonic() + seconds
        while time.monotonic() < until and gate.state == drive.Gate.OPEN:
            lines = read().decode('utf-8', 'replace')
            match = re.search(expr, lines[start:])
            if match:
                return match, len(lines)
            failure = re.search(r'SWRUN (?:stop:|refused:)[^\n]*|CRASH unhandled[^\n]*', lines[start:])
            if failure:
                raise RuntimeError(failure[0])
            time.sleep(.18)
        raise RuntimeError('excursion did not observe ' + expr)

    send('status')
    _, mark = wait(r'STREAMWORLD under the player')
    send('away')
    depart, mark = wait(r'SWBATTLE departure to \(([-.\d]+),[-.\d]+,([-.\d]+)\)', mark)
    x, z = float(depart[1]), float(depart[2])
    if max(abs(x), abs(z)) < 3000:
        raise RuntimeError('excursion did not leave the original district')
    # Allow the occupancy and prop queues to observe the new window.
    time.sleep(3)
    send('status')
    _, mark = wait(r'STREAMWORLD under the player', mark)
    send(f'dig {x:.1f} {z:.1f} 12 1.5')
    edit, mark = wait(r'SWDIG seq=([1-9]\d*) x=[-.\d]+ z=[-.\d]+ radius=12.00 depth=1.50 live=1 '
                      r'surf_before=([-.\d]+) surf_after=([-.\d]+)', mark)
    before, after = float(edit[2]), float(edit[3])
    if not 1.40 <= before - after <= 1.60:
        raise RuntimeError(f'incorrect crater {before} to {after}')
    time.sleep(3)
    send('status')
    changed, mark = wait(r'STREAMWORLD under the player .*?surface ([-.\d]+):', mark)
    _, mark = wait(r'SWBATTLE return to ', mark)
    time.sleep(3)
    send('status')
    _, mark = wait(r'STREAMWORLD under the player', mark)
    revisit, mark = wait(r'SWBATTLE quick out to \(([-.\d]+),[-.\d]+,([-.\d]+)\)', mark)
    send('status')
    recovered, mark = wait(r'STREAMWORLD under the player .*?surface ([-.\d]+):', mark)
    _, mark = wait(r'SWBATTLE over', mark)
    if (float(revisit[1]), float(revisit[2])) != (x, z) or abs(float(recovered[1])-after) > .15:
        raise RuntimeError('the second visit did not retain the excavated surface')
    return dict(x=x,z=z,sequence=int(edit[1]),original=before,excavated=after,
                first_surface=float(changed[1]),return_surface=float(recovered[1]))


@contextmanager
def probe_environment(enabled, key, value):
    if not enabled:
        yield
        return
    import os
    previous = os.environ.get(key)
    os.environ[key] = value
    try:
        yield
    finally:
        if previous is None:
            os.environ.pop(key, None)
        else:
            os.environ[key] = previous


def window_probe(mode):
    if mode is None:
        return nullcontext()
    import atmosphere_run
    return atmosphere_run.observation(True, player=mode == 'player')


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('output', nargs='?', type=Path)
    ap.add_argument('--out', type=Path)
    ap.add_argument('--rows', default=DEFAULT, help='comma-separated zero-based rows on installed offline packs')
    ap.add_argument('--list', action='store_true', help='inspect rows without mounting or launching')
    ap.add_argument('--crossing', action='store_true', help='offline high-speed crossing with origin rebase (96 km on real terrain, otherwise 54 km)')
    ap.add_argument('--floor-seam', action='store_true', help='two real rounds crossing separate primary and spare terrain height origins')
    ap.add_argument('--floor-projectiles', action='store_true', help='fire one native round per empty target site, then revisit the two craters after unloading')
    ap.add_argument('--pressure-floor', action='store_true', help='full-pool test using 160 synthetic contact tiles with real native collision')
    ap.add_argument('--reserve-floor', action='store_true', help='isolated native terrain-body creation, edit, rebase and removal check')
    ap.add_argument('--journey', type=int, choices=(1000000,2000000,5000000),
                    help='single-traveller geographic return trip in metres on the original range:11')
    ap.add_argument('--journey-angle', type=int, default=0, help='heading for the solo geographic trip, in degrees')
    ap.add_argument('--battle-crossing', action='store_true', help='crossing with continuous native rear-actor checks')
    ap.add_argument('--battle-distance', type=int, choices=(180000, 320000, 480000, 500000, 510000, 512000, 516000, 600000, 700000, 720000, 728000),
                    default=180000, help='outbound route length in metres, limited to 516 km on each axis')
    ap.add_argument('--battle-angle', type=int, default=0, help='degrees from positive X towards positive Z, 0 to 359')
    ap.add_argument('--seam-pulses', action='store_true', help='apply controlled bidirectional heat pulses on streamed tile edges')
    ap.add_argument('--island-dispatch', action='store_true', help='enable native island dispatch for an offline engagement')
    ap.add_argument('--battle-return', action='store_true', help='fly home after the 50 s observation and verify the original squad')
    ap.add_argument('--battle-round-sync', action='store_true',
                    help='also shift one block during natural fire in the existing 50 s observation, no test weapon')
    ap.add_argument('--battle-hit', action='store_true', help='also issue one explicit offline 1 HP test hit to a remote enemy')
    ap.add_argument('--battle-engagement', action='store_true', help='observe the rear battle passively for 50 s at the destination')
    ap.add_argument('--excursion', action='store_true', help='one offline surface mission, move out and back twice and verify an ephemeral crater')
    ap.add_argument('--earth-excursion', action='store_true', help='offline Chiyoda to Ikebukuro and back twice with verified survey handovers')
    ap.add_argument('--earth-damage', action='store_true', help='one temporary offline Earth trip with the native single-building destruction probe')
    ap.add_argument('--report', action='store_true', help='review a completed launch and its atlas releases offline')
    ap.add_argument('--stay', type=int, default=26, help='observation seconds per map once ready')
    ap.add_argument('--timeout', type=int, default=180, help='maximum entry and terrain load time per map')
    ap.add_argument('--native-shots', action='store_true', help='retain the complete game-window resolution for visual comparisons')
    ap.add_argument('--shot-interval', default=8., type=float, help='seconds between captures, at least 1')
    ap.add_argument('--shots', action='store_true', help='off-screen captures of the game window only')
    ap.add_argument('--ini', action='append', default=[])
    ap.add_argument('--window-probe', choices=('player', 'secondary'),
                    help='measure actual player openings or a separate controlled survey')
    ap.add_argument('--render-assets', type=Path, help='temporary version-matched map assets with a hash receipt')
    ap.add_argument('--fleet', type=Path, help='temporarily stage the paired land battleship plugin')
    ap.add_argument('--clear-spawns', type=Path, help='verified local RMPA collision-solving receipt')
    ap.add_argument('--local-return', action='store_true', help='offline local survey destruction, unload and two native returns')
    ap.add_argument('--earth-local', type=Path, help='verified local EarthRange MAP fixture with its survey.json')
    ap.add_argument('--worlddem', type=Path, help='temporarily mount and verify an EDWG v1 height archive')
    ap.add_argument('--worldcover', type=Path, help='temporarily mount an EDWC v1 land-cover archive and verify restoration')
    group = ap.add_mutually_exclusive_group()
    group.add_argument('--installed', action='store_true')
    group.add_argument('--crew', type=Path)
    args = ap.parse_args()
    if args.floor_seam:
        args.floor_projectiles = True
    floor_checks = sum((args.reserve_floor, args.pressure_floor, args.floor_projectiles))
    if floor_checks > 1:
        ap.error('choose a single floor test')
    if floor_checks:
        if args.battle_hit or args.battle_crossing or args.battle_engagement or args.excursion:
            ap.error('floor probes must be separate offline checks')
        args.crossing = True
    if args.battle_engagement:
        if args.battle_hit:
            ap.error('--battle-engagement cannot issue a test hit')
        args.battle_crossing = True
    if args.report:
        if bool(args.out) == bool(args.output) or args.list:
            ap.error('use --report with one existing output directory')
        return report((args.out or args.output).resolve())
    if not 1. <= args.shot_interval < 3600.:
        ap.error('choose a capture interval of 1..3599 seconds')
    game = gamedir.find_or_dev()
    rows = [r.strip().lower() for r in args.rows.split(',')]
    if not all(ROW.fullmatch(r) or PLACE.fullmatch(r) or r == 'range' for r in rows):
        ap.error('expected numeric stock rows, range[:ROW], edf41:ROW, edf5:ROW or place:ID')
    if args.list:
        profile = Path(game) / 'Mods-AllForces'
        if not profile.is_dir():
            profile = Path(game) / 'Mods'
        for entry in prepare(game, profile, rows, None)[0]:
            print(json.dumps(entry, ensure_ascii=False))
        return 0
    if bool(args.out) == bool(args.output) or not (args.installed or args.crew):
        ap.error('use one output directory and --installed or --crew PATH')
    if floor_checks and (len(rows) != 1 or not PLACE.fullmatch(rows[0])):
        ap.error('floor probes need one geographic fixture, e.g. --rows place:shinjuku')
    if not 0 <= args.journey_angle < 360 or (args.journey_angle and not args.journey):
        ap.error('--journey-angle needs a solo trip and an integer from 0 to 359')
    if args.journey:
        if (rows != ['range:11'] or not args.crew or args.crossing or args.battle_crossing or floor_checks
                or args.excursion or args.earth_excursion or args.earth_damage or args.worlddem):
            ap.error('--journey needs --crew and an unmodified solo --rows range:11 with no other route')
        values = {k.lower().strip():v.strip() for a in args.ini for k,_,v in (a.partition('='),)}
        if values.get('earthrange') != '1' or not {'earthlatitude','earthlongitude'} <= values.keys():
            ap.error('--journey requires EarthRange=1 and explicit EarthLatitude and EarthLongitude')
        args.timeout = max(args.timeout,2*args.journey//8000+200)
        args.crossing = True
    if args.battle_distance != 180000 and not args.battle_crossing:
        ap.error('--battle-distance needs --battle-crossing or --battle-engagement')
    if args.battle_hit and not args.battle_crossing:
        ap.error('--battle-hit needs --battle-crossing')
    if not 0 <= args.battle_angle < 360 or (args.battle_angle and not args.battle_crossing):
        ap.error('--battle-angle needs a battle crossing and an integer heading from 0 to 359')
    if args.island_dispatch and not args.battle_engagement:
        ap.error('--island-dispatch needs --battle-engagement')
    if args.battle_return and not args.battle_engagement:
        ap.error('--battle-return needs --battle-engagement')
    if args.battle_round_sync and (not args.battle_return or args.battle_distance < 320000):
        ap.error('--battle-round-sync needs --battle-return and --battle-distance of at least 320000')
    angle = math.radians(args.battle_angle)
    axial = max(abs(math.cos(angle)), abs(math.sin(angle)))
    if args.battle_distance * axial > 516000.0001:
        ap.error('route exceeds 516 km on a horizontal axis, choose a shorter distance or a diagonal heading')
    if args.battle_crossing:
        args.crossing = True
        if args.battle_engagement or args.battle_angle or args.battle_distance > 180000:
            if len(rows) != 1 or not PLACE.fullmatch(rows[0]):
                ap.error('passive, directional and long crossings need one geographic mission, e.g. --rows place:shinjuku')
        args.timeout = max(args.timeout, (270 if args.battle_return else 180) if args.battle_engagement
                           else 105 + args.battle_distance//800)
    if args.crossing and (len(rows) != 1 or args.excursion):
        ap.error('crossing requires one ground mission, separate from the excursion')
    if args.excursion and (len(rows) != 1 or args.report):
        ap.error('excursion requires a single offline mission')
    if args.earth_damage:
        if not args.crew:
            ap.error('--earth-damage requires a temporary --crew build')
        args.earth_excursion = True
    if args.earth_excursion:
        if args.excursion or args.crossing or rows not in (['range'], ['range:0']):
            ap.error('--earth-excursion needs --rows range:0 without any other crossing probe')
        import streamworld_earth_trip
        if any(item.partition('=')[0].strip().lower() in ('earthrange','earthlatitude','earthlongitude') for item in args.ini):
            ap.error('--earth-excursion supplies its own geographic origin')
        args.ini.extend(streamworld_earth_trip.SETTINGS)
        args.timeout = max(args.timeout, 170)
    if args.crew and not args.crew.is_file():
        ap.error('missing crew DLL')
    if args.fleet and (not args.crew or not args.fleet.is_file() or args.fleet.name != Path(FLEET).name
                       or '=' in str(args.fleet.resolve())):
        ap.error('--fleet needs the matching EDF6LandBattleship.dll and a temporary --crew')
    if args.clear_spawns and (not args.clear_spawns.is_file() or not args.earth_local):
        ap.error('--clear-spawns requires an existing collision receipt and --earth-local')
    if args.local_return:
        if not args.earth_local or args.report or args.crossing or args.earth_excursion or args.excursion:
            ap.error('--local-return requires --earth-local without any other crossing probe')
        args.timeout = max(args.timeout,180)
    if args.earth_local and (not args.worlddem or not args.worldcover or not args.fleet or not args.earth_local.is_dir()):
        ap.error('--earth-local requires --fleet, --worlddem and --worldcover')
    if args.worlddem and (not args.worlddem.is_file() or rows != ['range:0'] or not args.crew
                          or args.crossing or args.earth_excursion or args.excursion):
        ap.error('--worlddem needs a file, --crew and --rows range:0 without other travel commands')
    if args.worldcover and not args.worldcover.is_file():
        ap.error('missing WorldCover archive')
    if args.stay < 8 or args.timeout < 10:
        ap.error('allow at least 8 s to observe two wind frames and 10 s to load')
    out = (args.out or args.output).resolve()
    out.mkdir(parents=True, exist_ok=False)
    result = {'entries': [], 'targets': [], 'unrestored': [], 'rc': 1}
    with (gamelease.lease(game, 'Streaming map verification'),
          window_probe(args.window_probe),
          probe_environment(args.island_dispatch, 'EDF6_SW_ISLANDS', 'dispatch'),
          probe_environment(args.seam_pulses, 'EDF6_WIND_SEAM', '1')):
        if drive.game_pids():
            raise RuntimeError('another game is running')
        with drive.test_mount(game), tempfile.TemporaryDirectory(prefix='earth-',dir=out) as local_tmp:
            mods = Path(game) / 'Mods'
            log = perfrun.plugin_log(game)
            before = {}
            mark = None
            gate = drive.Gate()

            def read() -> bytes:
                blob = perfrun.run_log(log, mark)
                if blob is None:
                    raise RuntimeError('this scene log is missing or has rotated out')
                return blob

            def tour():
                nonlocal mark
                try:
                    if capture := result.get('render_capture'):
                        # Both INI reads are between placement and quit, never after restoration.
                        with gate.writing():
                            capture['active_ini_sha256'] = digest(mods/'Plugins/EDF6VehicleCrew.ini')
                            capture['fleet_sha256'] = digest(mods/FLEET)
                            capture['autopilot_sha256'] = digest(mods/'Plugins/EDF6Autopilot.dll')
                            capture['turret_sha256'] = digest(mods/'Plugins/EDF6AutoTurret.dll')
                    if assets := result.get('render_assets'):
                        assets['active'] = all(digest(mods/key)==value for key,value in assets['files'].items())
                        if not assets['active']:
                            raise RuntimeError('unverified temporary renderer assets')
                    result['active_sha256'] = digest(plugin)
                    if result['active_sha256'] != result['crew_sha256']:
                        raise RuntimeError('active DLL differs from the requested build')
                    if fleet := result.get('fleet'):
                        fleet['active_sha256'] = digest(mods/FLEET)
                        if fleet['active_sha256'] != fleet['sha256']:
                            raise RuntimeError('active fleet plugin does not match')
                    if placement := result.get('local_spawn'):
                        placement['active'] = digest(mods/LOCAL_POINTS)==placement['sha256'] and digest(mods/LOCAL_MISSION)==placement['mission']
                        if not placement['active']:
                            raise RuntimeError('wrong mission or translated points')
                    if package := result.get('local'):
                        package['active'] = all(digest(mods/key)==value for key,value in package['files'].items())
                        if not package['active']:
                            raise RuntimeError('unverified local urban fixture')
                    if heights := result.get('worlddem'):
                        heights['active_sha256'] = digest(mods / WORLDDEM)
                        if heights['active_sha256'] != heights['sha256']:
                            raise RuntimeError('active elevation file differs from the requested file')
                    if cover := result.get('worldcover'):
                        cover['active_sha256'] = digest(mods / WORLDCOVER)
                        if cover['active_sha256'] != cover['sha256']:
                            raise RuntimeError('active WorldCover archive differs from the requested file')
                    for number, target in enumerate(result['targets']):
                        seen = 0
                        if number:
                            mark = perfrun.log_mark(log)
                            seen = len(drive.rows(game))
                            drive.command(game, drive.next_command(target['mission'], 0), gate)
                        deadline = time.monotonic() + args.timeout
                        entered = None
                        cave = target.get('profile', {}).get('kind') == 5
                        while gate.state == drive.Gate.OPEN and time.monotonic() < deadline:
                            if not entered:
                                state = drive.entry_outcome(drive.rows(game)[seen:], number)
                                if state and state[0] == 'failed':
                                    raise RuntimeError(state[1])
                                if state:
                                    entered = state[1]
                                    wrong = drive.entry_mismatch(entered, target['index'], 0, target['content'])
                                    if wrong:
                                        raise RuntimeError(f'{target["mission"]}: {wrong}')
                            if entered:
                                text = read().decode('utf-8', 'replace')
                                if ready(text, target['map'], cave):
                                    break
                                fault = FAULT.search(text)
                                if fault:
                                    raise RuntimeError(f'{target["map"]}: {fault[0]}')
                                if not cave and re.search(r'STREAMWORLD map ' + re.escape(target['map']) +
                                                          r': [^\n]*not streamed', text):
                                    raise RuntimeError(f'{target["map"]} did not receive the expected streaming pool')
                            time.sleep(.5)
                        else:
                            raise RuntimeError(f'{target["mission"]}: no entered map with live terrain and wind')
                        print(f'{number+1}/{len(result["targets"])} {target["mission"]} {target["map"]} active', flush=True)
                        if args.crossing:
                            place = target['map'].startswith('AF_PLACE_')
                            if cave:
                                raise ValueError('choose a map with a movable origin')
                            if place and b'STREAMWORLD global ETOPO ready' not in read():
                                raise RuntimeError('missing the complete global height pack')
                            distance = args.battle_distance if args.battle_crossing else 96000 if place and not floor_checks else 54000
                            result['reserve_floor'] = args.reserve_floor
                            result['pressure_floor'] = args.pressure_floor
                            result['floor_projectiles'] = args.floor_projectiles
                            result['floor_seam'] = args.floor_seam
                            if args.journey:
                                if target['map'] != sw.RANGE_MAP or b'STREAMWORLD Earth range lat=' not in read():
                                    raise RuntimeError('the requested geographic journey did not load')
                                distance = args.journey
                                result['journey_angle'] = args.journey_angle
                                result['require_standby'] = True
                            result['distance'] = distance
                            result['battle_angle'] = args.battle_angle
                            result['battle_return'] = args.battle_return
                            result['battle_round_sync'] = args.battle_round_sync
                            result['battle_hit'] = args.battle_hit
                            result['battle_engagement'] = args.battle_engagement
                            if (args.battle_engagement or args.battle_distance > 180000) and target['map'] == sw.RANGE_MAP:
                                raise ValueError('passive test needs a native battle, e.g. --rows place:shinjuku')
                            mode = '' if target['map'] == sw.RANGE_MAP else ' terrain=1'
                            if args.battle_crossing:
                                mode += ' battle=1' + (' hit=1' if args.battle_hit else '')
                            if args.battle_engagement:
                                mode += ' engage=1'
                            if args.battle_angle:
                                mode += f' angle={args.battle_angle}'
                            if args.battle_return:
                                mode += ' return=1'
                            if args.battle_round_sync:
                                mode += ' roundsync=1'
                            if args.reserve_floor:
                                mode += ' reserve=1'
                            if args.pressure_floor:
                                mode += ' pressure=1'
                            if args.floor_projectiles:
                                mode += ' projectiles=1' + (' seam=1' if args.floor_seam else '')
                            speed = 800 if args.battle_crossing or floor_checks else 600
                            if args.battle_engagement:
                                speed = math.floor(8000 / axial) if distance > 516000 else 8000 if distance >= 320000 else 4000
                            if args.journey:
                                speed = 8000
                                mode = f' terrain=1 journey=1 return=1 angle={args.journey_angle}'
                            drive.command(game, f'probe streamworld straight dist={distance} speed={speed} alt=110 shiftat=24576' + mode, gate)
                            finish = time.monotonic()+args.timeout
                            while gate.state == drive.Gate.OPEN and time.monotonic() < finish:
                                text = read().decode('utf-8','replace')
                                stop = re.search(r'SWRUN (?:stop:|refused:)[^\n]+|CRASH unhandled[^\n]*',text)
                                if stop:
                                    raise RuntimeError(stop[0])
                                end = re.search(r'SWRUN straight done flown=([\d.]+) shifts=(\d+) epoch=(\d+) samples=(\d+)',text)
                                if end:
                                    if args.journey:
                                        from streamworld_journey_analyze import analyze as review_journey
                                        trip = result['journey'] = review_journey(text,distance,args.journey_angle,require_standby=True)
                                        if trip['problems']:
                                            raise RuntimeError(f"incomplete geographic trip {trip['problems']}")
                                        print('validated solo journey',trip['total_metres'],trip['shifts'],flush=True)
                                        break
                                    result['crossing'] = crossing_stats(text, target['map'] == sw.RANGE_MAP, distance, args.battle_hit, args.battle_engagement, args.reserve_floor, args.pressure_floor, args.floor_projectiles, args.floor_seam, args.battle_angle, args.battle_return, args.battle_round_sync)
                                    if result['crossing']['problems']:
                                        raise RuntimeError(f"incomplete crossing {result['crossing']}")
                                    print('validated crossing',result['crossing'],flush=True)
                                    break
                                time.sleep(.65)
                            else:
                                raise RuntimeError('crossing interrupted')
                        if args.excursion:
                            if cave or not target.get('profile') or target['profile']['streamed_core']:
                                raise ValueError('use an original district with a generated exterior for the round trip')
                            result['excursion'] = excursion(game,gate,read,args.timeout)
                            print('excursion', result['excursion'], flush=True)
                        if args.earth_excursion:
                            result['earth_damage'] = args.earth_damage
                            strike = None
                            if args.earth_damage:
                                def strike():
                                    drive.command(game, 'probe swprops destroy=1 break=0 settle=1 walk=0 storeys=0 survey=1',gate)
                            result['earth_excursion'] = streamworld_earth_trip.travel(
                                lambda value: drive.command(game, 'probe streamworld ' + value, gate),
                                read, lambda: gate.state == drive.Gate.OPEN, args.timeout, strike)
                            print('earth excursion', result['earth_excursion'], flush=True)
                        if args.local_return:
                            import streamworld_local_trip
                            result['local_return'] = streamworld_local_trip.travel(
                                lambda value: drive.command(game, 'probe streamworld ' + value, gate),
                                read, lambda: gate.state == drive.Gate.OPEN, args.timeout,
                                lambda: drive.command(game, 'probe swprops destroy=1 break=0 settle=1 walk=0 storeys=0 survey=1',gate),
                                result['local'])
                            print('local excursion',result['local_return'],flush=True)
                        end = time.monotonic() + args.stay
                        sent = False
                        while gate.state == drive.Gate.OPEN and time.monotonic() < end:
                            if not cave and not sent and time.monotonic() >= end - min(6, args.stay / 2):
                                # The passive status request casts one ground ray. No mouse,
                                # key, warp, destruction or cutscene-control commands.
                                drive.command(game, 'probe streamworld status', gate)
                                sent = True
                            time.sleep(.35)
                        if gate.state != drive.Gate.OPEN:
                            raise RuntimeError('observation interrupted')
                        data = read()
                        if capture := result.get('render_capture'):
                            with gate.writing():
                                active = digest(mods/'Plugins/EDF6VehicleCrew.ini')
                            capture['scenes'].append(dict(index=len(result['entries']),
                                log_sha256=hashlib.sha256(data).hexdigest(), length=len(data),
                                final_ini_sha256=active))
                        (out / f'{number:02d}-{target["map"]}.log').write_bytes(data)
                        text = data.decode('utf-8', 'replace')
                        observed = analyze(text, target)
                        if args.earth_excursion:
                            result['earth_excursion'] = streamworld_earth_trip.analyze_trip(text,args.earth_damage)
                            observed['problems'].extend(result['earth_excursion']['problems'])
                        if args.worldcover:
                            earth = target['map'] == sw.RANGE_MAP and ('STREAMWORLD Earth range lat=' in text or
                                    any(s.strip().lower() == 'earthrange=1' for s in args.ini))
                            observe_worldcover(text,observed,earth)
                        if args.worlddem:
                            observe_dem(text,observed,result['worlddem'])
                        if args.clear_spawns:
                            check_clearance(text,observed,result['local_spawn'])
                        if args.earth_local:
                            observe_local(text,observed,result['local'])
                            if args.local_return:
                                result['local_return'] = streamworld_local_trip.analyze_trip(text,result['local'])
                                observed['problems'].extend(result['local_return']['problems'])
                        result['entries'].append(dict(target=target, entered=entered, **observed))
                        print('verified' if not observed['problems'] else observed['problems'], flush=True)
                        with (out / 'vehiclecrew.log').open('ab') as f:
                            f.write(data)
                        mark = perfrun.log_mark(log)
                except Exception as exc:
                    result['error'] = str(exc)

            try:
                targets, files = prepare(game, mods, rows, out)
                result['targets'] = targets
                plugin = mods / 'Plugins' / 'EDF6VehicleCrew.dll'
                if args.crew:
                    files.append(f'{args.crew.resolve()}=Plugins/EDF6VehicleCrew.dll')
                elif not plugin.is_file():
                    raise FileNotFoundError(plugin)
                if args.fleet:
                    result['fleet'] = dict(sha256=digest(args.fleet),before_sha256=digest(mods/FLEET))
                    files.append(f'{args.fleet.resolve()}={FLEET}')
                if args.render_assets:
                    if not args.crew or args.earth_local or args.worldcover or args.worlddem or os.environ.get('EDF6_RENDER_COVERAGE','') in ('','0'):
                        raise ValueError('renderer assets require a temporary crew and a software capture')
                    result['render_assets'] = stage_render_assets(args.render_assets,mods,targets,files)
                if (any(t.get('profile', {}).get('kind', 5) != 5 for t in targets)
                        and not result.get('render_assets', {}).get('files', {}).get('MAP/AF_FRINGE.PROPS')):
                    verify_props((mods/'MAP/AF_FRINGE.PROPS').read_bytes(), targets)
                if args.worldcover:
                    result['worldcover'] = stage_worldcover(args.worldcover,mods,files)
                if args.worlddem:
                    result['worlddem'] = stage_dem(args.worlddem,mods,files,args.ini)
                if args.earth_local:
                    result['local'] = stage_local(args.earth_local,args.worlddem,result['worlddem'],files)
                if args.clear_spawns:
                    result['local_spawn'] = clear_spawns(args.clear_spawns,mods,args.earth_local,args.worlddem,files,Path(local_tmp))
                result['crew_sha256'] = digest(args.crew or plugin)
                result['source'] = 'installed' if args.installed else 'temporary'
                paths = ['Plugins/EDF6VehicleCrew.ini', 'Plugins/EDF6VehicleCrew.dll',
                         *('Plugins/' + drive.NAME + ext for ext in (*drive.SESSION_EXTS, '.session.json')),
                         *(item.partition('=')[2] for item in files), *((WORLDCOVER,) if args.worldcover else ()),
                         *((WORLDDEM,) if args.worlddem else ())]
                before = {key: digest(mods / key) for key in dict.fromkeys(paths)}
                settings = ('Debug=1', *(('RangePlace=1',) if args.crossing else ()), 'GpuFxProbe=1', 'PerfProbe=0', 'WindSound=1',
                            'TerrainDestruction=1', 'StreamWorldProps=1', *args.ini,
                            *(('PerfCombat=1',) if args.battle_engagement else ()))
                result['ini'] = settings
                result['window_probe_request'] = args.window_probe
                result['seam_fixture'] = args.seam_pulses
                if os.environ.get('EDF6_RENDER_COVERAGE', '') not in ('', '0'):
                    from render_coverage import environment_digest
                    expected = drive.ini_text_with((mods/'Plugins/EDF6VehicleCrew.ini').read_bytes(), settings)
                    result['render_capture'] = dict(
                        version=1, environment_sha256=environment_digest(os.environ),
                        before_ini_sha256=before['Plugins/EDF6VehicleCrew.ini'],
                        expected_ini_sha256=hashlib.sha256(expected).hexdigest(),
                        engine_sha256=digest(Path(game)/'EDF.dll'), scenes=[])
                mark = perfrun.log_mark(log)
                result['rc'] = drive.run(game, targets[0]['mission'], 0, (args.timeout + args.stay + (175 if args.excursion or args.earth_excursion or args.local_return or args.crossing else 30)) * len(targets),
                                         str(out / 'autopilot.log'), extra=('running',), place=tuple(files), ini=settings,
                                         during=tour, gate=gate, nudge=False, audible=False,
                                         shots=str(out / 'shots') if args.shots or args.native_shots else None,
                                         every=args.shot_interval, native_shots=args.native_shots)
            except (Exception, SystemExit) as exc:
                result['error'] = str(exc)
            finally:
                if mark is not None:
                    tail = perfrun.run_log(log, mark) or b''
                    with (out / 'vehiclecrew.log').open('ab') as f:
                        f.write(tail)
                    if error := FAULT.search(tail.decode('utf-8', 'replace')):
                        result.setdefault('error', error[0])
                if heights := result.get('worlddem'):
                    heights['restored_sha256'] = digest(mods / WORLDDEM)
                    heights['restored'] = heights['restored_sha256'] == heights['before_sha256']
                    if not heights['restored']:
                        result.setdefault('error', 'the original elevation file was not restored')
                if cover := result.get('worldcover'):
                    cover['restored_sha256'] = digest(mods / WORLDCOVER)
                    cover['restored'] = cover['restored_sha256'] == cover['before_sha256']
                    if not cover['restored']:
                        result.setdefault('error', 'the original WorldCover archive was not restored')
                result['unrestored'] = [path for path, previous in before.items() if digest(mods / path) != previous]
                if assets := result.get('render_assets'):
                    assets['restored'] = all(key in before and key not in result['unrestored'] for key in assets['files'])
                    if not assets['restored'] or not assets['active']:
                        result.setdefault('error','temporary render assets not fully verified or restored')
                if fleet := result.get('fleet'):
                    fleet['restored'] = digest(mods/FLEET) == fleet['before_sha256']
                    if not fleet['restored']:
                        result.setdefault('error','the fleet plugin was not restored')
                if placement := result.get('local_spawn'):
                    placement['restored'] = (digest(mods/LOCAL_POINTS)==placement['original'] and digest(mods/LOCAL_MISSION)==placement['mission'])
                    if not placement['restored']:
                        result.setdefault('error','the original mission or points were not restored')
                if package := result.get('local'):
                    package['restored'] = all(k in before and k not in result['unrestored'] for k in package['files'])
                    if not package['restored']:
                        result.setdefault('error','the urban fixture was not restored')
                result['game_running'] = bool(drive.game_pids())
                result['placed_files_remaining'] = drive.anything_left(game)
                archive = out / 'vehiclecrew.log'
                if capture := result.get('render_capture'):
                    capture['log_sha256'] = digest(archive)
                lifecycle(result, archive.read_text(encoding='utf-8', errors='replace') if archive.exists() else '')
                (out / 'measurements.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(out / 'measurements.json', result.get('error', ''), flush=True)
    return int(not result['ok'])


if __name__ == '__main__':
    raise SystemExit(live_place.run(main, __file__))
