"""Apply, verify or remove this local build in the isolated All Forces profile."""
import argparse
import hashlib
import json
from pathlib import Path

import campaign_rework as campaign
import allforces_launch as launch


def deploy(root, source, entries, action):
    plan = []
    for key, info in entries.items():
        rel = Path('MISSION') / key / 'MISSION.AC'
        path = root / rel
        path.resolve().relative_to(root.resolve())
        data = (source / rel).read_bytes()
        if hashlib.sha256(data).hexdigest() != info['sha256'] or not data.decode('utf-8-sig').startswith(campaign.MARK):
            raise ValueError(f'Unverified local build: {key}')
        if path.exists() and path.read_bytes() != data:
            raise FileExistsError(f'Different script, leaving profile alone: {path}')
        if action == 'verify' and not path.exists():
            raise FileNotFoundError(path)
        plan.append((path, data))
    created = []
    if action == 'install':
        try:
            for path, data in plan:
                if not path.exists():
                    path.parent.mkdir(parents=True, exist_ok=True)
                    with path.open('xb') as stream:
                        created.append((path, data))
                        stream.write(data)
                if path.read_bytes() != data:
                    raise IOError(path)
        except Exception:
            for path, data in created:
                if path.is_file() and path.read_bytes() == data:
                    path.unlink()
            raise
    elif action == 'remove':
        for path, data in plan:
            if path.is_file() and path.read_bytes() == data:
                path.unlink()
    return len(plan)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['install', 'verify', 'remove'])
    parser.add_argument('--game', default=campaign.rootcpk.DEFAULT_GAME)
    args = parser.parse_args()
    game = args.game
    if launch.edf6_running() or launch.is_mounted(game):
        raise SystemExit('Close EDF6 and unmount the profile first.')
    root = Path(game) / launch.AF_DIR
    if not (root / launch.PLUGIN_REL).is_file():
        raise SystemExit('Isolated All Forces profile required.')
    build = campaign.sim.OUT / 'campaign'
    entries = json.loads((build / 'report.json').read_text(encoding='utf8'))['missions']
    if set(entries) != {key for key, _ in campaign.catalog(campaign.rootcpk.Game(game))}:
        raise SystemExit('Mission list mismatch.')
    print(args.action, deploy(root, build / 'Mods', entries, args.action), root)


if __name__ == '__main__':
    main()
