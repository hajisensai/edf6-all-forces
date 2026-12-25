"""One command for the stream world objects probe (docs/re/streamworld-objects-re.md §4, §6; src/streamworld_objects.cpp):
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
                                                    [--row sample|STEM@YAW,... [--shots DIR]]

--no-pack: no extra pack (model b then finds only the range map's own pack: u1 not_in_pack).
--pack-dir DIR: the extra pack is the one already built in DIR (its <name>.MAC / .RAB / .MAD / .IDX; one pack there),
not a cut of the stock map: generated buildings (tools/worldmap_buildings.py sample --out DIR); --b names one of its
models (its index must list <b>.mdb, or for a generated building every part's: <b>_sK.mdb, the part list
read from the pack's *.buildings.json).
--row STEM@YAW,... (with --pack-dir; a generated building's slot gets `#N` parts, N from the pack's *.buildings.json;
`sample`: the sample pack's L block at 0, the house at 30, the courtyard block at 0
and the L again at 90): model b is that row of the pack's models, each turned its yaw, along world +x 70 m apart.
--shots DIR (with --row): the orientation shots (docs/notes/streamworld-buildings.md): each slot surveyed by down rays and
photographed from a fixed view from the south once empty, once built and (building 0) once hit; the photos are moved
from the game's Captures folder into DIR and judged (pylib/building_shots.py: which turn / mirror of each model the
collision and the picture show, against the generator's frame), DIR/judged-*.png with the expected outline in green
and the best other one in red, DIR/report.json. Exit 1 too when a slot is not judged `ok`. When building 0 is a
generated building of storeys (the pack's <name>.STOREYS, tools/swobj_pack.py storeys_file, puts them in the storey
collapse) the hit is an area inside its lowest storey (STOREY_HIT_Y / STOREY_HIT_R, the probe's sy / sr), photographed 0.5 / 1 / 2 s after
(hit05 / hit10 / hit20) and judged from the collapse's lines (pylib/building_shots.py collapse: the storeys above fall
lowest first in batches, with dust and native debris). DIR/plugin.log: the launch's whole plugin log.

Needs build.cmd's build/Mods/Plugins/EDF6VehicleCrew.dll and `cmake --build build --target EDF6Autopilot`'s
build/tools/EDF6Autopilot.dll. Waits for the game queue (pylib/gamelease.py; already held under EDF6_GAME_LEASE: no
wait). The game must be closed. Only this launch's rows of the log (from its mark on, across rotations: launch_log.py) are kept, in
build/streamworld_objects.log, and analysed from there. Exit code: 0 when every unknown passed, else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import json
import os
import re
import shutil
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
SAMPLE_ROW = 'edf6bldpk_sample_0000@0,edf6bldpk_sample_0001@30,edf6bldpk_sample_0002@0,edf6bldpk_sample_0000@90'
ROW_SPACING = 70   # m: more than the survey's 55 m square (streamworld_objects_logic.h kSurveyHalf)


def options(argv: list[str]) -> dict:
    o = {'n': 4, 'd': 200, 'thread': 'both', 'b': 'ksm_ym_parkbridge01', 'mission': 'range', 'pack': True, 'cycles': 20,
         'pack_dir': None, 'row': None, 'shots': None}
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
        elif a == '--row':
            o['row'] = rest.pop(0)
            o['row'] = SAMPLE_ROW if o['row'] == 'sample' else o['row']
        elif a == '--shots':
            o['shots'] = os.path.abspath(rest.pop(0))
        else:
            raise SystemExit(f'unknown option {a}\n{__doc__}')
    if o['pack_dir'] and not o['pack']:
        raise SystemExit('--pack-dir and --no-pack together')
    if o['row'] and not o['pack_dir']:
        raise SystemExit('--row needs --pack-dir (the row is the pack\'s models)')
    if o['shots'] and not o['row']:
        raise SystemExit('--shots needs --row')
    if o['row']:
        o['b'] = row_stems(o['row'])[0]
    return o


def row_stems(row: str) -> list[str]:
    return [re.split('[@#]', item)[0] for item in row.split(',')]


def row_items(row: str) -> list[tuple[str, float]]:
    """(stem, yaw) per slot of `row` (`STEM[@YAW][#PARTS],...`, the plugin's row=)."""
    out = []
    for item in row.split(','):
        m = re.fullmatch(r'([^@#]+)(?:@([^#]*))?(?:#\d+)?', item)
        out.append((m.group(1), float(m.group(2)) if m and m.group(2) else 0.0))
    return out


def pack_models(folder: str) -> dict:
    """The `models` of the pack's `*.buildings.json` in `folder` ({} when there is none)."""
    out: dict = {}
    for f in sorted(os.listdir(folder)):
        if f.endswith('.buildings.json'):
            with open(os.path.join(folder, f), encoding='utf-8') as fh:
                out.update(json.load(fh)['models'])
    return out


# The hit on building 0 when it is a generated building with storeys: an area this far over its ground point and this
# wide, inside its lowest storey (the generator's storeys are 3 m and more: top 2.7 m), so the storeys above fall for want
# of it (the storey collapse) rather than being hit themselves. 3 m wide at least: a smaller blast carries no "break
# buildings" flag (0x2320FF) and an ordinary building takes no durability from it (2026-12-15 shots8: r=1.5, hp 50/50,
# HOLD flags=0x2). Applies to the storey-registered building 0 only; model a and the rest keep r / hity's defaults.
STOREY_HIT_Y = -0.5
STOREY_HIT_R = 3.2


def pack_parts(folder: str) -> dict[str, list[str]]:
    """stem -> its parts' model names (`<stem>_sK.mdb`...) from the pack's `*.buildings.json` in `folder` (the generator's
    list: one part a storey slab); {} when there is none (a stock model: the one part named by the stem)."""
    out: dict[str, list[str]] = {}
    for f in sorted(os.listdir(folder)):
        if f.endswith('.buildings.json'):
            with open(os.path.join(folder, f), encoding='utf-8') as fh:
                for stem, m in json.load(fh)['models'].items():
                    out[stem] = [p['mdb'] for p in m['parts']]
    return out


def row_arg(row: str, parts: dict[str, list[str]]) -> str:
    """The plugin's row= for `row`: each slot of a generated building gets `#N`, N its part count."""
    items = []
    for item in row.split(','):
        stem = re.split('[@#]', item)[0]
        items.append(item if '#' in item or stem not in parts else f'{item}#{len(parts[stem])}')
    return ','.join(items)


def probe_args_max() -> int:
    """The autopilot's hand-over limit (tests/autopilot/probe_args.h kProbeArgsMax, its buffers' size)."""
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'probe_args.h'), encoding='utf-8') as f:
        m = re.search(r'kProbeArgsMax=(\d+);', f.read())
    if not m:
        raise SystemExit('tests/autopilot/probe_args.h: no kProbeArgsMax')
    return int(m.group(1))


