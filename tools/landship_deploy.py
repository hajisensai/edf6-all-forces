"""Putting a checked land battleship pack into the game. The installer and the streamed map need this half alone:
building a pack (make_land_battleship.py) and publishing one (vehicle_pack.py) bring the launcher and the release tools."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import zipfile

import land_battleship_mission as mission
import landship_revision
import rootcpk

RECORD = 'vehicles.json'
LIMIT = 300_000_000


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def members(release):
    return set(mission.OBJECT_FILES) | ({mission.PLUGIN} if release else set())


def record(files):
    data = dict(revision=landship_revision.REVISION, files={k: digest(v) for k, v in files.items()})
    return json.dumps(data, sort_keys=True, indent=2).encode()


def read_payload(path, *, release):
    expected = members(release)
    with zipfile.ZipFile(path) as src:
        names = src.namelist()
        if len(names) != len(expected)+1 or set(names) != expected | {RECORD}:
            raise ValueError('Unexpected, missing or duplicate vehicle files')
        if sum(i.file_size for i in src.infolist()) > LIMIT:
            raise ValueError('Vehicle package exceeds the input size limit')
        # Read by allowlisted name. No archive path is ever extracted.
        files = {name: src.read(name) for name in sorted(expected)}
        if src.read(RECORD) != record(files):
            raise ValueError('Vehicle revision or file hashes differ')
    if release and f'LANDSHIP_REVISION={landship_revision.REVISION}\0'.encode() not in files[mission.PLUGIN]:
        raise ValueError('Land battleship plugin revision mismatch')
    return files


def add_fleet(game, files, wide=False):
    import modfiles
    import sgo
    import steel_tide

    if sgo.read(files[f'OBJECT/{mission.OBJECT}.SGO'])[1].get('edf6vc_airlift') != 3:
        raise ValueError('Steel Tide requires the six-aircraft airlift with working drone hangars')
    battle = steel_tide.build(game, wide)
    source = Path(modfiles.profile(game.root)) / 'MAP'
    files.update(steel_tide.private_map(game, source, wide))
    for path, src in zip(mission.FLEET, (steel_tide.ca.SCRIPT, steel_tide.ca.POINTS)):
        files[path] = battle[src]


def _owned(ledger, source):
    previous = {}
    for path in source:
        current = Path(ledger.disk(path))
        if current.exists():
            if not ledger.written_by(mission.OWNER, path):
                raise FileExistsError(f'Existing file belongs to another installation or was edited: {current}')
            if path.upper().startswith('MAP/') and path.upper().endswith('.RAB'):
                # Roll back the writer's archive, not its compact texture pool encoding.
                import maptexpool
                previous[path] = maptexpool.read_original(str(current.parent.parent.parent), str(current))
            else:
                previous[path] = current.read_bytes()
    return previous


def _change_mission(game, files, paths, uninstall):
    import ledger
    import make_edf5_campaign as campaign

    if not campaign.range_installed(game):
        raise ValueError('Install the EDF6VehicleCrew test-range pack before adding the mission')
    owned = ledger.Ledger(game)
    old = _owned(owned, paths)
    fleet_change = any(p in files or p in old for p in mission.FLEET)
    if mission.FLEET[0] in files:
        import steel_tide
        steel_tide.verify_resources(rootcpk.Game(game), Path(game) / 'Mods', files[mission.FLEET[0]], files)
    try:
        retired = sorted(set(old) - set(files))
        if retired:
            owned.release(mission.OWNER, retired, writer=True)
        if not uninstall:
            owned.put_files(mission.OWNER, files)
        campaign.refresh_range(game, preserve_scenarios=True, replace_combined=fleet_change)
        available = mission.row(game) is not None
        if available == uninstall:
            raise ValueError('The installed mission manifest did not verify')
    except (Exception, SystemExit):
        owned.release(mission.OWNER, [path for path in paths if path not in old], writer=True)
        owned.put_files(mission.OWNER, old)
        campaign.refresh_range(game, preserve_scenarios=True, replace_combined=fleet_change)
        raise
