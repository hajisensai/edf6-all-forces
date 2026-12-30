"""Report actual observed field inputs, independently of proof and publication."""
from __future__ import annotations

import re


def field_colour_availability(text: str) -> dict:
    """Availability alone never authorizes a native terrain submission."""
    epochs = {}
    categories = ('warmup','deferred','blocked','singleton','oversized','invalid','matched')
    keys = ('epoch','views','draws','lastDraw','lastMatch',*categories,'opened','proved','submitted')
    for line in text.splitlines():
        if 'FIELDCOLOR12 availability ' not in line:
            continue
        row = line.split('FIELDCOLOR12 availability ', 1)[1]
        pairs = re.findall(r'\b(\w+)=([^\s]+)', row)
        values = dict(pairs)
        try:
            sample = {key:int(values[key]) for key in keys}
            epoch = sample['epoch']
            previous = epochs.get(epoch)
            if (len(values) != len(pairs) or min(sample.values()) < 0 or not sample['views'] or
                    sample['draws'] != sum(sample[k] for k in categories) or
                    not 0 <= sample['lastMatch'] <= sample['lastDraw'] <= sample['views'] or
                    bool(sample['lastDraw']) != bool(sample['draws']) or
                    bool(sample['lastMatch']) != bool(sample['matched']) or
                    not sample['proved']+sample['submitted'] <= sample['opened'] <= sample['matched'] or
                    (sample['submitted'] and not sample['proved']) or
                    (previous and any(sample[k] < previous[k] for k in keys)) or
                    (epochs and epoch < max(epochs))):
                raise ValueError('inconsistent input counters')
            epochs[epoch] = sample
        except (ValueError, KeyError):
            return dict(status='invalid', observed=False, epochs=list(epochs.values()))
    if not epochs:
        return dict(status='unobserved', observed=False, epochs=[])
    latest = epochs[max(epochs)]
    if latest['submitted']:
        status = 'publication-reported'
    elif latest['proved']:
        status = 'proof-only'
    elif latest['opened']:
        status = 'no-approved-group'
    elif latest['matched']:
        status = 'matched-without-acquisition'
    elif latest['views'] < 120:
        status = 'short-observation'
    elif not latest['draws']:
        status = 'no-field-colour-draws'
    elif latest['draws'] == latest['warmup']:
        status = 'warmup-only'
    elif latest['views']-latest['lastDraw'] >= 120:
        status = 'no-recent-field-colour-draws'
    elif latest['singleton'] == latest['draws']-latest['warmup']:
        status = 'single-mesh-leaves-only'
    else:
        status = 'no-matched-group'
    return dict(status=status, observed=True, epochs=list(epochs.values()))


