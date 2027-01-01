"""Audit for the opt-in native island observations and command dispatch.

This checks only the independently observed rays. It never replaces
the mission, engagement, HP, motion, landing or origin checks.
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import re
import struct


def _record(line):
    pairs=re.findall(r'\b(\w+)=(\([^)]+\)|\S+)',line)
    if len(pairs)!=len(dict(pairs)):
        raise ValueError('duplicate key')
    fields={}
    for key,value in pairs:
        if re.fullmatch(r'-?\d+',value):
            fields[key]=int(value)
        elif re.fullmatch(r'\(-?\d+,-?\d+\)',value):
            fields[key]=tuple(map(int,value[1:-1].split(',')))
        elif re.fullmatch(r'-?\d+\.\d+',value):
            fields[key]=float(value)
        else:
            raise ValueError('bad '+key)
    return fields


def _real_hit(r,origins):
    keys='epoch fired serial step age team filter offered allowed all original selected visited excluded actor fixed same'.split()
    if not all(isinstance(r.get(k),int) for k in keys):
        return False
    error=r.get('error_mm')
    return (isinstance(error,(float,int)) and math.isfinite(error) and 0<=error<=2. and
            isinstance(r.get('source'),tuple) and isinstance(r.get('cell'),tuple) and
            r['fired'] in origins and r['epoch'] in origins and r['fired']<=r['epoch'] and
            r['step']>0 and r['age']>=0 and r['serial']>0 and 0<=r['filter']<2**32 and
            0<r['allowed']<=r['offered']<=4096 and 0<=r['excluded']<r['visited'] and
            r['actor'] in (0,1) and r['fixed'] in (0,1) and r['same']==1 and
            0<=r['original']<2**32 and r['original']&0xffffff!=0xffffff and r['selected']==r['original'])


def _residence(text,issues,required):
    active=False
    published={}
    samples=set()
    done=None
    for line in text.splitlines():
        if 'SWISLAND begin ' in line:
            active=True
        if 'SWISLAND done ' in line:
            active=False
        if active and 'SWTRANSFER apply ' in line and 'published=1' in line:
            try:
                commit=_record(line)
                published[commit['epoch']]=commit['groups']
            except (KeyError,ValueError):
                issues.append('resident transfer lacks a directory')
        if 'SWRESIDE ' not in line:
            continue
        if not active or done is not None:
            issues.append('stale residence sample')
        try:
            r=_record(line)
        except ValueError:
            issues.append('invalid residence sample')
            continue
        if not all(isinstance(v,int) and v>=0 for v in r.values()):
            issues.append('invalid floor count')
            continue
        if 'SWRESIDE done ' in line:
            done=r
        elif 'SWRESIDE batch ' in line:
            keys='epoch groups cells routes fallback players riders physics committed'.split()
            if (any(k not in r for k in keys) or r['epoch'] not in published or r['committed']!=1
                    or not 0<r['groups']<=published[r['epoch']] or r['physics']>1
                    or not 0<r['cells']<=r['routes']+r['fallback']
                    or not max(r['groups'],r['players'],r['riders'])<=r['routes']):
                issues.append('unowned or conflicted physical occupancy')
            else:
                samples.add(r['epoch'])
        else:
            issues.append('unknown ground transfer')
    d=done or {}
    keys='scans shared before dual routes fallback players riders failed stale'.split()
    if (not samples or any(k not in d for k in keys) or d['failed']
            or d['scans']!=d['shared']+d['before']+d['stale']
            or d['dual']>d['shared']+d['before']
            or d['routes']<max(d['riders'],d['players'],d['shared']+d['before'])):
        issues.append('incomplete physical floor submission')
    if required and (samples!=set(published) or not all(d.get(k) for k in ('before','shared','dual','players','riders'))):
        issues.append('no completed multi-region and mounted floor delivery')
    return done


def _dispatch(text,issues,required,clear=False,admitted=False,require_admission=False):
    active=False
    header=done=None
    seen=set()
    shifted=set()
    prepared={}
    resumed=set()
    reduced=carried=empty=0
    for line in text.splitlines():
        if 'SWISLAND begin ' in line:
            active=True
        if 'SWISLAND done ' in line:
            active=False
        if active and admitted and 'SWTRANSFER prepare ' in line:
            try:
                info=_record(line)
                if info.get('ready')==1:
                    prepared[info['epoch']]=info['current']
            except (KeyError,ValueError):
                issues.append('missing transition evidence for the current round')
        if active and 'SWTRANSFER apply ' in line and 'published=1' in line:
            try:
                shifted.add(_record(line)['epoch'])
            except (ValueError,KeyError):
                issues.append('missing active command publication')
        if 'SWDISPATCH ' not in line:
            continue
        kind=line.partition('SWDISPATCH ')[2].partition(' ')[0]
        try:
            fields=_record(line)
        except ValueError:
            issues.append('malformed dispatch')
            continue
        if not all(isinstance(x,int) and x>=0 for x in fields.values()):
            issues.append('invalid command fields')
            continue
        if kind=='installed':
            if header is not None or active or any(fields.get(k)!=1 for k in ('ray','sphere','original')):
                issues.append('unverified command hooks')
            header=fields
        elif not active or done is not None:
            issues.append('command outside the scheduled batch')
        elif kind=='transfer':
            keys='epoch token step group witness sphere source command first_age current_age checked'.split()
            item=fields
            if (not admitted or any(k not in item for k in keys) or 'serial' in item or 'fired' in item
                    or item['epoch'] not in shifted or not 0<item['token']<=prepared.get(item['epoch'],0)
                    or not item['step'] or item['group']>=4 or item['sphere']>1
                    or item['witness']>=2**32 or item['witness']&0xffffff==0xffffff
                    or not 0<item['source']==item['command']<=4096
                    or item['current_age']<item['first_age'] or item['checked']!=1):
                issues.append('unverified current round permit or altered input order')
                continue
            stamp=(item['epoch'],item['token'],item['step'],item['sphere'])
            if stamp in resumed:
                issues.append('multiple fills for a current-only permit')
            resumed.add(stamp)
        elif kind=='load':
            keys='epoch serial step group witness sphere carried source command checked'.split()
            d=fields
            if (any(k not in d for k in keys) or d['epoch'] not in shifted or not d['serial'] or not d['step']
                    or d['witness']>=2**32 or d['witness']&0xffffff==0xffffff or d['group']>=4
                    or d['sphere']>1 or d['carried']>1 or d['checked']!=1 or not 0<d['source']<=4096
                    or d['command']>d['source'] or (not d['command'] and not clear)
                    or (clear and d.get('clear')!=int(not d['command']))
                    or (d['sphere'] and d['source']!=d['command'])):
                issues.append('invalid native command or truncated actor sweep')
                continue
            stamp=(d['serial'],d['step'],d['sphere'])
            if stamp in seen:
                issues.append('multiple fills for the same command')
            seen.add(stamp)
            reduced+=d['source']>d['command']
            empty+=not d['command']
            carried+=d['carried']
        elif kind=='done':
            done=fields
        else:
            issues.append('native dispatch rejected')
    d=done or {}
    fields='offers issued loaded ray sphere carried full reduced removed verified blocked errors changed unclaimed peak pending'.split()
    additional=d.get('continued',0) if admitted else 0
    if (not header or any(k not in d for k in fields) or any(d[k] for k in ('blocked','errors','changed','pending'))
            or not min(8,d['loaded']-additional)<=len(seen)<=d['loaded']-additional or not d['loaded']==d['issued']<=d['offers']
            or (admitted and ('continued' not in d or additional>d['full'] or len(resumed)!=min(12,additional)))
            or d['loaded']!=d['ray']+d['sphere'] or d['full']+d['reduced']!=d['loaded']
            or d['unclaimed']+d['issued']>d['offers'] or d['peak']>4096
            or not min(16,d['reduced'])<=reduced<=d['reduced']==d['verified']<=d['removed']
            or not min(8,d['carried'])<=carried<=d['carried']<=d['loaded']):
        issues.append('failed command lifetime or completeness')
    if clear and (not all(k in d for k in ('empty','ground','above','no_hit','extra','removed','reduced','ray','offers'))
                  or not empty<=d['empty']<=d['reduced']<=d['ray']
                  or not d['removed']<=d['no_hit']<=d['above']<=d['ground'] or d['extra']>d['offers']):
        issues.append('unproven empty terrain command')
    if require_admission and not resumed:
        issues.append('no verified current-shot command')
    if required and not (d.get('ray') and d.get('sphere') and reduced and carried):
        issues.append('no complete physical dispatch with a proven clearance')
    return done


def _births(text,issues,s,required):
    active=False
    seen=set()
    done=None
    for line in text.splitlines():
        if 'SWISLAND begin ' in line:
            active=True
        if 'SWISLAND done ' in line:
            active=False
        if 'SWBIRTH ' not in line:
            continue
        if not active or done is not None:
            issues.append('birth outside the observed native step')
        try:
            row=_record(line)
        except ValueError:
            issues.append('malformed launch sample')
            continue
        if 'SWBIRTH done ' in line:
            done=row
            continue
        if ('SWBIRTH adopted ' not in line or not all(isinstance(row.get(k),int) and row[k]>=0
                for k in ('epoch','fired','serial','step','prior','age','filter'))
                or row['epoch']<row['fired'] or not 0<row['prior']<row['step'] or not row['age']
                or row['serial'] in seen or not 0<row['serial']<=s.get('born',0)):
            issues.append('duplicate, unaged or reshaped emission')
        else:
            seen.add(row['serial'])
    d=done or {}
    if (not all(isinstance(d.get(k),int) and d[k]>=0 for k in
                ('batches','seen','eligible','delayed','adopted','discarded','remaining','failed'))
            or d['failed'] or d['batches']>s.get('steps',0)
            or not d['seen']>=d['eligible']>=d['delayed']>=d['adopted'] or d['adopted']>s.get('born',0)
            or d['delayed']!=d['adopted']+d['discarded']+d['remaining'] or len(seen)!=min(16,d['adopted'])):
        issues.append('incomplete delayed launch accounting')
    if required and not seen:
        issues.append('no late first-cast linked to its original launch')
    return d


def _transfers(text,issues,required,seats=False,require_seats=False):
    """Pair actual native shift transactions and their first subsequent queries."""
    primary={}
    before={}
    after={}
    published=set()
    casts=set()
    carried=0
    done=None
    active=False
    shared='epoch groups actors original bodies moved rounds'.split()
    roster=0
    if seats:
        shared.extend(('riders','motion'))
    faults='actor_faults body_faults pose_faults velocity_faults shot_faults'.split()
    for line in text.splitlines():
        if 'SWISLAND begin ' in line:
            active=True
        if 'SWISLAND done ' in line:
            active=False
        if active and seats and 'SWBACK s=' in line:
            match=re.search(r'\boriginal=(\d+)',line)
            if match:
                roster=int(match[1])
        if active and 'SWISLAND_DIR ' in line:
            try:
                d=_record(line)
                if d.get('world')==0:
                    primary[d['epoch']]=d
            except (KeyError,ValueError):
                issues.append('invalid physical transfer table')
        if active and 'SWORIGIN epoch=' in line:
            origin=re.search(r'SWORIGIN epoch=(\d+) .*?\brounds=(\d+)',line)
            if origin:
                epoch=int(origin[1])
                if epoch in primary:
                    if epoch not in after or before.get(epoch,{}).get('active',0)>int(origin[2]):
                        issues.append('physical shift lacks the matching active publication')
                    published.add(epoch)
        if 'SWTRANSFER ' not in line:
            continue
        kind=line.partition('SWTRANSFER ')[2].partition(' ')[0]
        if done is not None or not active:
            issues.append('transfer outside the observation window')
        try:
            r=_record(line)
        except ValueError:
            issues.append('malformed transfer')
            continue
        if not all(isinstance(v,int) and v>=0 for v in r.values()):
            issues.append('invalid transfer label')
            continue
        if kind=='done':
            done=r
            continue
        epoch=r.get('epoch')
        if epoch not in primary:
            issues.append('transfer outside a physical epoch')
            continue
        table=primary[epoch]
        if kind=='prepare':
            if (epoch in before or epoch in published or not all(k in r for k in shared+['ready','active','unbound'])
                    or not 0<r['original']<=r['actors'] or r['actors']>r['bodies']+r.get('riders',0)
                    or not 0<r['bodies']<=table.get('added',0)
                    or not r['groups']==table.get('groups') or r['moved']>r['actors']
                    or r['active']!=r['unbound']+r['rounds'] or r['ready']!=1):
                issues.append('unprepared or stale actor and round transfer')
                continue
            if seats and (not all(k in r for k in ('riders','motion','unresolved','current','independent','roster','retired'))
                    or r['unresolved'] or r['riders']>r['actors'] or r['motion']!=r['active']
                    or r['current']+r['independent']!=r['unbound'] or r['roster']!=roster
                    or r['original']+r['retired']!=roster):
                issues.append('incomplete roster, seat or unregistered round coverage')
            before[epoch]=r
        elif kind=='apply':
            if (epoch not in before or epoch in after or epoch in published or r.get('published')!=1
                    or any(r.get(k)!=before[epoch][k] for k in shared) or any(r.get(k)!=0 for k in faults)):
                issues.append('movement or identity changed inside a native transfer')
                continue
            after[epoch]=r
        elif kind=='cast':
            stamp=(r.get('serial'),r.get('step'))
            if (epoch not in published or epoch not in after or stamp in casts
                    or not all(k in r for k in ('serial','step','group','witness','ids','carried','fired'))
                    or not r['serial'] or not r['step'] or r['group']>=4 or not 0<r['ids']<=4096
                    or r['witness']>=2**32 or r['witness']&0xffffff==0xffffff or r['fired']>epoch
                    or r['carried'] not in (0,1) or (r['carried'] and (r['fired']==epoch or not after[epoch]['rounds']))):
                issues.append('unverified transferred native-query identity')
                continue
            casts.add(stamp)
            carried+=r['carried']
        else:
            issues.append('unknown transfer phase')
    fields='attempts accepted declined switched decisions owned dispatched carried fallback wrong clear'.split()
    d=done or {}
    if (not primary or set(primary)!=published or published!=set(after) or set(before)!=set(after)
            or any(k not in d for k in fields) or d['declined'] or d['wrong'] or d['clear']!=1
            or not d['attempts']==d['accepted']==len(after) or d['switched']!=sum(x['moved'] for x in after.values())
            or not min(8,d['dispatched'])<=len(casts)<=d['dispatched']<=d['owned']<=d['decisions']
            or not min(24,d['carried'])<=carried<=d['carried']<=d['dispatched']
            or d['dispatched']+d['fallback']!=d['decisions']):
        issues.append('physical handoff transaction did not close')
    if seats:
        d=dict(d,rider_checks=sum(e['riders'] for e in after.values()),
               projectile_checks=sum(e['motion'] for e in after.values()))
    if require_seats and (not d.get('rider_checks') or not d.get('projectile_checks')):
        issues.append('no seat or projectile movement observed')
    if required and (not d.get('switched') or not carried):
        issues.append('no observed actor reassignment or previously airborne dispatch')
    return d


def _sweeps(text,issues,total,required):
    records={}
    samples=set()
    crossings=foreign=multiple=0
    done=None
    active=False
    for line in text.splitlines():
        if 'SWISLAND begin ' in line:
            active=True
        if 'SWISLAND done ' in line:
            active=False
        if 'SWISLAND arrival ' in line or 'SWISLAND contact ' in line:
            try:
                row=_record(line)
                if row['ray']==0:
                    records.setdefault((row['serial'],row['step']),row)
            except (KeyError,ValueError):
                issues.append('malformed native projectile record')
        if 'SWBALL ' not in line:
            continue
        tag=line.partition('SWBALL ')[2].partition(' ')[0]
        try:
            r=_record(line)
        except ValueError:
            issues.append('malformed sphere query')
            continue
        if not active or done is not None:
            issues.append('sphere query outside the active batch')
        if tag=='done':
            done=r
        elif tag=='hit':
            fields='epoch fired step serial filter ids groups original whole selected paired same'.split()
            if (not all(isinstance(r.get(k),int) for k in fields)
                    or not isinstance(r.get('source'),tuple) or not isinstance(r.get('cell'),tuple)
                    or not 1<=r['groups']<=r['ids']<=4096 or r['same']!=1 or r['paired']!=1
                    or r['whole']!=r['original'] or r['selected']!=r['original']
                    or not isinstance(r.get('radius'),(int,float)) or not 0<=r['radius']<math.inf
                    or not isinstance(r.get('error_mm'),(int,float)) or not 0<=r['error_mm']<=2.):
                issues.append('wrong sweep owner, flight fraction, normal or position')
                continue
            stamp=(r['serial'],r['step'])
            original=records.get(stamp,{})
            if (stamp in samples or original.get('id')!=r['original'] or
                    any(original.get(k)!=r[k] for k in ('source','fired','epoch','filter'))):
                issues.append('sweep cannot be paired to the native hit')
            samples.add(stamp)
            crossings+=(r['epoch']!=r['fired'])
            foreign+=(r['source']!=r['cell'])
            multiple+=r['groups']>1
        else:
            issues.append('unsupported or unmatched sphere cast')
    d=done or {}
    fields='recorded invalid expired errors matched mismatch through foreign multi'.split()
    if (not all(isinstance(d.get(k),int) and d[k]>=0 for k in fields)
            or any(d[k] for k in ('invalid','expired','errors','mismatch'))
            or not min(64,d['matched'])<=len(samples)<=d['matched']==d['recorded']
            or not len(records)<=d['recorded']<=total.get('contacts',0)+total.get('arrivals',0)
            or d['through']!=crossings or not foreign<=d['foreign']<=d['matched']
            or not multiple<=d['multi']<=d['matched']):
        issues.append('incomplete or conflicted moving-body casts')
    if required and not samples:
        issues.append('no qualified native sphere contacts')
    return done


def _projection(data):
    """Recompute the two float32 projections from the actual command bits."""
    def real(i):
        x=struct.unpack('<f',struct.pack('<I',i))[0]
        if not math.isfinite(x):
            raise ValueError('non-finite projection input')
        return x

    def word(x):
        return struct.unpack('<I',struct.pack('<f',x))[0]

    def f32(x):
        return real(word(x))

    def ulp(x):
        k=word(abs(x))
        return real(k+1)-real(k)

    def plus(a,b):
        if a==(0.,0.):
            return b
        if b==(0.,0.):
            return a
        value,error=a[0]+b[0],a[1]+b[1]
        return value,error+.5*ulp(abs(value)+error)

    def times(a,b):
        value,error=a[0]*b,a[1]*abs(b)
        return (value,error) if b in (0.,-1.,1.) else (value,error+.5*ulp(abs(value)+error))

    def vector(tag):
        return tuple(real(data[tag+axis]) for axis in 'xyz')

    if (not 0<=data['full']<2**32 or data['full']&0xffffff==0xffffff or data['selected']!=data['full']
            or data['key']==0xffffffff or any(data[k]!=data['other_'+k] for k in ('key','material','tag','flags'))
            or any(data[k]!=1 for k in ('normal','axes','clear','accepted'))):
        raise ValueError('surface identity changed')
    t,u=real(data['t']),real(data['u'])
    if not 0<=min(t,u)<=max(t,u)<=1 or abs(word(t)-word(u))>2:
        raise ValueError('fraction not adjacent')
    a,b,base,p,q,normal=(vector(k) for k in ('s','e','b','p','q','n'))
    d=tuple(f32(v-w) for w,v in zip(a,b))
    if abs(word(t)-word(u))==2 and (p!=q or abs(t-u)*math.hypot(*d)>=.002):
        raise ValueError('non-adjacent fractions at distinct physical impacts')
    matrix=[real(data['c'+str(i)]) for i in range(9)]
    if not .98<=sum(v*v for v in normal)<=1.02 or not sum(x*y for x,y in zip(d,normal)):
        raise ValueError('invalid normal or direction')
    for i in range(3):
        for j in range(i+1):
            dot=sum(matrix[3*i+k]*matrix[3*j+k] for k in range(3))
            if not abs(dot-float(i==j))<1.e-5:
                raise ValueError('non-rigid projection')
    m=matrix
    if (m[0]*m[4]-m[1]*m[3])*m[8]+(m[1]*m[5]-m[2]*m[4])*m[6]+(m[2]*m[3]-m[0]*m[5])*m[7]<=0:
        raise ValueError('reflected basis')

    def limits(fraction,point):
        if matrix==[1.,0.,0.,0.,1.,0.,0.,0.,1.]:
            result=[]
            for start,translation,delta,hit in zip(a,base,d,point):
                local=start-translation
                increment=delta*fraction
                subtotal=f32(local)+f32(increment)
                projected=translation+f32(subtotal)
                result.append(.5*(ulp(local)+ulp(increment)+ulp(subtotal)+max(ulp(projected),ulp(hit))))
        else:
            local=[]
            for i in range(3):
                pos=vel=(0.,0.)
                for j in range(3):
                    pos=plus(pos,times(plus((a[j],0.),(-base[j],0.)),matrix[3*i+j]))
                    vel=plus(vel,times((d[j],0.),matrix[3*i+j]))
                local.append(plus(pos,times(vel,fraction)))
            result=[]
            for j in range(3):
                value=(0.,0.)
                for i in range(3):
                    value=plus(value,times(local[i],matrix[3*i+j]))
                ideal,error=plus(value,(base[j],0.))
                result.append(error+abs(ideal-(a[j]+d[j]*fraction)))
        result=[min(.05,v) for v in result]
        if any(abs(a[j]+d[j]*fraction-point[j])>result[j] for j in range(3)):
            raise ValueError('position outside rounded projection')
        return result

    x,y=limits(t,p),limits(u,q)
    budget=[x[i]+y[i]+abs(t-u)*abs(d[i]) for i in range(3)]
    error=math.dist(p,q)
    if any(abs(p[i]-q[i])>budget[i] for i in range(3)) or (error<=.002 and t==u):
        raise ValueError('not a physical projection difference')
    bound=math.hypot(*budget)
    if abs(data['bound_mm']-bound*1000)>.000001 or abs(data['error_mm']-error*1000)>.000001:
        raise ValueError('incorrect projection budget')
    if data['competitor']!=0xffffffff:
        nearest=real(data['next'])
        if (not 0<=data['competitor']<2**32 or data['competitor']&0xffffff==0xffffff
                or data['competitor']==data['full'] or nearest>1 or
                (nearest-max(t,u))*math.hypot(*d)<=bound):
            raise ValueError('nearer or ambiguous obstruction')
    elif real(data['next'])!=2.:
        raise ValueError('inconsistent absent competitor')
    return error*1000


def _casts(text,issues,required,trees,projection):
    differences={}
    epochs={}
    groups={}
    active=False
    for line in text.splitlines():
        if 'SWISLAND begin ' in line:
            active=True
        if 'SWISLAND done ' in line:
            active=False
        if 'SWISLAND_DIR ' in line:
            try:
                row=_record(line)
                if row.get('world')==0:
                    groups[row['epoch']]=row['groups']
            except (KeyError,ValueError):
                issues.append('missing native cast directory')
        if 'SWPROJECTION ' in line:
            try:
                detail=_record(line)
                epoch=detail['epoch']
                sample=detail['sample']
                if (not projection or not active or epoch in epochs or sample in differences.get(epoch,{})
                        or not isinstance(sample,int) or sample<=0):
                    raise ValueError('stale projection')
                differences.setdefault(epoch,{})[sample]=_projection(detail)
            except (KeyError,ValueError,OverflowError,TypeError,struct.error):
                issues.append('unverified physical projection or nearer face')
        if 'SWISLAND_CAST ' not in line:
            continue
        try:
            r=_record(line)
        except ValueError:
            issues.append('malformed native cast')
            continue
        fields='epoch groups sites issued crossing candidates hits misses mismatch failed shared'.split()
        if (not active or not all(isinstance(r.get(k),int) and r[k]>=0 for k in fields)
                or not all(isinstance(r.get(k),(int,float)) and 0<=r[k]<math.inf
                           for k in ('longest','error_mm','ms'))):
            issues.append('invalid native cast data')
            continue
        n=r['sites']
        if (r['epoch'] in epochs or r['epoch'] in groups or r['shared']!=1 or r['mismatch'] or r['failed']
                or not 1<=n<=r['groups']<=4 or r['hits']+r['misses']!=r['issued']
                or r['issued']<n*n or r['crossing']!=n*(n-1) or r['hits']<n
                or r['candidates']<n+2*r['crossing'] or (not projection and r['error_mm']>2.)
                or (r['longest']>0)!=(n>1)):
            issues.append('world and per-group nearest collisions disagree')
        if projection:
            samples=differences.get(r['epoch'],{})
            over=[v for v in samples.values() if v>2.]
            if (not all(isinstance(r.get(k),int) and r[k]>=0 for k in ('strict','over2','projected'))
                    or r['projected']!=len(samples) or r['strict']+r['projected']!=r['hits']
                    or max(samples,default=0)>r['issued'] or len(over)!=r['over2']
                    or abs(max(over,default=0.)-(r['error_mm'] if r['error_mm']>2. else 0.))>.0001):
                issues.append('physical projection count or legacy statistic is inconsistent')
        if trees:
            fields='rows nodes visits routed missed'.split()
            if (not all(isinstance(r.get(k),int) and r[k]>=0 for k in fields)
                    or r['missed'] or not r['groups']<=r['rows']<=7*r['groups']
                    or r['nodes']<2*r['rows'] or r['routed']!=r['candidates']
                    or not n+2*r['crossing']<=r['visits']<=r['routed']):
                issues.append('native SIMD tree and full roster candidates differ')
        epochs[r['epoch']]=r
    if set(differences)-set(epochs) or not epochs or {epoch:r['groups'] for epoch,r in epochs.items()}!=groups:
        issues.append('cast and directory epochs do not match')
    crossing=sum(r['crossing'] for r in epochs.values())
    if required and not crossing:
        issues.append('no bidirectional physical group comparison')
    return dict(translations=len(epochs),crossing=crossing,
                routed_ids=sum(r.get('routed',0) for r in epochs.values()) if trees else None,
                strict_hits=sum(r.get('strict',0) for r in epochs.values()) if projection else None,
                over_2mm=sum(r.get('over2',0) for r in epochs.values()) if projection else None,
                projected_hits=sum(len(v) for v in differences.values()) if projection else None,
                verified_hits=sum(r['hits'] for r in epochs.values()),
                longest=max((r['longest'] for r in epochs.values()),default=0.),
                error_mm=max((r['error_mm'] for r in epochs.values()),default=0.))


def _directories(text,issues,required):
    """Read the two holders at real physical translations, including the empty accessory table."""
    keys=('epoch world slots added inactive fixed boxes empty linked unlisted independent anonymous '
          'bad layers masks checked overlap groups handoffs status complete').split()
    fields='epoch world slots moving boxes listed'.split()
    shifts=set()
    motion={}
    tables={}
    active=False
    for line in text.splitlines():
        if 'SWISLAND begin ' in line:
            active=True
        if 'SWISLAND done ' in line:
            active=False
        if 'SWISLAND_DIR ' in line and not active:
            issues.append('directory outside the offline observation window')
        if not active:
            continue
        if 'SWORIGIN epoch=' in line:
            # A width change can issue a new epoch without a shift.
            hit=re.search(r'SWORIGIN epoch=(\d+) from=(\(-?\d+,-?\d+\)) to=(\(-?\d+,-?\d+\))',line)
            if not hit or int(hit[1]) in shifts:
                issues.append('missing or repeated physical translation')
            elif hit[2]!=hit[3]:
                shifts.add(int(hit[1]))
        elif 'SWMOTION ' in line:
            values=re.findall(r'\b(\w+)=(\d+)(?=\s|$)',line)
            data={k:int(v) for k,v in values}
            if len(data)!=len(values) or any(k not in data for k in fields):
                issues.append('invalid native body census')
                continue
            key=(data['epoch'],data['world'])
            if key in motion or key not in tables or data['epoch'] in shifts:
                issues.append('missing, duplicate or stale world observation')
            motion[key]=data
        elif 'SWISLAND_DIR ' in line:
            try:
                d=_record(line)
            except ValueError:
                issues.append('malformed island directory')
                continue
            if not all(isinstance(d.get(k),int) and d[k]>=0 for k in keys):
                issues.append('incomplete island directory')
                continue
            key=(d['epoch'],d['world'])
            reach=d.get('reach')
            n=d['added']
            if (key in tables or d['epoch'] in shifts or d['complete']!=1 or d['bad'] or d['overlap'] or d['status']
                    or d['slots']<n+d['inactive'] or n!=d['checked']
                    or n!=d['linked']+d['unlisted']+d['independent']+d['anonymous']
                    or max(d['fixed'],d['boxes'],d['empty'],d['handoffs'])>n
                    or d['layers']!=d['masks'] or d['layers']!=(7 if d['slots'] else 0)
                    or not (int(n>0)<=d['groups']<=min(n,4)) or (d['world']==0 and not n)
                    or not isinstance(reach,(int,float)) or not 0<=reach<=261220.-2048.
                    or (not n and reach!=0)):
                issues.append(f'unproven layer mapping or contact isolation at {key}')
            tables[key]=d
    expected={(epoch,w) for epoch in shifts for w in (0,1)}
    if not shifts or set(motion)!=expected or set(tables)!=expected:
        issues.append('physical shifts and both world tables do not agree')
    for key in set(tables)&set(motion):
        d=tables[key]
        m=motion[key]
        if (m['slots']!=d['slots'] or m['moving']!=d['added']-d['fixed']
                or m['listed']>d['linked'] or m['boxes']>d['boxes']):
            issues.append(f'directory does not cover the stock roster at {key}')
    peak=max((d['groups'] for (_,w),d in tables.items() if not w),default=0)
    if required and peak<2:
        issues.append('no separated primary-world groups at any translation')
    return dict(translations=len(shifts),observations=len(tables),max_groups=peak,
                inspected=sum(d['checked'] for d in tables.values()),
                handoffs=sum(d['handoffs'] for d in tables.values()))


def analyze(text: str,*,require_crossing=False,require_actor=False,require_contact=False,require_partition=False,
            require_arrival=False,require_directory=False,require_casts=False,require_sweeps=False,
            require_transfers=False,require_trees=False,require_seats=False,require_birth=False,
            require_dispatch=False,require_residence=False,require_admission=False) -> dict:
    issues=[]
    origins=set()
    stamps=set()
    contacts=set()
    arrivals=set()
    gaps=contact_crossings=arrival_crossings=0
    emitters={}
    hits=through=actors=0
    multi=away=ties=groups=group_hits=candidates=0
    begin=summary=None
    started=ended=False
    for line in text.splitlines():
        if 'SWRUN straight start ' in line:
            started='engage=1' in line and 'hit=0' in line
        if 'SWRUN straight done ' in line:
            ended=True
        if any(x in line for x in ('SWBACK hit','SWWIN hit','CRASH unhandled')):
            issues.append('conflicting test or game fault')
        if match:=re.search(r'\bSWORIGIN epoch=(\d+)',line):
            origins.add(int(match[1]))
        if 'SWISLAND ' not in line:
            continue
        tag=line.partition('SWISLAND ')[2].partition(' ')[0]
        try:
            f=_record(line)
        except ValueError as err:
            issues.append(str(err))
            continue
        if tag=='begin':
            if begin is not None or summary is not None or not started:
                issues.append('unexpected start')
            begin=f
            mode=f.get('dispatch',0)
            if (f.get('offline')!=1 or mode not in (0,1) or f.get('read_only')!=1-mode or
                    not isinstance(f.get('epoch'),int)):
                issues.append('missing explicit offline observation evidence')
            else:
                origins.add(f['epoch'])
        elif tag=='done':
            if begin is None or summary is not None:
                issues.append('unexpected end')
            summary=f
        elif tag=='gap':
            gaps+=1
            if 'error_mm' in f:
                issues.append('erroneous position comparison without a pair of hits')
        elif tag in ('contact','arrival'):
            retained=tag=='contact'
            fields='serial step age epoch fired team target_team filter id ray original'.split()
            if (not begin or summary is not None or not all(isinstance(f.get(k),int) for k in fields)
                    or f['original']!=int(retained) or (not retained and begin.get('late')!=1)
                    or f['epoch'] not in origins or f['fired'] not in origins or f['epoch']<f['fired']
                    or f['serial']<=0 or f['step']<=0 or f['age']<0 or f['ray'] not in (0,1)
                    or f['id']&0xffffff==0xffffff or not 0<=f['id']<2**32
                    or not isinstance(f.get('source'),tuple) or not isinstance(f.get('cell'),tuple)):
                issues.append('unverified target or contact lifetime')
                continue
            stamp=(f['serial'],f['step'])
            seen=contacts if retained else arrivals
            if stamp in seen:
                issues.append('repeated contact for one projectile step')
            seen.add(stamp)
            if retained:
                contact_crossings+=f['fired']!=f['epoch']
            else:
                arrival_crossings+=f['fired']!=f['epoch']
        elif tag=='ray':
            if not begin or summary is not None or not _real_hit(f,origins):
                issues.append('invalid reference, lifetime or nearest hit')
                continue
            if begin.get('partition'):
                keys='domains domain_hits ties routed exact'.split()
                if (not all(isinstance(f.get(k),int) for k in keys) or not isinstance(f.get('destination'),tuple)
                        or not 0<f['domain_hits']<=f['domains']<=f['allowed']
                        or not 0<=f['ties']<f['domain_hits'] or f['routed']!=f['selected'] or f['exact']!=1):
                    issues.append('wrong routed candidate, fraction or contact')
                    continue
                multi+=f['domains']>1
                away+=f['source']!=f['destination']
                groups+=f['domains']
                group_hits+=f['domain_hits']
                candidates+=f['allowed']
                ties+=f['ties']
            serial=f['serial']
            stamp=(serial,f['step'])
            if stamp in stamps:
                issues.append('duplicate projectile step')
            stamps.add(stamp)
            source=(f['fired'],f['source'],f['team'],f['filter'])
            if emitters.setdefault(serial,source)!=source:
                issues.append('changed launch identity')
            hits+=1
            actors+=f['actor']
            through+=f['epoch']!=f['fired']
        else:
            issues.append('unexpected event '+tag)
    if not started or not ended:
        issues.append('missing completed passive battle')
    keys=('steps casts source stale lost skipped unsupported rays empty original matched mismatch actors fixed '
          'occluded other_cell faults born unbound changed other_epoch').split()
    s=summary or {}
    if not begin or not all(isinstance(s.get(k),int) and s[k]>=0 for k in keys):
        issues.append('missing observation totals')
    else:
        if any(s[k] for k in ('mismatch','faults','unsupported','changed','skipped')):
            issues.append('different hit, changed binding, coverage limit or query fault')
        if not (s['steps']>0 and s['casts']>=s['source']>=s['rays']>=s['original']==s['matched']>=hits>0 and
                0<s['born']<=s['source'] and s['born']>=max(emitters,default=0) and
                actors<=s['actors']<=s['matched'] and through<=s['other_epoch']<=s['matched'] and
                s['fixed']<=s['matched'] and s['other_cell']<=s['matched'] and s['occluded']<=s['matched'] and
                hits>=min(96,s['matched'])):
            issues.append('inconsistent projectile counts or missing records')
    if gaps or s.get('missing',0):
        issues.append('missing native or replay hit record')
    if begin and begin.get('witness'):
        fields='before_shape before_reset contacts crossed_contacts missing unobserved_empty peak'.split()
        if (not all(isinstance(s.get(k),int) and s[k]>=0 for k in fields)
                or s.get('original',0)>s['before_shape']+s['before_reset']
                or len(contacts)<min(64,s['contacts']) or len(contacts)>s['contacts']
                or contact_crossings!=s['crossed_contacts']
                or any(serial>s.get('born',0) for serial,_ in contacts)):
            issues.append('missing pre-reset observations or inconsistent contact counts')
    if begin and begin.get('partition'):
        fields=('routed groups candidates group_hits multi multi_hits foreign away ties route_errors '
                'rays matched').split()
        if (begin['partition']!=1 or begin.get('witness')!=1 or begin.get('targeted')!=1
                or not all(isinstance(s.get(k),int) and s[k]>=0 for k in fields)
                or s['route_errors'] or not s['routed']==s['rays']<=s['groups']<=s['candidates']
                or not s['matched']<=s['group_hits']<=s['groups']
                or not min(16,s['multi_hits'])<=multi<=s['multi_hits']<=s['multi']<=s['rays']
                or s['multi_hits']>s['matched'] or s['groups']<s['rays']+s['multi']
                or groups>s['groups'] or group_hits>s['group_hits'] or candidates>s['candidates']
                or not away<=s['away']<=s['foreign']<=s['group_hits']
                or s['away']>s['matched'] or not ties<=s['ties']<=s['group_hits']-s['matched']):
            issues.append('incomplete candidate grouping or different routed contacts')
    if require_partition and (not begin or begin.get('partition')!=1 or not multi):
        issues.append('no checked contact with candidates from multiple domains')
    if begin and begin.get('late'):
        fields='recordings offered_hits registered contacts arrivals crossed_arrivals'.split()
        if (begin.get('witness')!=1 or begin['late']!=1
                or not all(isinstance(s.get(k),int) and s[k]>=0 for k in fields)
                or not min(64,s['arrivals'])<=len(arrivals)<=s['arrivals']
                or arrival_crossings!=s['crossed_arrivals']
                or not s['contacts']+s['arrivals']<=s['registered']<=s['offered_hits']<=s['recordings']
                or any(serial>s.get('born',0) for serial,_ in arrivals)):
            issues.append('missing or inconsistent reinforcement evidence')
    if begin and begin.get('batch'):
        fields=('scans scanned empty_seen unobserved_empty steps rays original missing lost empty '
                'before_shape cleared').split()
        if (begin.get('witness')!=1 or begin['batch']!=1
                or not all(isinstance(s.get(k),int) and s[k]>=0 for k in fields)
                or not all(isinstance(s.get(k),(float,int)) and 0<=s[k]<math.inf
                           for k in ('scan_ms','replay_ms','peak_ms'))
                or s['cleared']!=1 or s['scans']>s['steps'] or s['peak_ms']>s['replay_ms']+.0001
                or s['empty_seen']+s['unobserved_empty']+s['original']+s['missing']!=s['rays']
                or not s['before_shape']<=s['scanned']<=s['rays']+s['lost']+s['empty']
                or (s['scanned'] and not s['scans'])):
            issues.append('incomplete pre-shape batch or lifetime accounting')
    if require_arrival and not arrivals:
        issues.append('no confirmed reinforcement in hit recorder')
    if require_contact and not contacts:
        issues.append('no confirmed retained target in hit recorder')
    if require_crossing and not through:
        issues.append('no observed hit across an origin')
    if require_actor and not actors:
        issues.append('no observed hit on a retained actor')
    directory=None
    if begin and begin.get('directory')==1:
        directory=_directories(text,issues,require_directory)
    elif require_directory or 'SWISLAND_DIR ' in text:
        issues.append('missing directory registration')
    world_casts=None
    if directory and begin.get('casts')==1:
        world_casts=_casts(text,issues,require_casts,begin.get('trees')==1,begin.get('projection')==1)
    elif require_casts or 'SWISLAND_CAST ' in text:
        issues.append('missing native cast registration')
    if require_trees and (not world_casts or not world_casts.get('routed_ids')):
        issues.append('missing physical SIMD traversal')
    sweeps=None
    if begin and begin.get('balls')==1:
        sweeps=_sweeps(text,issues,s,require_sweeps)
    elif require_sweeps or 'SWBALL ' in text:
        issues.append('missing moving-body query registration')
    transfers=None
    if directory and begin.get('transfers')==1:
        transfers=_transfers(text,issues,require_transfers,begin.get('seats')==1,require_seats)
    elif require_seats or require_transfers or 'SWTRANSFER ' in text:
        issues.append('missing transfer registration')
    births=None
    if begin and begin.get('birth')==1:
        births=_births(text,issues,s,require_birth)
    elif require_birth or 'SWBIRTH ' in text:
        issues.append('missing birth observation')
    dispatch=None
    if begin and begin.get('dispatch')==1 and transfers and sweeps and world_casts:
        dispatch=_dispatch(text,issues,require_dispatch,begin.get('clear_ray')==1,
                           begin.get('admitted')==1,require_admission)
    elif require_admission or require_dispatch or 'SWDISPATCH ' in text or (begin and begin.get('dispatch')):
        issues.append('absent or unauthorized command dispatch')
    residence=None
    if dispatch and begin.get('residence')==1:
        residence=_residence(text,issues,require_residence)
    elif require_residence or 'SWRESIDE ' in text or (begin and begin.get('residence')):
        issues.append('missing residence registration')
    return dict(problems=issues,verified=not issues,directory=directory,world_casts=world_casts,births=births,
                residence=residence,
                dispatch=dispatch,
                sweeps=sweeps,transfers=transfers,accepted=hits,actor_hits=actors,
                crossed_hits=through,registered_contacts=len(contacts),contact_crossings=contact_crossings,
                reinforcement_hits=len(arrivals),arrival_crossings=arrival_crossings,
                missing_records=gaps,multi_domain_hits=multi,foreign_hits=away,begin=begin,totals=summary)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('path',type=Path)
    parser.add_argument('--require-crossing',action='store_true')
    parser.add_argument('--require-actor',action='store_true')
    parser.add_argument('--require-contact',action='store_true')
    parser.add_argument('--require-partition',action='store_true')
    parser.add_argument('--require-arrival',action='store_true')
    parser.add_argument('--require-directory',action='store_true')
    parser.add_argument('--require-casts',action='store_true')
    parser.add_argument('--require-sweeps',action='store_true')
    parser.add_argument('--require-transfers',action='store_true')
    parser.add_argument('--require-trees',action='store_true')
    parser.add_argument('--require-birth',action='store_true')
    parser.add_argument('--require-seats',action='store_true')
    parser.add_argument('--require-dispatch',action='store_true')
    parser.add_argument('--require-residence',action='store_true')
    parser.add_argument('--require-admission',action='store_true')
    args=parser.parse_args()
    path=args.path/'vehiclecrew.log' if args.path.is_dir() else args.path
    result=analyze(path.read_text(encoding='utf-8',errors='replace'),
                   require_crossing=args.require_crossing,require_actor=args.require_actor,require_contact=args.require_contact,
                   require_partition=args.require_partition,require_arrival=args.require_arrival,
                   require_directory=args.require_directory,require_casts=args.require_casts,
                   require_sweeps=args.require_sweeps,require_transfers=args.require_transfers,require_trees=args.require_trees,
                   require_birth=args.require_birth,require_seats=args.require_seats,require_dispatch=args.require_dispatch,
                   require_residence=args.require_residence,require_admission=args.require_admission)
    print(json.dumps(result,indent=2,ensure_ascii=False))
    raise SystemExit(int(not result['verified']))