def check_probe(probe: str) -> None:
    """A probe line whose arguments the autopilot cannot hand over whole stops the run before the game is touched."""
    args = probe.split(' ', 2)[2] if probe.count(' ') >= 2 else ''
    limit = probe_args_max()
    if len(args.encode()) >= limit:
        raise SystemExit(f'the probe arguments are {len(args.encode())} bytes, the autopilot hands over at most {limit - 1}')


def pilot_probe_rows(path: str) -> list[str]:
    """The autopilot log's command and probe rows (CMD probe / PROBE): what became of the request."""
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return [r for r in f.read().splitlines() if 'PROBE' in r or 'CMD probe' in r]
    except OSError:
        return [f'(no autopilot log at {path})']


def built_pack(folder: str, models: list[str]) -> tuple[str, dict[str, bytes]]:
    """(name, files) of the one pack in `folder` (its index lists every `model`.mdb, or every part's of a generated
    building: pack_parts)."""
    names = sorted(f[:-4] for f in os.listdir(folder) if f.upper().endswith('.IDX'))
    if len(names) != 1:
        raise SystemExit(f'{folder}: {len(names)} packs (.IDX) there, one wanted')
    name = names[0]
    files = {}
    for ext in ('MAC', 'RAB', 'MAD', 'IDX'):
        with open(os.path.join(folder, f'{name}.{ext}'), 'rb') as f:
            files[f'{name}.{ext}'] = f.read()
    listed = map_pack_index.read(files[f'{name}.IDX'])
    parts = pack_parts(folder)
    for model in models:
        for mdb in parts.get(model, [f'{model}.mdb']):
            if ('mb', mdb) not in listed:
                raise SystemExit(f'{name}.IDX does not list {mdb}: --b / --row must name its models')
    return name, files


