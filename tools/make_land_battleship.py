"""Build the supplied land battleship as a local EDF6 mission asset."""

from __future__ import annotations

import argparse
import contextlib
import re
import json
from pathlib import Path

import _paths  # noqa: F401
import landship_revision
import rootcpk
import land_battleship_mission as mission


def build(game, glb, ac8, out, maps=None):
    import land_battleship

    if out.exists() and any(out.iterdir()):
        raise ValueError('--out must be empty')
    files, report = land_battleship.build(game, glb, ac8, maps)
    files.update(mission.mission_files(game))
    files[mission.PLUGIN] = plugin()
    add_fleet(game, files)
    write_bundle(files, out, report)


def plugin():
    """The companion plugin of this revision. It moves the pack's parts by the same measurements."""
    data = (Path(__file__).resolve().parents[1] / 'build/tools/EDF6LandBattleship.dll').read_bytes()
    if f'LANDSHIP_REVISION={landship_revision.REVISION}\0'.encode() not in data:
        raise ValueError('build/tools/EDF6LandBattleship.dll is another revision: run build.cmd first')
    return data


def add_fleet(game, files, wide=False):
    import allforces_launch
    import sgo
    import steel_tide

    if sgo.read(files[f'OBJECT/{mission.OBJECT}.SGO'])[1].get('edf6vc_airlift') != 3:
        raise ValueError('Steel Tide requires the six-aircraft airlift with working drone hangars')
    battle = steel_tide.build(game, wide)
    source = Path(allforces_launch.plugins_dir(game.root)).parent / 'MAP'
    files.update(steel_tide.private_map(game, source, wide))
    for path, src in zip(mission.FLEET, (steel_tide.ca.SCRIPT, steel_tide.ca.POINTS)):
        files[path] = battle[src]


def repack(game, bundle, out, wide=False):
    """Recompile mission logic and replace the DLL without re-exporting meshes."""
    if out.exists() and any(out.iterdir()):
        raise ValueError('--out must be empty')
    import land_battleship
    import sgo

    files = mission.read_ship(bundle)
    land_battleship.audit(files)
    for i in range(8):
        path = f'OBJECT/{mission.OBJECT}_VLS_{i + 1}.SGO'
        version, node = sgo.read(files[path])
        if node.get('edf6vc_deck_dispatch') != 1:
            raise ValueError(f'{path}: rebuild from source for independent deck cells')
        node['attack'], node['battery_config'][3] = land_battleship.deck_cadence(i)
        files[path] = sgo.write_depth_first(version, dict(sorted(node.items())))
    files[mission.PLUGIN] = plugin()
    add_fleet(game, files, wide)
    write_bundle(files, out, json.loads((bundle / 'land-battleship-build.json').read_bytes()))


