"""Build the supplied land battleship as a local EDF6 mission asset."""

from __future__ import annotations

import argparse
import json
from pathlib import Path

import _paths  # noqa: F401
import rootcpk
import land_battleship_mission as mission


def build(game, glb, dds, out, ac8=None):
    import land_battleship

    if out.exists() and any(out.iterdir()):
        raise ValueError('--out must be empty')
    files, report = land_battleship.build(game, glb, dds, ac8)
    files.update(mission.mission_files(game, airlift=bool(ac8)))
    files[mission.PLUGIN] = (Path(__file__).resolve().parents[1] / 'build/tools/EDF6LandBattleship.dll').read_bytes()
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
            previous[path] = current.read_bytes()
    return previous


def deploy(game, bundle, *, uninstall=False):
    import allforces_launch
    import gamelease
    import modfiles

    files = {} if uninstall else check(bundle)
    paths = (*sorted(mission.EXPECTED), mission.MANIFEST)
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
    try:
        if uninstall:
            owned.release(mission.OWNER, list(old), writer=True)
        else:
            owned.put_files(mission.OWNER, files)
        campaign.refresh_range(game, preserve_scenarios=True)
        available = mission.row(game) is not None
        if available == uninstall:
            raise ValueError('The installed mission manifest did not verify')
    except Exception:
        owned.release(mission.OWNER, [path for path in paths if path not in old], writer=True)
        owned.put_files(mission.OWNER, old)
        campaign.refresh_range(game, preserve_scenarios=True)
        raise


def check(bundle):
    import land_battleship

    files = mission.read_bundle(bundle)
    land_battleship.audit(files)
    print(f'Verified {len(files)} game files in {bundle.resolve()}')
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game', default=rootcpk.DEFAULT_GAME)
    actions = parser.add_subparsers(dest='action', required=True)
    build_parser = actions.add_parser('build')
    build_parser.add_argument('glb', type=Path)
    source = build_parser.add_mutually_exclusive_group()
    source.add_argument('--dds', type=Path, help='directory with the matching source DDS textures')
    source.add_argument('--ac8', type=Path, help='extracted animation pack containing anims/ and static/')
    build_parser.add_argument('--out', type=Path, required=True, help='an empty output directory')
    actions.add_parser('check').add_argument('bundle', type=Path)
    actions.add_parser('install').add_argument('bundle', type=Path)
    actions.add_parser('uninstall')
    args = parser.parse_args()
    if args.action == 'build':
        build(rootcpk.Game(args.game), args.glb, args.dds, args.out, args.ac8)
    elif args.action == 'check':
        check(args.bundle)
    elif args.action == 'install':
        deploy(args.game, args.bundle)
    else:
        deploy(args.game, None, uninstall=True)


if __name__ == '__main__':
    main()
