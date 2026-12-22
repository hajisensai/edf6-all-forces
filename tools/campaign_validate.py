"""Independently evaluate candidate difficulty rules against each mission's design band."""
import argparse
import csv
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path

import campaign_matrix as m


def evaluate(row,index,exe,digest,runs,seed,candidate=None):
    key,mode,diff,skill = (row[k] for k in ('mission','mode','difficulty','skill'))
    name = key.replace('/','_')+'_'+mode
    fit = m.read(m.OUT/'fit'/(name+'.json'))
    if any(fit[k]!=row[k] for k in ('mission','mode','difficulty','skill','target')):
        raise ValueError(name)
    factor = fit['factor']
    if candidate is not None:
        factor = candidate.get(key,{}).get(mode+'/'+diff,1.)
    scene = m.preset(index,key,mode,diff,skill,row['roles'].split(','),override=factor)
    stats = m.run(scene,seed,runs,exe,digest)
    lo,hi = m.band(index['missions'][key],mode,diff,skill)
    win = stats['friend']/runs
    prev = float(row['rework_friend'])
    gap = lambda x: max(0.,lo-x,x-hi)
    return dict(mission=key,mode=mode,difficulty=diff,skill=skill,intent=row['intent'],
                low=lo,high=hi,baseline=prev,baseline_n=row['runs'],factor=factor,training=fit['estimate'],
                validation=win,validation_n=runs,seed=seed,draw=stats['draw'],unresolved=stats['unresolved'],
                distance=round(gap(win),5),status=m.judge(stats,runs,(lo,hi)))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs',type=int,default=8)
    parser.add_argument('--runs',type=int,default=12)
    parser.add_argument('--seed',type=int,default=31001)
    parser.add_argument('--output',default='holdout_levels')
    parser.add_argument('--candidate',type=Path)
    args=parser.parse_args()
    candidate = m.read(args.candidate) if args.candidate else None
    index=m.read(m.OUT/'index.json')
    exe=m.cr.sim.REPO/'sim/target/release/edf6sim.exe'
    digest=hashlib.sha256(exe.read_bytes()).digest()
    with (m.OUT/'extended.csv').open(encoding='utf-8-sig') as stream:
        rows=[r for r in csv.DictReader(stream) if r['mode']!='npc']
    with ThreadPoolExecutor(args.jobs) as pool:
        results=list(pool.map(lambda r:evaluate(r,index,exe,digest,args.runs,args.seed,candidate),rows))
    with (m.OUT/(args.output+'.csv')).open('w',encoding='utf-8-sig',newline='') as out:
        writer=csv.DictWriter(out,fieldnames=results[0])
        writer.writeheader()
        writer.writerows(results)
    print('validated',len(results),'within band',sum(r['distance']==0 for r in results))


if __name__=='__main__':
    main()
