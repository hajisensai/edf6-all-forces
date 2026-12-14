"""One command for the stream world objects probe (docs/streamworld-objects-re.md §4, §6; src/streamworld_objects.cpp):
mounts All Forces (tools/allforces_launch.py), puts this build's EDF6VehicleCrew.dll in, enters the empty test range
(ig_Heigen601's plain) in the background (tests/autopilot/drive.py run) and asks `probe swobj n=N d=D models=ab
thread=T`: the plugin lays N buildings on a grid D m ahead of the camera, model a (a single-part .mosb of the open map,
copied) then model b (--b STEM, a model the range map never references), each twice: Preload (0x1169B0, a worker
thread or the game thread) -> object (0x111C50) -> attach (Preload slot 0) -> rays / render / Havok bodies checked ->
an area hit on building 0 (first round) -> Delete -> expiry -> Preload released -> rays and bodies checked again. Once
it logs `SWOBJ done` (or stops) the game is quit, everything put back, and
tests/autopilot/streamworld_objects_analyze.py prints a PASS / FAIL row an unknown.

  python tests/autopilot/streamworld_objects_run.py [--n 4] [--d 200] [--thread both] [--b ksm_ym_parkbridge01]
                                                    [--mission range]

Needs build.cmd's build/Mods/Plugins/EDF6VehicleCrew.dll and `cmake --build build --target EDF6Autopilot`'s
build/tools/EDF6Autopilot.dll. Waits for the game queue (pylib/gamelease.py; already held under EDF6_GAME_LEASE: no
wait). The game must be closed. The run's log is copied to build/streamworld_objects.log. Exit code: 0 when every unknown
passed, else 1.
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
import streamworld_objects_analyze as analyze  # noqa: E402

ENDED = ('SWOBJ done', 'SWOBJ stop:', 'SWOBJ request refused', 'SWOBJ refused')


def options(argv: list[str]) -> dict:
    o = {'n': 4, 'd': 200, 'thread': 'both', 'b': 'ksm_ym_parkbridge01', 'mission': 'range'}
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a in ('--n', '--d'):
            o[a[2:]] = int(rest.pop(0))
        elif a in ('--thread', '--b', '--mission'):
            o[a[2:]] = rest.pop(0)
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
    probe = f'probe swobj n={o["n"]} d={o["d"]} models=ab thread={o["thread"]} b={o["b"]}'
    # the scene, then 2 models x 2 rounds of settle 1.5 s, the hit 3 s (round 0), expiry up to 15 s, release 0.5 s
    seconds = 120 + 2 * 2 * 25
    with gamelease.lease(game, 'streamworld_objects_run.py ' + ' '.join(argv)):
        allforces_launch.mount(game, for_game=True)
        try:
            rc = drive.run(game, o['mission'], 1, seconds, None, place=(f'{crew}=Plugins/EDF6VehicleCrew.dll',),
                           ini=('RangePlace=1',), extra=(probe,), during=until_ended(game))
            src = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
            kept = os.path.join(drive.ROOT, 'build', 'streamworld_objects.log')
            if os.path.isfile(src):
                shutil.copyfile(src, kept)
        finally:
            if drive.game_pids():
                print('!!! the game is still running: All Forces stays mounted (allforces_launch.recover)')
            else:
                allforces_launch.unmount(game)
        rows = analyze.this_run(drive.crew_rows(game))
    lines, ok = analyze.table(analyze.analyze(rows), f'{probe} (drive.py rc {rc})')
    if not rows:
        lines.append('no SWOBJ run in the log (the probe never got the request: see PROBE swobj in the autopilot log)')
        ok = False
    print('\n'.join(lines))
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
