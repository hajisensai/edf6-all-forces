"""Passive off-screen observation of the stock Erginus attacks.

Default is preflight only. --run uses the existing offline mission,
normal exit, mission-cycle result suppression and save verification.
No input, equipment or mission-script override is supplied.
--stock-blast runs a distinct comparison with stock blast handling for
that offline process only. Its evidence does not certify the default.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import math
from pathlib import Path
import re
import shutil

import _paths_autopilot  # noqa: F401
import allforces_launch
import drive
import gamedir
import perfrun
import live_place
import save_backup
import sgo


MISSION = 'range:5'
KEY = 'EDF6/EDF6TR_PVP_ERGINUS'
EXPECTED = {'MISSION.AC':'44b47bc6d6a4b06eaa8f70628287044b71460b9cc0e5e0534710d7619433f5a5',
            'MISSION.RMPA':'d492c981a353ef628ad4654e82ea67a68e07b7e70a9cc23e085d80d6dc6b2dbb'}


def digest(path):
    if not path.is_file():
        return None
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def saves():
    root = Path(save_backup.save_root()) / save_backup.SAVES
    return {str(p.relative_to(root)): digest(p) for p in root.rglob('*') if p.is_file()}


def _values(line):
    return {k:float(v) if '.' in v else int(v)
            for k,v in re.findall(r'\b(\w+)=(-?\d+(?:\.\d+)?)(?=\s|$)',line)}


def _clock(line):
    match = re.search(r'\[(\d+):(\d+):(\d+\.\d+)\]',line)
    return (int(match[1])*3600+int(match[2])*60+float(match[3])) if match else None


def analyze(crew, pilot, *, stock_blast=None):
    problems=[]
    rows=[]
    states=[]
    periods=[]
    for line in crew.splitlines():
        if 'SWRECOVER ' in line:
            tag=line.partition('SWRECOVER ')[2].split()[0]
            rows.append(dict(tag=tag,stamp=_clock(line),**_values(line)))
        if 'SWBONES state ' in line:
            states.append(dict(stamp=_clock(line),**_values(line)))
        if 'PERFCOMBAT frames=' in line:
            periods.append((_clock(line),_values(line)))
    if any(token in crew for token in ('SWROUND planned','SWBACK hit','SWWIN hit','SWSTANDBY ',
                                       'SWJOURNEY begin','CRASH unhandled')):
        problems.append('conflicting probe or game fault')
    for reason in re.findall(r'SWRECOVER incomplete reason=(\S+)',crew):
        problems.append('incomplete observation: '+reason)
    if any(r['tag']=='incomplete' for r in rows) and not problems:
        problems.append('incomplete observation')
    if (not all(token in pilot for token in ('CYCLE armed:', 'CYCLE 0/1 entered: the mission runs (row 5)',
                                             'CYCLE result=2 ABORT', 'Result_Offline skipped', 'CYCLE done:')) or
            re.search(r'CYCLE (?:failed|refused)|CYCLE result=1 CLEAR|ended on its own',pilot)):
        problems.append('offline result suppression and normal withdrawal were not verified')
    if not periods or any(p.get('rounds_player',0) for _,p in periods):
        problems.append('missing combat witness or player fire detected')
    selected=[r for r in rows if r['tag'] not in ('requested','loss','rising')]
    summary=dict(records=rows,problems=problems,enemy_hits=0,verified=False,
                 states=states,enemy_hits_total=sum(p.get('enemy_hits',0) for _,p in periods),
                 player_rounds=sum(p.get('rounds_player',0) for _,p in periods),
                 blast_mode='historical' if stock_blast is None else ('stock' if stock_blast else 'default'))
    if stock_blast is not None:
        expected=int(not stock_blast)
        summary['expected_model']=expected
        if ('BLASTWAVE installed:' not in crew or not states or
                any(s.get('ExplosionModel')!=expected or s.get('effective')!=expected or
                    s.get('gravity_ready')!=1 for s in states)):
            problems.append('runtime explosion settings are absent, inconsistent or different from this comparison')
    if [r['tag'] for r in selected]!=['ready','fallen','motion','recovered']:
        problems.append('natural standing, knockdown, simulation and recovery were not all observed')
        return summary
    start,fall,move,end=selected
    fields=('ms','same','verified','mode1','mode4','joined','queued','instances','fallen','support','hp','max',
            'loss','hit_ms','down_ms','active_steps','moving_steps','speed','relative_m','standing_steps','stable_ms')
    if any(any(k not in r or not math.isfinite(r[k]) for k in fields) for r in selected):
        problems.append('missing native sample data')
        return summary
    if (not start['ms']<fall['ms']<move['ms']<end['ms'] or
            any(r['same']!=1 or r['verified']!=18 or r['queued'] or r['hp']<=0 or r['max']!=start['max'] for r in selected)):
        problems.append('control identity, maximum health or native ordering changed')
    if any(r['mode1']!=18 or r['mode4'] or r['joined'] or r['instances']!=18 or r['fallen'] or
           r['support']!=1 for r in (start,end)):
        problems.append('not all standby parts returned with player foot support')
    if any(r['mode1'] or r['mode4']!=18 or r['joined']!=18 or r['instances'] or r['fallen']!=1 for r in (fall,move)):
        problems.append('incomplete full-body activation')
    if (not 0<=fall['ms']-fall['hit_ms']<=1000 or fall['loss']<=0 or fall['hp']>=start['hp'] or
            any(r['down_ms']!=fall['ms'] for r in (fall,move,end)) or
            move['active_steps']<3 or move['moving_steps']<2 or move['speed']<=.05 or move['relative_m']<=.005 or
            end['standing_steps']<6 or end['stable_ms']<250 or not any(r['tag']=='rising' for r in rows)):
        problems.append('no health loss, independent bone motion or stable recovery')
    if fall['stamp'] is not None:
        # Workspace timestamps are wall clock. Relate the HP transition
        # to a stock enemy damage period, including a midnight rollover.
        for when,p in periods:
            if when is None:
                continue
            dt=(when-fall['stamp']+43200.)%86400.-43200.
            if -1.<=dt<=.75 and p.get('enemies')==2:
                summary['enemy_hits']+=p.get('enemy_hits',0)
    if not summary['enemy_hits']:
        problems.append('no corroborating enemy damage in the knockdown interval')
    summary['verified']=not problems
    return summary


def _range_configured(ini):
    # Match drive.pack_content against the isolated install without
    # mounting it. The plugin only accepts the fixed range id (kRange).
    section=''
    for line in ini.read_text(encoding='utf-8-sig',errors='replace').splitlines():
        line=line.strip()
        if line.startswith('[') and line.endswith(']'):
            section=line[1:-1].strip().lower()
        elif section=='vehiclecrew':
            key,_,value=line.partition('=')
            if key.strip().lower()=='testrangecontent':
                return bool(re.fullmatch(r'0*68(?:[ \t]*[;#].*)?',value.strip()))
    return False


def preflight(game,crew,autopilot,*,active=False):
    # The launcher chooses one complete install. Never mix the user's
    # ordinary Mods directory with files in the isolated profile.
    mods=Path(allforces_launch.plugins_dir(game)).parent
    if not allforces_launch.is_installed(game) or not _range_configured(mods/'Plugins/EDF6VehicleCrew.ini'):
        raise RuntimeError('missing installed plugin or offline range pack')
    if active and (mods!=Path(game,'Mods') or drive.mission_target(game,MISSION)!=(5,68)):
        raise RuntimeError('the mounted mission and the game driver disagree')
    mission=mods/'MISSION'/KEY
    listing=sgo.load(data=(mods/'MISSION/MISSIONLIST_EDF6TR.OFFLINE.LIST.SGO').read_bytes())['table']
    if (len(listing)<=5 or list(listing[5][:3])!=[5.,'app:/Mission/'+KEY,KEY]
            or (mission/'MISSION.BVM').exists()):
        raise RuntimeError('the installed offline mission differs')
    if any(digest(mission/k)!=v for k,v in EXPECTED.items()):
        raise RuntimeError('the original Erginus script or spawn points differ')
    if (mods/'Plugins'/drive.LOADOUT).exists():
        raise RuntimeError('an existing equipment override is present')
    if not crew.is_file() or not autopilot.is_file() or '=' in str(crew):
        raise RuntimeError('matching offline probe binaries required')
    return mods


@contextmanager
def _mounted_profile(game,crew,autopilot,report):
    with drive.gamelease.lease(game,'Read-only player recovery verification'):
        drive.require_closed()
        profile=preflight(game,crew,autopilot)

        def layout():
            root=Path(game)
            folders=(root/'Mods',root/allforces_launch.AF_DIR,root/allforces_launch.BACKUP_DIR)
            return (tuple(p.stat().st_ino if p.exists() else None for p in folders),
                    digest(root/allforces_launch.INI_FILE),digest(root/allforces_launch.STATE_FILE))

        before=layout()
        identity=profile.stat().st_ino
        try:
            with drive.test_mount(game):
                mods=preflight(game,crew,autopilot,active=True)
                if mods.stat().st_ino!=identity:
                    raise RuntimeError('the selected installation changed on mount')
                yield mods
        finally:
            report['profile_restored']=layout()==before
            if not report['profile_restored']:
                report['problems'].append('the selected profile or loader state did not restore exactly')


def _settings(stock_blast):
    base=('Debug=1','PerfCombat=1','PerfProbe=0')
    return base+('ExplosionModel=0',) if stock_blast else base


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('out',type=Path)
    ap.add_argument('--crew',required=True,type=Path)
    ap.add_argument('--autopilot',required=True,type=Path)
    ap.add_argument('--run',action='store_true',help='launch after validating mission and backups')
    ap.add_argument('--stock-blast',action='store_true',help='separate stock blast comparison in this run only')
    args=ap.parse_args()
    game=gamedir.find_or_dev()
    crew,autopilot=args.crew.resolve(),args.autopilot.resolve()
    if not args.run:
        preflight(game,crew,autopilot)
        print('Offline mission and probe preflight passed. Game not launched.')
        return 0
    out=args.out.resolve()
    out.mkdir(parents=True,exist_ok=False)
    report=dict(mission=MISSION,difficulty=0,problems=[],verified=False,
                blast_mode='stock' if args.stock_blast else 'default')
    with _mounted_profile(game,crew,autopilot,report) as mods:
        before_saves=saves()
        if not before_saves or not any(p.upper().endswith('MAIN.GST') for p in before_saves):
            raise RuntimeError('missing current saves, no launch')
        backup=out/'save-before'
        shutil.copytree(Path(save_backup.save_root())/save_backup.SAVES,backup)
        if any(digest(backup/p)!=h for p,h in before_saves.items()) or before_saves!=saves():
            raise RuntimeError('save backup could not be verified, no launch')
        names=['Plugins/EDF6VehicleCrew.dll','Plugins/EDF6VehicleCrew.ini',
               *['Plugins/'+drive.NAME+ext for ext in (*drive.SESSION_EXTS,'.session.json')]]
        before={k:digest(mods/k) for k in names}
        log=perfrun.plugin_log(game)  # run_log appends .1/.2 for rotated logs
        mark=perfrun.log_mark(log)
        try:
            report['crew_sha256']=digest(crew)
            report['autopilot_sha256']=digest(autopilot)
            report['driver_rc']=drive.run(game,MISSION,0,270,str(out/'autopilot.log'),
                extra=('probe swshift recovery',),cycle=(1,90.,False),
                place=(f'{crew}=Plugins/EDF6VehicleCrew.dll',),
                ini=_settings(args.stock_blast),probe_dll=str(autopilot),nudge=False,audible=False)
            raw=perfrun.run_log(log,mark) or b''
            (out/'vehiclecrew.log').write_bytes(raw)
            pilot=(out/'autopilot.log').read_text(encoding='utf-8',errors='replace')
            report.update(analyze(raw.decode('utf-8','replace'),pilot,stock_blast=args.stock_blast))
            if not raw or raw.startswith(b'(perfrun:'):
                report['problems'].append('the marked session log is incomplete')
            if report['driver_rc']:
                report['problems'].append('driver did not verify clean muted shutdown')
        except Exception as err:
            report['problems'].append(str(err))
        finally:
            report['save_files_checked']=len(before_saves)
            report['saves_unchanged']=before_saves==saves()
            report['files_restored']=before=={k:digest(mods/k) for k in names}
            if not report['saves_unchanged']:
                report['problems'].append('save files changed; keep the verified local backup')
            if not report['files_restored']:
                report['problems'].append('temporary probe files did not restore exactly')
    report['verified']=not report['problems']
    report['default_recoveries']=int(report['verified'] and not args.stock_blast)
    report['stock_recoveries']=int(report['verified'] and args.stock_blast)
    (out/'recovery.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
    print(out/'recovery.json',report['problems'])
    return int(not report['verified'])


if __name__=='__main__':
    raise SystemExit(live_place.run(main, __file__, lambda a: '--run' in a))
