"""Run matched stock / reworked battles. Private scenarios and results stay under build/."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import hashlib
import json
from pathlib import Path
import subprocess

import sim_export as sim


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runs',type=int,default=3)
    parser.add_argument('--jobs',type=int,default=4)
    parser.add_argument('--seed',type=int,default=1)
    parser.add_argument('--exe',type=Path,default=sim.REPO/'sim/target/release/edf6sim.exe')
    args = parser.parse_args()
    if min(args.runs,args.jobs) < 1:
        parser.error('Positive runs and jobs required.')
    root = sim.OUT/'campaign'
    report = json.loads((root/'report.json').read_text(encoding='utf8'))
    exe = hashlib.sha256(args.exe.read_bytes()).digest()
    results = root/'results'
    results.mkdir(exist_ok=True)

    def run(task):
        key, version = task
        file = root/version/(key.replace('/','_')+'.json')
        data = file.read_bytes()
        cache = hashlib.sha256(exe + f'{args.runs}:{args.seed}:'.encode() + data).hexdigest()
        path = results/(cache+'.json')
        if not path.exists():
            subprocess.run([args.exe,'run',file,'--runs',str(args.runs),'--jobs','1','--seed',str(args.seed),
                            '--json',path],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
        summaries = json.loads(path.read_text(encoding='utf8'))['summaries']
        row = {'mission': key,'version':version,'runs_per_mode':args.runs,'seed':args.seed}
        info = report['missions'][key]
        row.update(info[version]['forces'])
        row['buildings'] = info['buildings']
        row['delayed'] = info[version]['delayed']
        row['missing'] = sum(n for k,n in info[version]['issues'].items() if k.startswith('missing_'))
        for s in summaries:
            for side in ('friend','enemy','draw'):
                row[s['mode']+'_'+side] = round(s['win'][side],4)
            if s['mode']=='with_player':
                row['seconds'] = round(s['metrics']['duration']['mean'],1)
                row['player_damage_share'] = s['metrics'].get('player_damage_share',{}).get('mean')
        return row

    tasks = [(key,v) for key,m in report['missions'].items() if not m.get('protected') for v in ('stock','rework')]
    with ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(run,tasks))
    with (root/'balance.csv').open('w',encoding='utf-8-sig',newline='') as out:
        writer = csv.DictWriter(out,fieldnames=list(dict.fromkeys(k for row in rows for k in row)))
        writer.writeheader()
        writer.writerows(rows)
    print(len(rows),'scenarios',root/'balance.csv')


if __name__ == '__main__':
    main()
