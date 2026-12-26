"""Background Steel Tide benchmark. Restores the current install after each run."""
import argparse
import hashlib
import json
import re
from pathlib import Path
import time

import _paths  # noqa: F401
import combined_arms_mission as ca
import drive
import edf41_objects
import fortress_aa
import gamelease
import make_land_battleship
import gamedir
import perfrun
import perf_report
import rootcpk
import steel_tide
import steel_airfield


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.exists() else None


def burrow_scene():
    """Isolate six native ants and the deployment trigger, without vehicle or fleet combat."""
    base = steel_tide
    name, rescue, _ = next(row for row in ca.FRIENDLY_VEHICLES if row[2])
    field = base.Field(lambda x, z: 0.)
    field.point('player', -60, -420, 14.)
    field.point(name, 120, -3260, 17.5)
    events = ['Wait(1.0f);']
    for i, kind in enumerate((base.ANT, base.RED, 'giantant04') * 2):
        # Ground units fall onto the actual map; initial height deliberately clears the rolling field.
        point = field.point(f'probe{i}', -68 + 8*(i%3), -370+12*(i//3), 18., False)
        events.append(f'CreateEnemy("{point}", "{base.asset(kind)}", 1.0f, true);')
        events.append('Wait(0.45f);')
    events.append('Wait(300.0f);')
    source = base.SCRIPT.replace('@map', base.PLAIN).replace('@budget', '').replace('@declarations', '').replace('@reserves', '')
    source = source.replace('@vehicles', f'Object rescue = CreateFriend("{name}", "{rescue}", 1.0f, false).SetTeamID(TEAM_ID_NEUTRAL);')
    source = source.replace('@events', '\n    '.join(events))
    preload = (rescue, base.asset(base.ANT), base.asset(base.RED), base.asset('giantant04'))
    source = source.replace('@preload', '\n    '.join(f'Preload("{p}", -1);' for p in preload))
    return {ca.SCRIPT: source.encode('utf-8-sig'), ca.POINTS: field.encode()}


def record_load(out, run):
    """Keep context for comparisons. Never remove a slow frame or change a pass result."""
    machine = run.get('machine')
    cpu = run.get('windows', {}).get('cpu')
    if not machine or not cpu or cpu[1] <= cpu[0]:
        return
    try:
        total = perf_report.read_cpu(out/'cpu.txt').get('total')
        if total is not None:
            game = total / (cpu[1] - cpu[0]) / 1000
            machine['game_cores'] = round(game, 2)
            machine['other_cores'] = round(machine['busy_cores'] - game, 2)
    except OSError:
        pass
    # Autopilot times are relative to process launch. Include loading,
    # diagnostics and shutdown, and label this separately from CPU timing.
    try:
        with (out/'autopilot.log').open(encoding='utf8', errors='replace') as log:
            lowest = min((int(m[1]) for line in log
                          if (m := re.search(r'\bmachine ram free (\d+) /', line))), default=None)
        if lowest is not None:
            machine['run_min_free_mb'] = lowest
    except OSError:
        pass


def summarize(out):
    """Only complete five-second periods in the CPU sample, not menu/loading or stack collection."""
    run = json.loads((out/'run.json').read_text(encoding='utf8'))
    if 'cpu' not in run.get('windows', {}):
        return None
    begin, end = run['windows']['cpu']
    def seconds(stamp):
        lt = time.localtime(stamp)
        return lt.tm_hour*3600+lt.tm_min*60+lt.tm_sec+stamp%1
    base = seconds(begin)
    period = re.compile(r'^\[(\d+):(\d+):([\d.]+)\] PERF90 frames=(\d+) late=(\d+) p50=([\d.]+) p95=([\d.]+) p99=([\d.]+) max=([\d.]+)')
    previous = None
    rows = []
    with (out/'vehiclecrew.log').open(encoding='utf8', errors='replace') as log:
        for line in log:
            m = period.match(line)
            if not m:
                continue
            hh, mm, ss, count, late, p50, p95, p99, worst = map(float, m.groups())
            elapsed = (hh*3600+mm*60+ss-base+43200)%86400-43200
            if previous is not None and 0 <= previous < elapsed <= end-begin:
                dt = elapsed-previous
                rows.append(dict(end_s=round(elapsed+begin-run['deployed'], 2), seconds=round(dt, 3),
                                 frames=int(count), fps=round(count/dt, 2), late=int(late), p50=p50,
                                 p95=p95, p99=p99, worst=worst))
            previous = elapsed
    if not rows:
        return None
    frames = sum(r['frames'] for r in rows)
    result = dict(seconds=round(sum(r['seconds'] for r in rows), 3),
                  fps=round(frames/sum(r['seconds'] for r in rows), 2), min_fps=min(r['fps'] for r in rows),
                  missed_pct=round(100*sum(r['late'] for r in rows)/frames, 2),
                  worst_ms=max(r['worst'] for r in rows),
                  passed_periods=sum(r['fps']>=90 and 100*r['late']<=r['frames'] for r in rows), periods=len(rows))
    (out/'budget.json').write_text(json.dumps(dict(result, windows=rows), indent=2), encoding='utf8')
    return result


def _phase_budgets(windows, scopes):
    """Group by report end since deployment. The five simulation scopes
    are per fixed step, the two recording scopes per drawn frame. Their
    wall times include waits. Never add concurrent render-thread replay.
    """
    phases = []
    for lo, hi in ((0, 65), (65, 142), (142, 205), (205, None)):
        def inside(seconds):
            return lo < seconds and (hi is None or seconds <= hi)
        selected = [w for w in windows if inside(w['end_s'])]
        if not selected:
            continue
        frames = sum(w['frames'] for w in selected)
        ms = sum(w['ms'] for w in selected)
        phase = dict(after_s=lo, through_s=hi, periods=len(selected), frames=frames,
                     fps=round(1000*frames/ms, 2), missed_pct=round(100*sum(w['late'] for w in selected)/frames, 2),
                     catchup_frames=sum(w['catchup'] for w in selected),
                     passed_periods=sum(w['passed'] for w in selected))
        phases.append(phase)
        samples = [row for seconds, row in scopes if inside(seconds)]
        if not samples:
            continue
        drawn, steps, *totals = map(sum, zip(*samples))
        if not drawn or not steps:
            continue
        step = sum(totals[:5])/steps
        draw = sum(totals[5:])/drawn
        phase['main_thread'] = dict(
            frames=int(drawn), steps=int(steps),
            ms_per_step=dict(zip(('ai', 'pre', 'physics', 'objects', 'camera'),
                                 (round(t/steps, 4) for t in totals[:5]))),
            step_ms=round(step, 4), recording_ms=round(draw, 4),
            projected_ms_per_second_at_170=round(59.94*step + 170*draw, 2))
    return phases


def summarize170(out):
    """Use measured input intervals and unrounded miss counts, never the 90 Hz histogram."""
    run = json.loads((out/'run.json').read_text(encoding='utf8'))
    if 'cpu' not in run.get('windows', {}):
        return None
    start, end = run['windows']['cpu']
    local = time.localtime(start)
    # Logs use the capture machine's local clock. Analysis may run in a different time zone.
    base = run.get('start_tod', local.tm_hour*3600 + local.tm_min*60 + local.tm_sec + start%1)
    line = re.compile(r'^\[(\d+):(\d+):([\d.]+)\] PERF170 frames=(\d+) late=(\d+) elapsed_ms=([\d.]+) '
                      r'stepped=(\d+) late_stepped=(\d+) stepped_ms=([\d.]+) catchup=(\d+) max=([\d.]+)')
    hud = re.compile(r'^\[(\d+):(\d+):([\d.]+)\] PERFHUD frames=(\d+) steps=(\d+) calls [\d/]+ '
                     r'ms ([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)')
    rows, scopes = [], []
    previous = None
    with (out/'vehiclecrew.log').open(encoding='utf8', errors='replace') as log:
        for raw in log:
            m = line.match(raw)
            if not m:
                if sample := hud.match(raw):
                    h, minute, seconds, *values = map(float, sample.groups())
                    elapsed = (h*3600+minute*60+seconds-base+43200)%86400-43200
                    if 0 <= elapsed <= end-start:
                        scopes.append((elapsed+start-run['deployed'], values))
                continue
            h, minute, seconds, count, late, ms, stepped, missed, step_ms, catchup, worst = map(float, m.groups())
            elapsed = (h*3600+minute*60+seconds-base+43200)%86400-43200
            if previous is not None and 0 <= previous < elapsed <= end-start and count and ms:
                if not (0 <= missed <= stepped <= count and 0 <= late-missed <= count-stepped
                        and catchup <= stepped and 0 <= step_ms <= ms):
                    raise ValueError(f'inconsistent frame counters at {elapsed}')
                rows.append(dict(end_s=round(elapsed+start-run['deployed'], 2), frames=int(count), late=int(late),
                                 ms=ms, fps=round(1000*count/ms, 3), stepped=int(stepped), late_stepped=int(missed),
                                 stepped_ms=step_ms, catchup=int(catchup), worst=worst,
                                 passed=count*1000 >= 170*ms and 100*late <= count))
            previous = elapsed
    if not rows:
        return None
    def total(field):
        return sum(r[field] for r in rows)
    def pct(misses, frames):
        return round(100*misses/frames, 2) if frames else None
    frames, ms, late = total('frames'), total('ms'), total('late')
    stepped, missed = total('stepped'), total('late_stepped')
    result = dict(frames=frames, late=late, stepped=stepped, late_stepped=missed,
                  seconds=round(ms/1000, 3), fps=round(1000*frames/ms, 2),
                  min_fps=min(r['fps'] for r in rows), worst_ms=max(r['worst'] for r in rows),
                  missed_pct=pct(late, frames), stepped_missed_pct=pct(missed, stepped),
                  render_only_missed_pct=pct(late-missed, frames-stepped), catchup_frames=total('catchup'),
                  passed_periods=sum(r['passed'] for r in rows), periods=len(rows))
    report = dict(result, windows=rows, phases=_phase_budgets(rows, scopes))
    (out/'budget170.json').write_text(json.dumps(report, indent=2), encoding='utf8')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    parser.add_argument('--warm', type=int, default=25)
    parser.add_argument('--seconds', type=int, default=150)
    parser.add_argument('--stacks', type=int, default=0)
    parser.add_argument('--ini', action='append', default=[])
    parser.add_argument('--crew-build', type=Path, help='compare a saved EDF6VehicleCrew.dll against the same companion plugins')
    parser.add_argument('--presentmon', help='Optional path to a local PresentMon executable for this game PID')
    parser.add_argument('--shots', action='store_true')
    parser.add_argument('--burrow', action='store_true')
    parser.add_argument('--audible', action='store_true', help='play the sound (default: silent); ask the user first')
    args = parser.parse_args()
    crew = (args.crew_build or Path(perfrun.DEFAULT_DLL)).resolve()
    if crew.name != 'EDF6VehicleCrew.dll' or not crew.is_file():
        parser.error('Expected an existing EDF6VehicleCrew.dll')
    # Fail before mounting: a stale build/tools DLL can replace a good
    # installed fleet and strand the benchmark before deployment.
    make_land_battleship.plugin()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    game = gamedir.find_or_dev()
    build = Path(perfrun.ROOT) / 'build'
    drive.BELOW_NORMAL = False
    launch_wait = round(perfrun.wait_quiet(), 1)  # outside the game lease and before the mission starts
    with gamelease.lease(game, 'Steel Tide 170Hz'), drive.test_mount(game):
        mods = Path(game) / 'Mods'
        if not (mods / 'MAP/AF_STEELTIDE.MAC').is_file():
            raise SystemExit('Steel Tide must already be installed')
        stock = rootcpk.Game(game)
        files = burrow_scene() if args.burrow else steel_tide.build(stock)
        map_name = f'MAP/{steel_tide.PLAIN}.MAC'
        installed_map = (mods / map_name).read_bytes()
        rebuild = not steel_airfield.aligned(installed_map)
        if rebuild:
            print('Installed airfield does not match the current mission. Building a temporary map with both navigation meshes.', flush=True)
            files.update(steel_tide.private_map(stock, mods/'MAP'))
        else:
            files.update(steel_tide.mission_units(stock))
        mission_map = files.get(map_name, installed_map)
        if not steel_airfield.aligned(mission_map):
            raise RuntimeError('aborting before launch: airfield and aircraft placement differ')
        steel_tide.verify_resources(stock, mods, files[ca.SCRIPT], files)
        files.update(fortress_aa.build(stock))
        for path, spec in fortress_aa.PORT.items():
            files[path] = fortress_aa.tune(edf41_objects.read(path), spec)
        place = list(perfrun.placements(perfrun.DEFAULT_DLL))
        # Keep every other plugin identical across a main plugin comparison.
        place[0] = f'{crew}=Plugins/EDF6VehicleCrew.dll'
        place.append(f'{build / "tools/EDF6LandBattleship.dll"}=Plugins/EDF6LandBattleship.dll')
        for dest, data in files.items():
            src = out / 'temporary' / dest
            src.parent.mkdir(parents=True, exist_ok=True)
            src.write_bytes(data)
            place.append(f'{src}={dest}')
        touched = [p.split('=', 1)[1] for p in place] + ['Plugins/EDF6VehicleCrew.ini']
        before = {p: digest(mods / p) for p in touched}
        log = perfrun.plugin_log(game)
        start = perfrun.log_mark(log)
        gate = drive.Gate()
        marks = dict(scenario='burrow' if args.burrow else 'range:8', warm=args.warm, launch_wait=launch_wait, edf_dll=str(Path(game) / 'EDF.dll'),
                     dll=perfrun.keep_symbols(str(crew), str(out)), ini=args.ini,
                     map_rebuilt=rebuild, map_sha256=hashlib.sha256(mission_map).hexdigest(),
                     installed_map_sha256=hashlib.sha256(installed_map).hexdigest(),
                     plugins={dest: digest(Path(src)) for src, _, dest in (item.partition('=') for item in place)
                              if dest.lower().endswith('.dll')})
        def measure():
            try:
                reason = perfrun.wait_next(game, 0, 0, 120, 'range:8', 1, gate)
                if reason:
                    raise RuntimeError(reason)
                marks['entered'] = time.time()
                for item in place:
                    src, _, dest = item.partition('=')
                    if digest(Path(src)) != digest(mods / dest):
                        raise RuntimeError('unexpected installed file ' + dest)
                marks['sha256'] = digest(mods / 'Plugins/EDF6VehicleCrew.dll')
                def wait_log(row, limit):
                    deadline = time.monotonic()+limit
                    while time.monotonic()<deadline and gate.state == drive.Gate.OPEN:
                        current = perfrun.run_log(log, start) or b''
                        if b'COMBINED_ARMS REFUSED' in current:
                            raise RuntimeError('mission pack mismatch, see COMBINED_ARMS REFUSED in vehiclecrew.log')
                        if row in current:
                            return True
                        time.sleep(.5)
                    return False
                if not wait_log(b'COMBINED_ARMS bound CSAR', 100):
                    raise RuntimeError('mission not ready')
                drive.command(game, 'probe mushroom protect', gate)
                drive.key(game, 'enter', 350, gate)
                if not wait_log(b'COMBINED_ARMS deployed local player', 12):
                    raise RuntimeError('deployment did not complete')
                marks['deployed'] = time.time()
                print('Measuring', marks, flush=True)
                perfrun.sample(str(out), args.warm, args.seconds, args.stacks, 3, marks, args.presentmon, fixed_start=True)
            except Exception as exc:
                marks['error'] = str(exc)
                print('measurement error', exc, flush=True)
        try:
            marks['drive_rc'] = drive.run(game, 'range:8', 1, args.warm+args.seconds+args.stacks+320,
                str(out / 'autopilot.log'), place=tuple(place), extra=('running', 'cycle 1 800'), during=measure, gate=gate,
                ini=('Debug=1', 'PerfProbe=1', *args.ini), shots=str(out/'shots') if args.shots else None,
                every=.45 if args.burrow else 15., nudge=False, audible=args.audible)
        finally:
            (out/'vehiclecrew.log').write_bytes(perfrun.run_log(log, start) or b'')
            marks['unrestored'] = [p for p in touched if digest(mods/p) != before[p]]
            record_load(out, marks)
            machine = marks.get('machine', {})
            if 'game_cores' in machine:
                marks['contention'] = perfrun.contention(marks, machine['game_cores'] * 100)
            if 'cpu' in marks.get('windows', {}):
                marks['sample_offset_s'] = round(marks['windows']['cpu'][0]-marks['deployed'], 3)
            (out/'run.json').write_text(json.dumps(marks, indent=2), encoding='utf8')
            for path in files:
                temp = out/'temporary'/path
                if digest(temp) == hashlib.sha256(files[path]).hexdigest():
                    temp.unlink()
        print(marks)
        print('90 Hz:', summarize(out))
        print('170 Hz:', summarize170(out))
        if args.presentmon:
            timing = perf_report.presentmon_summary(str(out / 'presentmon.csv'))
            print('Display:', timing or marks.get('presentmon', 'no display samples'))
            (out/'display.json').write_text(json.dumps(timing, indent=2), encoding='utf-8')
        return int(bool(marks.get('error') or marks['drive_rc'] or marks['unrestored'] or 'windows' not in marks))


if __name__ == '__main__':
    raise SystemExit(main())
