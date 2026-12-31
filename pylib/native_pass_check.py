"""Check actual game output ownership. Comparison frames are never counted as native."""
from __future__ import annotations

import math
import re

from render_lifetime import by_scope, checked

_FIELDS = re.compile(r'\b(\w+)=([^\s]+)')
_ROWS = re.compile(r'\b(LAYER12|AO12|LIGHTING12|FXAA12|SKY12|DECAL12) (.*)')
_ROLE = {'LAYER12': ('alpha','history'), 'AO12': ('clear','filter'),
         'LIGHTING12': ('base','shadow','alternate'), 'FXAA12': ('fxaa',), 'SKY12': ('sky',), 'DECAL12': ('decal',)}
_SITES = {'LAYER12': ('alpha','history'), 'AO12': ('constants','commands'),
          'LIGHTING12': ('shadow','plain'), 'FXAA12': (), 'SKY12': ('outer','upload'), 'DECAL12': ('upload',)}


def _size(text):
    x,y = map(int,text.split('x'))
    if not 1<=min(x,y)<=max(x,y)<=16384:
        raise ValueError('invalid extent')
    return x,y


def _lighting_quality(v, pixels):
    """Verify the original HDR image against the independently logged display-space limits."""
    verdict=v['verdict']
    names=('checked','missing','nonfinite','alphaDiff','leaks','rgbPixels','noticeable','region','cluster','different')
    q={name:int(v[name]) for name in names}
    q.update({name:float(v[name]) for name in ('ratio','peakAbs','peakRel','peakDisplay','rms','displayRms','bias','regionPower')})
    if any(not math.isfinite(x) or x<0 for x in q.values()):
        raise ValueError('negative or nonfinite lighting statistic')
    n=q['rgbPixels']
    if (q['checked']!=pixels or q['missing'] or q['nonfinite'] or q['alphaDiff'] or q['leaks']
            or verdict not in ('exact','bounded') or v['status']!=verdict
            or (verdict=='exact')!=(q['different']==0)
            or not n<=q['different']<=n*6+3*(pixels-n) or not math.isclose(q['ratio'],n/pixels,rel_tol=1.e-8)
            or q['peakAbs']>.25 or q['peakRel']>.025 or q['peakDisplay']>2
            or n>max(1,pixels//400) or q['noticeable']>min(n,max(1,pixels//4000))
            or q['region']>min(n,128) or bool(q['region'])!=bool(n)
            or q['cluster']>min(q['region'],q['noticeable'],16) or q['regionPower']>4
            or q['rms']>.001 or q['displayRms']>.02 or q['bias']>.0002+2./pixels):
        raise ValueError('incomplete coverage, visible lighting deviation, or inconsistent receipt')
    q['verdict']=verdict
    return q


def _proof(prefix,role,v):
    w,h = _size(v['extent'])
    quality=None
    if int(v['hr'],16) or v['approved']!='1':
        raise ValueError('render target rejected')
    if prefix=='DECAL12':
        # A decal atlas stores object identity and depth as well as colour.
        # The view may be smaller than the retained target in split-screen.
        if v['different']!='0/0/0':
            raise ValueError('decal projections or object identifiers differ')
    elif prefix=='LIGHTING12' and 'verdict' in v:
        quality=_lighting_quality(v,w*h)
    elif int(v['different']):
        raise ValueError('difference without a valid field-specific receipt')
    if prefix=='DECAL12':
        aw,ah=_size(v['active'])
        changed=list(map(int,v['changed'].split('/')))
        if (int(v['program']) not in (4112,4152) or aw>w or ah>h or int(v['direct'],16) & ~7
                or tuple(map(int,v['groups'].split('x')))!=((aw+7)//8,(ah+7)//8,1)
                or int(v['compared'])!=w*h*20 or v['status']!='proof' or len(changed)!=3
                or not any(changed) or any(d<0 or d>limit*w*h for d,limit in zip(changed,(8,8,4)))):
            raise ValueError('incomplete decal proof')
        n=sum(changed)
    elif prefix=='SKY12':
        n=int(v['changedPixels'])
        bpp={10:8,24:4,26:4,28:4}[int(v['fmt'])]
        gx,gy,gz=map(int,v['groups'].split('x'))
        mask=int(v['inputs'],16)
        sizes=[list(map(int,v[k].split('/'))) for k in ('views','sizes','mips')]
        if (not 0<=mask<=7 or not 0<gx<=1024 or not 0<gy<=1024 or gz!=1
                or v['status']!='proof' or not 0<n<=min(w,gx*16)*min(h,gy*16)
                or int(v['compared'])!=w*h*bpp or any(len(x)!=3 for x in sizes)
                or any((x[i]>0)!=bool(mask & 1<<i) or x[i]<0 for x in sizes for i in range(3))):
            raise ValueError('incomplete sky dispatch or inconsistent resources')
    elif prefix=='FXAA12':
        # UI12::Compare reports changed bytes, unlike the compute paths' pixel counters.
        n=int(v['changed'])
        if (v['fmt']!='10/10' or int(v['indices'])!=6 or int(v['samples'])!=1
                or int(v['compared'])!=w*h*8 or not 0<n<=w*h*8 or v['status']!='identical'):
            raise ValueError('invalid FXAA draw or coverage')
    elif prefix in ('LAYER12','LIGHTING12'):
        n = int(v['changedPixels'])
        if (int(v['fmt'])!=10 or tuple(map(int,v['groups'].split('x')))!=((w+15)//16,(h+15)//16,1)
                or int(v['compared'])!=w*h*8 or not 0<n<=w*h or (quality is None and v['status']!='identical')):
            raise ValueError('missing changed HDR pixels or incomplete comparison')
    else:
        x,y = _size(v['half'])
        changed = list(map(int,v['changedPixels'].split('/')))
        count = int(v['dispatches'])
        clear = role=='clear'
        if (not (w//2<=x<=8192 and h//2<=y<=8192) or int(v['compared'])!=x*y*(4 if clear else 12)
                or len(changed)!=3 or min(changed)<0 or max(changed)>x*y or not changed[1]
                or v['status']!='proof' or (count!=1 if clear else (count<3 or not count%2))
                or clear and (changed[0] or changed[2])):
            raise ValueError('invalid occlusion chain, coverage or byte count')
        n=changed[1]
    record=dict(generation=int(v['generation']),number=int(v['n']),extent=v['extent'],bytes=int(v['compared']),changed=n)
    if prefix=='DECAL12':record.update(program=v['program'],active=v['active'],inputs=v['inputs'])
    if quality is not None:record['quality']=quality
    return record


def _lighting(role,v,stats):
    views,shared,buffers,cb=(int(v[k],16) for k in ('views','shared','buffers','cb'))
    packed,tiles=int(v['packed']),int(v['tiles'])
    # t8, t9, t15, b10 and t10..14 can be absent. Match the bound masks
    # and the zero-initialized null descriptors without inventing resources.
    if (views & 0x7f != 0x7f or views & ~0x837f or shared & ~views or
            buffers & ~0x7c00 or cb not in (0x5,0x405) or role!='shadow' and views & 0x8000):
        raise ValueError('invalid lighting resource masks')
    for slot,name in ((8,'cube'),(9,'ao'),(15,'shadow')):
        if int(v[name])<0 or bool(views & (1<<slot))!=bool(int(v[name])):
            raise ValueError('inconsistent lighting view')
    if (not 0<packed<=128*65536 or tiles!=(packed+65535)//65536 or
            stats['calls']<stats['skipped']+stats['frames']):
        raise ValueError('invalid lighting transfer or invocation count')
    stats.update(views=views,shared=shared,buffers=buffers,constants=cb,packed=packed,tiles=tiles)


def review(text: str, *, layer: bool=False, ao: bool=False, lighting: bool=False, fxaa: bool=False, sky: bool=False, decal: bool=False) -> dict:
    expected = set()
    if layer:expected.add('LAYER12')
    if ao:expected.add('AO12')
    if lighting:expected.add('LIGHTING12')
    if fxaa:expected.add('FXAA12')
    if sky:expected.add('SKY12')
    if decal:expected.add('DECAL12')
    channels = {}
    proofs, paths, problems, missing = {}, {}, [], []
    for tag in sorted(expected):
        records = by_scope(text, tag, lambda rows: _review(rows, tag))
        channels[tag] = records
        receipt = checked(records)
        problems.extend(receipt['problems'])
        proofs.update(receipt['proofs'])
        paths.update(receipt['paths'])
        missing.extend(dict(map=r['map'], index=r['index'], channel=tag)
                       for r in records if r['state']=='unobserved')
    return dict(verified=bool(expected) and all(r['verified'] for records in channels.values() for r in records),
                problems=problems, proofs=proofs, paths=paths, scopes=channels, unobserved=missing)


def _review(rows, tag):
    proofs,logs,installed,problems = {},{},{},[]
    group_last={}
    def fail(reason):
        if len(problems)<24 and reason not in problems:problems.append(reason)
    for line_no,line in rows:
        match = _ROWS.search(line)
        if not match or match[1] != tag:
            continue
        prefix,raw=match.groups()
        fields=_FIELDS.findall(raw)
        v=dict(fields)
        try:
            if len(v)!=len(fields):
                raise ValueError('duplicate receipt fields')
            if raw.startswith('installed='):
                flags=('installed','verified','offlineOnly')+_SITES[prefix]
                if prefix in installed or any(v[k]!='1' for k in flags):
                    raise ValueError('missing, duplicate, or incomplete installation')
                installed[prefix]=True
                continue
            if prefix not in installed:
                raise ValueError('record before installation')
            if (prefix=='LIGHTING12' and raw.startswith(('path ','transport ','delta ','mismatch ','terms ','camera '))) or (
                    prefix=='AO12' and raw.startswith(('trace ','delta '))):
                # Diagnostics describe a failed proof, not a new candidate.
                # They never approve a path, even if a private repeat matched.
                fail(f'{prefix} private diagnostics after mismatch')
                continue
            proof=raw.startswith('proof ')
            role=_ROLE[prefix][0] if len(_ROLE[prefix])==1 else raw.split()[int(proof)]
            if role not in _ROLE[prefix]:
                raise ValueError('unknown path')
            verified=proofs.setdefault(role,[])
            if proof:
                item=_proof(prefix,role,v)
                if item['number']!=len(verified)+1 or verified and item['generation']<verified[-1]['generation']:
                    raise ValueError('unordered independent proof')
                verified.append(item)
                continue
            stats={k:int(v[k]) for k in ('generation','frames','native','proof','approved','fallback','calls','skipped','reused')}
            if min(stats.values())<0 or not stats['frames'] or stats['frames']!=stats['native']+stats['proof']+stats['fallback']:
                raise ValueError('unbalanced frame accounting')
            if int(v['hr'],16) or stats['fallback'] or stats['proof']!=len(verified) or stats['approved']!=len(verified):
                raise ValueError('unproved or failed draw')
            if not verified or verified[-1]['generation']!=stats['generation'] or not any(
                    p['extent']==v['extent'] and p['generation']==stats['generation'] for p in verified):
                raise ValueError('no matching approval in this scene')
            if stats['reused']>stats['native'] or v['status'] not in (('identical','active') if prefix=='FXAA12' else ('proof','active')):
                raise ValueError('invalid publication')
            last=logs.get(role,{})
            if any(stats[k]<last.get(k,0) for k in stats) or stats['frames']<=last.get('frames',0):
                raise ValueError('non-monotonic counters')
            if v['status']=='active' and stats['native']<=last.get('native',0):
                raise ValueError('no new native work')
            if prefix=='DECAL12':
                if (stats['calls']!=stats['skipped']+stats['frames'] or int(v['direct'],16)&~7
                        or len(v['inputs'].split('/'))!=3 or v['inputs'].split('/')[0]!='41'
                        or not any(all(q[k]==v[k] for k in ('extent','program','active','inputs'))
                                   and q['generation']==stats['generation'] for q in verified)):
                    raise ValueError('decal destination or program changed without another proof')
            elif prefix=='SKY12':
                mask=int(v['inputs'],16)
                if (stats['calls']!=stats['skipped']+stats['frames'] or
                        int(v['fmt']) not in (10,24,26,28) or not 0<=mask<=7 or int(v['direct'],16)&~mask
                        or int(v['partial']) not in (0,1) or int(v['bytes'])<0):
                    raise ValueError('invalid sky submission')
            elif prefix=='LIGHTING12':
                _lighting(role,v,stats)
                if 'quality' in verified[-1]:
                    for verdict in ('exact','bounded'):
                        stats[verdict]=int(v[verdict])
                        if stats[verdict]!=sum(p['quality']['verdict']==verdict for p in verified):
                            raise ValueError('incorrect lighting quality counts')
                seen=sum(logs[r]['frames'] for r in _ROLE[prefix] if r!=role and r in logs)
                if stats['calls']<stats['skipped']+stats['frames']+seen:
                    raise ValueError('lighting branches counted twice')
            elif prefix=='FXAA12':
                if (int(v['indices'])!=6 or int(v['samples'])!=1 or v['fmt']!='10/10' or
                        stats['calls']!=stats['skipped']+stats['frames'] or
                        not last.get('direct_source',0)<=int(v['direct'])<=stats['native']):
                    raise ValueError('invalid FXAA submission')
                stats['direct_source']=int(v['direct'])
            elif prefix=='LAYER12':
                a,b=map(int,v['direct'].split('/'))
                if stats['calls']!=stats['frames']+stats['skipped'] or min(a,b)<0 or max(a,b)>stats['native'] or role=='history' and b:
                    raise ValueError('inconsistent layer sources')
                stats['direct_source'],stats['direct_prior']=a,b
            else:
                total,nclear,nfilter=int(v['totalDispatches']),int(v['clear']),int(v['filter'])
                if (stats['calls']!=stats['skipped']+nclear+nfilter or int(v[role])!=stats['frames'] or
                        total<last.get('total_dispatches',0) or
                        (total!=stats['native'] if role=='clear' else total<3*stats['native'])):
                    raise ValueError('invalid AO accounting')
                stats['total_dispatches']=total
            if v['status']=='active':
                group_last[role]=(stats['generation'],stats['approved'])
            stats['extent']=v['extent']
            logs[role]=stats
        except (KeyError,IndexError,ValueError) as e:
            fail(f'{prefix} line {line_no} {e}')
    if not installed.get(tag) or not logs or tag=='LAYER12' and len(logs)!=2:
        fail(f'{tag} incomplete pass coverage')
    for role, evidence in proofs.items():
        # A new approval can change the target, program or resource layout.
        # The positive native counter from an earlier approval cannot cover it.
        if (not logs.get(role,{}).get('native') or not evidence or
                group_last.get(role)!=(evidence[-1]['generation'],len(evidence))):
            fail(f'{tag} {role} missing native publication after approval')
    return dict(verified=not problems,problems=problems,proofs=proofs,paths=logs)


def ui_survey(text: str) -> dict:
    """A diagnostic census of the two UI commands, with no native ownership."""
    issues=[]
    snapshots={}
    installed=False
    for line_no,line in enumerate(text.splitlines(),1):
        if 'UI12 installed=' in line:
            if installed or 'UI12 installed=1 verified=1 mode=survey' not in line:
                issues.append('ambiguous UI survey installation')
            installed=True
        if 'UI12 fullscreen submitted=' in line or 'UI12 proof ' in line:
            issues.append('UI comparison or draw in a survey')
        if 'UI12 survey summary ' not in line:
            continue
        try:
            v={k:int(num) for k,num in _FIELDS.findall(line.split('UI12 survey summary ',1)[1])}
            thread=str(v.pop('thread'))
            calls=v['calls']
            if not installed or min(v.values())<0 or calls<1 or not 1<=v['groups']<=256:
                raise ValueError('invalid UI survey totals')
            for family in (('Draw','DrawIndexed'), ('mask','solid','texture','glyph','other'),
                           ('zero','single','multi','unknownTarget','deferred')):
                if sum(v[k] for k in family)!=calls:
                    raise ValueError('unbalanced UI draws')
            if (v['eight']>v['multi'] or v['composite']>calls or v['overflow'] or v['indirect']>calls
                    or max(v['longest8'],v['runs8'])>v['eight']):
                raise ValueError('incomplete UI target inventory')
            old=snapshots.get(thread,{})
            if any(v[k]<value for k,value in old.items()):
                raise ValueError('decreasing UI counter')
            snapshots[thread]=v
        except (KeyError,ValueError) as e:
            if len(issues)<16:issues.append(f'UI12 line {line_no} {e}')
    total=sum(row['calls'] for row in snapshots.values())
    if not installed or not total:issues.append('missing UI draw inventory')
    return dict(mode='survey',verified=not issues,problems=issues,submitted=0,observed=total,threads=snapshots)


def foliage(text: str) -> dict:
    """Billboard dispatches and leaf scatter have different output bounds."""
    return checked(by_scope(text, 'LEAF12', _foliage))


def _foliage(rows):
    installed=False
    roles=('billboard','leaf')
    proofs={key:[] for key in roles}
    paths={}
    issues=[]
    for line_no,line in rows:
        if 'LEAF12 ' not in line:
            continue
        raw=line.split('LEAF12 ',1)[1]
        fields=_FIELDS.findall(raw)
        v=dict(fields)
        try:
            if len(v)!=len(fields):
                raise ValueError('duplicate receipt fields')
            if raw.startswith('installed='):
                if installed or any(v[k]!='1' for k in ('installed','verified','billboard','leaf','offlineOnly')):
                    raise ValueError('incomplete installation')
                installed=True
                continue
            proof=raw.startswith('proof ')
            name=raw.split()[int(proof)]
            if not installed or name not in roles:
                raise ValueError('unexpected path')
            seen=proofs[name]
            generation=int(v['generation'])
            if generation<=0 or int(v['hr'],16):
                raise ValueError('generation or device error')
            if proof:
                elements,vertices,compared,changed=(int(v[k]) for k in ('elements','vertices','compared','changed'))
                if (int(v['n'])!=len(seen)+1 or seen and generation<seen[-1]['generation']
                        or not 0<elements<=65535*32 or int(v['groups'])!=(elements+31)//32
                        or name=='billboard' and vertices!=4*elements
                        or compared!=vertices*80 or not 0<changed<=compared<=8*1024*1024
                        or v['approved']!='1' or int(v['different']) or v['status']!='proof'):
                    raise ValueError('missing or incomplete vertex proof')
                seen.append(dict(generation=generation,elements=elements,vertices=vertices,bytes=compared,changed=changed))
                continue
            row={k:int(v[k]) for k in ('generation','frames','proof','approved','native','fallback','elements','vertices',
                                      'calls','skipped','reused')}
            old=paths.get(name,{})
            if (not seen or seen[-1]['generation']!=generation or row['approved']!=len(seen) or row['proof']!=len(seen)
                    or row['frames']<=old.get('frames',0) or any(row[k]<old.get(k,0) for k in row)
                    or row['fallback'] or row['frames']!=row['native']+row['proof']
                    or row['calls']!=row['skipped']+row['frames'] or row['reused']>row['native']
                    or not 0<int(v['bytes'])<=8*1024*1024 or int(v['bytes'])%80 or not 1<=int(v['tiles'])<=128
                    or name=='billboard' and row['vertices']!=row['elements']*4
                    or v['status'] not in ('proof','active')):
                raise ValueError('inconsistent leaf counters')
            if v['status']=='active' and any(row[k]<=old.get(k,0) for k in ('native','vertices','elements')):
                raise ValueError('no new native output')
            paths[name]=dict(row,active=v['status']=='active')
        except (KeyError,ValueError,IndexError) as exc:
            if len(issues)<12:issues.append(f'LEAF12 line {line_no} {exc}')
    if not installed or not paths:issues.append('LEAF12 no foliage observed')
    for name,seen in proofs.items():
        if seen and (name not in paths or not paths[name]['active'] or not paths[name]['native'] or
                     paths[name]['approved']!=len(seen)):
            issues.append(f'LEAF12 {name} no confirmed publication')
    return dict(verified=not issues,problems=issues,proofs=proofs,paths=paths,unobserved=[k for k in roles if k not in paths])