def write_bundle(files, out, report):
    files[mission.MANIFEST] = mission.manifest(files)
    for path, raw in sorted(files.items()):
        target = out / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(raw)
    (out / 'land-battleship-build.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    mission.read_bundle(out)
    print(json.dumps(report, indent=2))
    print(f'Built {len(files)} game files in {out.resolve()}')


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


def deploy(game, bundle, *, uninstall=False):
    import allforces_launch
    import gamelease
    import modfiles

    files = {} if uninstall else check(bundle)
    paths = (*sorted(mission.WITH_FLEET), mission.MANIFEST)
    with gamelease.lease(game, 'land battleship'):
        modfiles.refuse_while_running()
        with allforces_launch.mounted(game):
            _change_mission(game, files, paths, uninstall)
    print('Removed Land Battleship' if uninstall else 'Installed Land Battleship in the test-range pack')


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


def check(bundle):
    import land_battleship

    files = mission.read_bundle(bundle)
    if mission.FLEET[0] in files:
        import make_destruct_data
        import nvmd
        import dsgo
        import sgo
        import struct
        import vcobjects
        import bigmap
        mac = bigmap.Marc.parse(files[f'MAP/{mission.PLAIN}.MAC'])
        _, external = sgo.read(mac.get('externals.sgo'))
        terrain = {f'MAP/{name.upper()}' for name in external['resource']}
        wide = files[mission.FLEET[0]].startswith(b'\xef\xbb\xbf// AF_STEELTIDE_WIDE\n')
        if not set(mission.private_ground_files(wide)) <= terrain:
            raise ValueError('Private terrain missing from the map preload table')
        _, bird = sgo.read(files[f'OBJECT/{mission.BIRD}.SGO'])
        for i in range(8):
            path = f'OBJECT/{mission.OBJECT}_VLS_{i + 1}.SGO'
            _, node = sgo.read(files[path])
            if (node['attack'], node['battery_config'][3]) != land_battleship.deck_cadence(i):
                raise ValueError(f'{path}: wrong deck cadence, repack the mission')
        ports = set()
        arms = bird['mission_setup'][3]
        mounts = bird['vehicle_weapon_setting']
        if len(mission.CELLS) != 12 or len(arms) != len(mounts) or len(arms) > 16:
            raise ValueError('Carrier weapon and mount counts differ')
        for path in mission.CELLS:
            refs = [mount for arm, mount in zip(arms, mounts) if arm[0] == 'app:/' + path.lower()]
            if refs != [[vcobjects.ARSENAL_VLS_BONE, 0]]:
                raise ValueError(f'{path}: expected one independent dorsal holder')
            cell = dsgo.parse(files[path]).root
            if (cell.get('FireBurstCount'), cell.get('FireInterval'), cell.get('AmmoCount')) != (1, 10800, 32):
                raise ValueError(f'{path}: wrong VLS cadence')
            block = cell.get('animation_model').items[2].data
            points = {struct.unpack_from('<3f', block, i) for _, _, i in vcobjects.mab_muzzles(block)}
            if len(points) != 1 or ports.intersection(points):
                raise ValueError(f'{path}: overlapping cell or wandering emitter')
            ports.update(points)
        make_destruct_data.unpack(files[f'MAP/{mission.PLAIN}.DESTRUCT'])
        for suffix in ('NAVMESH', 'NAVMESH_H'):
            path = f'MAP/{mission.PLAIN}.{suffix}'
            nvmd.verify_pair(files[path + '.HKT'], files[path + '.NVMD'])
    land_battleship.audit(files)
    print(f'Verified {len(files)} game files in {bundle.resolve()}')
    return files


@contextlib.contextmanager
def wide_bounds(mods: Path, script: bytes):
    """Scope the Havok expansion to a launch of the optional wide bundle."""
    import modfiles
    if not script.startswith(b'\xef\xbb\xbf// AF_STEELTIDE_WIDE\n'):
        yield
        return
    ini = mods / 'Plugins/EDF6VehicleCrew.ini'
    original = ini.read_bytes()
    setting = re.compile(rb'(?im)^([ \t]*BigWorld[ \t]*=[ \t]*)([0-9.]+)')
    matches = list(setting.finditer(original))
    if len(matches) != 1:
        raise ValueError('Wide Steel Tide requires a single BigWorld setting')
    if float(matches[0][2]) >= 10100:
        yield
        return
    # BigWorld reserves 100 m beyond the movement rectangle.
    expanded = setting.sub(lambda m: m[1] + b'10100', original)
    modfiles.atomic_write(str(ini), expanded)
    try:
        yield
    finally:
        current = ini.read_bytes()
        if current == expanded:
            modfiles.atomic_write(str(ini), original)
        elif current != original:
            # Preserve any unrelated edits made while the game was running.
            restored = setting.sub(lambda m: m[1] + matches[0][2] if m[2] == b'10100' else m[0], current)
            if restored != current:
                modfiles.atomic_write(str(ini), restored)


def launch(game):
    """Run the matching local build using the same mount lifecycle as the launcher."""
    import allforces_launch
    import gamelease
    import modfiles

    build = Path(__file__).resolve().parents[1] / 'build'
    shipped = {'EDF6VehicleCrew.dll': (build / 'Mods/Plugins/EDF6VehicleCrew.dll').read_bytes(),
               'EDF6LandBattleship.dll': plugin()}
    with gamelease.lease(game, 'Steel Tide'):
        modfiles.refuse_while_running()
        mods = Path(allforces_launch.plugins_dir(game)).parent
        import combined_arms_mission as ca
        mission.require_current(mods)
        for src, dst in zip(mission.FLEET, (ca.SCRIPT, ca.POINTS)):
            if (mods / src).read_bytes() != (mods / dst).read_bytes():
                raise ValueError('Steel Tide is not installed in the combined-arms slot')
        with wide_bounds(mods, (mods / ca.SCRIPT).read_bytes()):
            allforces_launch.launch_and_wait(game, shipped=shipped)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game', default=rootcpk.DEFAULT_GAME)
    actions = parser.add_subparsers(dest='action', required=True)
    build_parser = actions.add_parser('build')
    build_parser.add_argument('glb', type=Path)
    build_parser.add_argument('--ac8', type=Path, required=True,
                              help='extracted animation pack containing anims/, and static/ without --maps')
    build_parser.add_argument('--maps', type=Path, metavar='BUNDLE',
                              help='take the finished surface maps from an earlier bundle, of any revision')
    build_parser.add_argument('--out', type=Path, required=True, help='an empty output directory')
    actions.add_parser('check').add_argument('bundle', type=Path)
    refresh = actions.add_parser('fleet')
    refresh.add_argument('bundle', type=Path)
    refresh.add_argument('--wide', action='store_true', help='experimental +/-10 km map, requires BigWorld >= 10000')
    refresh.add_argument('--out', type=Path, required=True)
    actions.add_parser('install').add_argument('bundle', type=Path)
    actions.add_parser('uninstall')
    actions.add_parser('launch')
    args = parser.parse_args()
    try:
        run(args)
    except landship_revision.StalePack as e:
        raise SystemExit(f'REFUSED {e}') from None


def run(args):
    if args.action == 'build':
        build(rootcpk.Game(args.game), args.glb, args.ac8, args.out, args.maps)
    elif args.action == 'fleet':
        repack(rootcpk.Game(args.game), args.bundle, args.out, args.wide)
    elif args.action == 'check':
        check(args.bundle)
    elif args.action == 'launch':
        launch(args.game)
    elif args.action == 'install':
        deploy(args.game, args.bundle)
    else:
        deploy(args.game, None, uninstall=True)


if __name__ == '__main__':
    main()
