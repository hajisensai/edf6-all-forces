"""Offline range gate for independent fixed wings, legacy packs and the unmodified helicopter."""
from __future__ import annotations
import argparse
import json
import hashlib
import os
from contextlib import contextmanager
from pathlib import Path
import re
import time
import tempfile
import _paths_autopilot  # noqa: F401
import drive
import gamedir
import gamelease
import gen
import perfrun
import live_place


def stage_wings(mods: Path, scratch: Path, vehicles, place: list[str]):
    """Build only temporary mission variants. The normal drive journal restores both originals."""
    import fixed_wing
    import sgo
    for name, mark in fixed_wing.MARKS.items():
        if name not in vehicles:
            continue
        rel = 'OBJECT/' + name.upper() + '.SGO'
        raw = (mods / rel).read_bytes()
        version, members = sgo.read(raw)
        previous = members[fixed_wing.CLASS_KEY]
        fixed_wing.assign(members, mark)
        if previous == fixed_wing.FACTORY:
            continue
        out = scratch / Path(rel).name
        out.write_bytes(sgo.write(version, members))
        _, actual = sgo.read(out.read_bytes())
        if actual[fixed_wing.CLASS_KEY] != fixed_wing.FACTORY:
            raise ValueError(f'{name}: temporary factory not preserved')
        fixed_wing.assign(actual, mark)
        place.append(f'{out}={rel}')


@contextmanager
def canopy_session(enabled: bool):
    # LaunchGame inherits this process's environment. A normal *Key INI
    # entry is only a first-use seed, and must not modify a player's save.
    name='EDF6_TEST_CANOPY_KEY'
    old=os.environ.get(name)
    try:
        if enabled:
            os.environ[name]='219'
        else:
            os.environ.pop(name,None)
        yield
    finally:
        if old is None:
            os.environ.pop(name,None)
        else:
            os.environ[name]=old


def canopy_cycle_errors(text: str, aircraft: str) -> list[str]:
    """A camera change alone also exposes the listener. Require real in-cockpit transitions."""
    errors=[]
    boarded=re.search(r'TESTBOARD v=(\S+) EDF6VC_FixedWing:',text)
    if not boarded:
        return ['no fixed-wing pilot to match to the canopy']
    vehicle=boarded[1]
    mark=7201 if aircraft=='fighter' else 7202
    pilot=re.escape(vehicle)
    if not re.search(r'PJET v='+pilot+' boarded: '+aircraft+r', hp [^,\n]+, parked at ',text):
        errors.append('expected a parked pilot in the requested fixed wing')
    if 'WIND canopy probe virtual=1 offlineLaunch=1' not in text:
        errors.append('no verified pre-launch virtual canopy input')
    if not re.search(r'WIND canopy binding saved=0x[0-9A-F]+ selected=0xDB v='+pilot+rf' seat=0 mark={mark}\b',text):
        errors.append('canopy input did not bind to the expected pilot and aircraft')
    cockpit=text[boarded.end():].split('FP off (',1)[0]
    changes=list(re.finditer(r'WIND acoustic canopy (open|closed) v='+pilot+r' seat=0 cockpit=1 key=0xDB probe=1\b',cockpit))
    if [m[1] for m in changes]!=['open','closed']:
        return errors+['no full canopy cycle']
    opening,closing=changes
    for section,want,name in ((cockpit[:opening.start()],0,'initial closed'),
                              (cockpit[opening.end():closing.start()],1,'open'),
                              (cockpit[closing.end():],0,'closed again')):
        def matches(row):
            if 'WIND listener=0 ' not in row or not row.endswith(' vehicle='+vehicle):
                return False
            s=dict(re.findall(r'(\w+)=([-.\d]+)',row))
            return (s.get('seat')=='0' and s.get('cockpit')=='1' and s.get('aircraft')=='1' and
                    s.get('vent')==str(want) and float(s.get('velocity',0))>50 and
                    (float(s.get('open',0))>.99 if want else float(s.get('open',1))==0))
        if not any(matches(row) for row in section.splitlines()):
            errors.append(f'no high-speed cockpit sample for {name}')
        heard=re.findall(r'WIND jet loops EAS=([\d.]+) [^\n]*? exposure=([\d.]+) [^\n]*? listener=0\b',section)
        if not any(float(speed)>180 and (float(exposure)>.5 if want else 0<float(exposure)<.4)
                   for speed,exposure in heard):
            errors.append(f'no matching air-loop exposure for {name}')
    return errors


