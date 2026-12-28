"""Independent readback for a solitary, full-rate geographic round trip.

No game dependencies. Distances are in world space. A passing journey
does not stand in for a battle with a distant occupied starting sector.
"""
from __future__ import annotations

from collections import defaultdict
import math
import re

_FIELDS = re.compile(r'\b(\w+)=(-?\d+(?:\.\d+)?)(?=\s|$)')
_RECORD = re.compile(r'\b(SWJOURNEY (?:begin|shift|observe|home)|SWLINE landed|SWLINE(?= t=)|'
                     r'SWRETURN (?:start|done)|SWLAND|SWORIGIN|SWPRECISION|SWFLIGHT|SWSWEEP|SWMOTION)\b')
_START = re.compile(r'\bSWRUN straight start\b')
_END = re.compile(r'\bSWRUN straight done\b')
_FAIL = re.compile(r'CRASH unhandled|SWRUN (?:stop:|refused:)|SWLIMIT |SWFLIGHT held|BIGWORLD battle grown|'
                   r'\b(?:SWBACK|SWEDGE|SWWIN|SWPAIR|SWROUND|SWSEAM)\b|SWORIGIN outside:')


def _fields(line):
    return {k: float(v) if '.' in v else int(v) for k, v in _FIELDS.findall(line)}


def _vector(line, key, count):
    match = re.search(r'\b'+key+r'=\(([^)]*)\)', line)
    if not match:
        return None
    parts = match[1].split(',')
    if len(parts) != count or any(not re.fullmatch(r'-?\d+(?:\.\d+)?', p) for p in parts):
        return None
    values = tuple(map(float, parts))
    return values if all(map(math.isfinite, values)) else None


def _required(row, keys):
    return all(k in row and math.isfinite(row[k]) for k in keys.split())


def _roster(rows, fail):
    initial = rows[0].get('original', 0) if rows else 0
    for r in rows:
        if (not _required(r, 'epoch roots original retained gone outside players others complete traveller half') or
                not 0 < initial == r['original'] == r['retained'] <= r['roots'] or r['gone'] or r['outside'] or
                r['players'] != 1 or r['others'] != 0 or r['complete'] != 1 or r['traveller'] != 1 or r['half'] != 65636):
            fail('the original traveller or a registered game object was lost, replaced, outside or not checked')
    return dict(original=initial, minimum_retained=min((r.get('retained',0) for r in rows),default=0),
                maximum_gone=max((r.get('gone',0) for r in rows),default=0),
                maximum_outside=max((r.get('outside',0) for r in rows),default=0))


