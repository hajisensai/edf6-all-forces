"""Check actual game output ownership. Comparison frames are never counted as native."""
from __future__ import annotations

import re

_FIELDS = re.compile(r'\b(\w+)=([^\s]+)')
_ROWS = re.compile(r'\b(LAYER12|AO12|LIGHTING12|FXAA12|SKY12) (.*)')
_ROLE = {'LAYER12': ('alpha','history'), 'AO12': ('clear','filter'),
         'LIGHTING12': ('base','shadow','alternate'), 'FXAA12': ('fxaa',), 'SKY12': ('sky',)}
_SITES = {'LAYER12': ('alpha','history'), 'AO12': ('constants','commands'),
          'LIGHTING12': ('shadow','plain'), 'FXAA12': (), 'SKY12': ('outer','upload')}


def _size(text):
    x,y = map(int,text.split('x'))
    if not 1<=min(x,y)<=max(x,y)<=16384:
        raise ValueError('invalid extent')
    return x,y


def _proof(prefix,role,v):
    w,h = _size(v['extent'])
    if int(v['hr'],16) or int(v['different']) or v['approved']!='1':
        raise ValueError('not identical or not approved')
    if prefix=='SKY12':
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
                or int(v['compared'])!=w*h*8 or not 0<n<=w*h or v['status']!='identical'):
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
    return dict(generation=int(v['generation']),number=int(v['n']),extent=v['extent'],bytes=int(v['compared']),changed=n)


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


def review(text: str, *, layer: bool=False, ao: bool=False, lighting: bool=False, fxaa: bool=False, sky: bool=False) -> dict:
    expected = set()
    if layer:expected.add('LAYER12')
    if ao:expected.add('AO12')
    if lighting:expected.add('LIGHTING12')
    if fxaa:expected.add('FXAA12')
    if sky:expected.add('SKY12')
    proofs,logs,installed,problems = {},{},{},[]
    group_last={}
    def fail(reason):
        if len(problems)<24:problems.append(reason)
    for line_no,line in enumerate(text.splitlines(),1):
        match = _ROWS.search(line)
        if not match or match[1] not in expected:
            continue
        prefix,raw=match.groups()
        v=dict(_FIELDS.findall(raw))
        try:
            if raw.startswith('installed='):
                flags=('installed','verified','offlineOnly')+_SITES[prefix]
                if prefix in installed or any(v[k]!='1' for k in flags):
                    raise ValueError('missing, duplicate, or incomplete installation')
                installed[prefix]=True
                continue
            if prefix not in installed:
                raise ValueError('record before installation')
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
            if prefix=='SKY12':
                mask=int(v['inputs'],16)
                if (stats['calls']!=stats['skipped']+stats['frames'] or
                        int(v['fmt']) not in (10,24,26,28) or not 0<=mask<=7 or int(v['direct'],16)&~mask
                        or int(v['partial']) not in (0,1) or int(v['bytes'])<0):
                    raise ValueError('invalid sky submission')
            elif prefix=='LIGHTING12':
                _lighting(role,v,stats)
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
                group_last[role]=stats['generation']
            stats['extent']=v['extent']
            logs[role]=stats
        except (KeyError,IndexError,ValueError) as e:
            fail(f'{prefix} line {line_no} {e}')
    for name in expected:
        roles=set(_ROLE[name]).intersection(logs)
        if not installed.get(name) or not roles or name=='LAYER12' and len(roles)!=2:
            fail(f'{name} incomplete pass coverage')
        for role in roles:
            if (not logs[role]['native'] or logs[role]['generation']!=group_last.get(role)
                    or logs[role]['approved']!=len(proofs[role])):
                fail(f'{role} missing native publication after approval')
    return dict(verified=bool(expected) and not problems,problems=problems,proofs=proofs,paths=logs)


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