def combat_errors(text: str) -> list[str]:
    """Require opposing, moving fighters and actual expenditure against an identified target."""
    hostile=set(re.findall(r"\bJET v=(\S+) is the enemy's: team 1\b",text))
    rows=list(re.finditer(r'\bJET v=(\S+) fighter \S+ y=[^\n]*? real=([\d.]+) [^\n]*?'
                          r'target=([0-9A-Fa-f]+)(?:\(air\))? [^\n]*? guns=(-?\d+) msl=(-?\d+)',text))
    flying={m[1] for m in rows if float(m[2])>10}
    if not flying & hostile or not flying - hostile:
        return ['missing a flying friendly or hostile NPC fighter']
    previous={}
    for m in rows:
        who,target,guns,missiles=m[1],m[3],int(m[4]),int(m[5])
        if who not in flying:
            continue
        opposed=target in flying and (who in hostile)!=(target in hostile)
        if who in previous:
            prior,old_guns,old_missiles=previous[who]
            if (prior or opposed) and (0<=guns<old_guns or 0<=missiles<old_missiles):
                return []
        previous[who]=(opposed,guns,missiles)
    return ['no ammunition spent during a fighter engagement']


def seat_switch_errors(text: str) -> list[str]:
    """One Brute pilot, two parked player wings and a moving NPC fighter in the same mission."""
    errors=[]
    boarded=re.search(r'TESTBOARD v=(\S+) Helicopter410:',text)
    if not boarded:
        return ['no 410 board request']
    rotor=boarded[1]
    moves=list(re.finditer(r'SEAT v='+re.escape(rotor)+r' the player moved seat (\d+) -> (\d+)',text))
    door=next((m for m in moves if m.start()>boarded.end() and m.groups()==('0','1')),None)
    back=next((m for m in moves if door and m.start()>door.end() and m.groups()==('1','0')),None)
    if not back:
        errors.append('no 410 pilot to gunner and back on the same vehicle')
    elif not re.search(r'HELI v='+re.escape(rotor)+r' player (?:flight|starts|turn limit)',text[back.end():]):
        errors.append('the rotor pilot did not resume controls after the gunner seat')
    if door and back and not re.search(r'HELI v='+re.escape(rotor)+r' the player is off:',text[door.end():back.start()]):
        errors.append('the pilot did not release the rotor controls while in the gunner seat')
    if re.search(r'\bJET v='+re.escape(rotor)+r' ',text):
        errors.append('rotorcraft ran jet control')
    flying={}
    for m in re.finditer(r'\bJET v=(\S+) fighter \S+ y=[^\n]*? clear=(-?[\d.]+) [^\n]*? real=([\d.]+) ',text):
        if float(m[2])>2 and float(m[3])>10:
            flying.setdefault(m[1],[]).append(m.start())
    if not any(key!=rotor and door and back and rows[0]<door.start() and rows[-1]>back.end()
               and any(door.end()<row<back.start() for row in rows) for key,rows in flying.items()):
        errors.append('no distinct NPC fighter in flight across both 410 seat changes')
    for key in flying:
        if re.search(r'\bHELI v='+re.escape(key)+r' (?:player |crewed |tune:|.* flight=)',text):
            errors.append('NPC fighter received helicopter pilot state')
    if re.search(r'SEAT v=\S+ the move .* faulted:',text):
        errors.append('native seat move fault')
    return errors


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
    ap.add_argument('--seat-switch',action='store_true',help='with --crew --mixed --aircraft heli: switch seats on a 410 while an NPC fighter flies')
    ap.add_argument('--probe-dll',type=Path,help='use this muted EDF6Autopilot.dll')
    ap.add_argument('--combat',action='store_true',help='with --seat-switch: add a two-on-two range engagement')
    ns = ap.parse_args()
    if ns.combat and not ns.seat_switch:
        ap.error('--combat needs --seat-switch')
    if ns.seat_switch and not (ns.crew and ns.mixed and ns.aircraft=='heli' and not ns.legacy):
        ap.error('--seat-switch needs an explicit --crew DLL, --mixed and --aircraft heli without --legacy')
    if ns.eject and ns.aircraft=='heli':
        ap.error('ejection requires a player jet')
    if ns.legacy and ns.mixed and ns.aircraft=='heli':
        ap.error('legacy selector also matches parked helicopters')
    heli=ns.aircraft=='heli'
    selector='Helicopter410' if ns.seat_switch else '506_Helicopter' if heli else 'EDF6VC_FixedWing'
    names={'fighter':'edf6tr_pjet_fighter_mission','strike':'edf6tr_pjet_strike_mission',
           'heli':'edf6tr_vehicle410_heli_mission' if ns.seat_switch else 'edf6tr_v506_heli_mission'}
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
        with drive.test_mount(game), tempfile.TemporaryDirectory() as scratch:
            if ns.crew and not ns.assets and not ns.legacy:
                stage_wings(Path(game) / 'Mods', Path(scratch), vehicles, place)
            watched=['Plugins/EDF6VehicleCrew.dll','Plugins/EDF6VehicleCrew.ini','Plugins/EDF6Autopilot.dll']
            watched.extend(item.partition('=')[2] for item in place if item.partition('=')[2] not in watched)
            def checksums():
                current={}
                for rel in watched:
                    p=Path(game)/'Mods'/rel
                    current[rel]=hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else None
                if ns.combat:
                    # The range's temporary files, never any normal mission.
                    for name in gen.SCENARIO_FILES:
                        p=Path(gen.mission_dir(game,gen.RANGE_MISSION))/name
                        current['range/'+name]=hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else None
                return current
            before=checksums()
            build_sha=before[watched[0]] if ns.installed else hashlib.sha256(crew.read_bytes()).hexdigest()
            plan = gen.Plan(vehicles=vehicles)
            plan.waves.enabled = False
            if ns.seat_switch:
                plan.friends={'edf6tr_jet_fighter_mission':1}
            if ns.combat:
                # As in gen.air_battle: NPCs switch to the enemy team on
                # first sight. Do not replace missing installed resources.
                plan.friends={'edf6tr_jet_fighter_mission':2,gen.AIR_ENEMY:2}
            log = perfrun.plugin_log(game)
            start = perfrun.log_mark(log)
            gate = drive.Gate()
            errors = []
            active_sha=None

            def during():
                nonlocal active_sha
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
                    active_sha=checksums()[watched[0]]
                    if active_sha!=build_sha:
                        errors.append('mounted crew DLL differs from the requested build')
                        return
                    print('Boarded. Testing rotor climb.' if heli else 'Boarded. Testing throttle and acoustic canopy.', flush=True)
                    # The streamed range loads the parked fighter above the
                    # apron. Let the stock settling finish before counting speed.
                    time.sleep(6)
                    if heli:
                        if ns.seat_switch:
                            # Keyboard virtual keys 1,2,1. Establish the pilot
                            # seat first even when the nearest door was a gun.
                            for key,delay in (('31',1.5),('32',3.0),('31',2.0)):
                                drive.key(game,key,320,gate)
                                time.sleep(delay)
                        drive.key(game,'space+pad_lt',8500,gate)
                        drive.key(game,'space+pad_lt+stick_up',4500,gate)
                        time.sleep(3)
                        if ns.combat:
                            time.sleep(24)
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
                with canopy_session(not heli):
                    rc=drive.run(game,'range',0,180,str(out/'autopilot.log'),extra=('running',),
                        place=tuple(place),during=during,gate=gate,
                        ini=('Debug=1','GpuFxProbe=1','WindSound=1','FirstPerson=1','FirstPersonStart=1',
                             f'TestBoardVehicle={selector}','JetSound=1','JetSoundWind=1','NpcCrewTest=0')+
                            (('SeatSwitch=1','SeatNumberKeys=1','JetPilot=1') if ns.seat_switch else ()),
                        probe_dll=str(ns.probe_dll.resolve(strict=True)) if ns.probe_dll else None,
                        shots=str(out/'shots'),every=4,nudge=False,audible=False,calls=0,calls_upload=False)
            finally:
                if not drive.game_pids():
                    if not gen.restore_scenario(game):
                        errors.append('missing range scenario backup')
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
    if ns.seat_switch:
        errors.extend(seat_switch_errors(text))
        if ns.combat:
            errors.extend(combat_errors(text))
    if active_sha!=build_sha:
        errors.append('the selected build was not verified in the running session')
    if ns.assets or ns.installed or ns.seat_switch:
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
        if not ns.legacy and f'FIXEDWING own dynamics mark={mark} ' not in text:
            errors.append('missing independent dynamics')
        if not ns.legacy:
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
        errors.extend(canopy_cycle_errors(text,ns.aircraft))
        if not any(s['open']==0 for s in fast) or not any(s['open']>.99 for s in fast):
            errors.append('no enclosure change at speed')
    if any(abs(.5*s['rho']*s['rel']**2-s['q'])>max(.2,.002*s['q']) for s in samples):
        errors.append('dynamic pressure mismatch')
    result={'rc':rc,'sha256':build_sha,'active_sha256':active_sha,'aircraft':ns.aircraft,'legacy':ns.legacy,
            'seat_switch':ns.seat_switch,'combat':ns.combat,'errors':errors,'samples':samples}
    (out/'wind.json').write_text(json.dumps(result,indent=2),encoding='utf8')
    print(len(samples),'wind samples,',len(fast),'fast fixed-wing samples,',errors)
    return int(bool(rc or errors))


if __name__=='__main__':
    raise SystemExit(live_place.run(main, __file__))