def _physics(lines, records, shifts, fail):
    by_epoch = defaultdict(lambda: defaultdict(list))
    for kind in ('SWJOURNEY shift','SWFLIGHT','SWMOTION','SWPRECISION','SWORIGIN','SWSWEEP'):
        for i, row in records[kind]:
            by_epoch[row.get('epoch')][kind].append((i,row))
    if set(by_epoch) != set(range(1,shifts+1)):
        fail('non-contiguous or missing physical epochs')
    points = {0: (0.,0.)}
    previous = -1
    minimum = 65636.
    jump = native = projection = shot_error = 0.
    checked = measured = 0
    for epoch in range(1,shifts+1):
        group = by_epoch[epoch]
        if (any(len(group[k]) != 1 for k in ('SWJOURNEY shift','SWORIGIN','SWPRECISION','SWFLIGHT')) or
                len(group['SWMOTION']) != 2):
            fail('missing or repeated per-epoch native evidence')
            continue
        i, census = group['SWJOURNEY shift'][0]
        j, plan = group['SWFLIGHT'][0]
        k, precision = group['SWPRECISION'][0]
        end, moved = group['SWORIGIN'][0]
        pair = group['SWMOTION']
        if not previous < i < j < pair[0][0] < pair[1][0] < k < end:
            fail('rebase observations are out of order')
        previous = end
        rooms = [census.get(name,-1) for name in ('anchor_room','body_room','flight_room')]
        if (not _required(census, 'worlds added moving groups fixed shots protected') or census['worlds'] != 2 or
                min(census['groups'],census['fixed'],census['shots']) < 0 or census['moving'] <= 0 or
                census['moving']+census['groups']+census['fixed'] > census['added'] or
                not all(2048 <= n <= 65636 for n in rooms) or abs(min(rooms)-census['protected']) > .001):
            fail('missing native body census or less than 2048 metres of terrain, body or projectile clearance')
        minimum = min(minimum,min(rooms))
        if (not _required(plan,'seen inside margin horizon_ms') or plan['seen'] != census.get('shots') or
                not 0 <= plan['inside'] <= plan['seen'] or plan['margin'] < 0 or not 33.332 <= plan['horizon_ms'] <= 500.001):
            fail('incomplete native shot forecast')
        if {m.get('world') for _,m in pair} != {0,1}:
            fail('both native physics worlds must be observed independently')
        for _, m in pair:
            if (not _required(m,'slots moving listed unlisted no_owner no_wrapper stale unknown bad old_out exits') or
                    min(m['listed'],m['unlisted'],m['no_owner'],m['no_wrapper']) < 0 or
                    m['listed']+m['unlisted']+m['no_owner']+m['no_wrapper'] != m['moving'] or
                    not 0 <= m['moving'] <= m['slots'] or
                    any(m[key] != 0 for key in ('stale','unknown','bad','old_out','exits')) or
                    any(m.get(key,65636) < 2048 for key in ('room','box_room'))):
                fail('invalid motion identity, projected bounds or collision roster')
        if (not _required(precision,'blocks moved measured lost second_out native_mm projection_mm') or
                precision['blocks'] != 0 or precision['moved'] != 1 or precision['lost'] or precision['second_out'] or
                not 0 < precision['measured'] == sum(m.get('moving',0) for _,m in pair) or
                not 0 <= precision['native_mm'] < .01 or not 0 <= precision['projection_mm'] <= 7.813):
            fail('a native body was missing, outside, unmeasured or lost precision')
        native = max(native,precision.get('native_mm',0))
        projection = max(projection,precision.get('projection_mm',0))
        measured += precision.get('measured',0)
        if (not _required(moved,'out unresolved late objects rounds flight_checked flight_out flight_mm') or
                moved['out'] or moved['unresolved'] or moved['late'] or moved['objects'] < census.get('original',1) or
                moved['flight_out'] or not 0 <= moved['flight_checked'] <= moved['rounds'] or
                not 0 <= moved['flight_mm'] <= 7.813):
            fail('a rebase failed its body bounds, actor or projectile checks')
        checked += moved.get('flight_checked',0)
        shot_error = max(shot_error,moved.get('flight_mm',0))
        if len(group['SWSWEEP']) != int(bool(moved.get('rounds'))):
            fail('missing or unexpected projectile endpoint record')
        for stamp, sweep in group['SWSWEEP']:
            if (not pair[1][0] < stamp < k or
                    not _required(sweep,'checked integrated curve special unknown translated duplicates history_mm span_mm detached detached_moved shared') or
                    not sweep['checked'] == sweep['translated'] == moved.get('flight_checked') or
                    sweep['integrated']+sweep['curve']+sweep['special'] != sweep['checked'] or
                    sweep['unknown'] or sweep['shared'] or sweep['duplicates'] or sweep['detached'] != sweep['detached_moved'] or
                    not 0 <= sweep['history_mm'] <= 7.813 or not 0 <= sweep['span_mm'] <= 15.626):
                fail('incomplete or imprecise native projectile history')
        before, after = _vector(lines[end],'player',3), _vector(lines[end],'now',3)
        old, new = _vector(lines[end],'from',2), _vector(lines[end],'to',2)
        if (not before or not after or not old or not new or old != points.get(epoch-1) or old == new or
                any(abs(n) >= 1e9 or n%1024 for n in new)):
            fail('invalid player pose or broken world-origin chain')
            continue
        points[epoch] = new
        jump = max(jump,max(abs(x-y) for x,y in zip(before,after)))
    if jump > .01:
        fail('a rebase changed the player world position')
    return (dict(minimum_protected_m=minimum if shifts else None,max_origin_jump=round(jump,6),
                 max_native_mm=native,max_projection_mm=projection,moving_bodies=measured),
            dict(checked=checked,observed=checked>0,maximum_error_mm=shot_error),points)

