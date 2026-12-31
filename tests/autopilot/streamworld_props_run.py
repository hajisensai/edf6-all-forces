"""One command for the streamed props' live check (docs/notes/streamworld-props.md §7): takes the game queue, mounts All Forces,
puts the props test generator's table and packs into the installed test range
(tools/streamworld_props_gen.py: AF_STREAM_RANGE.PROPS + EDF6SWP_TR_*, built from the game's NW_KITAGUNICITY; removed after,
game files never enter the repository), puts this build's EDF6VehicleCrew.dll in, enters the empty test range in the
background and asks two probes:

  probe streamworld racetrack ... tow=1 digs=0   the player towed round the track (the props' prefetch follows the player),
                                                 blocks recycled every lap, SWMEM by lap;
  probe swprops walk=W destroy=N break=M settle=S   first, a soldier on each side of W outlined props sent to the other
                                                 side: no point of their paths in the outline (the track waits); after S s, N props destroyed the stock's forced way and M with a part
                                                 hidden; the frames and the obstacles every 10 s.

Once SWRUN done (or a stop) is logged the game is quit, everything put back, and
tests/autopilot/streamworld_props_analyze.py prints the verdict. Only this launch's rows are kept, in
build/streamworld_props_run.log; a crash is reported as its CRASH row.

  python tests/autopilot/streamworld_props_run.py [--dist 100000] [--speed 200] [--destroy 6] [--break 4] [--settle 60] [--walk 3] [--place PLACE]

--place prague: the same on that real place (tests/autopilot/streamworld_place.py): its ground, its real buildings and woods, made
here as the installer makes them, instead of the generator's props; the place's own rows are judged too
(streamworld_analyze.place_problems), and first the buildings near the player are looked at as they stand: a body for each,
at its place, and at one's walls every collision layer meets or passes as the game's layer table says.

Needs build.cmd's build/Mods/Plugins/EDF6VehicleCrew.dll and build/tools/EDF6Autopilot.dll. The game must be closed.
Exit code: 0 when it passed, else 1.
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
import map_pack  # noqa: E402
import streamworld  # noqa: E402
import streamworld_analyze  # noqa: E402
import streamworld_place  # noqa: E402
import streamworld_props_analyze as analyze  # noqa: E402
import world_fit  # noqa: E402
import streamworld_props_gen as gen  # noqa: E402

ENDED = ('SWRUN done', 'SWRUN stop', 'SWRUN request refused', 'SWRUN refused')


def options(argv: list[str]) -> dict:
    # dist: a lap is 10.8 km; the memory rule wants 6 lap-to-lap steps from lap 2 on (8 laps: 86.4 km; run 2's 80 km gave 5)
    o = {'dist': 100000, 'speed': 200, 'destroy': 6, 'break': 4, 'settle': 60, 'walk': 3, 'place': ''}
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a[2:] in o and a.startswith('--'):
            o[a[2:]] = rest.pop(0).lower() if a == '--place' else int(rest.pop(0))
        else:
            raise SystemExit(f'unknown option {a}\n{__doc__}')
    return o


def until_ended(log: str, start: int):
    def watch() -> None:
        while True:
            rows = analyze.this_run(analyze.rows_since(log, start))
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
    track = f'probe streamworld racetrack dist={o["dist"]} speed={o["speed"]} slots=9 digs=0 tow=1 outer=1'
    props = f'probe swprops destroy={o["destroy"]} break={o["break"]} settle={o["settle"]} walk={o["walk"]}' + (' layers=1' if o['place'] else '')
    seconds = 560 + o['dist'] // max(1, o['speed'])
    kept = os.path.join(drive.ROOT, 'build', 'streamworld_props_run.log')
    files = {} if o['place'] else gen.build(game)
    bad = gen.verify(files) if files else []
    if bad:
        print('\n'.join('PROBLEM ' + b for b in bad))
        return 1
    rc = 1
    with gamelease.lease(game, 'streamworld_props_run.py ' + ' '.join(argv)):
        allforces_launch.mount(game, for_game=True)
        try:
            ini = os.path.join(game, 'Mods', make_bigmap.INI)
            ini_before = read(ini)
            stock = world_fit.big_world(ini_before or b'')
            why = streamworld.range_problem(game)
            if why:
                print(why)
                return 1
            mods_map = os.path.join(game, 'Mods', 'MAP')
            before = {fn: read(os.path.join(mods_map, fn)) for fn in files}   # put back byte for byte after
            placed: list[str] = []
            mine = [f'{crew}=Plugins/EDF6VehicleCrew.dll']
            if o['place']:
                mine += streamworld_place.scenario(game, o['place'], os.path.join(drive.ROOT, 'build', 'streamworld_place'))
            try:
                placed = map_pack.install(game, files)
                for path in placed:
                    print('写入', path)
                log = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
                start = analyze.log_size(log)
                try:
                    rc = drive.run(game, 'range', 1, seconds, None, place=tuple(mine),
                                   ini=('RangePlace=1', 'TerrainDestruction=1',
                                        'StreamWorldProps=1'),
                                   extra=(props, track), during=until_ended(log, start), calls=0)
                finally:
                    with open(kept, 'w', encoding='utf-8', newline='\n') as f:
                        f.write('\n'.join(analyze.launch_rows(log, start)) + '\n')
            finally:
                if drive.game_pids():
                    print('!!! the game is still running: the props and the ini stay as they are')
                else:
                    for fn, data in before.items():
                        path = os.path.join(mods_map, fn)
                        if data is None:
                            map_pack.remove([path])
                        else:
                            with open(path, 'wb') as f:
                                f.write(data)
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
            'the probe never got the request: see PROBE streamworld / swprops in the autopilot log'])]))
        return 1
    result = analyze.analyze(rows)
    lines, ok = analyze.table(result, f'(drive.py rc {rc})')
    void = result['invalid'] and not result['why']
    print('\n'.join(lines))
    for why in [*world_fit.worlds(launch, stock), *world_fit.outer(rows, 'place' if o['place'] else 'stream'), *(streamworld_analyze.place_problems(launch, o['place']) if o['place'] else ()), *streamworld_analyze.packs_unsaid(launch)]:
        print('  ' + why)
        ok = void = False
    print('PASS' if ok else analyze.INVALID if void else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
