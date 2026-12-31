"""One command for the streamed blocks' racetrack (src/streamworld.cpp; docs/re/streamworld-re.md §9.8): takes the game
queue, mounts All Forces (tools/allforces_launch.py), checks that the installed test
range has the streamed map (AF_STREAM_RANGE, testrange/gen.py), puts
this build's EDF6VehicleCrew.dll in, enters the empty test range in the background (tests/autopilot/drive.py run) and
asks `probe streamworld racetrack ...`: a focus flies a racetrack inside the physics window (a jet's speed, 9 of the
pool's slots: blocks are recycled every lap), digs craters half a lap ahead of itself, passes them again after their
blocks were recycled, then a tank is parked by the first crater and left to settle. Before the flight a shell is lobbed
5 km out, past the window (SWFAR): taken over, its crater must be in the edit table when it lands. Once it logs `SWRUN done` (or stops)
the game is quit, everything put back, and tests/autopilot/streamworld_analyze.py prints the verdict.

  python tests/autopilot/streamworld_run.py [--dist 50000] [--speed 400] [--slots 9] [--digs 3] [--tow] [--mission range]
                                             [--place PLACE | --battle PLACE]

--tow flies the player's own soldier round the track (put on the track point every frame by the stock warp, its velocity
set along it; the velocity alone tops out at ~212 m/s) instead of a virtual focus: the blocks follow the game's own foci (the player and its 3 s look-ahead), the camera and the move area a
real object.

--place prague puts the test range on that real place's ground for the run (docs/notes/streamworld-data.md §4.10): the range mission's
script names AF_PLACE_PRAGUE instead of the range's map, its points are moved to the place's ground, and the place's STREAM and the
hi-res pack come from the model pack's worldmap_hires folder (tools/worldhires_pack.py); all put back after. The verdict then
also wants the place's own rows (streamworld_analyze.place_problems): the name redirected, the heights read, the physics world at
+-20580 with the ini off, live on the place.

--battle sakae runs that place's own mission (tools/bigworld_mission.py) as the installer put it in, nothing of it replaced: no
racetrack, `probe streamworld away` instead (after 14 s the player is put in the window's corner, 30 s later back at the start).
The verdict (streamworld_analyze.battle_problems) wants the place's rows, both navigation files under the place's name, and the
fight going on with nobody there and after the return.

Needs build.cmd's build/Mods/Plugins/EDF6VehicleCrew.dll and `cmake --build build --target EDF6Autopilot`'s
build/tools/EDF6Autopilot.dll. Waits for the game queue (pylib/gamelease.py; already held under EDF6_GAME_LEASE: no
wait). The game must be closed. Only this launch's rows of the log (from its mark on, across rotations: launch_log.py) are kept, in build/streamworld_run.log;
a crash is reported as its CRASH row and the last STREAMWORLD / SWRUN row before it. Exit code: 0 when it passed, else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import os
import sys
import time

import allforces_launch  # noqa: E402
import drive  # noqa: E402
import gamedir  # noqa: E402
import gamelease  # noqa: E402
import live_place  # noqa: E402
import launch_log  # noqa: E402
import make_bigmap  # noqa: E402
import make_edf5_campaign  # noqa: E402
import streamworld  # noqa: E402
import streamworld_analyze as analyze  # noqa: E402
import streamworld_place  # noqa: E402
import world_fit  # noqa: E402
import worldmap  # noqa: E402

ENDED = ('SWRUN done', 'SWRUN stop', 'SWRUN request refused', 'SWRUN refused')


def options(argv: list[str]) -> dict:
    o = {'dist': 50000, 'speed': 400, 'slots': 9, 'digs': 3, 'mission': 'range', 'tow': 0, 'place': '', 'battle': ''}
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a in ('--dist', '--speed', '--slots', '--digs'):
            o[a[2:]] = int(rest.pop(0))
        elif a == '--tow':
            o['tow'] = 1
        elif a == '--mission':
            o['mission'] = rest.pop(0)
        elif a == '--place':
            o['place'] = rest.pop(0).lower()
        elif a == '--battle':
            o['battle'] = rest.pop(0).lower()
        else:
            raise SystemExit(f'unknown option {a}\n{__doc__}')
    if o['place'] and o['mission'] != 'range':
        raise SystemExit('--place is the test range\'s ground: not with --mission')
    if o['battle']:
        keys = make_edf5_campaign.definition_keys(make_edf5_campaign.RANGE)
        key = worldmap.place_key(o['battle'])
        if o['place'] or o['mission'] != 'range' or key not in keys:
            raise SystemExit(f'--battle takes a real place alone (got {o["battle"]})')
        o['mission'] = f'range:{keys.index(key)}'
    return o


def until_ended(log: str, start: int):
    """drive.run's `during`: returns (so the run quits) once this launch's run ended, either way: only the rows this
    launch appended (from its mark on, across the rotated .log.1 / .log.2: launch_log.py), so an earlier launch's `SWRUN done` cannot end it."""
    def watch() -> None:
        while True:
            rows = analyze.this_run(analyze.rows_since(log, start))
            if any('SWBATTLE over' in r for r in rows):
                return
            if any(part in r for r in rows for part in ENDED):
                return
            time.sleep(1)
    return watch


