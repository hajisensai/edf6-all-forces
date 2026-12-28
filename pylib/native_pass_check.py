"""Check actual game output ownership. Comparison frames are never counted as native."""
from __future__ import annotations

import re

_FIELDS = re.compile(r'\b(\w+)=([^\s]+)')
_ROWS = re.compile(r'\b(LAYER12|AO12) (.*)')
_ROLE = {'LAYER12': ('alpha','history'), 'AO12': ('clear','filter')}


def _size(text):
    x,y = map(int,text.split('x'))
    if not 1<=min(x,y)<=max(x,y)<=16384:
        raise ValueError('invalid extent')
    return x,y


def _proof(prefix,role,v):
    w,h = _size(v['extent'])
    if int(v['hr'],16) or int(v['different']) or v['approved']!='1':
        raise ValueError('not identical or not approved')
    if prefix=='LAYER12':
        n = int(v['changedPixels'])
        if (int(v['fmt'])!=10 or tuple(map(int,v['groups'].split('x')))!=((w+15)//16,(h+15)//16,1)
                or int(v['compared'])!=w*h*8 or not 0<n<=w*h or v['status']!='identical'):
            raise ValueError('missing changed layer pixels or incomplete comparison')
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


def review(text: str, *, layer: bool=False, ao: bool=False) -> dict:
    expected = set()
    if layer:expected.add('LAYER12')
    if ao:expected.add('AO12')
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
                flags=('installed','verified','offlineOnly')+(('alpha','history') if prefix=='LAYER12' else ('constants','commands'))
                if prefix in installed or any(v[k]!='1' for k in flags):
                    raise ValueError('missing, duplicate, or incomplete installation')
                installed[prefix]=True
                continue
            if prefix not in installed:
                raise ValueError('record before installation')
            proof=raw.startswith('proof ')
            role=raw.split()[int(proof)]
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
            if stats['reused']>stats['native'] or v['status'] not in ('proof','active'):
                raise ValueError('invalid publication')
            last=logs.get(role,{})
            if any(stats[k]<last.get(k,0) for k in stats) or stats['frames']<=last.get('frames',0):
                raise ValueError('non-monotonic counters')
            if v['status']=='active' and stats['native']<=last.get('native',0):
                raise ValueError('no new native work')
            if prefix=='LAYER12':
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
