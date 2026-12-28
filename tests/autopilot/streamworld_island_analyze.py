"""Read-only audit for the opt-in native island experiment.

This checks only the independently observed rays. It never replaces
the mission, engagement, HP, motion, landing or origin checks.
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import re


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


def analyze(text: str,*,require_crossing=False,require_actor=False) -> dict:
    issues=[]
    origins=set()
    stamps=set()
    emitters={}
    hits=through=actors=0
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
            if f.get('offline')!=1 or f.get('read_only')!=1 or not isinstance(f.get('epoch'),int):
                issues.append('missing explicit offline observation evidence')
            else:
                origins.add(f['epoch'])
        elif tag=='done':
            if begin is None or summary is not None:
                issues.append('unexpected end')
            summary=f
        elif tag=='ray':
            if not begin or summary is not None or not _real_hit(f,origins):
                issues.append('invalid reference, lifetime or nearest hit')
                continue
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
    if require_crossing and not through:
        issues.append('no observed hit across an origin')
    if require_actor and not actors:
        issues.append('no observed hit on a retained actor')
    return dict(problems=issues,verified=not issues,accepted=hits,actor_hits=actors,
                crossed_hits=through,begin=begin,totals=summary)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('path',type=Path)
    parser.add_argument('--require-crossing',action='store_true')
    parser.add_argument('--require-actor',action='store_true')
    args=parser.parse_args()
    path=args.path/'vehiclecrew.log' if args.path.is_dir() else args.path
    result=analyze(path.read_text(encoding='utf-8',errors='replace'),
                   require_crossing=args.require_crossing,require_actor=args.require_actor)
    print(json.dumps(result,indent=2,ensure_ascii=False))
    raise SystemExit(int(not result['verified']))
