"""Normal installer lifecycle of Land Battleship Support and Steel Tide."""
from __future__ import annotations

import hashlib
import io
import os
from pathlib import Path
import sys

import land_battleship_mission as mission
import ledger
import make_land_battleship as ship
import modfiles
import rootcpk
import steel_tide
import vehicle_pack

MEMBER = 'vehicles/landship.zip'
PATHS = sorted(mission.WITH_FLEET | mission.WIDE_FLEET | {mission.MANIFEST})


def supplied() -> bool:
    if getattr(sys, 'frozen', False):
        import install_assets
        return MEMBER in install_assets.archive().namelist()
    return bool(os.environ.get('EDF6VC_VEHICLES'))


def payload() -> dict[str, bytes]:
    if getattr(sys, 'frozen', False):
        import install_assets
        src = io.BytesIO(install_assets.read(MEMBER))
    else:
        src = Path(os.environ['EDF6VC_VEHICLES'])
    # CI already audited the model graph against the measured hull and the
    # compiled companion. Players need neither the source GLB nor SciPy.
    return vehicle_pack.read_payload(src, release=True)


def preflight(game: str) -> None:
    # A previous standalone installation uses the same writer. Protect edits
    # before the normal installer changes any campaign files or plugins.
    book = ledger.Ledger(game)
    for rel in PATHS:
        target = Path(book.disk(rel))
        if target.exists() and not book.written_by(mission.OWNER, rel):
            raise FileExistsError(f'Land Battleship file was edited or belongs to another installation: {target}')


def prepare(game: str, files: dict[str, bytes]) -> dict[str, bytes]:
    source = rootcpk.Game(game)
    files.update(mission.mission_files(source))
    ship.add_fleet(source, files)
    if set(files) != mission.WITH_FLEET:
        raise ValueError('Incomplete Land Battleship and Steel Tide data')
    files[mission.MANIFEST] = mission.manifest(files)
    return files


def install(game: str) -> None:
    # The normal installer owns the game lease and mounted profile already.
    # It has just installed the aircraft, range and large flat map.
    if not supplied():
        return
    files = prepare(game, payload())
    ship._change_mission(game, files, PATHS, False)


def check(game: str) -> bool:
    import make_edf5_campaign as campaign
    root = Path(game) / 'Mods'
    data = payload()
    for rel, raw in data.items():
        if modfiles.sha256_file(str(root / rel)) != hashlib.sha256(raw).hexdigest():
            return False
    row = mission.row(game)
    fleet = mission.fleet_files(game, row)
    if not fleet:
        return False
    keys = campaign.installed_keys(game, campaign.RANGE.list, campaign.load_manifest(game)) or []
    return (mission.KEY in keys and steel_tide.ca.KEY in keys and
            all(modfiles.read(str(root / rel)) == raw for rel, raw in fleet.items()))


def remove(game: str):
    book = ledger.Ledger(game)
    paths = [rel for rel in PATHS if mission.OWNER in book.owners(rel)]
    return book.release(mission.OWNER, paths)
