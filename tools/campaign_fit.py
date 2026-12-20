"""Search mission levels on training seeds. Run campaign_matrix separately on held-out seeds."""
import csv
import json
import subprocess
import argparse
import campaign_levels as levels
from concurrent.futures import ThreadPoolExecutor

import campaign_matrix as matrix


def fit(row, index):
    key, mode, diff, skill = (row[k] for k in ('mission','mode','difficulty','skill'))
    lo, hi = matrix.band(index['missions'][key], mode, diff, skill)
    base = float(row['rework_friend'])
    if lo <= base <= hi:
        return dict(factor=1., estimate=base, trials=[])
    scene = matrix.preset(index,key,mode,diff,skill,row['roles'].split(','),calibrate=True)
    exe = matrix.cr.sim.REPO/'sim/target/release/examples/calibrate.exe'
    return json.loads(subprocess.check_output([exe,str(lo),str(hi),str(base)],input=json.dumps(scene).encode()))


def refine(row,index):
    key, mode, diff, skill = (row[k] for k in ('mission','mode','difficulty','skill'))
    lo,hi = matrix.band(index['missions'][key],mode,diff,skill)
    rate = float(row['validation'])
    old = float(row['factor'])
    delta = max(lo-rate,rate-hi,0)
    if delta <= .04:
        return old
    # Check an intermediate step for overshoot. Where level scaling alone failed
    # to save players, also try deploying a second line of free squads.
    scene = matrix.preset(index,key,mode,diff,skill,list(matrix.ROLES),calibrate=True)
    exe = matrix.cr.sim.REPO/'sim/target/release/examples/calibrate.exe'
    best = (delta,old)
    if rate < lo and old <= 1 and (rate < .2 or old < .4):
        levels.reinforce(scene,2)
        obj = json.loads(subprocess.check_output([exe,str(lo),str(hi),'0'],input=json.dumps(scene).encode()))
        for f,w,n,pending in obj['trials']:
            dist = max(lo-w/n,w/n-hi,0)
            if n>=6 and not pending and dist < best[0]:
                best = (dist,[f,2])
    if best[0] >= delta:
        # Use the original bracket and independent observed rate for a smaller correction.
        f = round(max(.25,min(3.,old*(1+min(.22,delta*.4)*(1 if rate>hi else -1)))),2)
        if float(row['baseline']) in (0.,1.) and old==1 and rate==float(row['baseline']):
            f = .25 if rate==0 else 3.
        return f
    return best[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs',type=int,default=8)
    parser.add_argument('--refine',action='store_true')
    args = parser.parse_args()
    index = matrix.read(matrix.OUT/'index.json')
    if args.refine:
        with (matrix.OUT/'holdout_levels.csv').open(encoding='utf-8-sig') as stream:
            data=list(csv.DictReader(stream))
        with ThreadPoolExecutor(args.jobs) as pool:
            factors=list(pool.map(lambda r:refine(r,index),data))
        result={}
        for row, factor in zip(data,factors):
            if factor!=1:
                result.setdefault(row['mission'],{})[row['mode']+'/'+row['difficulty']]=factor
        matrix.cr.write_json(matrix.OUT/'candidate.json',result)
        return
    with (matrix.OUT/'extended.csv').open(encoding='utf-8-sig') as stream:
        rows = [r for r in csv.DictReader(stream) if r['mode']!='npc']
    output = matrix.OUT/'fit'
    output.mkdir(exist_ok=True)

    def work(row):
        name = row['mission'].replace('/','_')+'_'+row['mode']
        obj = fit(row,index)
        obj.update({k:row[k] for k in ('mission','mode','difficulty','skill','target','rework_friend')})
        matrix.cr.write_json(output/(name+'.json'),obj)
        return obj
    with ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(work,rows))
    print('cases',len(results),'changed',sum(x['factor']!=1 for x in results))


if __name__=='__main__':
    main()
