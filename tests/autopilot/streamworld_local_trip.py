"""Local EarthRange, two genuine departures into an empty catalogue.

The driver issues one controlled native destruction before the scheduled
away legs. It never injects a state or builds props. The same analyzer is
used for live measurements and later read-only log review.
"""
from __future__ import annotations

import math
import re
import time

from streamworld_earth_trip import ACTIVE, GONE, INDEX_TIME, LEAVE, LEGS, READY, SURVEY
from streamworld_fringe_analyze import FAULT, RAY

NAME = 'AF_PLACE_EARTHLOCAL'
KEY = 4096
BASE = (1 << 61) | ((KEY-1) << 20)
DIST = 6768.
GRID = re.compile(r'STREAMWORLD OSM roads=(\d+) wet=(\d+) hash=([0-9A-F]{16})')
SHOT = re.compile(r'SWPTEST survey target=(\d+) model=(bd_earthlocal_\w+) survey=(\d+) distance=([\d.]+)')
EMPTY = re.compile(r'SWPTEST empty id=(\d+) survey=(\d+) blocks=(\d+) jobs=(\d+) retired=(\d+) '
                   r'left=(\d+) state_destroyed=([01])\b')
LEG = re.compile(r'SWBATTLE (departure|return|quick out|quick back) to \(([-\d.]+),\s*([-\d.]+),\s*([-\d.]+)\)')
FAIL = re.compile(r'SWPTEST (?:survey|request|destroy) refused|SWPROP Earth(?: prepare failed|: survey transition not completed)'
                  r'|SWRUN (?:stop:|refused:)[^\n]*|CRASH unhandled[^\n]*')


def _ground(segment: str, target, tolerance: float, problems: list) -> dict:
    rays = list(RAY.finditer(segment))
    if not rays:
        problems.append('missing a measured ground contact')
        return {}
    m = rays[-1]
    values = dict(x=float(m[1]),z=float(m[2]),ray=float(m[3]),surface=float(m[6]),feet=float(m[9]))
    if (not all(math.isfinite(v) for v in values.values()) or m[4]!='a pool block'
            or abs(values['ray']-values['surface'])>.035 or abs(values['feet']-values['surface'])>.15
            or max(abs(values[k]-p) for k,p in zip(('x','z'),target))>tolerance):
        problems.append('unsupported player or wrong geographic destination')
    return values


