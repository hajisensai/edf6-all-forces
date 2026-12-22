"""Pool matched runs of one campaign configuration, retaining the original targets."""
import argparse
from collections import Counter
import csv
from pathlib import Path

import campaign_matrix as matrix
import campaign_report


def combine(first, second):
    output = []
    for a,b in zip(first,second,strict=True):
        if any(a[k]!=b[k] for k in ('mission','mode','difficulty','skill','roles','target','intent')):
            raise ValueError('Unmatched campaign cases')
        if a['seed']==b['seed']:
            raise ValueError('Repeated seed')
        row = a.copy()
        n1,n2 = int(a['runs']),int(b['runs'])
        n = n1+n2
        if not n:
            output.append(row)
            continue
        counts = {}
        for name in ('friend','enemy','draw','over_window','unresolved'):
            col = 'rework_'+name
            counts[name] = sum(round(int(r['runs'])*float(r[col] or 0)) for r in (a,b))
            row[col] = round(counts[name]/n,4)
        for name in ('duration','first_contact','lost.friend.total','survivors.friend','player_damage_share'):
            col = 'rework_'+name
            row[col] = round((n1*float(a[col])+n2*float(b[col]))/n,4) if a.get(col) and b.get(col) else ''
        row['rework_peak'] = b.get('rework_peak','')
        row['runs'] = n
        row['seed'] = a['seed']+' + '+b['seed']
        row['rework_ci'] = tuple(round(v,3) for v in matrix.interval(counts['friend'],n))
        lo,hi = map(float,a['target'].strip('()').split(','))
        row['status'] = matrix.judge(counts,n,(lo,hi))
        row['sample_in_band'] = lo<=counts['friend']/n<=hi if a['mode']!='npc' else ''
        output.append(row)
    return output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('first','second','out'):
        parser.add_argument(arg,type=Path)
    args = parser.parse_args()
    with args.first.open(encoding='utf-8-sig') as a,args.second.open(encoding='utf-8-sig') as b:
        rows=combine(csv.DictReader(a),csv.DictReader(b))
    with args.out.open('w',encoding='utf-8-sig',newline='') as f:
        writer=csv.DictWriter(f,fieldnames=list(dict.fromkeys(k for r in rows for k in r)))
        writer.writeheader()
        writer.writerows(rows)
    campaign_report.render(args.out)
    print(Counter(r['status'] for r in rows))
    print('sample in band',sum(r.get('sample_in_band') is True for r in rows))
