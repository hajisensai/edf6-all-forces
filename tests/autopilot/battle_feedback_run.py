"""One silent, non-benchmark run on a configured test laptop.

Keep both halves on the real combined-arms mission row. Stage only private
mission inputs on top of the installed field. Never stage maps, models,
accounts or user saves. The ordinary driver owns the journal and cleanup.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import math
import re
import sys
import tempfile
import time

import _paths_autopilot  # noqa: F401
import combined_arms_mission as ca
import combined_bench
import drive
import gamedir
import gamelease
import live_place
import make_land_battleship
import perfrun
import rootcpk
import steel_airfield
import steel_tide

ROW, DIFFICULTY = 'range:8', 1
SETTINGS = ('Enabled=1', 'Debug=1', 'D3DCalls=0', 'PerfProbe=1', 'PerfCombat=1',
            'AntBurrow=1', 'AntBurrowGround=1', 'UndergroundRecover=1', 'AirframeCoarseShape=1')
SCENES = (('burrow', 35), ('battle', 420))
AUTOPILOT = 'Plugins/EDF6Autopilot.dll'
FLEET = 'Plugins/EDF6LandBattleship.dll'
PAIR = (ca.SCRIPT, ca.POINTS)
MAP = f'MAP/{steel_tide.PLAIN}.MAC'
LOG_LOST = b'(perfrun: the log turned over'
DEPLOYED = b'COMBINED_ARMS deployed local player'
HASH = re.compile(r'[0-9a-f]{64}')


def digest(raw: bytes) -> str:
    return hashlib.sha256(raw).hexdigest()


def file_hash(path: Path) -> str | None:
    try:
        with path.open('rb') as stream:
            return hashlib.file_digest(stream, 'sha256').hexdigest()
    except FileNotFoundError:
        return None


def sources() -> dict[str, Path]:
    build = Path(perfrun.ROOT) / 'build'
    return {'Plugins/EDF6VehicleCrew.dll': Path(perfrun.DEFAULT_DLL),
            'Plugins/EDF6AutoTurret.dll': build / 'Mods/Plugins/EDF6AutoTurret.dll',
            FLEET: build / 'tools/EDF6LandBattleship.dll', AUTOPILOT: Path(perfrun.AUTOPILOT)}


def require_streamed_field(mods: Path):
    """Both scenes need STREAMWORLD live evidence. Do not launch on a plain-only install."""
    import streamworld
    import streamworld_manifest as manifest

    name = steel_tide.PLAIN
    stream = (mods / f'MAP/{name}.STREAM').read_bytes()
    fringe = (mods / f'MAP/{name}.FRINGE').read_bytes()
    manifest.inspect(name, fringe)
    pool = streamworld.pack_stream(streamworld.default_stream(streamworld.pool_count(name)))
    if stream != manifest.bind_pool(pool, fringe):
        raise ValueError(f'{name}: streaming pool and terrain profile do not match')


def prepare(game: str, mods: Path):
    # We need the installed map to match before either entry. The ant scene
    # deliberately has no battle units. For the second entry restore the
    # version-matched mission and spawn points together under the drive gate.
    require_streamed_field(mods)
    make_land_battleship.plugin()
    if not steel_airfield.aligned((mods / MAP).read_bytes()):
        raise ValueError('The installed Steel Tide airfield does not match this build')
    stock = rootcpk.Game(game)
    ants = combined_bench.burrow_scene(rows=6)
    battle = steel_tide.build(stock)
    if any(set(batch) != set(PAIR) or not all(batch.values()) for batch in (ants, battle)):
        raise ValueError('Expected a mission and its spawn points')
    for batch in (ants, battle):
        steel_tide.verify_resources(stock, mods, batch[ca.SCRIPT], batch)
    return ants, battle


def fingerprint(mods, names):
    return {name: file_hash(mods / name) for name in names}


def validate_active(mods, expected):
    for name, value in expected.items():
        if not value or file_hash(mods / name) != value:
            raise ValueError(f'Unexpected active input {name}')


def _until(game, gate, seen, seconds, condition, waiting_for, *, transition=False):
    end = time.monotonic() + seconds
    while gate.state == drive.Gate.OPEN and time.monotonic() < end:
        rows = drive.rows(game)[seen:]
        for row in rows:
            # RUNNING confirms a menu selection before the plugin has bound
            # the field. A later visit to the same row is a different scene.
            if not transition and (' CYCLE 1/1 ' in row or ' CYCLE done:' in row):
                raise RuntimeError(f'Mission left before {waiting_for}')
            if any(bad in row for bad in (*drive.ENTRY_FAILED, ' MUSHROOM QA refused', ' MUSHROOM QA protect:')):
                raise RuntimeError(f'Game refused {waiting_for}')
        match = condition(rows)
        if match:
            return match
        time.sleep(.25)
    raise RuntimeError(f'Missing {waiting_for}')


def live_exit(data):
    return bool(re.search(rb'MECHWORM release actor=player same=1 alive=1 at=\([^)]+\) measured=1 floor=', data))


def protected(row):
    match = re.search(r' MUSHROOM QA protect player=(?:0x)?([0-9a-fA-F]{1,16}) before=\S+ hp=(\d+(?:\.\d+)?)\s*$', row)
    return bool(match and int(match[1], 16) and float(match[2]) >= 200000)


def _entered(game, gate, read, seen, target):
    def ready(rows):
        result = drive.entry_outcome(rows, 0)
        if not result:
            return None
        if result[0] != 'entered':
            raise RuntimeError('Autopilot refused the mission')
        entered = result[1]
        wrong = drive.entry_mismatch(entered, target[0], DIFFICULTY, target[1])
        if wrong:
            raise RuntimeError(wrong)
        data = read()
        if b'COMBINED_ARMS REFUSED' in data:
            raise RuntimeError('The game refused the mission pack')
        if DEPLOYED in data:
            raise RuntimeError('The deployment prompt was already consumed')
        if (b'COMBINED_ARMS bound CSAR' in data and
                any(' CYCLE 0/1 entered: the mission runs (row 8)' in row for row in rows)):
            return entered
        return None

    entered = _until(game, gate, seen, 150, ready, 'protected mission and rescue aircraft')
    # Keep the entry boundary. Advancing it here could swallow a late exit.
    drive.command(game, 'probe mushroom protect', gate)
    _until(game, gate, seen, 15, lambda rows: any(map(protected, rows)), 'local mission armour')
    drive.key(game, 'enter', 350, gate)
    _until(game, gate, seen, 20, lambda _: DEPLOYED in read(), 'deployment')
    return entered


def _transition(game, gate, seen):
    # A cycle protects the save until the second mission runs. A plain
    # 'next' is rejected inside a cycle and its new entry is not protected.
    def back(rows):
        left = any(' CYCLE 1/1 left: Result_Offline skipped' in row for row in rows)
        entered = any(' CYCLE 1/1 entered: the mission runs (row 8)' in row for row in rows)
        return left and entered and any(' CYCLE done: left and entered again 1 times' in row for row in rows)
    _until(game, gate, seen, 270, back, 'protected return to the combined-arms mission', transition=True)
    boundary = len(drive.rows(game))
    drive.command(game, 'running\n' + drive.cycle_command(1, 900, False), gate)
    return boundary


def battle_signals(text: str):
    """Report what a full minute and an observed contact actually establish."""
    marker = re.compile(r'^\[(\d{2}):(\d{2}):(\d{2})\.(\d{3})\] (.*)$')
    held = re.compile(r' teams (-?\d+) on (-?\d+), flags ([0-9a-fA-F]{8}), \d+ more held since$')
    base = last = None
    day = wrong_clock = 0
    wasted, bad, unknown_flag = [], 0, 0
    for line in text.splitlines():
        if not (m := marker.match(line)):
            continue
        hh, mm, ss, ms = map(int, m.groups()[:4])
        if hh >= 24 or mm >= 60 or ss >= 60:
            wrong_clock += 1
            continue
        now = day + 1000*(hh*3600 + mm*60 + ss) + ms
        if last is not None and now < last:
            if last - now > 12*3600*1000:
                day += 86400000
                now += 86400000
            elif last - now > 1000:
                wrong_clock += 1
        body = m[5]
        last = max(now, last or 0)
        if body.startswith(DEPLOYED.decode()):
            base = now
        if base is None or not (body.startswith('WASTEDFIRE ') and ' hurt nothing' in body):
            continue
        wasted.append(now-base)
        fields = held.search(body)
        if fields is None:
            bad += 1
        elif not int(fields[3], 16) & 1:
            unknown_flag += 1
    bins = [] if base is None or wrong_clock else [0] * ((last-base)//60000)
    for ms in wasted:
        if 0 <= ms//60000 < len(bins):
            bins[ms//60000] += 1
    # The team numbers alone do not identify the dynamic relationship table.
    shapes = re.findall(r'\bAIRFRAME coarse shape=\S+ boxes=(\d+)->(\d+)\b', text)
    instances = re.findall(r'\bBODY506 airframe compound: [^\n]*\bcoarse=(?:0x)?([0-9A-Fa-f]+)\b', text)
    return dict(full_minutes=bins, held_lines=len(wasted), old_format=bad, flag_zero=unknown_flag,
                reliable_clock=not wrong_clock, below_limit=bool(sum(bins) and not bad and max(bins) < 500),
                coarse_shapes=sum(0 < int(after) <= 16 < int(before) for before, after in shapes),
                coarse_airframes=sum(int(identity, 16) != 0 for identity in instances),
                wake_rows=text.count('PERF BODIES WAKE class='), wake_faults=text.count('PERF BODIES WAKE FAULT'))


def shots(name, seconds):
    # The ant breach is short. The long battle has its own, sparser cadence.
    return range(450, seconds * 1000, 450) if name == 'burrow' else range(2000, seconds * 1000, 15000)


def _capture(game: str, mods: Path, out: Path, record: dict, temp: Path) -> int:
    ants, battle = prepare(game, mods)
    place = sources().copy()
    if not all(p.is_file() for p in place.values()):
        raise FileNotFoundError('Build both plugins, the fleet and the autopilot first')
    expected = {name: file_hash(p) for name, p in place.items()}
    expected[perfrun.INI_DEST] = digest(drive.ini_with(game, SETTINGS))
    expected[MAP] = file_hash(mods / MAP)
    for name, payload in ants.items():
        path = temp / Path(name).name
        path.write_bytes(payload)
        place[name] = path
    entries = tuple(f'{src}={name}' for name, src in place.items() if name != AUTOPILOT)
    target = drive.mission_target(game, ROW)
    if target[0] != 8 or target[1] <= 0:
        raise ValueError('Test range content is not installed')
    before = fingerprint(mods, set(expected) | set(PAIR))
    record.update(inputs=expected, engine=file_hash(Path(game)/'EDF.dll'), before=before, content=target[1])
    gate = drive.Gate()
    log = perfrun.plugin_log(game)
    first = perfrun.log_mark(log)

    def tour():
        try:
            mark, seen = first, 0

            def read():
                data = perfrun.run_log(log, mark) or b''
                if LOG_LOST in data:
                    raise RuntimeError('Missing the start of this observation')
                return data

            for k, ((name, seconds), payload) in enumerate(zip(SCENES, (ants, battle))):
                if k:
                    mark = perfrun.log_mark(log)
                    seen = len(drive.rows(game))
                    # Updating the pair is serialized against quitting. If
                    # either write fails no next mission is ever requested.
                    with gate.writing():
                        for dest in PAIR:
                            drive.replace_placed(game, dest, payload[dest])
                hashes = {path: digest(data) for path, data in payload.items()}
                validate_active(mods, expected | hashes)
                if k:
                    seen = _transition(game, gate, seen)
                entered = _entered(game, gate, read, seen, target)
                started = time.monotonic()
                pictures = {}
                rearmed = False
                # Only capture this process's client. Do not let a screenshot
                # or a subsequent write outlive the driver's session.
                for at in (*shots(name, seconds), seconds*1000):
                    while gate.state == drive.Gate.OPEN:
                        left = started + at/1000 - time.monotonic()
                        if left <= 0:
                            break
                        time.sleep(min(.5, left))
                    else:
                        raise drive.RunEnded('Observation interrupted')
                    # Only in the ant exposure: a completed worm transit takes
                    # 80% of the test soldier's HP. Restore armour once after a
                    # measured live exit. Never fix his position or change battle.
                    if name == 'burrow' and not rearmed and live_exit(read()):
                        boundary = len(drive.rows(game))
                        drive.command(game, 'probe mushroom protect', gate)
                        _until(game, gate, boundary, 10, lambda rows: any(map(protected, rows)), 'post-exit armour')
                        rearmed = True
                    if at < seconds*1000:
                        shot = out / f'{name}-{at}.png'
                        with gate.writing():
                            if not gate.started or not gate.started.hwnd:
                                raise RuntimeError('Missing game window')
                            handle = gate.started.hwnd
                        # PrintWindow can block if a window hangs. Never keep
                        # the quit/restore lock across that system call.
                        drive.shot(str(shot), handle)
                        with gate.writing():
                            if gate.started.hwnd != handle:
                                raise RuntimeError('The game window was replaced')
                            pictures[at] = file_hash(shot)
                validate_active(mods, expected | hashes)
                data = read()
                if any(' CYCLE 1/1 ' in r for r in drive.rows(game)[seen:]):
                    raise RuntimeError('The mission ended before observation completed')
                if data.count(DEPLOYED) != 1:
                    raise RuntimeError('Unexpected number of deployments')
                record['scenes'].append(dict(name=name, entered=entered, mission=hashes, rearmed=rearmed,
                                             pictures=pictures, elapsed=time.monotonic()-started))
        except (Exception, SystemExit) as exc:
            record['error'] = str(exc)

    previous = drive.BELOW_NORMAL
    drive.BELOW_NORMAL = False
    try:
        return drive.run(game, ROW, DIFFICULTY, sum(t for _, t in SCENES) + 690, str(out/'autopilot.log'),
                         place=entries, ini=SETTINGS, extra=('running', drive.cycle_command(1, 90, False)), gate=gate, during=tour,
                         calls=0, calls_upload=False, audible=False, nudge=False)
    finally:
        drive.BELOW_NORMAL = previous
        record['after'] = fingerprint(mods, before)
        record['unrestored'] = [name for name in before if record['after'][name] != before[name]]
        record['running'] = bool(drive.game_pids())
        record['journal'] = os.path.exists(drive.placed_dir(game))
        full = perfrun.run_log(log, first) or b''
        (out/'vehiclecrew.log').write_bytes(full)
        # The interval between the first capture and the actual withdraw
        # still belongs to the first scene. Keep it, including any fall.
        if len(record['scenes']) == len(SCENES):
            bounds = [m.start() for m in re.finditer(rb'(?m)^(?:\[\d\d:\d\d:\d\d\.\d{3}\] )?MISSION start:', full)]
            if len(bounds) != 2 or LOG_LOST in full:
                record['error'] = 'Incomplete mission boundaries in the full log'
            else:
                for (name, _), entry, raw in zip(SCENES, record['scenes'], (full[:bounds[1]], full[bounds[1]:])):
                    (out / (name + '.log')).write_bytes(raw)
                    entry['log'] = digest(raw)
        record['logs'] = fingerprint(out, ('vehiclecrew.log', 'autopilot.log'))


def replay(out: Path):
    """Treat the log as evidence only. Never accept names from a result file as local paths."""
    import burrow_check
    from PIL import Image, ImageStat
    data = json.loads((out/'receipt.json').read_bytes())
    problems = []
    scenes, signals = {}, {}
    full = (out/'vehiclecrew.log').read_bytes()
    auto = (out/'autopilot.log').read_bytes()
    logs_intact = (data['logs'] == {'vehiclecrew.log': digest(full), 'autopilot.log': digest(auto)}
                   and LOG_LOST not in full)
    if not logs_intact:
        problems.append('full logs missing or changed')
    deployments = full.count(DEPLOYED)
    if deployments != len(SCENES):
        problems.append(f'expected two deployments, observed {deployments}')
    rows = auto.decode('utf-8-sig', errors='replace').splitlines()
    if drive.muted_log_fault(rows):
        problems.append('no evidence of continuous mute')
    split = [n for n, row in enumerate(rows) if ' CYCLE done: left and entered again 1 times' in row]
    if len(split) != 1 or any(' CYCLE failed' in row or ' CYCLE refused' in row for row in rows):
        problems.append('missing protected mission transition')
    offset = 0
    restored = (data.get('journal') is False and data.get('running') is False and data.get('unrestored') == []
                and isinstance(data.get('before'), dict) and data['before'] == data.get('after')
                and set(data['before']) == set(sources()) | {perfrun.INI_DEST, MAP, *PAIR})
    if not restored:
        problems.append('original files or game state not restored')
    if (data.get('format') != 1 or data.get('settings') != list(SETTINGS)
            or type(data.get('driver')) is not int or data['driver'] != 0):
        problems.append('driver or settings failed')
    if 'error' in data:
        problems.append('observation aborted')
    if (set(data['inputs']) != set(sources()) | {perfrun.INI_DEST, MAP} or data['content'] <= 0
            or not all(HASH.fullmatch(v or '') for v in [data['engine'], *data['inputs'].values()])
            or data['inputs'][MAP] != data['before'][MAP] or data['before'][AUTOPILOT] is not None):
        problems.append('incomplete input identities')
    if [s['name'] for s in data['scenes']] != [name for name, _ in SCENES]:
        problems.append('missing or unordered mission')
    else:
        first, second = data['scenes']
        if first['log'] == second['log'] or any(first['mission'][p] == second['mission'][p] for p in PAIR):
            problems.append('reused scene or capture')
        for index, (s, (name, seconds)) in enumerate(zip(data['scenes'], SCENES)):
            if len(split) == 1:
                block = rows[split[0]+1:] if index else rows[:split[0]]
                entry = drive.entry_outcome(block, 0)
                armour = [row for row in block if protected(row)]
                rearmed = s.get('rearmed') is True
                if (entry != ('entered', s['entered']) or len(armour) != 1 + int(rearmed)
                        or (rearmed and (name != 'burrow' or len({r.split('player=')[1].split()[0] for r in armour}) != 1))):
                    problems.append(f'{name} autopilot receipts disagree')
            evidence = (out / (name + '.log')).read_bytes()
            if s.get('rearmed') and not live_exit(evidence):
                problems.append('armour restored without a measured live exit')
            if not full.startswith(evidence, offset):
                problems.append(f'{name} log is not part of the recorded run')
            offset += len(evidence)
            if (digest(evidence) != s['log'] or LOG_LOST in evidence or evidence.count(DEPLOYED) != 1
                    or not math.isfinite(s['elapsed']) or s['elapsed'] < seconds
                    or not all(HASH.fullmatch(s['mission'][p]) for p in PAIR)
                    or drive.entry_mismatch(s['entered'], 8, DIFFICULTY, data['content'])):
                problems.append(f'{name} mismatched capture')
                continue
            for at in shots(name, seconds):
                path = out / f'{name}-{at}.png'
                if not path.is_file() or file_hash(path) != s['pictures'].get(str(at)):
                    problems.append(f'{name} screenshot mismatch')
                    continue
                with Image.open(path) as image:
                    if (image.format != 'PNG' or min(image.size) < 240 or max(image.size) > 1280
                            or ImageStat.Stat(image.convert('L')).stddev[0] < 3):
                        problems.append(f'{name} missing or blank screen')
            text = evidence.decode('utf8', errors='replace')
            if name == 'battle':
                signals = battle_signals(text)
            scenes[name] = burrow_check.review(text, burrow=name == 'burrow')
        if offset != len(full):
            problems.append('part of the observation was dropped')
    # These are separate questions. A successful transfer, or a nonblank
    # screenshot, does not prove a swallow, a physics diagnosis or a fix.
    return dict(scope='burrow_and_worm_events', capture_ok=not problems, problems=problems, scenes=scenes,
                restored=restored, logs_intact=logs_intact, deployments=deployments,
                measurements=signals, needs_visual_review=True,
                verified=not problems and all(s['verified'] for s in scenes.values()))


def launch(out: Path):
    game = gamedir.find_or_dev()
    record = dict(format=1, settings=SETTINGS, scenes=[])
    out.mkdir(parents=True, exist_ok=False)
    try:
        with gamelease.lease(game, 'Battle feedback'), drive.test_mount(game), tempfile.TemporaryDirectory() as tmp:
            record['driver'] = _capture(game, Path(game)/'Mods', out, record, Path(tmp))
    except (Exception, SystemExit) as exc:
        record['error'] = str(exc)
    finally:
        (out/'receipt.json').write_text(json.dumps(record, indent=2), encoding='utf8')
    if 'error' in record or record.get('driver') != 0:
        print('Capture failed:', record.get('error') or 'driver rejected the run')
        return 1
    return report(out)


def report(out: Path):
    try:
        result = replay(out)
    except (OSError, ValueError, IndexError, KeyError, TypeError) as exc:
        print('Invalid capture:', exc)
        return 1
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0 if result['verified'] else 1


def parse_args(argv):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('out', type=Path, help='new job folder, or an existing local capture to review')
    p.add_argument('--report', action='store_true')
    args = p.parse_args(argv)
    if not args.report and args.out.exists():
        p.error('use --report to review existing output')
    return args


def needs_laptop(argv):
    args = parse_args(argv)
    if args.report:
        return False
    live_place.check_field_output(str(args.out))
    return True


def is_laptop_job():
    # A stale HERE override on the controller is not a job. The laptop
    # agent verifies the binary hashes before spawning this process.
    if os.environ.get(live_place.HERE) != '1':
        return False
    root = Path(perfrun.ROOT).resolve()
    try:
        spec = json.loads((root/'job.json').read_bytes())
    except (OSError, ValueError):
        return False
    args = spec.get('args') if isinstance(spec, dict) else None
    return (isinstance(args, list) and bool(args) and args[0] == 'tests/autopilot/battle_feedback_run.py'
            and args[1:] == sys.argv[1:] and root == Path.cwd().resolve())


def main(argv=None):
    args = parse_args(argv)
    if args.report:
        return report(args.out)
    # This command is for an offline laptop job only. A controller with
    # missing configuration must not quietly start EDF on the owner's PC.
    if not is_laptop_job():
        print('NOT RUN: no configured laptop accepted this diagnostic')
        return live_place.NOT_RUN
    return launch(args.out)


if __name__ == '__main__':
    # Reject an existing output directory before remote_live.localize could send its contents.
    sys.exit(live_place.run(main, __file__, launches=needs_laptop))
