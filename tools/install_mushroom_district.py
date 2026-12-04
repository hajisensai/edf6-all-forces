"""Stage Mushroom District assets or install the built plugin and mission into a local EDF6 game."""
from __future__ import annotations

import argparse
import os
from pathlib import Path

import _paths  # noqa: F401
from modfiles import sha256, sha256_file
from make_mushroom_district import build, install, installed_signature


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game', required=True)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument('--out', help='stage the files without modifying the game')
    action.add_argument('--install', action='store_true', help='install the built VehicleCrew plugin, assets and test-range row')
    args = parser.parse_args()
    game = os.path.abspath(args.game)
    if args.out:
        for path, data in build(game).items():
            dest = Path(args.out) / path
            dest.parent.mkdir(exist_ok=True, parents=True)
            dest.write_bytes(data)
    else:
        import gamelease
        import make_edf5_campaign
        from modfiles import atomic_write, refuse_while_running

        with gamelease.lease(game, 'Install Mushroom District'):
            refuse_while_running()
            if not make_edf5_campaign.range_installed(game):
                raise SystemExit('请先用安装器安装测试场任务包。')
            # This focused developer install updates just the plugin that supplies
            # AF_MushroomEnemy. The existing range's settings remain the player's.
            dll = Path(__file__).resolve().parents[1] / 'build' / 'Mods' / 'Plugins' / 'EDF6VehicleCrew.dll'
            plugin = dll.read_bytes()
            if 'AF_MushroomEnemy'.encode('utf-16le') not in plugin:
                raise SystemExit('请先从当前源码构建含巨菇工厂的 EDF6VehicleCrew.dll。')
            files = build(game)
            if not files:
                raise SystemExit('缺少巨菇城区资源。')
            install(game, files)
            if installed_signature(game) is None:
                raise SystemExit('巨菇城区资源未通过安装校验。')
            live_dll = Path(game, 'Mods', 'Plugins', dll.name)
            if sha256_file(str(live_dll)) != sha256(plugin):
                atomic_write(str(live_dll), plugin)
            for updated in make_edf5_campaign.refresh_range(game):
                print(updated)
