"""Report DXR publication coverage from an offline --trace-residency log.

Do not credit a submitted page as completed. Do not combine partial snapshots
of different scenes or infer recovery from a change in geometry.
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path


def audit(text: str) -> list[dict]:
    maps = []
    submissions = {}
    for line in text.splitlines():
        if match := re.search(r'GPUFX world map ([^:]+):', line):
            maps.append((match[1], {}))
        if 'DXRTRACE ' not in line:
            continue
        row = {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', line)}
        key = row['fence']
        if 'DXRTRACE done ' in line:
            if key not in submissions or 'latency_ms' in submissions[key]:
                raise ValueError(f'unpaired or duplicate completion {key}')
            submissions[key]['latency_ms'] = row['latency_ms']
            continue
        if 'DXRTRACE submit ' not in line or key in submissions or not maps:
            raise ValueError(f'invalid submission {key}')
        if row['primary'] > row['pages'] or row['sent'] + row['invalid'] > row['plan']:
            raise ValueError(f'overcount at {key}')
        row['missing'] = row['pages'] - row['primary'] + row['plan'] - row['sent'] - row['invalid']
        submissions[key] = row
        maps[-1][1].setdefault(row['scene'], []).append(row)
    if not submissions:
        raise ValueError('no DXR submissions')
    output = []
    for name, scenes in maps:
        rows = [r for group in scenes.values() for r in group]
        if not rows:
            raise ValueError(f'no submissions for {name}')
        recovered = []
        incomplete = []
        for revision, group in scenes.items():
            first = group[0]['time_ms']
            complete = [r['time_ms'] + r['latency_ms'] for r in group
                        if 'latency_ms' in r and r['missing'] == 0]
            if complete:
                recovered.append(min(complete) - first)
            else:
                incomplete.append(dict(revision=revision, duration_ms=group[-1]['time_ms'] - first,
                                       min_missing=min(r['missing'] for r in group),
                                       provisional=group[0]['provisional']))
        output.append(dict(map=name, submitted=len(rows), completed=sum('latency_ms' in r for r in rows),
                           missing_frames=sum(r['missing'] > 0 for r in rows),
                           invalidated_frames=sum(r['invalid'] > 0 for r in rows),
                           pending=sum('latency_ms' not in r for r in rows),
                           publications=len(scenes), covered=len(recovered),
                           max_recovery_ms=max(recovered, default=None),
                           gap_peak=max(r['missing'] for r in rows),
                           incomplete=incomplete))
    return output


if __name__ == '__main__':
    print(json.dumps(audit(Path(sys.argv[1]).read_text(encoding='utf-8', errors='replace')), indent=2))
