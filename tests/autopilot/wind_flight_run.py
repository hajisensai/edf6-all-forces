"""Offline range gate for independent fixed wings, legacy packs and the unmodified helicopter."""
from __future__ import annotations
import argparse
import json
import hashlib
from pathlib import Path
import re
import time
import _paths_autopilot  # noqa: F401
import drive
import gamedir
import gamelease
import gen
import perfrun


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('out', type=Path)
    group=ap.add_mutually_exclusive_group()
    group.add_argument('--crew', type=Path)
    group.add_argument('--installed', action='store_true', help='do not place a test DLL')
    ap.add_argument('--aircraft',choices=('fighter','strike','heli'),default='fighter')
    ap.add_argument('--assets',type=Path,help='temporarily place new player SGOs from this OBJECT folder')
    ap.add_argument('--eject',action='store_true',help='exit in flight and check the real pilot and canopy')
    ap.add_argument('--mixed',action='store_true',help='park the selected plane with an Eros, or both planes for the Eros test')
    ap.add_argument('--legacy',action='store_true',help='verify the installed old 506 assets')
    ns = ap.parse_args()
    if ns.eject and ns.aircraft=='heli':
        ap.error('ejection requires a player jet')
    if ns.legacy and ns.mixed and ns.aircraft=='heli':
        ap.error('legacy selector also matches parked helicopters')
    heli=ns.aircraft=='heli'
    selector='506_Helicopter' if heli else 'EDF6VC_FixedWing'
    names={'fighter':'edf6tr_pjet_fighter_mission','strike':'edf6tr_pjet_strike_mission',
           'heli':'edf6tr_v506_heli_mission'}
    # Selecting from two parked aircraft of the same class is ambiguous.
    # Place only the chosen one with an Eros when testing a pilot.
    vehicles={names[ns.aircraft]:1}
    if ns.mixed:
        if heli:
            vehicles.update({names[x]:1 for x in ('fighter','strike')})
        else:
            vehicles[names['heli']]=1
    crew=ns.crew or Path(perfrun.DEFAULT_DLL)
    place=[] if ns.installed else [f'{crew.resolve()}=Plugins/EDF6VehicleCrew.dll']
    if ns.assets:
        for model in ('fighter','strike'):
            if names[model] not in vehicles:
                continue
            for name in (names[model],f'edf6vc_pjet_{model}'):
                path=(ns.assets / (name.upper()+'.SGO')).resolve(strict=True)
                place.append(f'{path}=OBJECT/{path.name}')
    out = ns.out.resolve()
    game = gamedir.find_or_dev()
    with gamelease.lease(game, 'aircraft wind checks'):
        if drive.game_pids():
            raise RuntimeError('another game is running')
        out.mkdir(parents=True, exist_ok=False)
        with drive.test_mount(game):
            watched=['Plugins/EDF6VehicleCrew.dll','Plugins/EDF6VehicleCrew.ini','Plugins/EDF6Autopilot.dll']
            watched.extend(item.partition('=')[2] for item in place if item.partition('=')[2] not in watched)
            def checksums():
                current={}
                for rel in watched:
                    p=Path(game)/'Mods'/rel
                    current[rel]=hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else None
                return current
            before=checksums()
            build_sha=before[watched[0]] if ns.installed else hashlib.sha256(crew.read_bytes()).hexdigest()
            plan = gen.Plan(vehicles=vehicles)
            plan.waves.enabled = False
            log = perfrun.plugin_log(game)
            start = perfrun.log_mark(log)
            gate = drive.Gate()
            errors = []

            def during():
                try:
                    deadline = time.monotonic()+105
                    while time.monotonic()<deadline and gate.state==gate.OPEN:
                        data = perfrun.run_log(log,start) or b''
                        if b'TESTBOARD: the player is aboard' in data:
                            break
                        time.sleep(.5)
                    else:
                        errors.append('did not board the requested aircraft')
                        return
                    print('Boarded. Testing rotor climb.' if heli else 'Boarded. Testing throttle and acoustic canopy.', flush=True)
                    # The streamed range loads the parked fighter above the
                    # apron. Let the stock settling finish before counting speed.
                    time.sleep(6)
                    if heli:
                        drive.key(game,'space',8500,gate)
                        drive.key(game,'space+stick_up',4500,gate)
                        time.sleep(3)
                        return
                    drive.key(game,'stick_up',14500,gate)
                    drive.key(game,'DB',220,gate)
                    drive.key(game,'stick_up+look_right',3000,gate)
                    drive.key(game,'stick_up+pad_rt',900,gate)
                    drive.key(game,'stick_up',3500,gate)
                    drive.key(game,'DB',220,gate)
                    time.sleep(3)
                    drive.key(game,'56',200,gate)
                    time.sleep(3)
                    if ns.eject:
                        # Use one input device per attempt. Never send another
                        # exit edge after we've already left the vehicle.
                        for button in ('45','pad_b'):
                            drive.key(game,button,190,gate)
                            time.sleep(1.1)
                            if re.search(rb'PJET v=\S+ left:',perfrun.run_log(log,start) or b''):
                                break
                        time.sleep(5)
                        drive.key(game,'58',200,gate)
                        time.sleep(2)
                except Exception as exc:
                    errors.append(str(exc))

            skipped=gen.write_scenario(game,plan)
            try:
                if skipped:
                    raise RuntimeError(f'aircraft missing: {skipped}')
                rc=drive.run(game,'range',0,180,str(out/'autopilot.log'),extra=('running',),
                    place=tuple(place),during=during,gate=gate,
                    ini=('Debug=1','GpuFxProbe=1','WindSound=1','FirstPerson=1','FirstPersonStart=1',
                         f'TestBoardVehicle={selector}','WindCanopyKey=219','JetSound=1','JetSoundWind=1','NpcCrewTest=0'),
                    shots=str(out/'shots'),every=4,nudge=False,audible=False)
            finally:
                if not drive.game_pids():
                    gen.restore_scenario(game)
                else:
                    errors.append('still running; range backup retained')
                data=perfrun.run_log(log,start) or b''
                (out/'vehiclecrew.log').write_bytes(data)
                after=checksums()
                errors.extend(f'not restored: {rel}' for rel in watched if before[rel]!=after[rel])
    text=data.decode('utf8',errors='replace')
    samples=[{k:float(v) for k,v in re.findall(r'(\w+)=(-?[\d.]+)',s)}
             for s in text.splitlines() if 'WIND listener=' in s]
    fast=[s for s in samples if s['velocity']>50 and s.get('aircraft')==1]
    if not re.search(r'TESTBOARD v=\S+ '+re.escape(selector)+r':',text):
        errors.append('wrong vehicle class')
    if not re.search(r'registered EDF6VC_FixedWing: .* -> OK',text):
        errors.append('factory registration failed')
    if 'FIXEDWING physics fault' in text:
        errors.append('physics fault')
    if ns.legacy and 'FIXEDWING create object=' in text:
        errors.append('expected legacy assets')
    if ns.assets or ns.installed:
        count=0 if ns.legacy else (2 if ns.mixed and heli else (0 if heli else 1))
        if text.count('FIXEDWING create object=')!=count:
            errors.append('wrong number of independent aircraft')
    if ns.installed:
        if 'STREAMWORLD map AF_STREAM_RANGE:' not in text or 'not streamed' in text:
            errors.append('range terrain unavailable')
        if ' m over the ground' in text and re.search(r'boarded: \w+, hp .*?, air at ',text):
            errors.append('parked aircraft spawned in the air')
        if ns.mixed and not ('506_Helicopter team=' in text and 'EDF6VC_FixedWing team=' in text):
            errors.append('missing the other aircraft type')
    if heli:
        if not any(s.get('velocity',0)>2 for s in samples):
            errors.append('no helicopter motion')
        if 'FIXEDWING own dynamics' in text or re.search(r'PJET v=\S+ boarded:',text):
            errors.append('Eros triggered fixed-wing flight')
    else:
        mark=7201 if ns.aircraft=='fighter' else 7202
        if not re.search(r'PJET v=\S+ boarded: '+ns.aircraft+r',',text):
            errors.append('wrong aircraft model')
        if (ns.assets or ns.installed) and not ns.legacy and f'FIXEDWING own dynamics mark={mark} ' not in text:
            errors.append('missing independent dynamics')
        if ns.installed and not ns.legacy:
            fired=set(re.findall(rf'PHYSICAL RECOIL EDF6VC_JET_GUN_([LR])\.SGO mark={mark}\b', text))
            if fired!={'L','R'}:
                errors.append('left or right cannon had no firing notification')
        if ns.eject:
            if 'PJET ejected:' not in text or not re.search(r'PJET v=\S+ left: got out',text):
                errors.append('pilot did not eject')
            if 'CHUTE made:' not in text or 'CHUTE gone:' not in text:
                errors.append('missing parachute lifecycle')
        if 'WIND jet loops EAS=' not in text:
            errors.append('jet loops did not consume the air sample')
        if 'takeoff at' not in text or not fast:
            errors.append('no fast flight')
        if 'WIND acoustic canopy open' not in text or 'WIND acoustic canopy closed' not in text:
            errors.append('no full canopy cycle')
        if not any(s['open']==0 for s in fast) or not any(s['open']>.99 for s in fast):
            errors.append('no enclosure change at speed')
    if any(abs(.5*s['rho']*s['rel']**2-s['q'])>max(.2,.002*s['q']) for s in samples):
        errors.append('dynamic pressure mismatch')
    result={'rc':rc,'sha256':build_sha,'aircraft':ns.aircraft,'legacy':ns.legacy,'errors':errors,'samples':samples}
    (out/'wind.json').write_text(json.dumps(result,indent=2),encoding='utf8')
    print(len(samples),'wind samples,',len(fast),'fast fixed-wing samples,',errors)
    return int(bool(rc or errors))


if __name__=='__main__':
    raise SystemExit(main())
