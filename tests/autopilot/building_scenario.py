"""Two independent building shots in stock offline mission 15. Without --run, only prepares assets.

Use a matching VehicleCrew DLL/linker map, building-aware Autopilot and a matching building-enabled DSTR.
The first trial targets the roof; the second reloads the same building whole before hitting the
middle storey. Match both the MapObject damage and the renderer/Havok evidence to placement 13.
"""
import argparse
import hashlib
import itertools
import json
import math
from pathlib import Path
import re
import shutil
import struct
import time

import drive
import rmpa
import rootcpk
import save_backup


MISSION = 'MISSION/EDF6/RM015_3'
MAP = 'NW_DANTI01'
PARTS = {'roof': 5, 'middle': 3, 'offset': 1, 'warehouse': 33, 'weakroof': 5, 'strongroof': 5}


def digest(path):
    if not path.is_file():
        return None
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def saves():
    root = Path(save_backup.save_root()) / save_backup.SAVES
    return {str(p.relative_to(root)): digest(p) for p in root.rglob('*') if p.is_file()}


class CrewLog:
    def __init__(self, path):
        self.path = path
        self.identity, self.offset = (0, 0)
        self.partial = b''
        if path.is_file():
            info = path.stat()
            self.identity, self.offset = info.st_ino, info.st_size

    def read(self):
        if not self.path.is_file():
            return []
        info = self.path.stat()
        data = b''
        if self.identity and self.identity != info.st_ino:
            generations = [self.path.with_suffix(ext) for ext in ('.log.2', '.log.1')]
            found = False
            for older in generations:
                if not older.is_file():
                    continue
                if older.stat().st_ino == self.identity:
                    with older.open('rb') as f:
                        f.seek(self.offset)
                        data = f.read()
                    found = True
                elif found:
                    data += older.read_bytes()
            if not found:
                self.partial = b''
            self.offset = 0
        self.identity = info.st_ino
        if info.st_size < self.offset:
            self.offset, self.partial = 0, b''
        with self.path.open('rb') as file:
            file.seek(self.offset)
            data += file.read()
            self.offset = file.tell()
        lines = (self.partial + data).split(b'\n')
        self.partial = lines.pop()
        return [s.decode('utf-8', 'replace') for s in lines]


def prepare(game, out, plugin, linkmap, dstr, offset, warehouse=False, ground=False, spawn_at=None):
    if dstr.read_bytes()[:8] != b'DSTR' + struct.pack('<I', 10):
        raise ValueError('A building-enabled v10 DSTR matching the DLL is required')
    pe = plugin.read_bytes()
    stamp = struct.unpack_from('<I', pe, struct.unpack_from('<I', pe, 0x3c)[0]+8)[0]
    with linkmap.open(encoding='utf-8', errors='replace') as f:
        header = ''.join(f.readline() for _ in range(8))
    if not re.search(rf'Timestamp is 0*{stamp:x}\b', header, flags=re.I):
        raise ValueError('Linker map must match the test plugin timestamp')
    stock = rootcpk.Game(game)
    mission = 'MISSION/EDF6/M094' if warehouse else MISSION
    map_name = 'NW_RINKAI01' if warehouse else MAP
    source = stock.read(mission, 'MISSION.RMPA')
    script = stock.read(mission, 'MISSION.AC').decode('utf-8-sig')
    if f'app:/map/{map_name.casefold()}.mac' not in script.casefold():
        raise ValueError('Unexpected stock map')
    player = re.search(r'\bCreatePlayer\(\s*"([^"]+)"', script).group(1)
    # Clear street southeast of the placement; at least 13 m from every mapped building footprint.
    watch = spawn_at or (((-612.5, 1.3, 460.57), (-602.3, 0.15, 460.57)) if ground else
             ((944.64, 2, 135.2), (1007.45, 9.52, 60.35)) if warehouse else
             ((637.49, 2, 518.13), (655.78, 6.05, 549.82)) if offset else
             ((391.12, 2, 183.01), (438.77, 8.36, 183.01)))
    changed = rmpa.moved(source, {player: watch})
    spawn = out / 'observer.RMPA'
    spawn.write_bytes(changed)
    return {f'{mission}/MISSION.RMPA': spawn, 'Plugins/EDF6VehicleCrew.dll': plugin,
            'Plugins/EDF6VehicleCrew.map': linkmap, f'MAP/{map_name}.DESTRUCT': dstr}


