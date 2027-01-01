"""Where a real-game test runs: on the test laptops, not on this machine (2027-01-01: 「以后测试自动上那两台机器。codex做的
时候也要上」).

Every background test's entry script ends in `sys.exit(live_place.run(main, __file__))`. While this machine has laptops
(tools/remote_live.py connect) the same command then runs on one of them and ends with its exit code; who typed it, a
person, Claude or codex, needs to know nothing. NOT_RUN (76) means no laptop could take it: the test did not run, leave
it for later. drive.launch refuses here as well, for a script that was not handed over.

EDF6_LIVE_HERE=1 runs it on this machine: only when the user asked for that (two-machine online play, absolute frame
rates). The laptop's agent sets it too: there, "here" is the laptop. A machine without laptops runs everything itself.
"""
from __future__ import annotations

import json
import ntpath
import os
import subprocess
import sys
from collections.abc import Callable

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(os.environ.get('APPDATA') or os.path.expanduser('~'), 'EDF6AllForces', 'remote-live.json')
HERE = 'EDF6_LIVE_HERE'
NOT_RUN = 76
# What an entry script does without starting the game: always on this machine.
OFFLINE = {'-h', '--help', 'help', '--list', '--dry', '--dry-run', '--report', '--restore', '--prepare-range'}


# Transfer must parse --place and --installed with the same argument boundaries as drive.py run.
# For example, a command or output name containing a DLL name does not place that plugin.
DRIVE_VALUE_OPTIONS = ('--cmd', '--loadout', '--shots', '--key', '--place', '--ini', '--every', '--cycle',
                       '--cycle-stay', '--tour', '--tour-count', '--tour-stay', '--tour-loadouts', '--calls', '--calls-out')
DRIVE_PLUGINS = ('EDF6VehicleCrew.dll', 'EDF6AutoTurret.dll')


def unplaced_plugins(place: tuple[str, ...], installed: bool) -> list[str]:
    """Names still taken from Mods/Plugins by the drive.py command line, in Windows path semantics."""
    destinations = {ntpath.normcase(ntpath.normpath(item.partition('=')[2])) for item in place}
    remaining = []
    for name in DRIVE_PLUGINS:
        if ntpath.normcase('Plugins/' + name) not in destinations:
            remaining.append(name)
        elif installed:
            raise SystemExit(f'--installed conflicts with --place for Plugins/{name}')
    return remaining


def check_field_output(path: str) -> None:
    """A capture takes one output directory, never a file to send."""
    from pathlib import PureWindowsPath
    rel = PureWindowsPath(path)
    omitted = {'symbols', 'saves-before', '.temp', '__pycache__', '..'}
    if (not rel.parts or rel.anchor or path.startswith('-') or str(rel).lower() == 'out'
            or any(part.lower() in omitted or part.endswith((' ', '.')) for part in rel.parts)
            or any(c in path for c in ',=:*?"<>|') or os.path.lexists(path)):
        raise SystemExit('Use a fresh relative output folder that will be returned with the job')


def elsewhere() -> bool:
    """Real-game tests of this machine belong on its laptops."""
    if os.environ.get(HERE):
        return False
    try:
        with open(CONFIG, encoding='utf-8') as f:
            return bool(json.load(f))
    except FileNotFoundError:
        return False


def refusal() -> str | None:
    """Why no test may start the game on this machine, None when it may."""
    if not elsewhere():
        return None
    return ('real-game tests run on the test laptops, not here: python tools/remote_live.py run SCRIPT ARGS... '
            f'({HERE}=1 only when the user asked for this machine)')


def run(main: Callable[[], int | None], script: str, launches: Callable[[list[str]], bool] | None = None) -> int | None:
    """`main()`, or the same command on a laptop. `launches(args)`: whether it starts the game at all (default: unless
    one of OFFLINE is among them)."""
    args = sys.argv[1:]
    starts = launches(args) if launches else True
    if not starts or OFFLINE.intersection(a.partition('=')[0] for a in args) or not elsewhere():
        return main()
    name = os.path.relpath(os.path.abspath(script), ROOT).replace(os.sep, '/')
    print(f'live_place: {name} runs on a test laptop', flush=True)
    return subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'remote_live.py'), 'run', name, *args]).returncode