def _hex(line, name):
    match = re.search(r'\b'+name+r'=0x([0-9a-fA-F]+)(?=\s|$)',line)
    return int(match[1],16) if match else -1


def _standby(lines,records,required,fail):
    """Check the reserve independently of game roots and active motions.

    In particular, an out=0 counter alone says nothing about the
    identities, registration states or numeric restoration of the parts.
    """
    declared = any('SWSTANDBY' in line for line in lines) or any(
        'SWRUN straight start' in line and _fields(line).get('standby') == 1 for line in lines)
    report = dict(declared=declared,required=required,records=0,verified_epochs=0,
                  minimum_kept=None,preserved_observations=0,maximum_pose_mm=None,activated=0,conflicts=0)
    if not declared:
        if required:
            fail('the required standby verification was not recorded')
        return report
    groups = defaultdict(lambda: defaultdict(list))
    for index,line in enumerate(lines):
        if 'SWRUN straight done' in line:
            break
        if 'SWSTANDBY' in line:
            tag='retained'
        elif 'SWDORM' in line:
            label=re.search(r'\bSWDORM (before|after|item)\b',line)
            if not label:
                fail('incomplete observation of the reserve bodies')
                continue
            tag=label[1]
        else:
            continue
        row=_fields(line)
        if tag!='retained' and row.get('world')!=0:
            if row.get('world')!=1 or row.get('actual_out',0) or row.get('predicted_out',0):
                fail('invalid physics world or unregistered body outside the auxiliary world')
            continue
        groups[row.get('epoch')][tag].append((index,row))
    changes=records['SWORIGIN']
    epochs=set(range(1,len(changes)+1))
    if set(groups)!=epochs:
        fail('standby epochs do not cover every physical origin')
    all_records=[r for group in groups.values() for _,r in group['retained']]
    report.update(records=len(all_records),
                  minimum_kept=min((r.get('kept',0) for r in all_records),default=None),
                  preserved_observations=sum(r.get('kept',0) for r in all_records),
                  maximum_pose_mm=max((r.get('pose_mm',0) for r in all_records),default=None),
                  activated=sum(r.get('activated',0) for r in all_records),
                  conflicts=sum(r.get('conflict',0) for r in all_records))
    precision={r.get('epoch'):i for i,r in records['SWPRECISION']}
    motions={r.get('epoch'):i for i,r in records['SWMOTION']}
    identities={}
    previous=-1
    for epoch,(applied,world) in enumerate(changes,1):
        group=groups[epoch]
        if (world.get('epoch')!=epoch or any(len(group[k])!=1 for k in ('before','after','retained')) or
                len(group['item'])!=(18 if epoch<=3 else 0)):
            fail('missing or repeated reserve identities or standby record')
            previous=applied
            continue
        first,before=group['before'][0]
        second,after=group['after'][0]
        kept,event=group['retained'][0]
        sequence=(previous < motions.get(epoch,-1) < first < second < kept < precision.get(epoch,-1) < applied)
        previous=applied
        if (not sequence or world.get('out')!=0 or
                any(before.get(k)!=18 for k in ('inactive','self','single','hero','parts','matched','verified')) or
                any(before.get(k)!=0 for k in ('shared','active_motion','no_owner','predicted_out','part_out','verified_out','fallen')) or
                before.get('slots',0)<18 or before.get('motions',0)<18 or after.get('same')!=18 or
                any(after.get(k)!=0 for k in ('reused','activated','changed','actual_out','motion_changed',
                                               'box_changed','previous_changed','pose_mm','motion_mm')) or
                any(event.get(k)!=18 for k in ('eligible','matched','kept')) or
                any(event.get(k)!=0 for k in ('activated','conflict','pose_mm')) or _hex(lines[kept],'code')!=0):
            fail('a standby batch lost ownership, pose, bounds or registration state')
            continue
        parts=set()
        old,new=_vector(lines[applied],'from',2),_vector(lines[applied],'to',2)
        if not old or not new:
            fail('missing world offset for reserve body verification')
            continue
        valid=True
        for index,item in group['item']:
            part=item.get('part',-1)
            raw=lines[index]
            pose,centre,box=_vector(raw,'pose',3),_vector(raw,'centre',3),_vector(raw,'box',6)
            if (not motions[epoch] < index < first or not pose or not centre or not box or
                    not _required(item,'id slot next shape motion') or
                    not all(isinstance(item[k],int) for k in ('id','slot','next','shape','motion')) or
                    not isinstance(part,int) or not 0<=part<18 or part in parts or
                    not 0<=item['slot']<before['slots'] or (item['id']&0xffffff)!=item['slot'] or
                    item['id']!=item['next'] or not 0<item['motion']<before['motions'] or
                    _hex(raw,'flags')!=0x20082 or _hex(raw,'filter')&31!=6 or item['shape']<0 or
                    any(item.get(k)!=1 for k in ('hero','mode','enabled','wrapper','users','status','previous')) or
                    any(item.get(k)!=0 for k in ('link','joined','speed','empty','exits'))):
                valid=False
                break
            parts.add(part)
            # 0xE53330 packs maxXYZ, minZ, minXY. Check both the
            # original local pose and its transient, pre-restore offset.
            if box[4]>box[0] or box[5]>box[1] or box[3]>box[2]:
                valid=False
                break
            for axis,component,low,high in ((0,0,4,0),(1,2,3,2)):
                for pos in (pose[component],centre[component],box[low],box[high]):
                    if max(abs(pos),abs(pos+old[axis]-new[axis]))>65636-2048:
                        valid=False
            value=(item['id'],item['motion'],item['shape'],_hex(raw,'filter'),pose,centre,box)
            if epoch==1:
                identities[part]=value
            elif identities.get(part)!=value:
                valid=False
        if (not valid or (epoch<=3 and (len(parts)!=18 or len({v[0] for v in identities.values()})!=18 or
                                       len({v[1] for v in identities.values()})!=18))):
            fail('invalid or changing reserve part identities, local poses or unique motions')
            continue
        report['verified_epochs']+=1
    if report['verified_epochs']!=len(changes) or len(all_records)!=len(changes):
        fail('not every origin shift preserved the complete reserve')
    return report


