"""Verify the installed Primer assets and build a temporary battle overlay.

python -B tools/stage_steel_primer.py --mods "D:/.../Mods-AllForces"
python -B tools/stage_steel_primer.py --capture build/steel-ref12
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


def capture(folder: Path) -> dict:
    report = json.loads((folder / 'budget160.json').read_text(encoding='utf-8'))
    periods = {row['period'] for row in report['windows']}
    if not periods:
        raise ValueError('no complete measurement periods')
    with (folder / 'vehiclecrew.log').open(encoding='utf-8', errors='replace') as log:
        return cast_evidence(log, periods)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument('--mods', type=Path, help='active Mods or unmounted Mods-AllForces')
    action.add_argument('--capture', type=Path, help='completed Steel Tide benchmark folder')
    action.add_argument('--frame-mods', type=Path, help='verify a separate, local-only Primer SHKT trial')
    args = parser.parse_args()
    if args.frame_mods:
        output = frame_hashes(args.frame_mods, stage_frame(args.frame_mods))
    else:
        output = capture(args.capture) if args.capture else hashes(args.mods, stage(args.mods))
    print(json.dumps(output, indent=2))