def read(path: str) -> bytes | None:
    try:
        with open(path, 'rb') as f:
            return f.read()
    except OSError:
        return None


def main(argv: list[str]) -> int:
    if any(a in ('-h', '--help') for a in argv):
        print(__doc__)
        return 0
    o = options(argv)
    crew = os.path.join(drive.ROOT, 'build', 'Mods', 'Plugins', 'EDF6VehicleCrew.dll')
    pilot = os.path.join(drive.ROOT, 'build', 'tools', drive.NAME + '.dll')
    for path, how in ((crew, 'build.cmd'), (pilot, 'cmake --build build --target EDF6Autopilot')):
        if not os.path.isfile(path):
            print(f'{path} is missing: {how} first')
            return 1
    game = gamedir.find_or_dev()
    if drive.game_pids():
        print('the game is running: close it first (this run never touches a running game)')
        return 1
    probe = (f'probe streamworld racetrack dist={o["dist"]} speed={o["speed"]} slots={o["slots"]} digs={o["digs"]} tow={o["tow"]} outer=1')
    if o['battle']:
        probe = 'probe streamworld away'
    # the scene, the first ring, the memory's settling (at most 180 s, src/streamworld.cpp kMostSettleMs), the far shot, the
    # flight, the tank's 30 s to appear and 12 s to settle, with room to spare
    seconds = 400 + o['dist'] // max(1, o['speed'])   # 40 s of it the far shot's (src/streamworld.cpp kFarMostMs)
    kept = os.path.join(drive.ROOT, 'build', 'streamworld_run.log')
    rc = 1
    with gamelease.lease(game, 'streamworld_run.py ' + ' '.join(argv)):
        allforces_launch.mount(game, for_game=True)
        try:
            ini = os.path.join(game, 'Mods', make_bigmap.INI)
            ini_before = read(ini)
            stock = world_fit.big_world(ini_before or b'')
            why = streamworld.range_problem(game)
            if why:
                print(why)
                return 1
            files = [f'{crew}=Plugins/EDF6VehicleCrew.dll']
            if o['place']:
                files += streamworld_place.scenario(game, o['place'], os.path.join(drive.ROOT, 'build', 'streamworld_place'))
            try:
                # The log of the mounted All Forces; only this launch's rows are kept (the log is appended across
                # launches: an earlier launch's rows must not be judged).
                log = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
                start = analyze.log_size(log)
                try:
                    rc = drive.run(game, o['mission'], 1, seconds, None, place=tuple(files),
                                   ini=('RangePlace=1', 'TerrainDestruction=1', *(('Debug=1',) if o['battle'] else ())),
                                   extra=(probe,), during=until_ended(log, start), calls=0)
                finally:
                    with open(kept, 'w', encoding='utf-8', newline='\n') as f:
                        f.write('\n'.join(analyze.launch_rows(log, start)) + '\n')
            finally:
                if drive.game_pids():
                    print('!!! the game is still running: the ini stays as they are')
                else:
                    if ini_before is not None and read(ini) != ini_before:
                        with open(ini, 'wb') as f:
                            f.write(ini_before)
        finally:
            if drive.game_pids():
                print('!!! the game is still running: All Forces stays mounted (allforces_launch.recover)')
            else:
                allforces_launch.unmount(game)
    with open(kept, encoding='utf-8', errors='replace') if os.path.isfile(kept) else open(os.devnull) as f:
        launch = f.read().splitlines()
    lost = [r for r in launch if r.startswith(launch_log.LOST)]
    if lost:
        print('\n'.join(lost + ['FAIL (the rows are not all there: no verdict on a part of the run)']))
        return 1
    rows = analyze.this_run(launch)
    if not rows:
        print('\n'.join([f'no SWRUN run in this launch\'s log ({kept}; drive.py rc {rc})', *(analyze.crash(launch) or [
            'the probe never got the request: see PROBE streamworld in the autopilot log'])]))
        return 1
    if o['battle']:
        why = analyze.battle_problems(launch, o['battle']) + world_fit.worlds(launch, stock) + analyze.packs_unsaid(launch)
        print('\n'.join([f'battle of {o["battle"]} (drive.py rc {rc})', *('  ' + w for w in why), 'FAIL' if why else 'PASS']))
        return 1 if why else 0
    lines, ok = analyze.table(analyze.analyze(rows, dist=float(o['dist']), place=bool(o['place'])), f'racetrack (drive.py rc {rc})')
    print('\n'.join(lines))
    for why in [*world_fit.worlds(launch, stock), *world_fit.outer(rows, 'place' if o['place'] else 'stream'), *(analyze.place_problems(launch, o['place']) if o['place'] else ()), *analyze.packs_unsaid(launch)]:
        print('  ' + why)
        ok = False
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
