"""One command for the smoke strip capture (src/smokecap.cpp): mounts All Forces (an isolated profile has no Mods of its
own: tools/allforces_launch.py), puts this build's EDF6VehicleCrew.dll in for the run, enters a range row with nothing
to fight (default range:1, the jet duel preset: the plain M045, a few parked empty fighters, no enemy, no target) in the
background (tests/autopilot/drive.py run), and lets the plugin do the rest: with SmokeProbe and SmokeProbeCapture it makes
the stock DEMOINDIRECTFIREE50 (RM034A's opening artillery, its own SGO's wait, sky start, speed, gravity and flame) on the
ground 170 m ahead of the player, who does not move, for each step of SmokeProbeHide / TrailShrinkScale (0/1, 0/4, 4/1, 4/4: the stock flame against the
stretched one, with the smoke drawn and hidden) in turn, and takes the pictures around each of those rounds' death only
(no other round on the field). Once it logs SMOKECAP all pictures written (every step done and every picture on the
disk: quitting at "all steps done" lost the pictures still queued) the game is quit its own way, everything put back,
and tests/autopilot/smokecap_analyze.py prints each step's table, the beam's length per picture and the steps side by
side.

  python tests/autopilot/smokecap_run.py [MISSION] [--seconds N] [--crops] [--profile] [--audible]

Silent like every autopilot run; --audible plays the sound (ask the user first).
Needs build.cmd's build/Mods/Plugins/EDF6VehicleCrew.dll and `cmake --build build --target EDF6Autopilot`'s
build/tools/EDF6Autopilot.dll. Waits for the game queue (pylib/gamelease.py; already held under EDF6_GAME_LEASE: no
wait). The game must be closed. Exit code: 0 when every step was captured and analysed, else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import glob
import os
import shutil
import sys
import time

import allforces_launch  # noqa: E402
import drive  # noqa: E402
import gamedir  # noqa: E402
import gamelease  # noqa: E402
import live_place  # noqa: E402
import smokecap_analyze  # noqa: E402

DEFAULT_MISSION = 'range:1'
DONE = ' SMOKECAP all pictures written'
STOPPED = ('cannot be hooked', ': no pictures')   # SMOKECAP lines of a capture that will not happen
INI = ('SmokeProbe=1', 'SmokeProbeCapture=1', 'SmokeProbeHide=0', 'SmokeProbeKey=0')


def options(argv: list[str]) -> tuple[str, int, list[str], bool]:
    mission, seconds, extra, audible = DEFAULT_MISSION, 480, [], False
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a == '--seconds':
            seconds = int(rest.pop(0))
        elif a == '--audible':
            audible = True
        elif a in ('--crops', '--profile'):
            extra.append(a)
        elif a.startswith('-'):
            raise SystemExit(f'unknown option {a}\n{__doc__}')
        else:
            mission = a
    return mission, seconds, extra, audible


def smokecap_rows(game: str) -> list[str]:
    """This launch's SMOKECAP rows: the plugin log is appended across launches, so only those after the last
    `SMOKECAP installed` (an earlier run's `all steps done` would end this one at once)."""
    rows = [r for r in drive.crew_rows(game) if 'SMOKECAP' in r]
    starts = [i for i, r in enumerate(rows) if 'SMOKECAP installed' in r]
    return rows[starts[-1]:] if starts else rows


def until_done(game: str, result: dict):
    """drive.run's `during`: returns (so the run quits) once the plugin says the capture ended, either way."""
    def watch() -> None:
        while True:
            rows = smokecap_rows(game)
            if any(DONE in r for r in rows):
                result['done'] = True
                return
            if any(part in r for r in rows for part in STOPPED):
                return
            time.sleep(1)
    return watch


def captures(game: str) -> set[str]:
    return set(glob.glob(os.path.join(game, 'Captures', 'smokeprobe_*')))


def main(argv: list[str]) -> int:
    if any(a in ('-h', '--help') for a in argv):
        print(__doc__)
        return 0
    mission, seconds, extra, audible = options(argv)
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
    with gamelease.lease(game, 'smokecap_run.py ' + ' '.join(argv)):
        before = captures(game)
        result: dict = {'done': False}
        allforces_launch.mount(game, for_game=True)
        log = None
        try:
            rc = drive.run(game, mission, 1, seconds, None, place=(f'{crew}=Plugins/EDF6VehicleCrew.dll',), ini=INI,
                           during=until_done(game, result), audible=audible)
            rows = smokecap_rows(game)
            new = sorted(captures(game) - before)
            if new:
                log = os.path.join(new[-1], 'EDF6VehicleCrew.log')
                src = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
                if os.path.isfile(src):
                    shutil.copyfile(src, log)
        finally:
            if drive.game_pids():
                print('!!! the game is still running: All Forces stays mounted (the next mount, e.g. this script '
                      'again once the game is closed, recovers it: allforces_launch.recover)')
            else:
                allforces_launch.unmount(game)
    print('\n'.join(['', 'SMOKECAP lines of EDF6VehicleCrew.log:', *rows]))
    if not new:
        print('no Captures/smokeprobe_* folder was made (see the lines above)')
        return 1
    print('\npictures:', new[-1], '\nplugin log kept at', log)
    status = smokecap_analyze.main([new[-1], *extra])
    failed = [r for r in rows if 'FAILED' in r]
    return 0 if rc == 0 and result['done'] and not failed and status == 0 else 1


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
