"""Fill the test site's store of generated asset groups (pylib/prebuilt.py) for the newest published installers.

A player's first install downloads every asset group the store holds for its installer build instead of generating it
(tools/installer.py download_assets). Only the published exe itself can fill its keys (they hold its recipes and its
Python / numpy / native helpers), on a machine with the game: this downloads the newest build of each channel and runs
its `seed` (reads the game, writes nothing there; uploads with the developer account, testhub.hub_for_dev). A build
already seeded here is skipped, and a group already in the store is not generated again (its key is there), so running
this every hour costs a request per channel when nothing was published.

Usage: python tools/seed_prebuilt.py [--game DIR] [--channel nightly --channel test] [--exe EXE]
  --game  the game folder read (default: EDF6_DIR, else the one found); a copy with the archives hard-linked works
  --exe   seed with this installer instead of downloading the newest
Run it after a release (CI publishes, the store fills here), or as a scheduled task.
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys

import _paths  # noqa: F401
import gamedir
import mapcache
import testhub

BELOW_NORMAL = 0x00004000


def seeded_file():
    return mapcache.folder().parent / 'prebuilt-seeded.txt'


def seeded() -> set[str]:
    try:
        return set(seeded_file().read_text(encoding='utf-8').split())
    except OSError:
        return set()


def run_seed(exe: str, game: str) -> int:
    env = {**os.environ, 'EDF6_DIR': game, 'PYTHONUTF8': '1'}
    print(f'seeding with {exe}', flush=True)
    return subprocess.call([exe, 'seed'], env=env, stdin=subprocess.DEVNULL,
                           creationflags=BELOW_NORMAL if os.name == 'nt' else 0)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('--game', default=os.environ.get('EDF6_DIR') or gamedir.find())
    ap.add_argument('--channel', action='append')
    ap.add_argument('--exe')
    args = ap.parse_args(argv)
    if not args.game or not gamedir.is_game(args.game):
        raise SystemExit('no game folder: --game DIR')
    if args.exe:
        return run_seed(args.exe, args.game)
    hub = testhub.hub_for_dev()
    into = mapcache.folder().parent / 'prebuilt-seed-builds'
    into.mkdir(parents=True, exist_ok=True)
    done = seeded()
    status = 0
    for channel in args.channel or ['nightly', 'test']:
        latest = hub.get_json(f'/api/latest?channel={channel}')
        if not latest or not latest.get('name'):
            continue
        if latest['name'] in done:
            print(f'{channel}: {latest["name"]} already seeded', flush=True)
            continue
        exe = testhub.download_latest(hub, str(into), channel=channel)
        if exe is None:
            continue
        code = run_seed(exe, args.game)
        # the build downloaded is the newest at download time: one published meanwhile is not the one seeded
        stem = latest['name'][:-4] if latest['name'].lower().endswith('.zip') else latest['name']
        if code == 0 and os.path.basename(os.path.dirname(exe)) == stem:
            done.add(latest['name'])
            seeded_file().write_text('\n'.join(sorted(done)) + '\n', encoding='utf-8')
        status = status or code
    return status


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
