"""Temporary offline camera/listener tour. Use only the requested stock rows.

python tests/autopilot/atmosphere_run.py build/air-tour --rows 14,51,120
The game lease, muted background mode, temporary files and restoration
are those of drive.py. Evidence comes only from this launch.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import time

import _paths_autopilot  # noqa: F401
import drive
import gamedir
import gamelease
import perfrun


def digest(path: Path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None


def summary(rows: list[str]) -> dict:
    def values(key):
        return [float(m[1]) for row in rows if 'WIND listener=' in row and
                (m := re.search(r'\b' + key + r'=(-?[\d.]+)', row))]
    rays = [(int(m[1]), int(m[2]), int(m[3]), int(m[4])) for row in rows
            if (m := re.search(r'GPUFX DXR mode=\d+ view=\d+ frames=(\d+) queued=(\d+) composed=(\d+) ageSum=\d+ extra=(\d+)', row))]
    geometry = [tuple(map(int, m.groups())) for row in rows
                if (m := re.search(r'GPUFX DXR buildings: (\d+) candidates, (\d+) parts checked, (\d+) MDB matches, (\d+) triangles', row))]
    return {
        'geometry': [{'candidates': c, 'parts': p, 'matches': m, 'triangles': n} for c,p,m,n in geometry],
        'models': [row for row in rows if 'GPUFX DXR map surfaces:' in row],
        'maps': [m[1] for row in rows if (m := re.search(r'GPUFX world map (\w+):', row))],
        'listener_updates': len(values('rel')), 'field_samples': sum(values('gpu')),
        'range': {key: (min(arr), max(arr)) for key in ('rel', 'velocity', 'q', 'side', 'front', 'roof', 'wake', 'rain', 'blast', 'fire', 'excess')
                  if (arr := values(key))},
        'dxr_observed': sum(c for _, _, c, _ in rays),
        'offscreen_triangles': max([n for _, _, _, n in rays], default=0),
        'foliage': [row for row in rows if 'FOLIAGE ' in row],
        'problems': [row for row in rows if any(x in row for x in ('CRASH unhandled', 'WIND source voice unavailable',
                     'WIND stream submission refused', 'GPUFX GPU particles off:', 'DXR device lost'))],
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('out', type=Path)
    ap.add_argument('--rows', default='14,51,120')
    ap.add_argument('--crew', type=Path, default=Path(perfrun.DEFAULT_DLL))
    ap.add_argument('--require-geometry', action='store_true',
                    help='require active ray composition and a resolved MDB building for each selected urban map')
    ap.add_argument('--stay', type=int, default=22)
    ap.add_argument('--ini', action='append', default=[])
    args = ap.parse_args()
    missions = args.rows.split(',')
    if not all(row.isdecimal() and 0 <= int(row) < 147 for row in missions) or not args.crew.is_file():
        ap.error('Expected stock zero-based rows and the built crew DLL')
    out = args.out.resolve()
    game = gamedir.find_or_dev()
    with gamelease.lease(game, 'Atmosphere verification'):
        if drive.game_pids():
            raise RuntimeError('another game is running')
        out.mkdir(parents=True, exist_ok=False)
        with drive.test_mount(game):
            paths = [Path(drive.plugins(game)) / name for name in ('EDF6VehicleCrew.dll', 'EDF6VehicleCrew.ini', 'EDF6Autopilot.dll')]
            before = list(map(digest, paths))
            log = perfrun.plugin_log(game)
            start = perfrun.log_mark(log)
            gate = drive.Gate()
            result = {'sha256': digest(args.crew), 'entries': []}

            def during():
                try:
                    for i, row in enumerate(missions):
                        mark = perfrun.log_mark(log) if i else start
                        if i:
                            drive.command(game, drive.next_command(row, 0), gate)
                        deadline = time.monotonic()+115
                        while gate.state == drive.Gate.OPEN and time.monotonic() < deadline:
                            data = perfrun.run_log(log, mark) or b''
                            if b'GPUFX world map ' in data and b'WIND listener=' in data:
                                break
                            time.sleep(.5)
                        else:
                            raise RuntimeError(f'no new map and listener on row {row}')
                        print(f'row {row}: scene and listener active', flush=True)
                        time.sleep(2)
                        drive.key(game, 'stick_up', 2300, gate)
                        drive.key(game, 'look_right', 450, gate)
                        drive.key(game, 'stick_right', 1700, gate)
                        time.sleep(max(2, args.stay-7))
                        data = (perfrun.run_log(log, mark) or b'').decode('utf-8', errors='replace')
                        evidence = summary(data.splitlines())
                        if args.require_geometry:
                            if not evidence['dxr_observed'] or not evidence['offscreen_triangles']:
                                evidence['problems'].append('no DXR frames or offscreen triangles')
                            if not any(g['matches'] for g in evidence['geometry']):
                                evidence['problems'].append('no exact MDB matches for this map')
                        result['entries'].append({'row': int(row), **evidence})
                        print(row, evidence['maps'], evidence['range'], flush=True)
                except Exception as exc:
                    result['error'] = str(exc)

            try:
                result['rc'] = drive.run(game, missions[0], 0, (130+args.stay)*len(missions), str(out/'autopilot.log'),
                    extra=('running',), place=(f'{args.crew.resolve()}=Plugins/EDF6VehicleCrew.dll',),
                    ini=('Debug=1', 'GpuFxProbe=1', 'WindSound=1', 'PerfProbe=1', *args.ini), during=during,
                    gate=gate, shots=str(out/'shots'), every=5, audible=False, nudge=False)
            finally:
                result['unrestored'] = [p.name for p, old in zip(paths, before) if digest(p)!=old]
                (out/'vehiclecrew.log').write_bytes(perfrun.run_log(log, start) or b'')
                (out/'measurements.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(out/'measurements.json')
    return int(bool(result.get('rc', 1) or result.get('error') or result['unrestored'] or
                    len(result['entries'])!=len(missions) or any(row['problems'] for row in result['entries'])))


if __name__ == '__main__':
    raise SystemExit(main())