def verify_leaf_stream(text: str) -> dict:
    """Reconcile every delivered leaf with its own per-draw live coverage."""
    problems, proofs, commits, retired = [], [], [], []
    active, members = {}, []
    deliveries = []
    reported = False
    observed = ready = False
    total = {}
    size = None
    previous_view = attempts = leaves = draws = indices = recovered = 0
    tested = 0

    def check(value, reason):
        if not value:
            raise ValueError(reason)

    names = ('view','observed','held','unclaimed','attempts','approved','groups','leaves','draws',
             'indices','packed','merged','peak','reusedLists','replayed','misses','busy','retired',
             'residentProofs','stopped')
    for line in text.splitlines():
        surface = re.search(r'\bFIELD12 pass=1 .*?\brtv=7/26 dsv=40/\d+/\d+ (\d+)x(\d+) samples=1\b',line)
        if surface:
            size=tuple(map(int,surface.groups()))
        if 'FIELDCOLOR12 ' not in line:
            continue
        body=line.split('FIELDCOLOR12 ',1)[1]
        kind=body.partition(' ')[0].partition('=')[0]
        if kind not in ('leafStream','resources','batchMember','batchProof','delivery','leafUses',
                        'leafTotals','leafRetired','leafReplay','streamFailure','batchSubmit'):
            continue
        entries=re.findall(r'\b(\w+)=([^\s]+)',body)
        v=dict(entries)
        try:
            check(len(v)==len(entries), 'duplicate field parameter')
            if kind=='leafStream':
                check(not observed and all(v[k]=='1' for k in ('leafStream','perLeafProof','privateDepth')),
                      'invalid terrain stream registration')
                observed=True
                continue
            if kind=='resources':
                check(not ready and all(v[k]=='1' for k in ('resources','batches','requested')),
                      'incomplete field targets')
                ready=True
                continue
            check(ready and observed, 'terrain event before hooks')
            if kind=='batchMember':
                num, n=int(v['i']),int(v['indices'])
                sample=[int(v[k]) for k in ('live','private11','private12')]
                check(num==len(members) and 0<=num<8 and n>0 and n%3==0 and
                      v['ps'] in ('B0CB5EE3','ADDCED94') and min(sample)>=0 and len(set(sample))==1,
                      'different or missing per-mesh coverage')
                members.append(dict(index=num,shader=v['ps'],indices=n,samples=sample))
            elif kind=='batchProof':
                attempts+=1
                key,view=int(v['ticket']),int(v['view'])
                check(int(v['attempt'])==attempts and view>previous_view and v['approved'] in ('0','1') and
                      bool(key)==(v['approved']=='1') and v['masks']=='00/00/00' and v['different']=='0/0/0' and
                      int(v['inputDiff'],16)==0, 'terrain comparison mismatch or repeated full trial')
                previous_view=view
                partial={'section','length','visible','screened'}
                if partial.intersection(v):
                    check(partial<=v.keys(),'incomplete member selection')
                    section,length,visible=int(v['section']),int(v['length']),int(v['visible'],16)
                    row,declared=map(int,v['draws'].split('/'))
                    check(1<=length<=8 and 0<=row<=declared and v['screened'] in ('0','1') and
                          ((not section and declared==length) or
                           (length>1 and declared==1 and 1<=section-(length-1)*8<=length)),
                          'wrong ordinal or owner shape')
                    if v['screened']=='1':
                        live,copy,gpu=map(int,v['samples'].split('/'))
                        check(not key and not members and row==declared and not int(v['bytes']) and
                              not int(v['coverage']) and live==gpu and live>=0 and not copy and
                              bool(live)==bool(visible) and 0<=visible<(1<<declared)-1,
                              'hidden branch attempted to qualify a publication')
                    elif key:
                        check(visible==(1<<declared)-1,'proof masks a hidden member')
                if key:
                    w,h=map(int,v['extent'].split('x'))
                    count,expected=map(int,v['draws'].split('/'))
                    samples=sum(m['samples'][0] for m in members)
                    summed=sum(m['indices'] for m in members)
                    mask=(1 if any(m['shader']=='B0CB5EE3' for m in members) else 0) | (
                          2 if any(m['shader']=='ADDCED94' for m in members) else 0)
                    check(key==attempts and 0<w<=16384 and 0<h<=16384 and (size is None or size==(w,h)) and
                          0<int(v['coverage'])<=w*h*4 and int(v['bytes'])==w*h*40 and
                          len(members)==count==expected and 1<=count<=8 and
                          all(m['samples'][0]>0 for m in members) and summed==int(v['indices']) and
                          v['samples']=='/'.join([str(samples)]*3) and mask==int(v['shaderMask']) and
                          (v['ready'],v['input'],v['output'],v['result'],v['hr'])==('7F','03','00','complete','00000000'),
                          'incomplete terrain proof or invisible mesh')
                    entry=dict(ticket=key,view=view,last=view,width=w,height=h,draws=count,indices=summed,
                               samples=samples,compared=w*h*40,members=members,uses=0,
                               section=int(v.get('section',0)),length=int(v.get('length',count)))
                    tested+=count
                    proofs.append(entry)
                    active[key]=entry
                members=[]
            elif kind=='delivery':
                first,second,num,n,count=(int(v[k]) for k in ('first','second','leaves','draws','indices'))
                stamp=int(v['view'])
                check(0<num<=n<=1024 and first in active and
                      ((num==1 and not second) or (num>1 and second!=first and second in active)) and
                      (v['depthCopies'],v['input'],v['output'],v['readback'])==('2','03','7F','0'),
                      'missing transfer or stale leaf submission')
                ids=[first,second] if second else [first]
                rows=[active[key] for key in ids]
                remaining=n-sum(r['draws'] for r in rows)
                more=count-sum(r['indices'] for r in rows)
                check(all(r['view']<stamp for r in rows) and
                      len({(r['width'],r['height']) for r in rows})==1 and
                      remaining>=num-len(rows) and more>=remaining*3 and not more%3 and
                      (num>2 or remaining==more==0), 'field aggregate exceeds proved extent')
                deliveries.append(dict(view=stamp,leaves=num,draws=n,indices=count,pending=ids))
            elif kind=='leafUses':
                key,n,first,last=(int(v[k]) for k in ('ticket','uses','first','last'))
                check(key in active, 'unverified or retired field owner')
                row=active[key]
                check(row['last']<first<=last and 0<n<=last-first+1 and (n>1 or first==last) and
                      int(v['draws'])==row['draws']*n and int(v['indices'])==row['indices']*n,
                      'unmatched field proof or repeated view')
                leaves+=n
                draws+=n*row['draws']
                indices+=n*row['indices']
                row['last']=last
                row['uses']+=n
                for delivery in deliveries:
                    pending=delivery['pending']
                    if key in pending and first<=delivery['view']<=last:
                        pending.remove(key)
            elif kind=='leafRetired':
                key=int(v['ticket'])
                check(key in active,'unknown field owner expired')
                retired.append(key)
                del active[key]
            elif kind=='leafReplay':
                check(v['submitted']=='0' and 0<int(v['held'])==int(v['replayed'])<=1024,
                      'incomplete or repeated field replay')
                recovered+=int(v['replayed'])
            elif kind=='leafTotals':
                sample={k:int(v[k]) for k in names}
                groups=sample['groups']
                check(not members and all(sample[k]>=total.get(k,0) for k in names) and not sample['stopped'] and
                      sample['view']>=previous_view and sample['attempts']==attempts and
                      sample['approved']==sample['residentProofs']==len(proofs) and sample['retired']==len(retired) and
                      (sample['draws'],sample['leaves'],sample['indices'])==(draws,leaves,indices) and
                      sample['held']==draws+recovered and recovered==sample['replayed'] and
                      sample['observed']==sample['held']+sample['unclaimed'] and tested<=sample['unclaimed'] and
                      sample['reusedLists']<=groups<=leaves and sample['merged']<=min(groups,leaves-groups) and
                      (not groups or sample['packed']>0 and 1<=sample['peak']<=leaves and bool(deliveries)) and
                      all(d['view']<=sample['view'] and not d['pending'] for d in deliveries) and
                      all(r['last']<=sample['view'] for r in proofs) and
                      bool(sample['merged'])==any(d['leaves']>1 for d in deliveries),
                      'unreconciled terrain submission totals')
                total=sample
                if groups:
                    commits.append(sample)
                    reported=True
            else:
                raise ValueError('failed or mixed terrain publication modes')
        except (ValueError,KeyError,TypeError) as exc:
            problems.append(f'{kind}: {exc}')
            break
    if not reported or not proofs or members:
        problems.append('missing complete proof and real terrain colour submission')
    return dict(verified=not problems,problems=problems,proofs=proofs,observations=len(commits),last=total,
                availability=field_colour_availability(text),deliveries=deliveries,retired=retired,
                adjacent=bool(total.get('merged')) and not problems)
