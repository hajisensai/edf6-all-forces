"""Verify the installed Primer assets and build a temporary battle overlay.

python -B tools/stage_steel_primer.py --mods "D:/.../Mods-AllForces"
python -B tools/stage_steel_primer.py --lookahead-mods "D:/.../Mods-AllForces"
python -B tools/stage_steel_primer.py --lookahead-mods "D:/.../Mods-AllForces" --distance 1.0
python -B tools/stage_steel_primer.py --capture build/steel-ref12
python -B tools/stage_steel_primer.py --motion build/steel-rig15
The CLI prints hashes or matches slow sweeps to dead parts. The game-queue
runner consumes stage(mods) and handles installation and restoration.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import re
from pathlib import Path

import _paths  # noqa: F401
import aircraft_collision
import rootcpk
import sgo
import vcobjects as vc

FILES = {
    f'OBJECT/EDF6VC_{name.upper()}.SGO': f'edf6tr_{name}_mission'
    for name in ('centipede', 'dragonfly', 'hawkmoth', 'emperor', 'butterfly')
}


def _build(data: bytes, expected: bytes, legacy: bytes, jet: vc.Jet) -> bytes:
    """Allow the installer-generated LOD list, but no class, physics or weapon changes."""
    version, src = sgo.read(data)
    target_version, target = sgo.read(expected)
    if version != target_version or sgo.write(version, src) != data:
        raise ValueError('unrecognized Primer SGO encoding')
    if (src.get('xgs_scene_object_class') != 'Vehicle506_Helicopter'
            or not jet.creature or vc._value(src['mission_setup'][1][0]) != jet.mark):
        raise ValueError('unexpected Primer class or mission mark')
    model, wanted_model = src['animation_model'], target['animation_model']
    if (model[0][:2] != list(jet.model) or model[0][:2] != wanted_model[0][:2]
            or model[1:] != wanted_model[1:]):
        raise ValueError('unexpected Primer model or animation')
    if len(model[0]) not in (2, 3):
        raise ValueError('unexpected Primer LOD encoding')
    if len(model[0]) == 3:
        levels = model[0][2]
        previous = 0.
        if not isinstance(levels, list):
            raise ValueError('unexpected Primer LOD list')
        stem = Path(jet.model[1]).stem
        for i, (mesh, distance) in enumerate(levels, start=1):
            current = vc._value(distance)
            if mesh != f'{stem}_lod{i}.mdb' or not math.isfinite(current) or not current > previous:
                raise ValueError('unexpected Primer LOD mesh or distance')
            previous = current
    if (src['ragdoll'][0] != target['ragdoll'][0]
            or src['ragdoll'][1] not in (legacy, target['ragdoll'][1])):
        raise ValueError('unexpected Primer ragdoll or part mapping')
    target['animation_model'] = model
    src['ragdoll'][1] = target['ragdoll'][1]
    if src != target:
        changed = sorted(k for k in src.keys() | target.keys() if src.get(k) != target.get(k))
        raise ValueError(f'changed Primer parameters: {changed}')
    return sgo.write(version, src)


def stage(mods: Path, game=None) -> dict[str, bytes]:
    """Build all five files in memory, without changing any installed file."""
    mods = Path(mods)
    if game is None:
        game = rootcpk.Game(str(mods.parent))
    if (mods / 'OBJECT' / aircraft_collision.STOCK).exists():
        raise ValueError('an overridden V506 SHKT requires its own joint audit')
    _, stock = sgo.read(game.read('OBJECT', 'V506_HELI.SGO'))
    result = {}
    for path, key in FILES.items():
        jet = vc.JETS[key]
        legacy = vc._jet_ragdoll(stock['ragdoll'][1], jet.body)
        try:
            result[path] = _build((mods / path).read_bytes(), vc.jet_sgo(game, key), legacy, jet)
        except (ValueError, TypeError, KeyError, IndexError) as error:
            raise ValueError(f'{path}: {error}') from error
    return result


def hashes(mods: Path, files: dict[str, bytes]) -> dict[str, dict[str, str]]:
    if files.keys() != FILES.keys():
        raise ValueError('expected the five Primer SGOs')
    return {path: {'source_sha256': hashlib.sha256((Path(mods) / path).read_bytes()).hexdigest(),
                   'candidate_sha256': hashlib.sha256(data).hexdigest()} for path, data in files.items()}


FRAME_RIG = aircraft_collision.PRIMER_RIG
FRAME_FILES = frozenset((*FILES, FRAME_RIG))


def stage_frame(mods: Path, game=None) -> dict[str, bytes]:
    """Keep the pose-only control intact and prepare the separate SHKT trial."""
    mods = Path(mods)
    if game is None:
        game = rootcpk.Game(str(mods.parent))
    pose = stage(mods, game)

    def read(path: str) -> bytes:
        return pose[path] if path in pose else (mods / path).read_bytes()

    files = aircraft_collision.primer_frame_files(game, read)
    rig = mods / FRAME_RIG
    if files.keys() != FRAME_FILES or rig.is_symlink() or (rig.exists() and rig.read_bytes() != files[FRAME_RIG]):
        raise ValueError('unknown or conflicting private Primer rig')
    return files


def stage_lookahead(mods: Path, game=None, *, distance: float = .5) -> dict[str, bytes]:
    """Single-field trial; all five SGOs are the exact frame-control bytes."""
    distance = aircraft_collision.primer_prediction_distance(distance)
    files = stage_frame(mods, game)
    files[FRAME_RIG] = aircraft_collision.primer_lookahead_shape(files[FRAME_RIG], distance=distance)
    return files


def frame_hashes(mods: Path, files: dict[str, bytes]) -> dict[str, dict[str, str | None]]:
    if files.keys() != FRAME_FILES:
        raise ValueError('expected the five Primer SGOs and one private SHKT')
    result = hashes(mods, {k: files[k] for k in FILES})
    path = Path(mods) / FRAME_RIG
    result[FRAME_RIG] = {'source_sha256': hashlib.sha256(path.read_bytes()).hexdigest() if path.exists() else None,
                         'candidate_sha256': hashlib.sha256(files[FRAME_RIG]).hexdigest()}
    return result


def cast_evidence(lines, periods: set[int]) -> dict:
    """Match retained full-cast peaks to actual dead parts.

    Only the heaviest 16 jobs of all kinds per period are retained. Counts
    here apply to those records, never to the entire simulation. A death
    may precede the period in which its corpse generates a slow contact.
    """
    deaths, casts, owners, bounds = {}, {}, {}, {}
    totals, kept = {}, {}
    period = None
    selected = False
    for line in lines:
        if '] PERF160 ' in line:
            match = re.search(r'\bperiod=(\d+)\b', line)
            period = int(match[1]) if match else None
            selected = period in periods
            continue
        if '] PERF ' not in line:
            continue
        kind, _, raw = line.split('] PERF ', 1)[1].partition(' ')
        if kind not in ('PRIMERDEATH', 'PHYSTASK', 'FULLCAST', 'CASTOWNER', 'CASTBOUNDS'):
            continue
        if not selected and kind != 'PRIMERDEATH':
            continue
        fields = dict(re.findall(r'(\w+)=(\S+)', raw))
        if kind == 'PHYSTASK':
            count = int(fields['total'])
            kept[period] = kept.get(period, 0) + 1
            if totals.setdefault(period, count) != count or kept[period] > count:
                raise ValueError(f'inconsistent slow-job totals in period {period}')
        elif kind == 'PRIMERDEATH':
            ids = fields['bodies'].split(',')
            if len(ids) != 8 or fields['parts'] != '8':
                continue
            for part, body in enumerate(ids):
                if not int(body, 16) or int(body, 16) & 0xffffff == 0xffffff:
                    continue
                key = fields['owner'], fields['mark'], body, part
                deaths[key] = fields['kind'] if key not in deaths else None
        else:
            key = fields['begin'], fields['first_body']
            target = {'FULLCAST': casts, 'CASTOWNER': owners, 'CASTBOUNDS': bounds}[kind]
            if key in target:
                raise ValueError(f'duplicate {kind} for {key}')
            target[key] = fields
    by_kind = {}
    bodies = set()
    longest = None
    for key, row in casts.items():
        owner = owners.get(key)
        if not owner or row.get('valid') != '1' or owner['dead'] != '1' or row.get('owner_vt') != '17DB238':
            continue
        part = int(owner['part'])
        identity = owner['owner'], owner['mark'], row['first_body'], part
        creature = deaths.get(identity)
        if not creature:
            continue
        bodies.add(identity)
        by_kind[creature] = by_kind.get(creature, 0) + 1
        ms = float(row['peak_ms'])
        if longest is None or ms > longest['peak_ms']:
            longest = dict(kind=creature, mark=int(owner['mark']), body=row['first_body'], part=part,
                           source_quality=int(owner['source_quality']), quality=int(row['quality']),
                           peak_ms=ms, speed=float(row['speed']), angular=float(row['angular']),
                           aabb_before=bounds.get(key, {}).get('in'), aabb_after=bounds.get(key, {}).get('out'))
    return dict(slow_jobs=sum(totals.values()), unretained_slow_jobs=sum(totals.values()) - sum(kept.values()),
                retained_full_casts=len(casts), owner_records=len(owners), matched_by_kind=by_kind,
                distinct_matched_parts=len(bodies), longest_match=longest)


def motion_evidence(lines, periods: set[int]) -> dict:
    """Count observations, never infer a zero peak from an unobserved corpse.

    PRIMERMOTION runs on the game thread before PERF160 closes that window.
    PHYSTASK is flushed after the same marker and keeps the 16 longest jobs
    of all kinds. Its durations bound missing jobs only with all 16 present.
    """
    pending, selected = [], []
    seen, deaths, tasks = set(), {}, {}
    period = None
    iteration_probe = None
    for line in lines:
        if '] HOOK perf physics outliers ' in line:
            if 'iterations=' in line:
                iteration_probe = 'iterations=1' in line.split()
            continue
        if '] PERF160 ' in line:
            fields = dict(re.findall(r'(\w+)=(\S+)', line))
            period = int(fields.get('period', -1))
            if period in periods:
                if period in seen:
                    raise ValueError(f'duplicate measurement period {period}')
                seen.add(period)
                selected.extend(pending)
                tasks[period] = (int(fields.get('hz', 0)), [])
            pending = []
            continue
        if '] PERF ' not in line:
            continue
        kind, _, raw = line.split('] PERF ', 1)[1].partition(' ')
        if kind not in ('PRIMERDEATH', 'PRIMERMOTION', 'PHYSTASK'):
            continue
        f = dict(re.findall(r'(\w+)=(\S+)', raw))
        if kind == 'PHYSTASK':
            if period in periods:
                tasks[period][1].append((int(f['total']), int(f['end']) - int(f['begin'])))
        elif kind == 'PRIMERDEATH':
            ids = f['bodies'].split(',')
            if f['parts'] == '8' and len(ids) == 8 and int(ids[0], 16) and int(ids[0], 16) & 0xffffff != 0xffffff:
                key = f['owner'], f['mark'], ids[0]
                deaths[key] = f['kind'] if key not in deaths else None
                pending.append((key, None))
        else:
            key = f['owner'], f['mark'], f['first_body']
            pending.append((key if key in deaths else None, f))
    if seen != periods:
        raise ValueError(f'missing measurement periods {sorted(periods - seen)}')

    gaps = []
    for number, (hz, jobs) in tasks.items():
        if not jobs:
            continue
        total = jobs[0][0]
        if len(jobs) != min(total, 16) or any(n != total or ticks < 0 for n, ticks in jobs):
            raise ValueError(f'incomplete or inconsistent slow-job records in period {number}')
        if total > len(jobs):
            if hz <= 0:
                raise ValueError(f'missing timer frequency in period {number}')
            gaps.append(dict(period=number, unretained=total - len(jobs),
                             upper_ms=1000 * min(ticks for _, ticks in jobs) / hz))
    tracks, death_keys, unmatched = {}, set(), 0
    for key, f in selected:
        if f is None:
            death_keys.add(key)
        elif not deaths.get(key):
            unmatched += 1
        else:
            age = int(f['age'])
            samples = tracks.setdefault(key, {})
            if age in samples:
                raise ValueError(f'duplicate motion age {age} for {key}')
            if not all(math.isfinite(float(f[name])) for name in ('speed', 'angular', 'span')):
                raise ValueError(f'nonfinite motion sample for {key}')
            samples[age] = f
    by_kind, spins, joints = {}, [], []
    for key, samples in tracks.items():
        kind = deaths[key]
        row = by_kind.setdefault(kind, dict(tracked=0, at_0=0, at_180=0, at_900=0, fast=0, spin=0))
        row['tracked'] += 1
        for age in (0, 180, 900):
            row[f'at_{age}'] += int(age in samples)
        for name in ('speed', 'angular', 'span'):
            field = 'sampled_max_' + name
            row[field] = max(row.get(field, 0.), max(float(f[name]) for f in samples.values()))
        for name, mask in (('fast', 1), ('spin', 2)):
            first = next((age for age, f in sorted(samples.items()) if int(f['events']) & mask), None)
            if first is not None:
                row[name] += 1
                if mask == 2:
                    spins.append(dict(owner=key[0], mark=int(key[1]), first_body=key[2], age=first,
                                      quality=int(samples[first]['quality']), xyz=samples[first]['xyz']))
        if not all('hub_gap' in f for f in samples.values()):
            continue
        flags = dict(speed=1, spin=2, limit=4, gap=8)
        if all('mask' in f for f in samples.values()):
            flags.update(child_limit=16, stretched=32, repeated_limit=64)
        first = {name: next((age for age, f in sorted(samples.items()) if int(f['events']) & bit), None)
                 for name, bit in flags.items()}
        for name in ('hub_gap', 'tail_gap', 'blade_gap', 'wheel_gap'):
            values = [float(f[name]) for f in samples.values()]
            if not all(math.isfinite(v) for v in values):
                raise ValueError(f'nonfinite {name} for {key}')
            if max(values) >= 0:
                field = 'sampled_max_' + name
                row[field] = max(row.get(field, 0.), max(values))
        for name in (k for k in flags if k not in ('speed', 'spin')):
            row[name] = row.get(name, 0) + int(first[name] is not None)
        if any(first[k] is not None for k in flags if k != 'speed'):
            limit = samples.get(first['limit'])
            joints.append(dict(owner=key[0], mark=int(key[1]), first_body=key[2], first_age=first,
                               limit=int(limit['exhausted_at']) if limit else None,
                               fraction=float(limit['fraction']) if limit else None,
                               last_age=max(samples), cumulative_limit_steps=int(samples[max(samples)]['limit_steps'])))
            if 'child_limit' in first:
                joints[-1].update(sampled_max_consecutive=max(int(f['consecutive']) for f in samples.values()),
                                  first_masks={name: samples[age]['mask'] for name, age in first.items() if age is not None})
    result = dict(tracked=len(tracks), observed_deaths=len(death_keys),
                  deaths_without_samples=len(death_keys - tracks.keys()), unmatched_samples=unmatched,
                  samples=sum(map(len, tracks.values())), by_kind=by_kind, first_spins=spins,
                  unretained_slow_jobs=gaps)
    if joints or iteration_probe is not None:
        result.update(iteration_probe=iteration_probe, joint_events=joints)
    return result


def capture(folder: Path, *, motion=False) -> dict:
    report = json.loads((folder / 'budget160.json').read_text(encoding='utf-8'))
    periods = {row['period'] for row in report['windows']}
    if not periods:
        raise ValueError('no complete measurement periods')
    with (folder / 'vehiclecrew.log').open(encoding='utf-8', errors='replace') as log:
        return motion_evidence(log, periods) if motion else cast_evidence(log, periods)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument('--mods', type=Path, help='active Mods or unmounted Mods-AllForces')
    action.add_argument('--capture', type=Path, help='completed Steel Tide benchmark folder')
    action.add_argument('--motion', type=Path, help='sampled post-death motion in complete benchmark periods')
    action.add_argument('--frame-mods', type=Path, help='verify a separate, local-only Primer SHKT trial')
    action.add_argument('--lookahead-mods', type=Path, help='verify contact prediction on the private primary body')
    parser.add_argument('--distance', type=float, choices=(.5, 1.), help='prediction distance in metres, default 0.5')
    args = parser.parse_args()
    if args.distance is not None and not args.lookahead_mods:
        parser.error('--distance requires --lookahead-mods')
    if args.frame_mods:
        output = frame_hashes(args.frame_mods, stage_frame(args.frame_mods))
    elif args.lookahead_mods:
        files = stage_lookahead(args.lookahead_mods, distance=.5 if args.distance is None else args.distance)
        output = frame_hashes(args.lookahead_mods, files)
    elif args.motion:
        output = capture(args.motion, motion=True)
    else:
        output = capture(args.capture) if args.capture else hashes(args.mods, stage(args.mods))
    print(json.dumps(output, indent=2))