def analyze_trip(text: str, local: dict) -> dict:
    problems = []
    result = dict(problems=problems,ground=[],transitions=[],surveys=[],damage={},indexes=[])
    def fail(why):
        problems.append(why)
        return result

    if FAIL.search(text) or FAULT.search(text):
        problems.append('native placement or probe failure')
    count,groups = local.get('buildings',0),local.get('groups',0)
    if not (0<count<=(1<<20) and 0<groups<=count):
        return fail('a compiled nonempty local catalogue is required')
    expected = [(str(local.get('roads')),str(local.get('wet')),local.get('hash'))]
    if GRID.findall(text)!=expected:
        problems.append('unexpected OSM coverage signature')
    surveys = [dict(name=m[1],buildings=int(m[2]),props=int(m[3]),fars=int(m[4])) for m in SURVEY.finditer(text)]
    result['surveys'] = surveys
    if surveys!=[dict(name=NAME,buildings=count,props=count,fars=groups)]*3:
        problems.append('the three loaded catalogues do not match the local package')
    legs = list(LEG.finditer(text))
    end = text.find('SWBATTLE over')
    if ([m[1] for m in legs]!=list(LEGS) or end<legs[-1].end() or text.count('SWBATTLE over')!=1):
        return fail('two complete return legs required')
    first = text[:legs[0].start()]
    targets = list(SHOT.finditer(first))
    if len(targets)!=1 or text.count('SWPTEST survey target=')!=1 or text.count('SWPTEST destroyed id=')!=1:
        return fail('expected one local survey destruction before departure')
    shot = targets[0]
    ident = shot[1]
    if not (BASE<=int(ident)<BASE+count and int(shot[3])==KEY and 80.<=float(shot[4])<=320.):
        problems.append('the target is not a nearby local building')
    hit = re.search(r'SWPTEST destroyed id='+ident+r' block=(\(-?\d+,-?\d+\)) group=(\d+) flag=1 gr=([01])\b',
                    first[shot.end():])
    if not hit or int(hit[2])>=groups:
        return fail('missing matching native destroyed flag or group')
    block = hit[1]
    after = first[shot.end()+hit.end():]
    state = re.search(r'SWPROP state id='+ident+r' kind=3\b[^\n]*\bseq=([1-9]\d*)\b',after)
    if (not state or not re.search(r'SWPROP fell id='+ident+r' block='+re.escape(block)+r'(?:\s|$)',after)
            or len(re.findall(r'SWPROP state id='+ident+r' kind=3\b',text))!=1):
        return fail('missing or duplicated native collapse and state event')
    damage = dict(id=ident,model=shot[2],survey=KEY,distance=float(shot[4]),sequence=int(state[1]),
                  block=block,replays=[],away_observations=0)
    result['damage'] = damage
    home = _ground(first,(0.,0.),1024.,problems)
    if not home:
        return result
    result['ground'].append(home)
    home_xy = home['x'],home['z']
    if not any(int(r[1])>0 for r in READY.finditer(first)) or any(int(r[3]) for r in READY.finditer(text)):
        problems.append('native objects were missing or failed')
    if (len(list(ACTIVE.finditer(text)))!=4 or len(list(LEAVE.finditer(text)))!=4
            or text.count('SWPTEST empty id=')!=2):
        problems.append('missing, unexpected or duplicate catalogue transitions')
    previous = 1
    for k,leg in enumerate(legs):
        returning = k%2==1
        origin,dest = (0,KEY) if returning else (KEY,0)
        target = home_xy if returning else (DIST,DIST)
        if max(abs(float(leg[q])-v) for q,v in zip((2,4),target))>(30. if returning else .2):
            problems.append('native warp coordinates differ from the requested route')
        segment = text[leg.end():legs[k+1].start() if k<3 else len(text)]
        leave,active = LEAVE.search(segment),ACTIVE.search(segment)
        if not leave or not active or active.start()<=leave.end():
            return fail(f'incomplete handover on {leg[1]}')
        gone = list(GONE.finditer(segment,leave.end(),active.start()))
        transition = dict(source=int(leave[1]),destination=int(active[1]),released=len(gone),expected=int(leave[3]),
                          previous=int(active[3]),props=int(active[2]),before=int(leave[4]),after=int(active[4]),
                          live_blocks=int(active[5]),rapid=k>=2)
        result['transitions'].append(transition)
        if ((int(leave[1]),int(leave[2]),int(active[1]))!=(origin,dest,dest)
                or (int(active[3]),int(active[2]))!=((0,count) if returning else (count,0))
                or int(active[5])<1 or not previous<=int(leave[4])<=int(active[4])):
            problems.append(f'wrong catalogue or reset state on {leg[1]}')
        previous = int(active[4])
        if (len(gone)!=int(leave[3]) or any(int(m[1]) or int(m[2]) for m in GONE.finditer(segment))
                or returning and len(gone)):
            problems.append(f'unreleased bodies on {leg[1]}')
        timing = INDEX_TIME.search(segment)
        if timing:
            result['indexes'].append(dict(survey=int(timing[1]),worker_ms=float(timing[2]),activation_us=float(timing[3])))
        tail = segment[active.end():]
        if not returning:
            empty = list(EMPTY.finditer(tail))
            if (len(empty)!=1 or empty[0].groups()!=(ident,'0','0','0','0','0','1')
                    or re.search(r'SWPROP replay id='+ident+r'\b',tail) or READY.search(tail)
                    or not re.search(r'SWPROP gone block='+re.escape(block)+r'[^\n]*own_bodies=0 stuck=0',segment[:active.start()])):
                problems.append(f'target or resources were not retired on {leg[1]}')
            else:
                damage['away_observations'] += 1
        else:
            if not any(int(m[1])>0 for m in READY.finditer(tail)) or EMPTY.search(tail):
                problems.append('local models did not reappear')
            replay = list(re.finditer(r'SWPROP replay id='+ident+r' block=(\(-?\d+,-?\d+\)) destroyed=([01]) '
                                      r'none=([01])([^\r\n]*)',tail))
            if not replay or any(
                    m[1]!=block or m[2]!='1' or (m[3]=='1' and hit[3]!='0') or
                    (m[3]=='0' and ('flag=1' not in m[4] or 'ok=1' not in m[4])) for m in replay):
                problems.append('local destroyed model not replayed on '+leg[1])
            else:
                damage['replays'].append(replay[0][0])
        if k!=2:
            tail = text[end:] if k==3 else tail
            result['ground'].append(_ground(tail,target,30. if returning else 100.,problems))
    if len(damage['replays'])!=2 or damage['away_observations']!=2:
        problems.append('two releases and two destroyed-state replays are required')
    return result


def travel(send,read,alive,timeout: float,strike,local: dict) -> dict:
    """Send through the caller's leased offline driver. Keep a single monotonic deadline."""
    if not callable(strike) or not local.get('buildings') or not local.get('groups'):
        raise ValueError('local trip requires a destruction probe and native models')
    deadline = time.monotonic()+timeout
    offset = 0

    def wait(pattern):
        nonlocal offset
        while alive() and time.monotonic()<deadline:
            text = read().decode('utf-8','replace')
            if fault:=FAIL.search(text,offset):
                raise RuntimeError(fault[0])
            found = pattern.search(text,offset)
            if found:
                offset = found.end()
                return found
            time.sleep(.2)
        raise RuntimeError(f'local trip did not observe {pattern.pattern}')

    def status():
        time.sleep(2.)
        send('status')
        wait(RAY)

    wait(GRID)
    wait(SURVEY)
    wait(READY)
    status()
    strike()
    shot = wait(SHOT)
    wait(re.compile(r'SWPROP state id='+shot[1]+r' kind=3\b[^\n]*\bseq=[1-9]\d*'))
    send('away')
    for k,leg in enumerate(LEGS):
        wait(re.compile('SWBATTLE '+leg+' to '))
        active = wait(ACTIVE)
        if int(active[1])!=(KEY if k%2 else 0):
            raise RuntimeError('incorrect local catalogue activated on '+leg)
        if k%2==0:
            wait(EMPTY)
        if k<2:
            status()
    wait(re.compile('SWBATTLE over'))
    status()
    # Replaying a destroyed single may finish after the first status
    # reply. Match within the *last* activation so an early replay can
    # never stand in for the required second one.
    text = read().decode('utf-8','replace')
    start = list(ACTIVE.finditer(text))[-1].end()
    replay = re.compile(r'SWPROP replay id='+shot[1]+r' block=')
    if not replay.search(text,start):
        wait(replay)
    return analyze_trip(read().decode('utf-8','replace'),local)
