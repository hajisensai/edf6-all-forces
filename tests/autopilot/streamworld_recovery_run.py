"""Passive off-screen observation of the stock Erginus attacks.

Default is preflight only. --run uses the existing offline mission,
normal exit, mission-cycle result suppression and save verification.
No input, equipment or mission-script override is supplied.
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import re
import shutil

import _paths_autopilot  # noqa: F401
import drive
import gamedir
import perfrun
import save_backup
import sgo
from building_scenario import digest, saves


MISSION = 'range:5'
KEY = 'EDF6/EDF6TR_PVP_ERGINUS'
EXPECTED = {'MISSION.AC':'44b47bc6d6a4b06eaa8f70628287044b71460b9cc0e5e0534710d7619433f5a5',
            'MISSION.RMPA':'d492c981a353ef628ad4654e82ea67a68e07b7e70a9cc23e085d80d6dc6b2dbb'}


def _values(line):
    return {k:float(v) if '.' in v else int(v)
            for k,v in re.findall(r'\b(\w+)=(-?\d+(?:\.\d+)?)(?=\s|$)',line)}


def _clock(line):
    match = re.search(r'\[(\d+):(\d+):(\d+\.\d+)\]',line)
    return (int(match[1])*3600+int(match[2])*60+float(match[3])) if match else None


def analyze(crew, pilot):
    problems=[]
    rows=[]
    periods=[]
    for line in crew.splitlines():
        if 'SWRECOVER ' in line:
            tag=line.partition('SWRECOVER ')[2].split()[0]
            rows.append(dict(tag=tag,stamp=_clock(line),**_values(line)))
        if 'PERFCOMBAT frames=' in line:
            periods.append((_clock(line),_values(line)))
    if any(token in crew for token in ('SWROUND planned','SWBACK hit','SWWIN hit','SWSTANDBY ',
                                       'SWJOURNEY begin','CRASH unhandled','SWRECOVER incomplete')):
        problems.append('conflicting probe, incomplete identity or game fault')
    if (not all(token in pilot for token in ('CYCLE armed:', 'CYCLE 0/1 entered: the mission runs (row 5)',
                                             'CYCLE result=2 ABORT', 'Result_Offline skipped', 'CYCLE done:')) or
            re.search(r'CYCLE (?:failed|refused)|CYCLE result=1 CLEAR|ended on its own',pilot)):
        problems.append('offline result suppression and normal withdrawal were not verified')
    if not periods or any(p.get('rounds_player',0) for _,p in periods):
        problems.append('missing combat witness or player fire detected')
    selected=[r for r in rows if r['tag'] not in ('requested','loss','rising')]
    summary=dict(records=rows,problems=problems,enemy_hits=0,verified=False)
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


def preflight(game,crew,autopilot):
    mods=Path(game,'Mods')
    mission=mods/'MISSION'/KEY
    row,mode=drive.mission_target(game,MISSION)
    listing=sgo.load(data=(mods/'MISSION/MISSIONLIST_EDF6TR.OFFLINE.LIST.SGO').read_bytes())['table']
    if row!=5 or mode<=0 or listing[row][2]!=KEY or (mission/'MISSION.BVM').exists():
        raise RuntimeError('the installed offline mission differs')
    if any(digest(mission/k)!=v for k,v in EXPECTED.items()):
        raise RuntimeError('the original Erginus script or spawn points differ')
    if (mods/'Plugins'/drive.LOADOUT).exists():
        raise RuntimeError('an existing equipment override is present')
    if not crew.is_file() or not autopilot.is_file() or '=' in str(crew):
        raise RuntimeError('matching offline probe binaries required')
    return mods


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('out',type=Path)
    ap.add_argument('--crew',required=True,type=Path)
    ap.add_argument('--autopilot',required=True,type=Path)
    ap.add_argument('--run',action='store_true',help='launch after validating mission and backups')
    args=ap.parse_args()
    game=gamedir.find_or_dev()
    crew,autopilot=args.crew.resolve(),args.autopilot.resolve()
    if not args.run:
        preflight(game,crew,autopilot)
        print('Offline mission and probe preflight passed. Game not launched.')
        return 0
    out=args.out.resolve()
    out.mkdir(parents=True,exist_ok=False)
    report=dict(mission=MISSION,difficulty=0,problems=[],verified=False)
    with drive.gamelease.lease(game,'Read-only player recovery verification'):
        drive.require_closed()
        mods=preflight(game,crew,autopilot)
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
        log=mods/'Plugins/EDF6VehicleCrew.log'
        mark=perfrun.log_mark(log)
        try:
            report['crew_sha256']=digest(crew)
            report['autopilot_sha256']=digest(autopilot)
            report['driver_rc']=drive.run(game,MISSION,0,270,str(out/'autopilot.log'),
                extra=('probe swshift recovery',),cycle=(1,90.,False),
                place=(f'{crew}=Plugins/EDF6VehicleCrew.dll',),
                ini=('Debug=1','PerfCombat=1','PerfProbe=0'),probe_dll=str(autopilot),nudge=False,audible=False)
            raw=perfrun.run_log(log,mark) or b''
            (out/'vehiclecrew.log').write_bytes(raw)
            pilot=(out/'autopilot.log').read_text(encoding='utf-8',errors='replace')
            report.update(analyze(raw.decode('utf-8','replace'),pilot))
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
    (out/'recovery.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
    print(out/'recovery.json',report['problems'])
    return int(not report['verified'])


if __name__=='__main__':
    raise SystemExit(main())
