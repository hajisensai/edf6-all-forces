"""One command for the origin shift probe (docs/streamworld-re.md §9.1 step 0; src/streamworld_shift.cpp): for each
world size (ini BigWorld, read once at the plugin's load: one launch each, default 3000 and 10000) it mounts All Forces
(tools/allforces_launch.py), puts this build's EDF6VehicleCrew.dll in, enters the empty test range in the background
(tests/autopilot/drive.py run) and asks `probe swshift mode=ABC d=D n=N`: the plugin places a parked tank 20 m beside
the player, lets it settle 5 s, then runs modes A (pingpong), B (recentre) and C (recentre + rebuild) in turn, N shifts
each, +D / -D along x and z. Once it logs `SWSHIFT done` (or stops) the game is quit, everything put back, and
tests/autopilot/streamworld_shift_analyze.py prints a PASS / FAIL row a mode for each world size.

  python tests/autopilot/streamworld_shift_run.py [--worlds 3000,10000] [--d 2000] [--n 6] [--wait 10] [--mission range]

Needs build.cmd's build/Mods/Plugins/EDF6VehicleCrew.dll and `cmake --build build --target EDF6Autopilot`'s
build/tools/EDF6Autopilot.dll. Waits for the game queue (pylib/gamelease.py; already held under EDF6_GAME_LEASE: no
wait). The game must be closed. Each run's log is copied to build/streamworld_shift_<world>.log. Exit code: 0 when
every mode of every world size passed, else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import os
import shutil
import sys
import time

import allforces_launch  # noqa: E402
import drive  # noqa: E402
import gamedir  # noqa: E402
import gamelease  # noqa: E402
import streamworld_shift_analyze as analyze  # noqa: E402

ENDED = ('SWSHIFT done', 'SWSHIFT stop:', 'SWSHIFT request refused', 'SWSHIFT refused')


def options(argv: list[str]) -> dict:
    o = {'worlds': [3000, 10000], 'd': 2000, 'n': 6, 'wait': 10, 'mission': 'range'}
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
    return o


def until_ended(game: str):
    """drive.run's `during`: returns (so the run quits) once this launch's run ended, either way."""
    def watch() -> None:
        while True:
            rows = analyze.this_run(drive.crew_rows(game))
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
            allforces_launch.mount(game, for_game=True)
            try:
                rc = drive.run(game, o['mission'], 1, seconds, None, place=(f'{crew}=Plugins/EDF6VehicleCrew.dll',),
                               ini=(f'BigWorld={world}', 'RangePlace=1'), extra=(probe,), during=until_ended(game))
                src = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
                kept = os.path.join(drive.ROOT, 'build', f'streamworld_shift_{world}.log')
                if os.path.isfile(src):
                    shutil.copyfile(src, kept)
            finally:
                if drive.game_pids():
                    print('!!! the game is still running: All Forces stays mounted (allforces_launch.recover)')
                else:
                    allforces_launch.unmount(game)
            rows = analyze.this_run(drive.crew_rows(game))
            lines, passed = analyze.table(analyze.analyze(rows), f'BigWorld={world} (drive.py rc {rc})')
            if not rows:
                lines.append('no SWSHIFT run in the log (the probe never got the request: see PROBE swshift in the '
                             'autopilot log)')
                passed = False
            tables += lines + ['']
            ok = ok and passed
            if drive.game_pids():
                break
    print('\n'.join(tables))
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
