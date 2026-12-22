"""Play the local Steel Tide build without replacing the installed extended pack."""
import argparse
import os
from pathlib import Path
import time

import _paths
import allforces_launch as launcher
import drive
import gamelease
import land_battleship_mission as mission
import rootcpk
import steel_airfield
import steel_tide
import steel_sim


def prepare(game, mods):
    build = Path(_paths.ROOT) / 'build'
    files = steel_tide.build(game)
    files.update(steel_sim.launchers(mods))
    for dll in ('Mods/Plugins/EDF6VehicleCrew.dll', 'tools/EDF6LandBattleship.dll'):
        files['Plugins/' + Path(dll).name] = (build / dll).read_bytes()
    mac = f'MAP/{steel_tide.PLAIN}.MAC'
    if not steel_airfield.aligned((mods / mac).read_bytes()):
        files.update(steel_tide.private_map(game, mods / 'MAP'))
        if not steel_airfield.aligned(files[mac]):
            raise ValueError('Steel Tide runway does not match the mission')
    else:
        files.update(steel_tide.mission_units(game))
    steel_tide.verify_resources(game, mods, files[steel_tide.ca.SCRIPT], files)
    for src, dst in zip(mission.FLEET, (steel_tide.ca.SCRIPT, steel_tide.ca.POINTS)):
        if (mods / src).read_bytes() != (mods / dst).read_bytes():
            raise ValueError('Steel Tide is not the active combined-arms mission')
    return files


def play(root, files):
    with drive.test_mount(root):
        if drive.anything_left(root):
            raise RuntimeError('Previous temporary files still present. Check drive.py restore.')
        try:
            for dest, data in files.items():
                drive.place_file(root, dest, data)
            os.startfile(launcher.STEAM_URL)
            deadline = time.monotonic() + launcher.START_TIMEOUT
            while not launcher.edf6_running():
                if time.monotonic() >= deadline:
                    raise TimeoutError('EDF6 did not start')
                time.sleep(launcher.POLL_INTERVAL)
            while launcher.edf6_running():
                time.sleep(launcher.POLL_INTERVAL)
        finally:
            if not drive.game_pids() and not drive.restore_placed(root):
                raise RuntimeError('Steel Tide temporary files could not be restored')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    root = rootcpk.DEFAULT_GAME
    with gamelease.lease(root, 'Steel Tide support'):
        drive.require_closed()
        prepared = prepare(rootcpk.Game(root), Path(launcher.plugins_dir(root)).parent)
        print('Steel Tide ready:', len(prepared), 'temporary files', flush=True)
        if not args.check:
            play(root, prepared)