def collect_shots(rows: list[str], folder: str) -> list[str]:
    """The photos the run logged (`CAMERA photo <path> (WxH)` after each `SWOBJ tag=shot`) moved into `folder` as
    <label>-<slot>-<stem>.png; the rows with their paths rewritten."""
    import building_shots
    os.makedirs(folder, exist_ok=True)
    _, shots = building_shots.parse(rows)
    moved = {}
    for s in shots:
        if s.photo and os.path.isfile(s.photo):
            to = os.path.join(folder, f'{s.label}-{s.slot}-{s.stem}.png')
            shutil.move(s.photo, to)
            moved[s.photo] = to
    out = []
    for r in rows:
        for a, b in moved.items():
            r = r.replace(f'CAMERA photo {a} (', f'CAMERA photo {b} (')
        out.append(r)
    return out


def judge_shots(rows: list[str], pack_dir: str, folder: str, row: list[tuple[str, float]]) -> bool | str:
    """The shots judged (building_shots.judge): True, False, or what made them void (all else right; not a pass). FAIL unless every slot's surveys / shots / photos of every stage are
    there and every slot is ok; what is missing listed."""
    import building_shots
    report = building_shots.judge_pack(rows, pack_dir, folder, row)   # no probe data: FAIL with the reason, no judge
    with open(os.path.join(folder, 'report.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(report, f, indent=1)
    for what in report.get('missing', []):
        print(f'shots missing: {what}')
    for slot, e in sorted(report['slots'].items()):
        if 'error' in e:
            print(f'shots slot {slot}: {e["error"]}')
            continue
        sv, ph = e['survey'], e['photo']
        print(f'shots slot {slot} {e["stem"]} yaw {e["yaw"]:g}: collision {sv["verdict"]} (best {sv["best"]}, lead {sv["lead"]}, '
              f'IoU {sv["expected_iou"]}), picture {ph["verdict"]}' +
              (f' (best {ph["best"]}, lead {ph["lead"]}, IoU {ph["expected_iou"]}, roof clipped {ph.get("roof_clipped")})'
               if 'best' in ph else ''))
    if 'after_hit' in report:
        print('shots building 0 after the hit:', report['after_hit'])
    else:
        print('shots building 0 after the hit: no damaged survey / photo logged')
    fall = report.get('collapse')
    if fall is not None:
        print('shots building 0 storey collapse:', {k: v for k, v in fall.items() if k != 'why'})
        for w in fall['why']:
            print(f'shots storey collapse: {w}')
    for what in report.get('invalid', []):
        print(f'shots void: {what}')
    void = bool(report.get('void'))
    print(f'shots: {"PASS" if report["ok"] else "INVALID" if void else "FAIL"} ({folder})')
    return '; '.join(report['invalid']) if void else report['ok']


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


def request(o: dict, game: str) -> tuple[str, dict[str, bytes]]:
    """(the probe's line, the extra pack's files by name) for options() `o`; the game's Root.cpk read only."""
    probe = f'probe swobj n={o["n"]} d={o["d"]} models=ab thread={o["thread"]} b={o["b"]}'
    if o['pack_dir'] and not o['row'] and o['b'] in pack_parts(o['pack_dir']):
        probe += f' bparts={len(pack_parts(o["pack_dir"])[o["b"]])}'   # a generated building: its slab parts
    if o['row']:
        probe += f' row={row_arg(o["row"], pack_parts(o["pack_dir"]))} spacing={ROW_SPACING}' + (' shot=1' if o['shots'] else '')
        if len(pack_parts(o['pack_dir']).get(o['b'], [])) > 1:
            probe += f' sy={STOREY_HIT_Y:g} sr={STOREY_HIT_R:g}'
    files = {}
    if o['pack']:
        # cut from the stock map before the game is touched (Root.cpk read only): the MAC (map.mapo's collision groups
        # of the model), the RAB (its .mdb files and every texture they name), the MAD (its bodies)
        if o['pack_dir']:
            pack_name, files = built_pack(o['pack_dir'], row_stems(o['row']) if o['row'] else [o['b']])
            # the generated buildings' storeys: the probe registers them with the storey collapse
            files[f'{pack_name}.STOREYS'] = swobj_pack.storeys_file(pack_models(o['pack_dir']))
        else:
            pack_name, files = swobj_pack.NAME, swobj_pack.build(game, model=o['b'])
        probe += f' pack={pack_name} cycles={o["cycles"]}'
    check_probe(probe)
    return probe, files


def longest(o: dict) -> int:
    """Seconds the probe may take: launch and load, the scene (waits up to 60 s for the player, rays and camera, then 3 s ready),
    then 2 models x 2 rounds of settle 1.5 s, the hit 3 s, expiry up to 15 s, release 0.5 s; the memory wait up to 180 s and each
    cycle's round (the same) and the pack's close (its debris gone)."""
    return 180 + 2 * 2 * 25 + (180 + o['cycles'] * 45 if o['pack'] else 0) + (90 if o['shots'] else 0)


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
    probe, files = request(o, game)
    seconds = longest(o)
    kept = os.path.join(drive.ROOT, 'build', 'streamworld_objects.log')
    # the autopilot's log (drive.run removes it with the autopilot): its PROBE rows say what became of the request
    pilot_log = os.path.join(drive.ROOT, 'build', 'streamworld_objects_autopilot.log')
    if os.path.exists(pilot_log):
        os.remove(pilot_log)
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
                rc = drive.run(game, o['mission'], 1, seconds, pilot_log, place=(f'{crew}=Plugins/EDF6VehicleCrew.dll',),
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
    shots_ok = True
    if o['shots']:
        rows = collect_shots(rows, o['shots'])
        with open(os.path.join(o['shots'], 'swobj.log'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(rows) + '\n')
        # the whole launch's plugin log beside the photos (across the .log.1 / .log.2 rotation: launch_log.py)
        shutil.copyfile(kept, os.path.join(o['shots'], 'plugin.log'))
        shots_ok = judge_shots(rows, o['pack_dir'], o['shots'], row_items(o['row']))
    lines, ok = analyze.table(analyze.analyze(rows), f'{probe} (drive.py rc {rc}, {kept})', rc)
    if not rows:
        lines.append('no SWOBJ run in this launch\'s log; the plugin\'s SWOBJ refusals and the autopilot\'s probe rows '
                     f'({pilot_log}):')
        lines += ['  ' + r for r in launch if 'SWOBJ' in r and 'refused' in r]
        ok = False
    ok = ok and shots_ok is True
    if not ok:
        lines.append(f'the autopilot\'s probe rows ({pilot_log}):')
        lines += ['  ' + r for r in pilot_probe_rows(pilot_log)]
    print('\n'.join(lines))
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
