"""Build an optional vehicle add-on without redistributing the player's mission or map files."""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import re
import tempfile
import zipfile

import _paths  # noqa: F401
import land_battleship_mission as mission
import landship_revision
from landship_deploy import LIMIT, RECORD, members, read_payload, record
import make_land_battleship as ship


def read(path, *, release):
    files = read_payload(path, release=release)
    if release and files[mission.PLUGIN] != ship.plugin():
        raise ValueError('Use the tools ZIP and vehicle pack from the same build')
    return files


def write(path, files, *, release):
    if set(files) != members(release):
        raise ValueError('Incomplete vehicle payload')
    if path.exists():
        raise FileExistsError(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent) as d:
        tmp = Path(d) / 'bundle.zip'
        with zipfile.ZipFile(tmp, 'w') as dst:
            for name, raw in sorted({**files, RECORD: record(files)}.items()):
                dst.writestr(zipfile.ZipInfo(name), raw, compress_type=zipfile.ZIP_DEFLATED, compresslevel=1)
        if tmp.stat().st_size > LIMIT:
            raise ValueError('Vehicle ZIP exceeds the input size limit')
        read(tmp, release=release)
        with tmp.open('rb') as stream:
            pin = f'{tmp.stat().st_size}:{hashlib.file_digest(stream, "sha256").hexdigest()}'
        tmp.rename(path)
    print(path, pin)


def seed(folder, out):
    import land_battleship
    files = mission.read_ship(folder)
    objects = {name: files[name] for name in mission.OBJECT_FILES}
    land_battleship.audit(objects)
    write(out, objects, release=False)


def package(source, out):
    import land_battleship
    files = read(source, release=False)
    land_battleship.audit(files)
    files[mission.PLUGIN] = ship.plugin()
    write(out, files, release=True)


def ci(pin, out):
    import hydrate_release_models as remote
    m = re.fullmatch(r'([1-9][0-9]{0,8}):([0-9a-f]{64})', pin)
    if not m or int(m[1]) > LIMIT:
        raise ValueError('Expected landship input as size:sha256')
    with tempfile.TemporaryDirectory() as d:
        src = Path(d) / 'input.zip'
        remote.fetch(remote.overlay_url(m[2]), src, int(m[1]), m[2], private=True)
        package(src, out)


def prepare(path, game, out):
    import land_battleship
    import rootcpk
    files = read(path, release=True)
    land_battleship.audit(files)
    source = rootcpk.Game(game)
    files.update(mission.mission_files(source))
    ship.add_fleet(source, files)
    ship.write_bundle(files, out, {'revision': landship_revision.REVISION})
    ship.check(out)


def main():
    import rootcpk
    p = argparse.ArgumentParser(description=__doc__)
    actions = p.add_subparsers(dest='action', required=True)
    for action in ('seed', 'package', 'ci', 'prepare', 'install'):
        sub = actions.add_parser(action)
        sub.add_argument('source', type=str if action == 'ci' else Path)
        if action != 'install':
            sub.add_argument('out', type=Path)
        if action in ('prepare', 'install'):
            sub.add_argument('--game', default=rootcpk.DEFAULT_GAME)
    args = p.parse_args()
    if args.action in ('seed', 'package', 'ci'):
        {'seed': seed, 'package': package, 'ci': ci}[args.action](args.source, args.out)
    elif args.action == 'prepare':
        if args.out.exists():
            raise FileExistsError(args.out)
        prepare(args.source, args.game, args.out)
    else:
        with tempfile.TemporaryDirectory() as d:
            prepare(args.source, args.game, Path(d))
            ship.deploy(args.game, Path(d))


if __name__ == '__main__':
    main()
