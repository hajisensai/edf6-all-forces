"""One command for the origin shift probe (docs/re/streamworld-re.md §9.1 step 0; src/streamworld_shift.cpp): for each
world size (ini BigWorld, one launch each; the test range is streamed, its world always +-65636 (src/bigworld_logic.h), so any
other size wants a mission on a map that is not: --mission) it mounts All Forces
(tools/allforces_launch.py), puts this build's EDF6VehicleCrew.dll in, enters the empty test range in the background
(tests/autopilot/drive.py run) and asks `probe swshift mode=ABC d=D n=N`: the plugin places a parked tank 20 m beside
the player, lets it settle 5 s, then runs modes A (pingpong), B (recentre) and C (recentre + rebuild) in turn, N shifts
each, +D / -D along x and z. Once it logs `SWSHIFT done` (or stops) the game is quit, everything put back, and
tests/autopilot/streamworld_shift_analyze.py prints a PASS / FAIL row a mode for each world size.

  python tests/autopilot/streamworld_shift_run.py [--worlds 65636] [--d 2000] [--n 6] [--wait 10] [--mission range]

Needs build.cmd's build/Mods/Plugins/EDF6VehicleCrew.dll and `cmake --build build --target EDF6Autopilot`'s
build/tools/EDF6Autopilot.dll. Waits for the game queue (pylib/gamelease.py; already held under EDF6_GAME_LEASE: no
wait). The game must be closed. Each launch's own rows of the log are kept in build/streamworld_shift_<world>.log
(analysed from there). Exit code: 0 when every mode of every world size passed, else 1.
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
import streamworld_shift_analyze as analyze  # noqa: E402

ENDED = ('SWSHIFT done', 'SWSHIFT stop:', 'SWSHIFT request refused', 'SWSHIFT refused')
RANGE_WORLD = 65636     # m: streamed ground's (src/bigworld_logic.h), no ini


def options(argv: list[str]) -> dict:
    o = {'worlds': [RANGE_WORLD], 'd': 2000, 'n': 6, 'wait': 10, 'mission': 'range'}
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a == '--worlds':
            o['worlds'] = [int(w) for w in rest.pop(0).split(',')]
        elif a in ('--d', '--n', '--wait'):
            o[a[2:]] = int(rest.pop(0))
        elif a == '--mission':
            o['mission'] = rest.pop(0)
        else:
            raise SystemExit(f'unknown option {a}\n{__doc__}')
    if o['mission'] == 'range' and o['worlds'] != [RANGE_WORLD]:
        raise SystemExit('the test range\'s world is +-65636 whatever BigWorld says: --worlds wants another --mission')
    return o


def until_ended(log: str, start: int):
    """drive.run's `during`: returns (so the run quits) once this launch's run ended, either way: only the rows this
    launch appended (from its mark on, across the rotated .log.1 / .log.2: launch_log.py), so an earlier launch's `SWSHIFT done` cannot end it."""
    def watch() -> None:
        while True:
            rows = analyze.rows_since(log, start)
            if any(part in r for r in rows for part in ENDED):
                return
            time.sleep(1)
    return watch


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
    probe = f'probe swshift mode=ABC d={o["d"]} n={o["n"]} wait={o["wait"]}'
    # the scene (spawn, load, settle) and three modes of n shifts, each wait s, with room to spare
    seconds = 120 + 3 * o['n'] * (o['wait'] + 2)
    tables: list[str] = []
    ok = True
    with gamelease.lease(game, 'streamworld_shift_run.py ' + ' '.join(argv)):
        for world in o['worlds']:
            kept = os.path.join(drive.ROOT, 'build', f'streamworld_shift_{world}.log')
            rc = 1
            allforces_launch.mount(game, for_game=True)
            try:
                # The log of the mounted All Forces: <game>/Mods is the player's own again once unmounted (where
                # drive.crew_rows read it before: no SWSHIFT row there). Only this launch's rows are kept.
                log = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
                start = analyze.log_size(log)
                try:
                    rc = drive.run(game, o['mission'], 1, seconds, None,
                                   place=(f'{crew}=Plugins/EDF6VehicleCrew.dll',),
                                   ini=('RangePlace=1',) if o['mission'] == 'range' else (f'BigWorld={world}', 'RangePlace=1'), extra=(probe,),
                                   during=until_ended(log, start))
                finally:
                    with open(kept, 'w', encoding='utf-8', newline='\n') as f:
                        f.write('\n'.join(analyze.launch_rows(log, start)) + '\n')
            finally:
                if drive.game_pids():
                    print('!!! the game is still running: All Forces stays mounted (allforces_launch.recover)')
                else:
                    allforces_launch.unmount(game)
            with open(kept, encoding='utf-8', errors='replace') as f:
                launch = f.read().splitlines()
            lost = [r for r in launch if r.startswith(launch_log.LOST)]
            if lost:
                print('\n'.join(lost + [f'BigWorld={world}: FAIL (the rows are not all there: no verdict on a part of the run)']))
                ok = False
                continue
            rows = analyze.this_run(launch)
            lines, passed = analyze.table(analyze.analyze(rows), f'BigWorld={world} (drive.py rc {rc}, {kept})')
            if not rows:
                lines.append('no SWSHIFT run in this launch\'s log (the probe never got the request: see PROBE swshift '
                             'in the autopilot log)')
                passed = False
            tables += lines + ['']
            ok = ok and passed
            if drive.game_pids():
                break
    print('\n'.join(tables))
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
