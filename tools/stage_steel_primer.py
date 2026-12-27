"""Verify the installed Primer assets and build a temporary battle overlay.

python -B tools/stage_steel_primer.py --mods "D:/.../Mods-AllForces"
The CLI only prints the input/output hashes. The game-queue
runner consumes stage(mods) and handles installation and restoration.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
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


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mods', type=Path, required=True, help='active Mods or unmounted Mods-AllForces')
    args = parser.parse_args()
    print(json.dumps(hashes(args.mods, stage(args.mods)), indent=2))