def analyze(text: str, distance: int, angle: int, require_standby: bool = False) -> dict:
    errors = []
    result = dict(problems=errors, metres=0., returned=0., total_metres=0., angle=angle,
                  shifts=0, epoch=0, samples=0, checked=0, pool_hits=0, missing=0,
                  max_pool_error=0., flight_offset=0., observer_drift=0., observed_s=0.,
                  route={}, roster={}, physics={}, flights={}, landings=[], standby={})

    def fail(problem):
        if problem not in errors:
            errors.append(problem)

    starts, ends = list(_START.finditer(text)), list(_END.finditer(text))
    if len(starts) != 1 or len(ends) != 1 or starts[0].start() >= ends[0].start():
        fail('expected a complete, isolated geographic journey without combat or recovery commands')
        return result
    lines = text[starts[0].start():].splitlines()
    cfg = _fields(lines[0])
    finish = _fields(next(line for line in lines if _END.search(line)))
    if not isinstance(angle,int) or not 0 <= angle < 360 or not isinstance(distance,int) or not 516000 < distance <= 5000000:
        fail('invalid requested route')
        return result
    dx,dz = math.cos(math.radians(angle)),math.sin(math.radians(angle))
    disabled = ('engage','hit','reserve','pressure','projectiles','seam','roundsync')
    if (not _required(cfg,'epoch half x z dist speed shiftat angle dir_x dir_z return journey landing_v') or
            cfg['journey'] != 1 or cfg['return'] != 1 or cfg['angle'] != angle or cfg['dist'] != distance or
            cfg['landing_v'] < 2 or cfg.get('battle',0) or any(cfg.get(k) != 0 for k in disabled) or
            cfg['epoch'] != 0 or cfg['half'] != 65636 or not 0 < cfg['speed'] <= 8000 or
            not 2048 <= cfg['shiftat'] <= 32768 or max(abs(cfg['dir_x']-dx),abs(cfg['dir_z']-dz)) > 1e-7):
        fail('wrong mission size, heading, speed or journey mode')
        return result
    records = defaultdict(list)
    for i,line in enumerate(lines):
        if _END.search(line):
            break
        match = _RECORD.search(line)
        if not match:
            continue
        kind = match[1]
        row = _fields(line)
        if kind in ('SWORIGIN','SWPRECISION','SWMOTION','SWFLIGHT','SWSWEEP') and 'epoch' not in row:
            continue
        records[kind].append((i,row))
    changes = records['SWORIGIN']
    samples = records['SWLINE']
    shifts = len(changes)
    result.update(shifts=shifts, samples=finish.get('samples',0), checked=len(samples), epoch=finish.get('epoch',0))
    if (not _required(finish,'flown returned epoch shifts samples') or finish['flown'] != distance or
            not shifts or shifts != finish['epoch'] or shifts != finish['shifts'] or finish['samples'] != len(samples)+1):
        fail('incomplete flight, sample count or epoch history')
    for name,n in [('SWJOURNEY begin',1),('SWJOURNEY observe',2),('SWJOURNEY home',1),('SWJOURNEY shift',shifts),
                   ('SWLAND',2),('SWLINE landed',2),('SWRETURN start',1),('SWRETURN done',1)]:
        if len(records[name]) != n:
            fail('missing or repeated '+name)
    if errors:
        return result
    # A completed but failed crossing still contains useful terrain,
    # lifetime and time-series evidence. Always reject every offending
    # marker, but do not discard those independent measurements.
    violations = list(dict.fromkeys(match[0] for match in _FAIL.finditer(text)))
    if violations:
        fail('journey contains failure or non-journey activity: '+', '.join(violations))
    begin,head = records['SWJOURNEY begin'][0]
    home,tail = records['SWJOURNEY home'][0]
    pivot,turn = records['SWRETURN start'][0]
    end,last = records['SWRETURN done'][0]
    (wait1,hold1),(wait2,hold2) = records['SWJOURNEY observe']
    (land1,_),(land2,_) = records['SWLAND']
    (feet1,outbound),(feet2,inbound) = records['SWLINE landed']
    if not begin < wait1 < land1 < feet1 < pivot < wait2 < land2 < feet2 < home < end:
        fail('wrong sequence of travel, settling and physical landings')
    if (head.get('epoch') != 0 or tail.get('epoch') != shifts or
            any(row.get('ms') != duration or row.get('home') != leg or row.get('hit') != 0
                for row,duration,leg in ((hold1,50000,0),(hold2,3000,1)))):
        fail('missing original observation windows or native landing intervals')
    result['roster'] = _roster([head]+[row for _,row in records['SWJOURNEY shift']]+[tail],fail)
    result['physics'],result['flights'],origins = _physics(lines, records, shifts, fail)
    result['standby'] = _standby(lines,records,require_standby,fail)
    outside = [row for _,row in changes if row.get('out',0)>0]
    first = re.search(r'SWORIGIN outside: (\d+) bodies, the first (\d+) flags=0x([\da-fA-F]+)',text)
    result['physics'].update(
        outside_epochs=len(outside),
        maximum_outside_bodies=max((row['out'] for row in outside),default=0),
        first_outside_epoch=outside[0].get('epoch') if outside else None,
        first_outside_slot=int(first[2]) if first else None,
        first_outside_flags=first[3] if first else None)
    if (not _required(turn,'epoch x z length dir_x dir_z speed') or
            not _required(last,'epoch x z origin_x origin_z gap') or
            any(not _required(row,'x z y ground surf') for row in (outbound,inbound))):
        fail('missing landing or return coordinates')
        return result
    for (_,land),feet in zip(records['SWLAND'],(outbound,inbound)):
        if (not _required(land,'raw pool stable_ms gap ray') or land['raw'] != 1 or land['pool'] != 1 or
                land['stable_ms'] < 80 or abs(land['gap']) > .15 or feet['ground'] != 1 or
                abs(land['ray']-feet['surf']) > .1201 or abs(land['ray']+land['gap']-feet['y']) > .001):
            fail('both landings need stable native contact with the actual streamed terrain')
        result['landings'].append(dict(**land,x=feet['x'],z=feet['z']))
    x,z = cfg['x'],cfg['z']
    length = turn['length']
    gap = math.hypot(last['x']-x,last['z']-z)
    if (not 0 < turn['epoch'] < shifts or last['epoch'] != shifts or
            not 0 < turn['speed'] <= cfg['speed']+.001 or abs(length-distance) >= 1024 or
            abs(finish['returned']-length) > .001 or abs(math.hypot(turn['x']-x,turn['z']-z)-length) > .003 or
            max(abs(turn[axis]-outbound[axis]) for axis in ('x','z')) > .001 or
            max(abs(last[axis]-inbound[axis]) for axis in ('x','z')) > .001 or
            max(abs(x+length*turn['dir_x']-turn['x']),abs(z+length*turn['dir_z']-turn['z'])) > .004 or
            origins.get(shifts) != (last['origin_x'],last['origin_z']) or gap > 10. or abs(gap-last['gap']) > .003 or
            max(abs(last['x']-last['origin_x']),abs(last['z']-last['origin_z'])) > cfg['shiftat']*1.5+1024):
        fail('return leg disagrees with the first landing or did not end at its original geographic location')
    result.update(metres=distance,returned=length,total_metres=round(distance+length,3))
    flights = [[],[]]
    stationary = [[],[]]
    active_epoch = 0
    visited = set()
    previous_time = -1.
    previous_s = [0.,length]
    for order,row in samples:
        if not _required(row,'s t epoch x z lx lz put_x put_z live pool ray surf') or row['live'] <= 0:
            result['missing'] += 1
            continue
        while active_epoch < shifts and changes[active_epoch][0] < order:
            active_epoch += 1
        centre = origins.get(active_epoch)
        if (row['epoch'] != active_epoch or not centre or
                max(abs(row['x']-centre[0]-row['lx']),abs(row['z']-centre[1]-row['lz'])) > .052 or
                max(abs(row['lx']),abs(row['lz'])) > 65636-4096):
            fail('unverified local position, epoch, or clearance along the journey')
        back = int(order>pivot)
        span,ux,uz = (length,turn['dir_x'],turn['dir_z']) if back else (distance,dx,dz)
        advance = (row['s']-previous_s[back])*(-1 if back else 1)
        if (not begin < order < home or not 0 <= row['s'] <= span+.06 or row['t'] <= previous_time or
                advance < -.06 or advance > 8192 or
                advance > cfg['speed']*(row['t']-previous_time+.125) or
                max(abs(row['put_x']-x-row['s']*ux),abs(row['put_z']-z-row['s']*uz)) > .06):
            fail('a section of the signed route was skipped or travelled in the wrong direction')
        previous_s[back]=row['s']
        previous_time=row['t']
        offset=max(abs(row['x']-row['put_x']),abs(row['z']-row['put_z']))
        if row['pool']==1:
            result['pool_hits'] += 1
            result['max_pool_error']=max(result['max_pool_error'],abs(row['ray']-row['surf']))
            visited.add(active_epoch)
        elif row['pool']!=0 or row['ray']<row['surf']-1.:
            result['missing'] += 1
        if order > (wait2 if back else wait1):
            result['observer_drift']=max(result['observer_drift'],offset)
            if row['s']!=(0 if back else distance) or order >= (land2 if back else land1):
                fail('a stationary observation moved along the route')
            if row['pool']==1 and offset<=1024.:
                stationary[back].append(row['t'])
        else:
            result['flight_offset']=max(result['flight_offset'],offset)
            flights[back].append(row)
    if (result['missing'] or result['max_pool_error'] > .12 or result['flight_offset'] > .025 or
            visited != set(range(shifts+1)) or any(len(leg)<distance/cfg['speed'] for leg in flights)):
        fail('missing native ground, insufficient travel samples, height error or flight position mismatch')
    observed = stationary[0][-1]-stationary[0][0] if stationary[0] else 0.
    if observed<48 or len(stationary[0])<100 or len(stationary[1])<4:
        fail('insufficient grounded observations at the destination or return')
    for key in ('max_pool_error','flight_offset','observer_drift'):
        result[key]=round(result[key],5)
    result['observed_s']=round(observed,2)
    result['route']=dict(outbound_samples=len(flights[0]),inbound_samples=len(flights[1]),
                         outbound_shifts=turn['epoch'],return_shifts=shifts-turn['epoch'],
                         max_axis_metres=max(abs(turn['x']-x),abs(turn['z']-z)),
                         destination_metres=length,return_gap=round(gap,3))
    return result