def evaluate(stage, lines):
    record = 10992 if stage=='ground' else 1775 if stage == 'warehouse' else 66 if stage == 'offset' else 13
    events = [(int(m[1]), int(m[2])) for s in lines
              if (m := re.search(rf'BUILDING HIT record={record} part=(\d+) remaining=(\d+)', s))]
    hit = [p for p, _ in events]
    draws = {}
    errors = {}
    up_errors = {}
    for s in lines:
        draw = re.search(rf'BUILDING DRAW record={record} part=(\d+) step=(\d+) world=\((.*?)\) quat=\((.*?)\)', s)
        body = re.search(rf'BUILDING BODY record={record} part=(\d+) step=(\d+) actual=\((.*?)\) wanted=\((.*?)\)', s)
        if draw:
            draws.setdefault(draw[1], []).append((int(draw[2]), [float(v) for v in draw[3].split(',')],
                                                   [float(v) for v in draw[4].split(',')]))
        if body:
            errors.setdefault(body[1], []).append(math.dist([float(v) for v in body[3].split(',')],
                                                           [float(v) for v in body[4].split(',')]))
            up = re.search(r' up=\((.*?)\) wantedUp=\((.*?)\)',s)
            if up:
                up_errors.setdefault(body[1], []).append(math.dist([float(v) for v in up[1].split(',')],
                                                                   [float(v) for v in up[2].split(',')]))
    move = [int(m[1]) for s in lines if (m := re.search(rf'BUILDING MOVE record={record} parts=(\d+)', s))]
    contacts = [s.strip() for s in lines if f'BUILDING CONTACT record={record} ' in s]
    tips = any(f'BUILDING MOVE record={record} ' in s and 'tips=1' in s for s in lines)
    # Compare two independently drawn original parts at identical physics steps. Sampling without
    # a common step (a culled part or a missing intermediate frame) is inconclusive.
    by_step = {part:{step:(pos,quat) for step,pos,quat in rows} for part,rows in draws.items()}
    members = sorted(draws) if stage in ('offset','ground') else ['4','5']
    steps = sorted(set.intersection(*(set(by_step.get(p, {})) for p in members))) if len(members)>=2 else []
    drifts = []
    if len(steps)>=2:
        for a,b in itertools.combinations(members,2):
            distances = [math.dist(by_step[a][s][0],by_step[b][s][0]) for s in steps]
            drifts.append(max(distances)-min(distances))
    drift = max(drifts, default=None)
    fall = {p:by_step[p][steps[0]][0][1]-by_step[p][steps[-1]][0][1]
            for p in members} if len(steps)>=2 else {}
    tilt = {}
    for p in fall:
        first=by_step[p][steps[0]][1]
        def rotation(current):
            norm=math.sqrt(sum(a*a for a in first)*sum(a*a for a in current))
            if not norm:
                return math.nan
            return math.degrees(2*math.acos(min(1,abs(sum(a*b for a,b in zip(first,current)))/norm)))
        tilt[p] = max(rotation(by_step[p][s][1]) for s in steps)
    max_error = max((e for samples in errors.values() for e in samples),default=None)
    max_up_error = max((e for samples in up_errors.values() for e in samples),default=None)
    return {'hit': events, 'move_groups': move, 'render_samples': draws, 'max_body_error_m': max_error,
            'common_render_steps':steps, 'interpart_distance_drift_m':drift, 'drop_m':fall,
            'tips':tips, 'max_render_rotation_degrees':tilt, 'max_body_up_error':max_up_error,
            'contacts': contacts,
            'observed': (events == [(5,5)] and not move if stage == 'roof' else
                         (stage=='ground' or PARTS[stage] in hit) and any(n>=2 for n in move) and drift is not None and drift<.15
                         and max(fall.values())>.25 and set(members)<=errors.keys() and max_error<.15 and bool(contacts)
                         and (stage!='offset' or (tips and min(tilt.values())>5 and set(members)<=up_errors.keys()
                                                  and max_up_error<.025)))}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--plugin', type=Path, required=True)
    ap.add_argument('--autopilot', type=Path, required=True)
    ap.add_argument('--linker-map', type=Path, required=True)
    ap.add_argument('--destruct', type=Path, required=True)
    ap.add_argument('--mac', type=Path, help='NW_DANTI01 MAC containing the independently registered building parts')
    ap.add_argument('--map-dir', type=Path, help='stage all four matching production map assets')
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--offset', action='store_true', help='test the eccentric two-part group of placement 66')
    ap.add_argument('--warehouse', action='store_true', help='test the single-model warehouse split at harbour record 1775')
    ap.add_argument('--ground', action='store_true', help='dig under grounded stock building 10992 without firing a weapon')
    ap.add_argument('--compat', choices=('enabled','disabled'), help='compare 0.5 and 3 m weapon impacts at the same collision surface')
    ap.add_argument('--run', action='store_true')
    ap.add_argument('--audible', action='store_true', help='play the sound (default: silent); ask the user first')
    args = ap.parse_args()
    game = drive.gamedir.find_or_dev()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    map_name = 'NW_RINKAI01' if args.warehouse else MAP
    row = 109 if args.warehouse else 14
    if sum((args.warehouse,args.offset,args.ground,bool(args.compat)))>1:ap.error('Select one scenario')
    stages = (('weakroof','strongroof') if args.compat else ('ground',) if args.ground else ('warehouse',)
              if args.warehouse else ('offset',) if args.offset else ('roof','middle'))
    places = prepare(game, out, args.plugin.resolve(), args.linker_map.resolve(), args.destruct.resolve(), args.offset, args.warehouse,args.ground)
    if args.mac:
        if not args.mac.is_file():
            ap.error('missing NW_DANTI01 MAC: ' + str(args.mac))
        places[f'MAP/{map_name}.MAC'] = args.mac.resolve()
    if args.map_dir:
        for ext in ('MAC','MAD','RAB','DESTRUCT'):
            name=f'{map_name}.{ext}'
            file=(args.map_dir/name).resolve()
            if not file.is_file() or (ext=='DESTRUCT' and digest(file)!=digest(args.destruct)):
                ap.error(f'Missing or inconsistent production map asset {name}')
            places[f'MAP/{name}']=file
    if not args.run:
        print('Prepared', out, flush=True)
        return 0
    result = {'stages': {}, 'sources': {k: digest(v) for k, v in places.items()}}
    gate = drive.Gate()
    with drive.gamelease.lease(game, 'NW_DANTI01 building structure tests'):
        drive.require_closed()
        expected_probe=digest(args.autopilot)
        if not expected_probe:
            raise RuntimeError('Missing probe snapshot')
        pre_saves = saves()
        if not pre_saves:
            raise RuntimeError('Player save files unavailable for validation')
        backup = out / 'save-before'
        shutil.copytree(Path(save_backup.save_root()) / save_backup.SAVES, backup)
        if any(digest(backup / p) != sha for p, sha in pre_saves.items()):
            raise RuntimeError('Save snapshot changed during copy')
        files = {*places, 'Plugins/EDF6Autopilot.dll', 'Plugins/EDF6VehicleCrew.ini'}
        before = {k: digest(Path(game, 'Mods', k)) for k in files}
        log = CrewLog(Path(drive.plugins(game), 'EDF6VehicleCrew.log'))
        def during():
            try:
                if digest(Path(drive.plugins(game),'EDF6Autopilot.dll')) != expected_probe:
                    raise RuntimeError('Installed probe differs from the preflight hash')
                result['autopilot_sha256']=expected_probe
                with (out / 'building.log').open('w', encoding='utf-8', buffering=1) as stream:
                    for i, stage in enumerate(stages):
                        if i:
                            drive.command(game, drive.next_command(str(row), 0), gate)
                        crew = []
                        def poll():
                            if gate.state != gate.OPEN or not drive.game_pids():
                                raise RuntimeError('Game ended before building observation finished')
                            for line in log.read():
                                if 'BUILDING' in line or 'TERRAINDIG map' in line or 'HOOK building' in line or (
                                        args.ground and ('TERRAINDIG debug key:' in line or 'TERRAINDIG event ' in line)):
                                    stream.write(line.rstrip()+'\n')
                                    crew.append(line)
                        end = time.monotonic()+120
                        while time.monotonic()<end:
                            poll()
                            entry = drive.entry_outcome(drive.rows(game), i)
                            if entry and entry[0] == 'entered' and not drive.entry_mismatch(entry[1],row,0,0) and any(
                                    f'TERRAINDIG map {map_name}:' in s for s in crew):
                                break
                            time.sleep(.25)
                        else:
                            raise RuntimeError('No matching real NW_DANTI01 mission entry')
                        # RUNNING is emitted during mission selection; map preloading also starts
                        # well before the soldier exists. Require a fresh game-thread observation.
                        record = 10992 if args.ground else 1775 if args.warehouse else 66 if stage=='offset' else 13
                        ready_deadline = time.monotonic()+180
                        while time.monotonic()<ready_deadline:
                            poll()
                            cursor=len(drive.rows(game))
                            drive.command(game,f'probe building state{record}',gate)
                            time.sleep(1)
                            if any(f'BUILDTEST snapshot record={record} ' in line and 'player=1' in line
                                   for line in drive.rows(game)[cursor:]):
                                break
                        else:
                            raise RuntimeError(f'No live local soldier for building {record}')
                        registration = 0
                        roof_surface = None
                        def snapshot():
                            nonlocal registration,roof_surface
                            cursor=len(drive.rows(game))
                            drive.command(game,f'probe building state{record}',gate)
                            until=time.monotonic()+8
                            while time.monotonic()<until:
                                fresh=drive.rows(game)[cursor:]
                                if any(f'BUILDTEST snapshot record={record} ' in s for s in fresh):
                                    registration=next((int(m[1]) for line in fresh if
                                                       (m:=re.search(rf'BUILDTEST binding record={record} .* registered=(\d+)',line))),0)
                                    roof_surface=next((float(m[1]) for line in fresh if
                                                       (m:=re.search(r'BUILDTEST roof-ray record=13 y=([-.\d]+)',line))),None)
                                    return {m[1]:(int(m[2]),int(m[3])) for s in fresh
                                            if (m:=re.search(rf'BUILDTEST STATE record={record} part=(\d+) drawable=(\d+) collision=(\d+)',s))}
                                time.sleep(.2)
                            raise RuntimeError('Timed out sampling actual building parts')
                        framing=[]
                        for attempt in range(12):
                            cursor=len(drive.rows(game))
                            before_parts=snapshot()
                            poses=[p for s in drive.rows(game)[cursor:] if
                                   (p:=re.search(rf'BUILDTEST framing record={record} ndc=\(([-.\d]+),([-.\d]+)\)',s))]
                            if not poses:
                                raise RuntimeError(f'No visible projection for building {record}')
                            x,y=map(float,poses[-1].groups())
                            framing.append((x,y))
                            tolerance=.018 if args.ground else .14
                            if abs(x)<=tolerance and abs(y)<=tolerance:
                                break
                            horizontal=abs(x)>abs(y)
                            delta=x if horizontal else y
                            key=(('look_right' if x>0 else 'look_left') if horizontal else
                                 ('look_up' if y>0 else 'look_down'))
                            drive.key(game,key,max(16,min(200,int(abs(delta)*95))),gate)
                            time.sleep(.5)
                        drive.shot(str(out / (stage+'-before.png')))
                        before_registration=registration
                        before_surface=roof_surface
                        start=len(crew)
                        if args.ground:
                            for _ in range(32):
                                drive.key(game,'79',350,gate)
                                time.sleep(.4)
                                poll()
                                if any(f'BUILDING GROUND record={record} ' in line for line in crew[start:]):
                                    break
                        else:
                            drive.command(game, 'probe building '+stage, gate)
                        impact_surface=None
                        for delay, label in ((.35,'impact'),(1.3,'fall'),(5,'rest'),(4,'settled')):
                            time.sleep(delay)
                            poll()
                            if label=='impact' and record==13:
                                snapshot()
                                impact_surface=roof_surface
                            drive.shot(str(out / (stage+'-'+label+'.png')))
                        obs=evaluate(stage,crew[start:])
                        after_parts=snapshot()
                        obs.update(before_parts=before_parts,after_parts=after_parts,framing=framing,
                                   registered_before=before_registration,registered_after=registration,
                                   roof_surface_before=before_surface,roof_surface_at_impact=impact_surface,
                                   roof_surface_after=roof_surface)
                        initial={k for k,v in before_parts.items() if v==(1,1)}
                        final={k for k,v in after_parts.items() if v==(1,1)}
                        obs['stable_roof_check'] = stage!='roof' or (initial==set('012345') and final==set('01234'))
                        obs['observed'] = obs['observed'] and obs['stable_roof_check']
                        if stage=='warehouse':
                            obs['observed']=(any(part==33 for part,_ in obs['hit']) and len(initial)==106 and
                                             final==initial-{'33'} and after_parts.get('33')==(0,0))
                        if args.compat=='enabled':
                            obs['observed']=before_registration==7 and initial==set('012345') and (
                                (stage=='weakroof' and not obs['hit'] and final==initial) or
                                (stage=='strongroof' and obs['hit']==[(5,5)] and final==initial-{'5'}))
                        if args.compat=='disabled':
                            obs['observed']=not obs['hit'] and before_registration==1 and (
                                (stage=='weakroof' and registration==1) or (stage=='strongroof' and registration==0))
                        obs['projectile_spawned'] = any(f'BUILDTEST stage={stage} real GrenadeBullet01 spawned=1' in s
                                                        for s in drive.rows(game))
                        if args.ground:
                            triggered=next((i for i,s in enumerate(crew[start:]) if f'BUILDING GROUND record={record} ' in s),None)
                            obs['dig_receipts']=[s for s in crew[start:] if 'TERRAINDIG debug key: an 8 m blast' in s]
                            obs['detached_by_ground']=triggered is not None and not any(
                                f'BUILDING HIT record={record} ' in s for s in crew[start:start+triggered])
                            obs['observed']=bool(obs['observed'] and obs['dig_receipts'] and obs['detached_by_ground'])
                        result['stages'][stage]=obs
            except Exception as error:
                result['error'] = str(error)
        result['driver_rc'] = drive.run(game,str(row),0,500,str(out/'autopilot.log'),extra=('running',),
                                        place=tuple(f'{path}={dest}' for dest,path in places.items()),
                                        ini=('Debug=1','TerrainDestruction='+str(int(args.compat!='disabled')),
                                             'TerrainDestructDebugKey=121'),during=during,gate=gate,
                                        probe_dll=str(args.autopilot.resolve()),audible=args.audible)
        result['files_restored'] = before == {k: digest(Path(game, 'Mods', k)) for k in files}
        result['save_files_checked'] = len(pre_saves)
        result['saves_unchanged'] = pre_saves == saves()
    (out/'evidence.json').write_text(json.dumps(result,indent=2),encoding='utf-8')
    print(out/'evidence.json',flush=True)
    return int(result['driver_rc'] or not result['files_restored'] or not result['saves_unchanged'] or
               len(result['stages'])!=len(stages) or any(not s['observed'] or (name!='ground' and not s['projectile_spawned'])
                                                for name,s in result['stages'].items()))


if __name__ == '__main__':
    raise SystemExit(main())
