"""Offline, muted map-transition and streaming checks on the installed mission lists.

python tests/autopilot/streamworld_fringe_run.py build/fringe-tour --installed --rows 14,63,range:8,33,31,44,range:0
python tests/autopilot/streamworld_fringe_run.py --list --rows 14,edf41:1,range:8,place:shinjuku
python tests/autopilot/streamworld_fringe_run.py build/place --crew build/Mods/Plugins/EDF6VehicleCrew.dll --rows place:shinjuku

A place:ID first looks for an installed mission. A standalone place:ID with
no installed mission can temporarily use the project's range fixture and
local model pack, explicitly marked in the report. A numbered row never
falls back to another mission.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import time

import _paths_autopilot  # noqa: F401
import drive
import gamedir
import gamelease
import perfrun
import rootcpk
import sgo
import streamworld as sw
import streamworld_manifest as manifest
from streamworld_fringe_analyze import FAULT, analyze, lifecycle, ready

DEFAULT = '14,63,range:8,33,31,44,range:0'
LISTS = {'': '', 'range': '_EDF6TR', 'edf41': '_EDF41', 'edf41mp01': '_EDF41MP01',
         'edf41mp02': '_EDF41MP02', 'edf5': '_EDF5'}
MAP_PATH = re.compile(rb'app:/map/([a-z0-9_-]+)\.mac', re.I)
ROW = re.compile(r'(?:(range|edf41|edf41mp01|edf41mp02|edf5):)?([0-9]{1,5})')
PLACE = re.compile(r'place:([a-z0-9_]{1,31})')
KEY = re.compile(r'[A-Za-z0-9_-]+/[A-Za-z0-9_-]+')


def digest(path: Path) -> str | None:
    if not path.is_file():
        return None
    sha = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b''):
            sha.update(chunk)
    return sha.hexdigest()


def names(data: bytes) -> list[str]:
    # BVM strings are UTF-16. AC source uses the same ASCII map paths.
    return list(dict.fromkeys(m.decode('ascii').upper() for m in MAP_PATH.findall(data.replace(b'\0', b''))))


def manifest_for(directory: Path, name: str) -> dict:
    """Cross-check the header, profile and trailer before starting the game."""
    if name == sw.RANGE_MAP or name.startswith(sw.PLACE_PREFIX):
        if name.startswith(sw.PLACE_PREFIX):
            place = sw.parse_place((directory / (name + '.STREAM')).read_bytes())
            if place.base != sw.RANGE_MAP or sw.place_map(place.place) != name:
                raise ValueError(f'{name}: wrong real-world binding')
        pool = sw.parse_stream((directory / (sw.RANGE_MAP + '.STREAM')).read_bytes())
        return {'pool': pool.count, 'ring': pool.ring}
    raw = (directory / (name + '.FRINGE')).read_bytes()
    meta = manifest.inspect(name, raw)
    path = directory / (name + '.STREAM')
    if meta['kind'] == 5:
        if path.exists():
            raise ValueError(f'{name}: underground map has a surface pool')
        return {'profile': meta}
    data = path.read_bytes()
    original = data[:-manifest.TRAILER.size]
    pool = sw.parse_stream(original)
    if manifest.bind_pool(original, raw) != data:
        raise ValueError(f'{name}: pool and profile disagree')
    return {'profile': meta, 'pool': pool.count, 'ring': pool.ring}


class Catalog:
    def __init__(self, game: str, mods: Path):
        self.mods = mods
        self.game = rootcpk.Game(game)
        self.lists = {}

    def read(self, directory: str, file: str) -> bytes:
        path = self.mods / directory / file
        if path.is_file():
            return path.read_bytes()
        try:
            return self.game.read(directory, file)
        except KeyError:
            return b''

    def table(self, pack: str):
        if pack not in self.lists:
            leaf = 'MISSIONLIST' + LISTS[pack] + '.OFFLINE.LIST.SGO'
            data = self.read('MISSION', leaf)
            if not data:
                raise ValueError(f'no installed mission list {leaf}')
            self.lists[pack] = sgo.load(data=data)['table']
        return self.lists[pack]

    def resolve(self, row: str) -> dict:
        requested = row
        if row == 'range':
            row = 'range:0'
        if place := PLACE.fullmatch(row):
            name = sw.place_map(place[1])
            table = self.table('range')
            match = next((i for i, r in enumerate(table) if r[2].upper() == f'EDF6/{name}'), None)
            if match is None:
                raise ValueError(f'{name}: unknown place in the installed range pack')
            if not (self.mods / 'MAP' / (name + '.STREAM')).is_file() or not self.read(f'MISSION/EDF6/{name}', 'MISSION.AC'):
                return {'requested': row, 'mission': 'range:0', 'map': name, 'fixture': place[1],
                        'key': table[0][2], 'slot': match}
            row = f'range:{match}'
        m = ROW.fullmatch(row)
        if not m:
            raise ValueError(f'invalid mission row {row!r}')
        pack, index = m[1] or '', int(m[2])
        table = self.table(pack)
        if index >= len(table):
            raise ValueError(f'{row}: only {len(table)} entries in this pack')
        item = table[index]
        path = item[1]
        if not path.lower().startswith('app:/mission/') or not KEY.fullmatch(path[13:]):
            raise ValueError(f'{row}: invalid mission path {path!r}')
        folder = path[5:].upper()
        for file in ('MISSION.AC', 'MISSION.BVM'):
            script = self.read(folder, file)
            found = names(script)
            if found:
                break
        if len(found) != 1:
            raise ValueError(f'{row} {item[2]}: expected a playable mission with one map, found {found}')
        return {'requested': requested, 'mission': row, 'key': item[2], 'file': file, 'map': found[0]}


def prepare(game: str, mods: Path, rows: list[str], out: Path | None) -> tuple[list[dict], list[str]]:
    catalog = Catalog(game, mods)
    targets, files = [], []
    for row in rows:
        spec = catalog.resolve(row)
        if place := spec.get('fixture'):
            if out is not None:
                if len(rows) != 1:
                    raise ValueError('run an uninstalled place fixture alone, so no other mission is replaced')
                import streamworld_place
                files = streamworld_place.scenario(game, place, str(out / 'place'))
            spec.update(manifest_for(mods / 'MAP', sw.RANGE_MAP))
        else:
            try:
                spec.update(manifest_for(mods / 'MAP', spec['map']))
            except (OSError, ValueError) as e:
                if out is not None:
                    raise
                spec['unavailable'] = str(e)
        if out is not None:
            index, content = drive.mission_target(game, spec['mission'])
            if ':' in spec['mission'] and not content:
                raise ValueError(f'{row}: pack has no configured content id')
            spec.update(index=index, content=content)
        targets.append(spec)
    if out is not None:
        # An external FMB is dereferenced by the map loader itself, before
        # runtime diagnostics can report a failed pool. Catch omissions here.
        for k in range(max(t.get('pool', 0) for t in targets)):
            fmb = mods / 'MAP' / sw.file_name(k)
            if not fmb.is_file() or not fmb.stat().st_size:
                raise ValueError(f'missing streamed terrain piece {fmb.name}')
    return targets, files


def report(out: Path) -> int:
    """Review an existing launch without replacing the original measurements."""
    result = json.loads((out / 'measurements.json').read_bytes())
    text = (out / 'vehiclecrew.log').read_text(encoding='utf-8', errors='replace')
    for i, row in enumerate(result['entries']):
        target = row['target']
        file = out / f'{i:02d}-{target["map"]}.log'
        previous = row['problems']
        row.update(analyze(file.read_text(encoding='utf-8', errors='replace'), target))
        row['problems'] = list(dict.fromkeys(previous + row['problems']))
    lifecycle(result, text)
    for i, span in enumerate(result['atlas_lifetimes']):
        print(i, span, flush=True)
    path = out / 'review.json'
    path.write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(path, 'verified' if result['ok'] else 'failed', result['lifecycle_problems'])
    return int(not result['ok'])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('output', nargs='?', type=Path)
    ap.add_argument('--out', type=Path)
    ap.add_argument('--rows', default=DEFAULT, help='comma-separated zero-based rows on installed offline packs')
    ap.add_argument('--list', action='store_true', help='inspect rows without mounting or launching')
    ap.add_argument('--report', action='store_true', help='review a completed launch and its atlas releases offline')
    ap.add_argument('--stay', type=int, default=26, help='observation seconds per map once ready')
    ap.add_argument('--timeout', type=int, default=180, help='maximum entry and terrain load time per map')
    ap.add_argument('--shots', action='store_true', help='off-screen captures of the game window only')
    ap.add_argument('--ini', action='append', default=[])
    group = ap.add_mutually_exclusive_group()
    group.add_argument('--installed', action='store_true')
    group.add_argument('--crew', type=Path)
    args = ap.parse_args()
    if args.report:
        if bool(args.out) == bool(args.output) or args.list:
            ap.error('use --report with one existing output directory')
        return report((args.out or args.output).resolve())
    game = gamedir.find_or_dev()
    rows = [r.strip().lower() for r in args.rows.split(',')]
    if not all(ROW.fullmatch(r) or PLACE.fullmatch(r) or r == 'range' for r in rows):
        ap.error('expected numeric stock rows, range[:ROW], edf41:ROW, edf5:ROW or place:ID')
    if args.list:
        profile = Path(game) / 'Mods-AllForces'
        if not profile.is_dir():
            profile = Path(game) / 'Mods'
        for entry in prepare(game, profile, rows, None)[0]:
            print(json.dumps(entry, ensure_ascii=False))
        return 0
    if bool(args.out) == bool(args.output) or not (args.installed or args.crew):
        ap.error('use one output directory and --installed or --crew PATH')
    if args.crew and not args.crew.is_file():
        ap.error('missing crew DLL')
    if args.stay < 8 or args.timeout < 10:
        ap.error('allow at least 8 s to observe two wind frames and 10 s to load')
    out = (args.out or args.output).resolve()
    out.mkdir(parents=True, exist_ok=False)
    result = {'entries': [], 'targets': [], 'unrestored': [], 'rc': 1}
    with gamelease.lease(game, 'Streaming map verification'):
        if drive.game_pids():
            raise RuntimeError('another game is running')
        with drive.test_mount(game):
            mods = Path(game) / 'Mods'
            log = perfrun.plugin_log(game)
            before = {}
            mark = None
            gate = drive.Gate()

            def read() -> bytes:
                blob = perfrun.run_log(log, mark)
                if blob is None:
                    raise RuntimeError('this scene log is missing or has rotated out')
                return blob

            def tour():
                nonlocal mark
                try:
                    result['active_sha256'] = digest(plugin)
                    if result['active_sha256'] != result['crew_sha256']:
                        raise RuntimeError('active DLL differs from the requested build')
                    for number, target in enumerate(result['targets']):
                        seen = 0
                        if number:
                            mark = perfrun.log_mark(log)
                            seen = len(drive.rows(game))
                            drive.command(game, drive.next_command(target['mission'], 0), gate)
                        deadline = time.monotonic() + args.timeout
                        entered = None
                        cave = target.get('profile', {}).get('kind') == 5
                        while gate.state == drive.Gate.OPEN and time.monotonic() < deadline:
                            if not entered:
                                state = drive.entry_outcome(drive.rows(game)[seen:], number)
                                if state and state[0] == 'failed':
                                    raise RuntimeError(state[1])
                                if state:
                                    entered = state[1]
                                    wrong = drive.entry_mismatch(entered, target['index'], 0, target['content'])
                                    if wrong:
                                        raise RuntimeError(f'{target["mission"]}: {wrong}')
                            if entered:
                                text = read().decode('utf-8', 'replace')
                                if ready(text, target['map'], cave):
                                    break
                                fault = FAULT.search(text)
                                if fault:
                                    raise RuntimeError(f'{target["map"]}: {fault[0]}')
                                if not cave and re.search(r'STREAMWORLD map ' + re.escape(target['map']) +
                                                          r': [^\n]*not streamed', text):
                                    raise RuntimeError(f'{target["map"]} did not receive the expected streaming pool')
                            time.sleep(.5)
                        else:
                            raise RuntimeError(f'{target["mission"]}: no entered map with live terrain and wind')
                        print(f'{number+1}/{len(result["targets"])} {target["mission"]} {target["map"]} active', flush=True)
                        end = time.monotonic() + args.stay
                        sent = False
                        while gate.state == drive.Gate.OPEN and time.monotonic() < end:
                            if not cave and not sent and time.monotonic() >= end - min(6, args.stay / 2):
                                # The passive status request casts one ground ray. No mouse,
                                # key, warp, destruction or cutscene-control commands.
                                drive.command(game, 'probe streamworld status', gate)
                                sent = True
                            time.sleep(.35)
                        if gate.state != drive.Gate.OPEN:
                            raise RuntimeError('observation interrupted')
                        data = read()
                        (out / f'{number:02d}-{target["map"]}.log').write_bytes(data)
                        observed = analyze(data.decode('utf-8', 'replace'), target)
                        result['entries'].append(dict(target=target, entered=entered, **observed))
                        print('verified' if not observed['problems'] else observed['problems'], flush=True)
                        with (out / 'vehiclecrew.log').open('ab') as f:
                            f.write(data)
                        mark = perfrun.log_mark(log)
                except Exception as exc:
                    result['error'] = str(exc)

            try:
                targets, files = prepare(game, mods, rows, out)
                result['targets'] = targets
                plugin = mods / 'Plugins' / 'EDF6VehicleCrew.dll'
                if args.crew:
                    files.append(f'{args.crew.resolve()}=Plugins/EDF6VehicleCrew.dll')
                elif not plugin.is_file():
                    raise FileNotFoundError(plugin)
                result['crew_sha256'] = digest(args.crew or plugin)
                result['source'] = 'installed' if args.installed else 'temporary'
                paths = ['Plugins/EDF6VehicleCrew.ini', 'Plugins/EDF6VehicleCrew.dll',
                         *('Plugins/' + drive.NAME + ext for ext in (*drive.SESSION_EXTS, '.session.json')),
                         *(item.partition('=')[2] for item in files)]
                before = {key: digest(mods / key) for key in dict.fromkeys(paths)}
                settings = ('Debug=1', 'GpuFxProbe=1', 'PerfProbe=0', 'WindSound=1',
                            'TerrainDestruction=1', 'StreamWorldProps=1', *args.ini)
                result['ini'] = settings
                mark = perfrun.log_mark(log)
                result['rc'] = drive.run(game, targets[0]['mission'], 0, (args.timeout + args.stay + 30) * len(targets),
                                         str(out / 'autopilot.log'), extra=('running',), place=tuple(files), ini=settings,
                                         during=tour, gate=gate, nudge=False, audible=False,
                                         shots=str(out / 'shots') if args.shots else None, every=8)
            except (Exception, SystemExit) as exc:
                result['error'] = str(exc)
            finally:
                if mark is not None:
                    tail = perfrun.run_log(log, mark) or b''
                    with (out / 'vehiclecrew.log').open('ab') as f:
                        f.write(tail)
                    if error := FAULT.search(tail.decode('utf-8', 'replace')):
                        result.setdefault('error', error[0])
                result['unrestored'] = [path for path, previous in before.items() if digest(mods / path) != previous]
                result['game_running'] = bool(drive.game_pids())
                result['placed_files_remaining'] = drive.anything_left(game)
                archive = out / 'vehiclecrew.log'
                lifecycle(result, archive.read_text(encoding='utf-8', errors='replace') if archive.exists() else '')
                (out / 'measurements.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(out / 'measurements.json', result.get('error', ''), flush=True)
    return int(not result['ok'])


if __name__ == '__main__':
    raise SystemExit(main())
