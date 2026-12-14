"""Tune only the active MovingFortress batteries, leaving shared payloads intact."""
from __future__ import annotations

from dataclasses import dataclass
import struct

import ledger
import rootcpk
import sgo

OWNER = 'fortress-aa'


@dataclass(frozen=True)
class Battery:
    factory: str
    speed: float
    life: int
    damage: float
    blast: float | None = None
    interval: int | None = None
    wait: tuple[int, int] | None = None
    charge: int | None = None


# Distances are per simulation tick. The native battery draws its own
# attack delay before starting a charge. A long delay can miss a whole pass.
OUTER = Battery('PlasmaBullet01', 700.0 / 60, 257, 24., 15., wait=(30, 150), charge=45)
MIDDLE = Battery('BeamBullet01', 12., 125, 1., 8., interval=6, wait=(30, 240), charge=45)
INNER = Battery('LaserBullet02', 40., 15, 4.)
STOCK = {f'OBJECT/E510_FORTRESS_PARTS_SMALLCANNON{key}.SGO': spec
         for key, spec in [('2_AA', OUTER), ('1_AA', MIDDLE), ('1', INNER)]}
# The 4.1 port has two tracking groups. Its fixed, invisible main guns
# have no aiming pivot and must never take the tracking configuration.
PORT = {'OBJECT/ALIEN4LEGTANK301_GATLING.SGO':
        Battery('BeamBullet01', 12., 125, 50., interval=8, wait=(0, 300), charge=120),
        'OBJECT/ALIEN4LEGTANK301_BIT.SGO': Battery('LaserBullet02', 20., 30, 4.)}


def tune(raw: bytes, spec: Battery) -> bytes:
    version, obj = sgo.read(raw)
    config = obj['battery_config']
    fire = config[1]
    factory, payload = obj[fire[0]]
    if factory != spec.factory or payload[0] != 0:
        raise ValueError(f'Unexpected active battery {fire[0]}: {factory}')
    fields = payload[1]
    keys = fields[::2]
    changes = {0: spec.speed, 1: spec.life}
    if spec.blast is not None:
        changes[2] = spec.blast
    if spec.factory in ('BeamBullet01', 'PlasmaBullet01'):
        # TypeBullet 9, AmmoHitSizeAdjust. Same tagging convention as barrage.cpp.
        marker = struct.unpack('<f', struct.pack('<I', 0x3F803EA1))[0]
        if 9 in keys:
            changes[9] = marker
        else:
            fields.extend([9, marker])
    for key, value in changes.items():
        if key == 2 and key not in keys:
            fields.extend([key, value])
            continue
        if keys.count(key) != 1:
            raise ValueError(f'Invalid {factory} field {key}')
        fields[2 * keys.index(key) + 1] = value
    fire[3] = spec.damage
    if spec.interval is not None:
        fire[6] = spec.interval
    if spec.wait is not None:
        obj['attack'] = [list(spec.wait)]
    if spec.charge is not None:
        config[3] = spec.charge
    obj['attack_target_range'][1] = round(spec.speed * spec.life)
    return sgo.write_depth_first(version, obj)


def build(game):
    return {path: tune(game.read(*path.split('/')), spec) for path, spec in STOCK.items()}


def install(root: str, objects41: dict[str, bytes]):
    # Derive after registry verification, before the port writer records its hashes.
    files = build(rootcpk.Game(root))
    for path, spec in PORT.items():
        if path in objects41:
            objects41[path] = tune(objects41[path], spec)
    return ledger.Ledger(root).put_files(OWNER, files)


def remove(root: str):
    return ledger.Ledger(root).release(OWNER, writer=True)
