"""One command for the stream world objects probe (docs/streamworld-objects-re.md §4, §6; src/streamworld_objects.cpp):
mounts All Forces (tools/allforces_launch.py), puts this build's EDF6VehicleCrew.dll in, enters the empty test range
(ig_Heigen601's plain) in the background (tests/autopilot/drive.py run) and asks `probe swobj n=N d=D models=ab
thread=T`: the plugin lays N buildings on a grid D m ahead of the camera, model a (a single-part .mosb of the open map,
copied) then model b (--b STEM, a model the range map never references; found in an extra resource pack that
tools/swobj_pack.py cuts from the stock map that has it, with its index, and puts in <game>/Mods/MAP for this run only,
src/map_packs.h: the probe asks for b's names, the index opens the pack before b's lookups; let go after its rounds and
closed once nothing holds its resources), each twice: Preload (0x1169B0, a worker
thread or the game thread) -> object (0x111C50) -> attach (Preload slot 0) -> rays / render / Havok bodies checked ->
an area hit on building 0 (first round) -> Delete -> expiry -> Preload released -> rays and bodies checked again. Once
the pack is closed: a wait until the memory has settled (11 one-second samples within 4 MB, at most 180 s; never
settled: no cycles, u6 INVALID), then --cycles times the pack asked for again, one round of b, the pack let go and
closed, the memory logged after each close (the analyzer checks the raw values do not grow over the second half). Once it logs `SWOBJ done` (or stops) the game is quit, everything put back, and
tests/autopilot/streamworld_objects_analyze.py prints a PASS / FAIL row an unknown.

  python tests/autopilot/streamworld_objects_run.py [--n 4] [--d 200] [--thread both] [--b ksm_ym_parkbridge01]
                                                    [--mission range] [--no-pack | --pack-dir DIR] [--cycles 20]

--no-pack: no extra pack (model b then finds only the range map's own pack: u1 not_in_pack).
--pack-dir DIR: the extra pack is the one already built in DIR (its <name>.MAC / .RAB / .MAD / .IDX; one pack there),
not a cut of the stock map: generated buildings (tools/worldmap_buildings.py sample --out DIR); --b names one of its
models (its index must list <b>.mdb).

Needs build.cmd's build/Mods/Plugins/EDF6VehicleCrew.dll and `cmake --build build --target EDF6Autopilot`'s
build/tools/EDF6Autopilot.dll. Waits for the game queue (pylib/gamelease.py; already held under EDF6_GAME_LEASE: no
wait). The game must be closed. Only this launch's rows of the log (from its mark on, across rotations: launch_log.py) are kept, in
build/streamworld_objects.log, and analysed from there. Exit code: 0 when every unknown passed, else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import os
import sys
import time

import allforces_launch  # noqa: E402
import drive  # noqa: E402
import gamedir  # noqa: E402
import launch_log  # noqa: E402
import map_pack_index  # noqa: E402
import gamelease  # noqa: E402
import streamworld_objects_analyze as analyze  # noqa: E402
import swobj_pack  # noqa: E402

ENDED = ('SWOBJ done', 'SWOBJ stop:', 'SWOBJ request refused', 'SWOBJ refused')


def options(argv: list[str]) -> dict:
    o = {'n': 4, 'd': 200, 'thread': 'both', 'b': 'ksm_ym_parkbridge01', 'mission': 'range', 'pack': True, 'cycles': 20,
         'pack_dir': None}
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a in ('--n', '--d', '--cycles'):
            o[a[2:]] = int(rest.pop(0))
        elif a in ('--thread', '--b', '--mission'):
            o[a[2:]] = rest.pop(0)
        elif a == '--no-pack':
            o['pack'] = False
        elif a == '--pack-dir':
            o['pack_dir'] = rest.pop(0)
        else:
            raise SystemExit(f'unknown option {a}\n{__doc__}')
    if o['pack_dir'] and not o['pack']:
        raise SystemExit('--pack-dir and --no-pack together')
    return o


def built_pack(folder: str, model: str) -> tuple[str, dict[str, bytes]]:
    """(name, files) of the one pack in `folder` (its index lists `model`.mdb)."""
    names = sorted(f[:-4] for f in os.listdir(folder) if f.upper().endswith('.IDX'))
    if len(names) != 1:
        raise SystemExit(f'{folder}: {len(names)} packs (.IDX) there, one wanted')
    name = names[0]
    files = {}
    for ext in ('MAC', 'RAB', 'MAD', 'IDX'):
        with open(os.path.join(folder, f'{name}.{ext}'), 'rb') as f:
            files[f'{name}.{ext}'] = f.read()
    if ('mb', f'{model}.mdb') not in map_pack_index.read(files[f'{name}.IDX']):
        raise SystemExit(f'{name}.IDX does not list {model}.mdb: --b must name one of its models')
    return name, files


def until_ended(log: str, start: int):
    """drive.run's `during`: returns (so the run quits) once this launch's run ended, either way: only the rows this
    launch appended (from its mark on, across the rotated .log.1 / .log.2: launch_log.py), so an earlier launch's `SWOBJ done` cannot end it."""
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
    probe = f'probe swobj n={o["n"]} d={o["d"]} models=ab thread={o["thread"]} b={o["b"]}'
    files = {}
    if o['pack']:
        # cut from the stock map before the game is touched (Root.cpk read only): the MAC (map.mapo's collision groups
        # of the model), the RAB (its .mdb files and every texture they name), the MAD (its bodies)
        if o['pack_dir']:
            pack_name, files = built_pack(o['pack_dir'], o['b'])
        else:
            pack_name, files = swobj_pack.NAME, swobj_pack.build(game, model=o['b'])
        probe += f' pack={pack_name} cycles={o["cycles"]}'
    # launch and load, the scene (waits up to 60 s for the player, rays and camera, then 3 s ready), then 2 models x 2
    # rounds of settle 1.5 s, the hit 3 s, expiry up to 15 s, release 0.5 s; the memory wait up to 180 s and each cycle's round
    # (the same) and the pack's close (its debris gone)
    seconds = 180 + 2 * 2 * 25 + (180 + o['cycles'] * 45 if o['pack'] else 0)
    kept = os.path.join(drive.ROOT, 'build', 'streamworld_objects.log')
    rc = 1
    with gamelease.lease(game, 'streamworld_objects_run.py ' + ' '.join(argv)):
        allforces_launch.mount(game, for_game=True)
        placed = []
        try:
            placed = swobj_pack.install(game, files) if files else []
            # The log of the mounted All Forces: <game>/Mods is the player's own again once unmounted (no SWOBJ row
            # there). Only this launch's rows are kept.
            log = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
            start = analyze.log_size(log)
            try:
                rc = drive.run(game, o['mission'], 1, seconds, None, place=(f'{crew}=Plugins/EDF6VehicleCrew.dll',),
                               ini=('RangePlace=1',), extra=(probe,), during=until_ended(log, start))
            finally:
                with open(kept, 'w', encoding='utf-8', newline='\n') as f:
                    f.write('\n'.join(analyze.launch_rows(log, start)) + '\n')
        finally:
            if drive.game_pids():
                print('!!! the game is still running: the extra pack stays in Mods/MAP too')
            else:
                swobj_pack.remove(placed)
            if drive.game_pids():
                print('!!! the game is still running: All Forces stays mounted (allforces_launch.recover)')
            else:
                allforces_launch.unmount(game)
    with open(kept, encoding='utf-8', errors='replace') as f:
        launch = f.read().splitlines()
    lost = [r for r in launch if r.startswith(launch_log.LOST)]
    if lost:
        print('\n'.join(lost + ['FAIL (the rows are not all there: no verdict on a part of the run)']))
        return 1
    rows = analyze.this_run(launch)
    lines, ok = analyze.table(analyze.analyze(rows), f'{probe} (drive.py rc {rc}, {kept})', rc)
    if not rows:
        lines.append('no SWOBJ run in this launch\'s log (the probe never got the request: see PROBE swobj in the '
                     'autopilot log)')
        ok = False
    print('\n'.join(lines))
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
