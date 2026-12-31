"""Background Steel Tide benchmark. Restores the current install after each run.

The exit status measures capture validity. Read budget160.json for the 160 Hz
input interval decision, separate Present timings and every five-second row.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
from pathlib import Path
import time

import _paths  # noqa: F401
import busy_gate
import combined_arms_mission as ca
import drive
import d3d_calls_collect as records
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


def memory_context(out):
    """Run-wide observations, including loader peaks outside the scored frame windows."""
    info = {}
    low_commit = 'run_min_commit_free_mb'
    low_ram = 'run_min_free_mb'
    peak = 'game_peak_commit_mb'
    # The driver samples once a second. Loading checkpoints in the game
    # can catch a much smaller commit margin between two driver samples.
    sources = (
        ('autopilot.log', 'machine ram free', r'machine ram free (\d+) / \d+(?:, commit free (\d+) / (\d+))?',
         r'\bcommit \d+ MB \(peak (\d+)\)'),
        ('vehiclecrew.log', '] MEMORY ', r'the machine (\d+) of \d+ MB RAM free, (\d+) of (\d+) MB commit free',
         r'the game \d+ MB committed \(peak (\d+)\)'),
    )
    for name, marker, system, game in sources:
        try:
            with (out/name).open(encoding='utf8', errors='replace') as log:
                for line in log:
                    if marker not in line:
                        continue
                    if m := re.search(game, line):
                        value = int(m[1])
                        info[peak] = max(info.get(peak, value), value)
                    if not (m := re.search(system, line)):
                        continue
                    ram = int(m[1])
                    info[low_ram] = min(info.get(low_ram, ram), ram)
                    if m[2] is not None:
                        free, limit = int(m[2]), int(m[3])
                        info[low_commit] = min(info.get(low_commit, free), free)
                        for key, choose in (('run_min_commit_limit_mb', min), ('run_max_commit_limit_mb', max)):
                            info[key] = choose(info.get(key, limit), limit)
        except OSError:
            continue
    return info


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
    machine.update(memory_context(out))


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


def _phase_budgets(windows, scopes, target=170):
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
            step_ms=round(step, 4), recording_ms=round(draw, 4))
        phase['main_thread'][f'projected_ms_per_second_at_{target}'] = round(59.94*step + target*draw, 2)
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


_STAMP = re.compile(r'^\[(\d+):(\d+):([\d.]+)\] (.*)$')
_FRAME160 = re.compile(r'PERF160 frames=(\d+) late=(\d+) ticks=(\d+) hz=(\d+) stepped=(\d+) '
                       r'late_stepped=(\d+) stepped_ticks=(\d+) steps=(\d+) catchup=(\d+) max_ticks=(\d+) '
                       r'crossed=(\d+)/(\d+)/(\d+) period=(\d+)')
_PRESENT160 = re.compile(r'PERF PRESENT160 period=(\d+) presents=(\d+) gaps=(\d+) late=(\d+) gap_ticks=(\d+) '
                         r'max_ticks=(\d+) paired=(\d+) own_ticks=(\d+) prev2_ticks=(\d+) dropped=(\d+)')
_PHASES = re.compile(r'PERFHUD frames=(\d+) steps=(\d+) calls [\d/]+ '
                     r'ms ([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)')
_CPU = re.compile(r'PERF FRAME (\d+) frames split, (\d+) without a step: a frame input ([\d.]+), app ([\d.]+), '
                  r'draw ([\d.]+) \(umbra resolve [\d.]+\), steps ([\d.]+) \(([\d.]+) a step\), fence wait ([\d.]+)')
_ACTORS = re.compile(r'PERF OBJECTS enemies (\d+), player team (\d+), friends (\d+)')
_PARTICLES = re.compile(r'PERF PARTICLE (\d+) frames: (\d+) updates \([^)]*peak (\d+)/step\), (\d+) ran, (\d+) skipped '
                        r'\([^)]*\), (\d+) emitters capped')
_SWAP = re.compile(r'PERF RENDER swap chain (\d+)x(\d+) .+ samples (\d+)')
_DIRECT = re.compile(r'PRESENT12 direct (\d+)x(\d+) source_samples=(\d+) format=\d+ status=00000000 active')
_FIELD12 = re.compile(r'FIELD12 (native|shadow) attempts=(\d+) submitted=(\d+) fallback=(\d+) totalDraws=(\d+) '
                      r'totalIndices=(\d+)(?: .*)?')
_POST12 = re.compile(r'RENDER DX12 post (full|plain) frames=(\d+) native=(\d+) fallback=(\d+) '
                     r'dispatches=(\d+) scratch=\d+x\d+(?: fmt=\d+/\d+)? status=(.+) hr=([a-fA-F0-9]{8})(?: direct=([01])/([01])/([0-4]))?'
                     r'(?: draws=(\d+) privateScratch=(\d+) scratchBytes=(\d+) extent=(\d+)x(\d+))?')
_CLOUD12 = re.compile(r'GPUFX CLOUD12 view=([01]) frames=(\d+) raster=(\d+) failed=(\d+) last=(.+)')
_DIRECT_PRESENT = re.compile(r'PRESENT12 direct frames=(\d+) ring_waits=(\d+)')
_MSAA = re.compile(r'PERF MSAA requested=(\d+) original=(\d+) actual=(\d+) quality=(\d+)')


def parse_surface(value):
    match = re.fullmatch(r'([1-9][0-9]{1,4})x([1-9][0-9]{1,4})x(1|2|4|8|16|32)',value)
    if not match:
        raise argparse.ArgumentTypeError('expected WIDTHxHEIGHTxSAMPLES, for example 3840x2160x8')
    return tuple(map(int,match.groups()))


def launch_surface(text, expected):
    """Verify startup logging before deployment, never change desktop resolution or in-game settings."""
    primary, swaps = set(),set()
    for raw in text.splitlines():
        m = _STAMP.match(raw)
        if not m:
            continue
        body = m.groups()[-1]
        for pattern,observed in ((_DIRECT,primary),(_SWAP,swaps)):
            if hit := pattern.fullmatch(body):
                observed.add(tuple(map(int,hit.groups())))
    expected = tuple(expected)
    if (not swaps or primary and swaps!={(*expected[:2],1)} or (primary or swaps)!={expected}):
        raise RuntimeError(f'render surface mismatch: expected {expected}, source {primary}, swap chain {swaps}')


def _budget160(match, end_s):
    """Compare integer ticks with no rounding at the 160 Hz or 1% boundary."""
    (count, late, ticks, hz, stepped, step_late, step_ticks, steps, catchup,
     worst, game, fence, tail, seq) = map(int, match.groups())
    if not (hz > 0 and ticks > 0 and count > 0 and 0 <= step_late <= min(late, stepped)
            and 0 <= late-step_late <= count-stepped and catchup <= stepped and steps >= stepped+catchup
            and 0 <= step_ticks <= ticks and 0 < worst <= ticks <= worst*count and game+fence+tail <= late
            and bool(late) == (worst*160 > hz)):
        raise ValueError(f'inconsistent PERF160 counters in period {seq}')
    return dict(period=seq, end_s=round(end_s, 3), frames=count, late=late, ticks=ticks, hz=hz,
                ms=ticks*1000/hz, fps=round(count*hz/ticks, 3), stepped=stepped, late_stepped=step_late,
                stepped_ticks=step_ticks, stepped_ms=step_ticks*1000/hz, steps=steps, catchup=catchup,
                worst_ticks=worst, worst=worst*1000/hz, crossed=dict(game=game, fence=fence, tail=tail,
                unknown=late-game-fence-tail), passed=count*hz >= 160*ticks and late*100 <= count)


def _evidence(row, body):
    if m := _PRESENT160.fullmatch(body):
        seq, count, gaps, late, ticks, worst, paired, own, prev2, dropped = map(int, m.groups())
        if not (seq == row['period'] and late <= gaps <= count and paired <= count and worst <= ticks <= worst*gaps
                and 'present' not in row and bool(late) == (worst*160 > row['hz'])):
            raise ValueError(f'inconsistent PERF PRESENT160 counters in period {seq}')
        row['present'] = dict(presents=count, gaps=gaps, late=late, ticks=ticks, worst_ticks=worst, paired=paired,
                              own_ticks=own, prev2_ticks=prev2, dropped=dropped,
                              fps=round(gaps*row['hz']/ticks, 3) if ticks else None,
                              passed=bool(ticks and gaps and not dropped and gaps*row['hz'] >= 160*ticks and late*100 <= gaps))
    elif m := _CPU.match(body):
        frames, idle, *times = m.groups()
        row['cpu'] = dict(frames=int(frames), render_only=int(idle), **dict(zip(
            ('input_ms', 'app_ms', 'draw_ms', 'simulation_ms', 'step_ms', 'fence_ms'), map(float, times))))
    elif m := _ACTORS.fullmatch(body):
        row['objects'] = dict(zip(('enemies', 'player_team', 'friends'), map(int, m.groups())))
    elif m := _PARTICLES.fullmatch(body):
        frames, total, peak, ran, skipped, capped = map(int, m.groups())
        if total != ran + skipped:
            raise ValueError(f'inconsistent particle counters in period {row["period"]}')
        row['particles'] = dict(frames=frames, total=total, peak=peak, ran=ran, skipped=skipped, capped=capped)
    elif body.startswith('PERF LATENCY '):
        row['latency'] = {k: float(v) for k, v in re.findall(r'(\w+)=([-\d.]+)', body)}


def _totals160(rows, hz):
    def total(field):
        return sum(row[field] for row in rows)
    def pct(part, count):
        return round(100*part/count, 3) if count else None
    frames, ticks, late, stepped, missed = map(total, ('frames', 'ticks', 'late', 'stepped', 'late_stepped'))
    summary = dict(frames=frames, ticks=ticks, hz=hz, seconds=round(ticks/hz, 4),
                   fps=round(frames*hz/ticks, 3), min_fps=min(r['fps'] for r in rows),
                   late=late, missed_pct=pct(late, frames), worst_ms=round(max(r['worst'] for r in rows), 4),
                   stepped=stepped, late_stepped=missed, stepped_missed_pct=pct(missed, stepped),
                   render_only_missed_pct=pct(late-missed, frames-stepped), catchup_frames=total('catchup'),
                   steps=total('steps'), steps_per_s=round(total('steps')*hz/ticks, 3),
                   passed_periods=sum(r['passed'] for r in rows), periods=len(rows))
    summary['crossed'] = {k: sum(r['crossed'][k] for r in rows) for k in rows[0]['crossed']}
    if all('present' in r for r in rows):
        p = {k: sum(r['present'][k] for r in rows) for k in
             ('presents', 'gaps', 'late', 'ticks', 'paired', 'own_ticks', 'prev2_ticks', 'dropped')}
        p['fps'] = round(p['gaps']*hz/p['ticks'], 3) if p['ticks'] else None
        p['missed_pct'] = pct(p['late'], p['gaps'])
        p['passed_periods'] = sum(r['present']['passed'] for r in rows)
        for name in ('own', 'prev2'):
            p[name+'_ms'] = round(1000*p[name+'_ticks']/hz/p['paired'], 4) if p['paired'] else None
        summary['present'] = p
    if all('particles' in r for r in rows):
        summary['particles'] = {k: sum(r['particles'][k] for r in rows) for k in ('total', 'ran', 'skipped', 'capped')}
        summary['particles']['peak'] = max(r['particles']['peak'] for r in rows)
    if all('objects' in r for r in rows):
        summary['peak_objects'] = {k: max(r['objects'][k] for r in rows) for k in rows[0]['objects']}
    if all('cpu' in r for r in rows):
        samples = [r['cpu'] for r in rows]
        count = sum(sample['frames'] for sample in samples)
        if count:
            summary['cpu'] = {key: round(sum(s['frames']*s[key] for s in samples)/count, 4)
                              for key in ('input_ms', 'app_ms', 'draw_ms', 'simulation_ms', 'fence_ms')}
            summary['cpu']['frames'] = count
            # PERF FRAME excludes >1 s hitches. The deadline counter never
            # excludes a frame. Don't combine the two denominators.
            if count == frames and summary['steps']:
                summary['cpu']['step_ms'] = round(sum(s['frames']*s['simulation_ms'] for s in samples)/summary['steps'], 4)
    return summary


def summarize160(out):
    """A separate QPC measurement. PERF170 cannot distinguish 6.0 ms from 6.5 ms."""
    run = json.loads((out/'run.json').read_text(encoding='utf8'))
    if 'cpu' not in run.get('windows', {}):
        return None
    start, end = run['windows']['cpu']
    local = time.localtime(start)
    base = run.get('start_tod', local.tm_hour*3600+local.tm_min*60+local.tm_sec+start%1)
    rows, scopes, surfaces, msaa, issues = [], [], [], [], []
    direct, submitted, waits = [], 0, 0
    cloud = dict(groups=0, frames=0, raster=0, failed=0)
    cloud_errors = set()
    post = {}
    post_errors = set()
    fields = {}
    primer_actors, primer_samples = set(), {}
    model_log, colour_log, other_passes = [], [], []
    surface_trial = bool(run.get('measure_surface'))
    direct_post_observed = set()
    previous = row = None
    with (out/'vehiclecrew.log').open(encoding='utf8', errors='replace') as log:
        for raw in log:
            if not (m := _STAMP.match(raw)):
                continue
            h, minute, seconds, body = m.groups()
            elapsed = (int(h)*3600+int(minute)*60+float(seconds)-base+43200)%86400-43200
            rel = elapsed+start-run['deployed']
            if body.startswith('PERF SURFACE '):
                surface_trial = True
            if body.startswith(('UI12 ','MESHCOLOR12 ')):
                other_passes.append(body)
            if body.startswith('MESH12 '):
                model_log.append(body)
            if body.startswith(('FIELDCOLOR12 batch','FIELDCOLOR12 resources=','FIELD12 pass=1 ')):
                colour_log.append(body)
            if run.get('primer_frame') and body.startswith(('PERF PRIMERDEATH ','PERF PRIMERMOTION ')):
                data = dict(re.findall(r'\b(\w+)=(\S+)',body))
                if body.startswith('PERF PRIMERDEATH '):
                    ids = data.get('bodies','').split(',')
                    if data.get('parts')=='8' and len(ids)==8:
                        primer_actors.add((data.get('owner'),data.get('mark'),ids[0]))
                elif 'lookahead' in data:
                    key = (data.get('owner'),data.get('mark'),data.get('first_body'))
                    if key in primer_actors and data.get('age')=='0' and data.get('live')=='FF':
                        primer_samples[key] = data['lookahead']
            if body.startswith('PERF160 '):
                if not (matched := _FRAME160.fullmatch(body)):
                    raise ValueError('malformed PERF160 row')
                row = None
                if previous is not None and 0 <= previous < elapsed <= end-start:
                    row = _budget160(matched, rel)
                    if not 4.75 <= elapsed-previous <= 5.25:
                        issues.append(f'period {row["period"]}: unexpected report interval')
                    if rows and row['period'] != rows[-1]['period']+1:
                        issues.append('missing or duplicate interval')
                    rows.append(row)
                previous = elapsed
            elif body.startswith(('FIELD12 native attempts=', 'FIELD12 shadow attempts=')):
                match = _FIELD12.fullmatch(body)
                if match is None:
                    issues.append('malformed native terrain counters')
                    continue
                name = match[1]
                attempts, successful, fallback, draws, indices = map(int, match.groups()[1:])
                last = fields.get(name,{})
                if (attempts <= last.get('attempts',0) or successful + fallback != attempts or
                        successful < last.get('submitted',0) or fallback < last.get('fallback',0) or
                        draws < last.get('draws',0) or indices < last.get('indices',0) or
                        not (bool(successful)==bool(draws)==bool(indices))):
                    issues.append('inconsistent native terrain counters')
                counts = dict(attempts=attempts, submitted=successful, fallback=fallback,
                              draws=draws, indices=indices)
                totals = dict(re.findall(r'\b(seenDraws|seenIndices|totalDirect)=(\d+)',body))
                if 'totalDirect' in totals:
                    counts['direct'] = int(totals['totalDirect'])
                    if not last.get('direct',0) <= counts['direct'] <= successful:
                        issues.append('invalid direct depth count')
                # The application must consume the returned depth with its own D3D11 view.
                # A direct DX12 write to the same DSV leaves stale hardware occlusion state.
                copies = dict(re.findall(r'\b(totalPaired|totalDepthBytes|pairedDepth|depthCopies|depthBytes)=(\d+)',body))
                if copies:
                    paired, transferred, is_pair, moves, size = (
                        int(copies.get(k,-1)) for k in ('totalPaired','totalDepthBytes','pairedDepth','depthCopies','depthBytes'))
                    done = successful-last.get('submitted',0)
                    if (len(copies)!=5 or counts.get('direct')!=0 or is_pair not in (0,1) or
                            not 0<=paired-last.get('paired',0)<=done or paired>successful or
                            transferred<last.get('depth_copy_bytes',0) or
                            (done>0 and transferred==last.get('depth_copy_bytes',0)) or
                            (done==0 and transferred!=last.get('depth_copy_bytes',0)) or
                            (moves==0 and size!=0) or
                            (moves and (moves!=(2 if is_pair else 4) or size<=0 or size%(moves*4)))):
                        issues.append('inconsistent isolated depth transfer counters')
                    counts.update(paired=paired,depth_copy_bytes=transferred)
                elif 'paired' in last:
                    issues.append('missing isolated depth transfer counters')
                if 'seenDraws' in totals or 'seenIndices' in totals:
                    seen, all_indices = int(totals.get('seenDraws',0)), int(totals.get('seenIndices',0))
                    if (seen < max(1,draws,last.get('seen_draws',0)) or
                            all_indices < max(1,indices,last.get('seen_indices',0))):
                        issues.append('invalid field draw denominator')
                    else:
                        counts.update(seen_draws=seen, seen_indices=all_indices,
                                      draw_share_pct=round(100*draws/seen,4),
                                      index_share_pct=round(100*indices/all_indices,4))
                fields[name] = counts
            elif body.startswith(('RENDER DX12 post full ', 'RENDER DX12 post plain ')):
                match = _POST12.fullmatch(body)
                if not match:
                    post_errors.add('malformed counters')
                    continue
                name = match[1]
                frames, native, fallback, groups = map(int, match.groups()[1:5])
                if (native + fallback != frames or not frames or
                        frames <= post.get(name, {}).get('frames', 0)):
                    post_errors.add('inconsistent counters')
                if fallback or not native or match[6] != 'active' or int(match[7], 16):
                    post_errors.add('fallback')
                connections = tuple(map(int,match.groups()[7:10])) if match[8] is not None else None
                info = dict(frames=frames,native=native,fallback=fallback,dispatches=groups,last_shared=connections)
                if match[11] is not None:
                    draws,private,total,w,h = map(int,match.groups()[10:15])
                    sw,sh = map(int,re.search(r'\bscratch=(\d+)x(\d+)',body).groups())
                    if (not connections or connections[2] or draws!=1 or not 1<=w<=16384 or not 1<=h<=16384 or
                            name=='full' and (min(w,h)<128 or not w//2<=sw<=16384 or not h//2<=sh<=16384)):
                        post_errors.add('invalid post handoff')
                    # Three downsampling steps, two three-step bloom passes, a
                    # further reduction, crop and adaptation. End with an RTV draw.
                    count = size = 0
                    if name=='full':
                        count = 12
                        x,y = w//64,h//64
                        while x>1 or y>1:
                            x,y = (x+7)//8,(y+7)//8
                            count += 1
                        size = 8*(2*sw*sh + sum(min(sw,(w+k-1)//k)*min(sh,(h+k-1)//k) for k in (2,4)))
                    if groups!=count or total!=size or private!=(4 if name=='full' else 0):
                        post_errors.add('invalid post scratch allocation or plan')
                    info.update(draws=draws,private_scratch=private,scratch_bytes=total,extent=[w,h])
                elif not (2 <= groups <= 18 if name == 'full' else groups == 1):
                    post_errors.add('invalid dispatch count')
                if post.get(name) and ('draws' in post[name])!=('draws' in info):
                    post_errors.add('inconsistent post path')
                if name == 'full':
                    direct_post_observed.add((connections,'draws' in info))
                post[name] = info
            elif body.startswith('GPUFX CLOUD12 '):
                match = _CLOUD12.fullmatch(body)
                if match is None:
                    cloud_errors.add('malformed counters')
                    continue
                eye, frames, raster, failures = map(int, match.groups()[:4])
                if not 0 < frames <= 600 or raster + failures > frames:
                    cloud_errors.add('inconsistent counters')
                if failures:
                    cloud_errors.add('fallback')
                # Startup and first-error lines overlap the following 600-frame
                # group. Count completed groups only, even across the warm-up.
                if frames == 600:
                    cloud['groups'] += 1
                    cloud['frames'] += frames
                    cloud['raster'] += raster
                    cloud['failed'] += failures
                    if raster != frames:
                        cloud_errors.add('incomplete raster coverage')
            elif match := _DIRECT.fullmatch(body):
                direct.append(tuple(map(int, match.groups())))
            elif match := _DIRECT_PRESENT.fullmatch(body):
                submitted, waits = map(int, match.groups())
            elif body.startswith('PRESENT12 submission failed'):
                issues.append('native D3D12 submission failed')
            elif match := _SWAP.fullmatch(body):
                surfaces.append(tuple(map(int, match.groups())))
            elif body.startswith('PERF MSAA '):
                if match := _MSAA.fullmatch(body):
                    msaa.append(tuple(map(int, match.groups())))
                else:
                    issues.append('invalid MSAA measurement: ' + body[:150])
            elif sample := _PHASES.fullmatch(body):
                if 0 <= elapsed <= end-start:
                    scopes.append((rel, list(map(float, sample.groups()))))
            elif row is not None and body.startswith('PERF '):
                _evidence(row, body)
    if not rows:
        return None
    hz = rows[0]['hz']
    if any(r['hz'] != hz for r in rows):
        raise ValueError('QPC frequency changed during the capture')
    result = _totals160(rows, hz)
    requested = run.get('requested_msaa')
    requests = [v.strip().lower() for v in run.get('ini', []) if v.partition('=')[0].strip().lower() == 'perfmsaa']
    if requested is not None:
        if (requested not in (4, 8) or len(msaa) != 1 or msaa[0][:3] != (requested, 8, requested)
                or requests != [f'perfmsaa={requested}'] or not surfaces or any(surface[2] != requested for surface in surfaces)):
            issues.append('MSAA request, observed creation and swap chain differ')
    elif msaa or requests:
        issues.append('MSAA override without --msaa')
    if run.get('error') or run.get('drive_rc', 0) or run.get('unrestored'):
        issues.append('run, exit or restoration failed')
    if not surfaces or len(set(surfaces)) != 1:
        issues.append('missing or inconsistent swap chain')
    if result['seconds'] < end-start-10.5:
        issues.append('incomplete sample coverage')
    if not result.get('present') or result['present']['dropped'] or not result['present']['paired']:
        issues.append('missing or dropped Present measurements')
    if not result.get('peak_objects') or not all(result['peak_objects'][k] for k in ('enemies', 'friends')):
        issues.append('missing active battle population')
    if not result.get('particles') or not result['particles']['total']:
        issues.append('missing native particle evidence')
    if not all(r.get('cpu') and r['steps'] for r in rows):
        issues.append('missing simulation timing')
    if run.get('scenario') != 'range:8':
        issues.append('not the full Steel Tide scenario')
    if not run.get('sha256') or run.get('sha256') != run.get('plugins', {}).get('Plugins/EDF6VehicleCrew.dll'):
        issues.append('measured plugin differs from the tested build')
    if (primer := run.get('primer_pose')) is not None:
        import stage_steel_primer
        frame = run.get('primer_frame',False)
        lookahead = run.get('primer_lookahead',False)
        distance = run.get('primer_distance',.5 if lookahead else 0.)
        if (type(frame) is not bool or type(lookahead) is not bool or (lookahead and not frame) or
                type(distance) not in (int,float) or distance not in ((.5,1.) if lookahead else (0.,))):
            issues.append('unverified Primer rig mode')
        required = stage_steel_primer.FRAME_FILES if frame else set(stage_steel_primer.FILES)
        if (set(primer) != required or
                any(not re.fullmatch('[0-9a-f]{64}',v.get(k) or '') for dest,v in primer.items()
                    for k in ('source_sha256','candidate_sha256')
                    if not (dest == stage_steel_primer.FRAME_RIG and k == 'source_sha256' and
                            k in v and v[k] is None))):
            issues.append('unverified Primer overlay')
        result['primer_pose'] = primer
        result['primer_frame'] = frame
        result['primer_lookahead'] = lookahead
        result['primer_distance'] = distance
        if frame:
            result['primer_precontact'] = {value:list(primer_samples.values()).count(value)
                                           for value in sorted(set(primer_samples.values()))}
            # Older runs did not have a distance probe. New experiments must
            # include the real, initialized eight-part native body at age zero.
            if 'primer_lookahead' in run:
                expected = f'{distance:.4f}' if type(distance) in (int,float) else None
                if not primer_samples or set(primer_samples.values())!={expected}:
                    issues.append('unverified native Primer precontact distance')
    elif run.get('primer_frame') or run.get('primer_lookahead') or run.get('primer_distance'):
        issues.append('Primer rig mode without verified files')
    if (terrain := run.get('shared_terrain')) is not None:
        if (not run.get('installed_map_sha256') or not run.get('map_sha256') or
                terrain.get('source_sha256') != run['installed_map_sha256'] or
                terrain.get('candidate_sha256') != run['map_sha256'] or
                run['map_sha256'] == run['installed_map_sha256'] or not terrain.get('definitions') or
                not terrain.get('removed') or terrain.get('slots') != 144):
            issues.append('unverified shared terrain overlay')
        result['shared_terrain'] = terrain
    # Offline replays of older runs can recover the memory context without
    # rewriting their run.json or changing the timing decision.
    machine = dict(run.get('machine') or {})
    if 'run_min_commit_free_mb' not in machine:
        machine.update(memory_context(out))
    # Flip chains must be single sampled. The multisampled producer still
    # owns the colour target. Preserve evidence for both independently.
    chain = surfaces[0] if surfaces else None
    requested_direct = [v.partition('=')[2].strip() for v in run.get('ini', [])
                        if v.partition('=')[0].strip().lower() == 'nativepresent12']
    if direct or submitted or (requested_direct and requested_direct[-1] == '1'):
        if (not direct or not submitted or len(set(direct)) != 1 or not chain or
                chain[:2] != direct[0][:2] or chain[2] != 1 or direct[0][2] not in (1,2,4,8,16,32)):
            issues.append('native D3D12 requires matching colour target, one-sample chain and successful submissions')
    requested_cloud = [v.partition('=')[2].strip() for v in run.get('ini', [])
                       if v.partition('=')[0].strip().lower() == 'nativecloud12']
    cloud['requested'] = bool(requested_cloud and requested_cloud[-1] == '1')
    if cloud['requested'] and not cloud['groups']:
        cloud_errors.add('no complete group')
    cloud['issues'] = sorted(cloud_errors)
    if cloud['requested'] and cloud_errors:
        issues.append('native D3D12 cloud: ' + ', '.join(cloud['issues']))
    result.update(cloud12=cloud, native_cloud12=bool(cloud['groups'] and not cloud_errors))
    requested_post = [v.partition('=')[2].strip() for v in run.get('ini', [])
                      if v.partition('=')[0].strip().lower() == 'nativepost12']
    if requested_post and requested_post[-1] == '1':
        if not post:
            post_errors.add('no native post commands')
        if post_errors:
            issues.append('native D3D12 post: ' + ', '.join(sorted(post_errors)))
    shared_request = [v.partition('=')[2].strip() for v in run.get('ini', [])
                      if v.partition('=')[0].strip().lower() == 'nativepostshared12']
    # Direct texture counters are sampled, not cumulative. Do not infer a
    # per-frame zero-copy count from periodic reports.
    observed = direct_post_observed in ({((1,1,4),False)}, {((1,1,0),True)})
    if shared_request and shared_request[-1] == '1' and not observed:
        issues.append('missing shared input, output or intermediate texture evidence')
    result.update(post12=post, native_post12=bool(post and not post_errors), post_shared_observed=observed)
    # Model and terrain counts in a joint draw use distinct denominators.
    # The independent field list is disabled for a verified combined pass.
    model_passes = {}
    for prefix,key in (('UI12','ui12'), ('MESHCOLOR12','mesh_colour')):
        if mode := run.get(key+'_mode'):
            from streamworld_fringe_analyze import colour_consumer
            consumer = colour_consumer('\n'.join(other_passes),prefix,mode)
            result[key] = consumer
            issues.extend(consumer['problems'])
            if mode!='native':
                issues.append('diagnostic rendering is separate from frame scoring')
    if run.get('mesh12_mode') or model_log:
        from streamworld_fringe_analyze import mesh_evidence
        mesh = mesh_evidence('\n'.join(model_log),run.get('mesh12_mode',''),run.get('mesh12_clip',''))
        result['mesh12'] = mesh
        issues.extend(mesh['problems'])
        if run.get('mesh12_dense') and (mesh.get('installed') or {}).get('dense')!='1':
            issues.append('missing measured model batch selector')
        if any(v['proof'] for v in mesh['passes'].values()):
            issues.append('model comparison alone cannot count as a scored native submission')
        if mesh['verified'] and (mesh.get('installed') or {}).get('joint')=='1':
            model_passes = mesh['passes']
    wants_colour = [v.partition('=')[2].strip() for v in run.get('ini', [])
                    if v.partition('=')[0].lower()=='nativefieldcolor12']
    if (wants_colour and wants_colour[-1]=='1') or any('batchSubmit ' in line for line in colour_log):
        from streamworld_fringe_analyze import field_batch_evidence
        colour = field_batch_evidence('\n'.join(colour_log))
        result['field_batches'] = colour
        issues.extend(colour['problems'])
    # These are cumulative attempts, not a complete count of all field
    # draws. Unmatched command ranges always stay on the original device.
    for name, key in (('native','nativefield12'),('shadow','nativefieldshadow12')):
        wanted = [v.partition('=')[2].strip() for v in run.get('ini', [])
                  if v.partition('=')[0].strip().lower() == key]
        joint_pass = model_passes.get('0' if name=='native' else '3',{})
        if (wanted and wanted[-1] == '1' and not fields.get(name,{}).get('submitted')
                and not joint_pass.get('fieldNative')):
            issues.append('missing native terrain ' + name + ' submissions')
    result['field12'] = fields
    if surface_trial:
        import perf_surface
        check = perf_surface.review((out/'vehiclecrew.log').read_text(encoding='utf8', errors='replace'))
        result['surface_probe'] = check
        if not check['verified'] or (run.get('measure_surface') and run['measure_surface'] != '3840x2160x8'):
            issues.append('incomplete 4K surface or viewport proof')
        if not direct or direct[0] != (3840,2160,8) or chain != (3840,2160,1):
            issues.append('4K trial did not use 8x colour and a native presentation chain')
    if expected := run.get('expected_surface'):
        if len(expected)!=3 or tuple(expected)!=(direct[0] if direct else chain):
            issues.append('measured render surface differs from the requested profile')
    # Keep the original two frame-budget decisions reproducible. Reject a
    # nominal pass obtained by thinning simulation or particle workloads.
    # A window can lose one tick at its boundaries (native 59.94 Hz clock).
    result['slow_sim_periods'] = [r['period'] for r in rows if (r['steps'] + 1)*hz*100 < 5994*r['ticks']]
    result.update(valid=not issues, issues=issues, surface=direct[0] if direct else chain,
                  swap_surface=chain, native_present12=bool(direct and submitted),
                  direct_last_counter=submitted, direct_ring_waits=waits,
                  msaa=msaa[0] if msaa else None, sha256=run.get('sha256'), machine=machine or None,
                  stable160=not issues and result['passed_periods'] == len(rows),
                  present_stable160=not issues and result['present']['passed_periods'] == len(rows))
    result['full_speed_160'] = bool(result['stable160'] and result['present_stable160'] and
                                     not result['slow_sim_periods'] and not result['particles']['skipped'] and
                                     not result['particles']['capped'])
    report = dict(result, windows=rows, phases=_phase_budgets(rows, scopes, 160))
    (out/'budget160.json').write_text(json.dumps(report, indent=2), encoding='utf8')
    return result


def report160(out):
    result = summarize160(out)
    if not result:
        print('160 Hz: no full raw 160 Hz window. Use the instrumented build.')
        return 1
    print('160 Hz:', result)
    p = result.get('present', {})
    status = '数据不完整' if not result['valid'] else '全部达标' if result['stable160'] else '存在超预算窗口'
    device = result.get('surface')
    surface = f'{device[0]}×{device[1]}，{device[2]}× MSAA' if device else '交换链缺测'
    if result.get('native_present12'):
        surface += '，原生 DX12 呈现，交换链单采样'
    rows = ['# 钢铁洪流 160 FPS', '', f'{surface}。主循环输入间隔{status}。', '',
            '每个完整窗口均须达到 160 FPS，且大于 6.25 毫秒的帧不超过 1%。通过与否按原始计数判定。',
            'Present 返回只表示程序已提交画面。显示扫描和实际输入到发光延迟未测。', '',
            '| 计时位置 | 平均 FPS | 超预算帧 | 达标窗口 |', '|---|---:|---:|---:|',
            f'| 两次输入采样之间 | {result["fps"]} | {result["late"]}/{result["frames"]} | '
            f'{result["passed_periods"]}/{result["periods"]} |']
    if p:
        rows.append(f'| 两次 Present 返回之间 | {p["fps"]} | {p["late"]}/{p["gaps"]} | '
                    f'{p["passed_periods"]}/{result["periods"]} |')
    rows.extend(['', f'平均每秒模拟 {result["steps_per_s"]:.2f} 步，低于原步频的完整窗口共 '
                 f'{len(result["slow_sim_periods"])} 个。'])
    if check := result.get('surface_probe'):
        verified = '通过' if check['verified'] else '未通过'
        rows.extend(['', f'绘制尺寸独立核验{verified}。原客户端 {check["client"]}，实际渲染设备 {check["device"]}，'
                     f'核对 {check["targets"]} 组渲染目标和 {check["viewports"]} 次视口。'])
    for name, values in result['post12'].items():
        extra = (f'和 {values["draws"]} 次光栅合成，私有中间纹理 {values["scratch_bytes"]/2**20:.2f} MiB'
                 if 'draws' in values else '')
        rows.append(f'DX12 后处理 {name} 最近一次累计计数为 {values["native"]:,}/{values["frames"]:,}，'
                    f'最后一次命令有 {values["dispatches"]} 次计算派发{extra}。')
    for stage, values in result.get('mesh12',{}).get('passes',{}).items():
        label = '模型主深度' if stage=='0' else '模型阴影'
        rows.append(f'DX12 {label}实际绘制 {values["native"]:,}/{values["seenDraws"]:,} 次。')
        if values.get('fieldSeen'):
            rows.append(f'同批地形实际绘制 {values["fieldNative"]:,}/{values["fieldSeen"]:,} 次。')
    for name, values in result['field12'].items():
        label = '地形深度' if name=='native' else '地形阴影'
        if 'seen_draws' in values:
            rows.append(f'DX12 {label}绘制 {values["draws"]:,}/{values["seen_draws"]:,} 次，'
                        f'占该通道全部地形绘制的 {values["draw_share_pct"]:.2f}%。')
        rows.append(f'DX12 {label}在选中的 {values["attempts"]:,} 个批次中提交 {values["submitted"]:,} 个，'
                    f'回退 {values["fallback"]:,} 个。其余地形绘制仍走原版路径。')
        if 'paired' in values:
            rows.append(f'其中 {values["paired"]:,} 批通过独立共享深度缓冲交接，'
                        f'累计复制 {values["depth_copy_bytes"]/2**30:.2f} GiB。')
    if terrain := result.get('shared_terrain'):
        rows.extend(['', f'临时地图保留 {terrain.get("slots")} 个活动地块，去掉 '
                     f'{len(terrain.get("removed", []))} 项停用地形预载。'])
    cloud = result['cloud12']
    if cloud['groups']:
        rows.extend(['', f'原生 DX12 体积云在 {cloud["groups"]} 个完整分组中绘制 '
                     f'{cloud["raster"]:,}/{cloud["frames"]:,} 帧。分组包含预热，与上表的采样窗口独立。'])
    machine = result.get('machine') or {}
    if 'run_min_commit_free_mb' in machine:
        rows.extend(['', '以下为整个进程期间的内存采样，含加载和退出阶段。', ''])
        for key, label in (('run_min_free_mb', '系统可用物理内存最低值'),
                           ('run_min_commit_free_mb', '系统可用提交额度最低值'),
                           ('game_peak_commit_mb', '游戏进程提交峰值')):
            if key in machine:
                rows.append(f'- {label} {machine[key]:,} MB')
        lo, hi = (machine.get(f'run_{kind}_commit_limit_mb') for kind in ('min', 'max'))
        if lo is not None and hi is not None and lo != hi:
            rows.append(f'- 系统提交上限在 {lo:,} 到 {hi:,} MB 之间变化。')
    rows.extend(['', *[f'- {issue}' for issue in result['issues']],
                 f'本轮插件哈希为 `{result["sha256"]}`。',
                 '[逐窗数据与场景负载](budget160.json) · [测试设置和还原记录](run.json) · [原始日志](vehiclecrew.log)'])
    (out/'summary160.md').write_text('\n'.join(rows)+'\n', encoding='utf8')
    return int(not result['valid'])


def compare_terrain(first, second):
    """Compare only the preload list change, with equal active content and plugin binaries."""
    runs = [json.loads((path/'run.json').read_text(encoding='utf8')) for path in (first, second)]
    scores = [summarize160(path) for path in (first, second)]
    if any(not s or not s['valid'] for s in scores):
        raise ValueError('both terrain runs must pass the capture checks')
    for field in ('scenario', 'warm', 'requested_s', 'plugins', 'installed_map_sha256', 'mission_sha256',
                  'points_sha256', 'setup_sha256', 'nonmap_sha256', 'shots', 'presentmon_enabled',
                  'autopilot_sha256', 'engine_sha256'):
        if any(run.get(field) is None for run in runs) or runs[0][field] != runs[1][field]:
            raise ValueError('unmatched terrain runs: ' + field)
    if (scores[0]['surface'] != scores[1]['surface'] or scores[0]['swap_surface'] != scores[1]['swap_surface']
            or scores[0]['periods'] != scores[1]['periods']):
        raise ValueError('unmatched resolution, multisampling or coverage')
    if sum(bool(r.get('shared_terrain')) for r in runs) != 1:
        raise ValueError('need one shared map and one installed map')
    shared = int(bool(runs[1].get('shared_terrain')))
    base = 1-shared
    data = runs[shared]['shared_terrain']
    same = data.get('identical', {})
    if (runs[base]['map_sha256'] != runs[base]['installed_map_sha256'] or
            {name.lower() for name in data['removed']} != set(same) or
            not all(v.get('source') and v['source'].lower() not in same and
                    re.fullmatch('[0-9a-f]{64}',v.get('sha256','')) for v in same.values())):
        raise ValueError('incomplete proof of identical terrain data')
    peak = 'game_peak_commit_mb'
    if any(peak not in (s['machine'] or {}) for s in scores):
        raise ValueError('missing peak process commit')
    return dict(installed=scores[base], shared=scores[shared],
                saved_commit_mb=scores[base]['machine'][peak]-scores[shared]['machine'][peak])


def compare_msaa(first, second):
    """Pair two fresh captures only when the static inputs match. Variable
    background load, population and work remain visible side by side."""
    runs = [json.loads((folder/'run.json').read_text(encoding='utf8')) for folder in (first, second)]
    scores = [summarize160(folder) for folder in (first, second)]
    if any(not s or not s['valid'] for s in scores):
        raise ValueError('both full battle runs must pass the measurement checks')
    if {r.get('requested_msaa') for r in runs} != {4, 8}:
        raise ValueError('need one verified 4x and one verified 8x run')
    for key in ('scenario', 'warm', 'requested_s', 'plugins', 'map_sha256', 'mission_sha256', 'points_sha256',
                'setup_sha256', 'content_sha256', 'shots', 'presentmon_enabled', 'autopilot_sha256', 'engine_sha256'):
        if any(run.get(key) is None for run in runs) or runs[0][key] != runs[1][key]:
            raise ValueError(f'unmatched MSAA runs: {key}')
    if (runs[0]['scenario'] != 'range:8' or scores[0]['surface'][:2] != scores[1]['surface'][:2] or
            scores[0]['msaa'][3] != scores[1]['msaa'][3]):
        raise ValueError('unmatched scenario, resolution or sample quality')
    return {r['requested_msaa']: s for r, s in zip(runs, scores)}


STEP_WARM = 3.0


def parse_step(text):
    """SECONDS:KEY=VALUE[,KEY=VALUE]"""
    span, _, rest = text.partition(':')
    settings = tuple(v.strip() for v in rest.split(','))
    try:
        seconds = int(span)
    except ValueError:
        seconds = 0
    if seconds < 11 or not all(re.fullmatch(r'\w+=[^=]+', v) for v in settings):
        raise argparse.ArgumentTypeError(f'{text!r}: SECONDS:KEY=VALUE[,KEY=VALUE], at least 11 s (two whole five-second rows)')
    return seconds, settings


def run_steps(args, out, game, log, gate, effective, marks, busy):
    """The ini hot reloaded once a step inside the same battle, each step sampled on its own."""
    marks['steps'] = []
    for i, (seconds, settings) in enumerate(args.step):
        step = dict(ini=settings)
        marks['steps'].append(step)
        if not busy.wait():
            raise RuntimeError(busy.over or 'the game is gone')
        mark = perfrun.log_mark(log)
        with gate.writing():
            drive.replace_placed(game, perfrun.INI_DEST, drive.edit_ini(effective, settings))
        if why := perfrun.wait_reload(log, mark, perfrun.RELOAD_TIMEOUT, gate):
            raise RuntimeError(why)
        folder = out / f'step-{i + 1:02d}'
        folder.mkdir()
        perfrun.sample(str(folder), STEP_WARM, seconds, 0, 3, step, args.presentmon, busy=busy)
        if step.get('error') or 'windows' not in step:
            raise RuntimeError(f'step {i + 1}: ' + (step.get('error') or step.get('ended') or 'not sampled'))
        # The budgets of the whole battle: from the first step's sample to the last one's.
        marks['windows'] = {'cpu': [marks['steps'][0]['windows']['cpu'][0], step['windows']['cpu'][1]]}


def steps_table(out, marks):
    """Whole five-second PERF LIMIT / FLUSH rows inside each step: the views' wall time and the frame, milliseconds."""
    limit = re.compile(r'\] PERF LIMIT .*? n=(\d+) .*? ms=([\d.]+) .*? views=(\d+)/([\d.]+)/')
    flush = re.compile(r'\] PERF FLUSH views=(\d+) requested=(\d+) submitted=(\d+) queries=(\d+)')
    stamp = re.compile(r'\[(\d+):(\d+):([\d.]+)\]')
    rows = []
    for line in (out/'vehiclecrew.log').read_text(encoding='utf8', errors='replace').splitlines():
        a, b, t = limit.search(line), flush.search(line), stamp.match(line)
        if t and (a or b):
            rows.append((int(t[1])*3600 + int(t[2])*60 + float(t[3]), a, b))
    lines = ['| step | ini | frames | frame ms | views wall ms | submits a view | requested a view |', '|---|---|---:|---:|---:|---:|---:|']
    for i, step in enumerate(marks.get('steps', []), 1):
        if 'windows' not in step:
            continue
        begin, end = step['windows']['cpu']
        inside = [r for r in rows if 5.1 <= (r[0] - perfrun.tod(begin)) % 86400 <= end - begin]
        lim = [tuple(map(float, r[1].groups())) for r in inside if r[1]]
        flu = [tuple(map(int, r[2].groups())) for r in inside if r[2]]
        n, seen, views = sum(v[0] for v in lim), sum(v[2] for v in lim), sum(v[0] for v in flu)
        step['frames'] = int(n)
        step['frame_ms'] = round(sum(v[0]*v[1] for v in lim)/n, 4) if n else None
        step['views_wall_ms'] = round(sum(v[2]*v[3] for v in lim)/seen, 4) if seen else None
        step['submits'] = round(sum(v[2] for v in flu)/views, 2) if views else None
        step['requests'] = round(sum(v[1] for v in flu)/views, 2) if views else None
        lines.append(f'| {i} | {" ".join(step["ini"])} | {step["frames"]} | {step["frame_ms"]} | {step["views_wall_ms"]} | '
                     f'{step["submits"]} | {step["requests"]} |')
    text = '\n'.join(lines) + '\n'
    (out/'steps.md').write_text(text, encoding='utf8')
    print(text)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    parser.add_argument('--expect-surface', type=parse_surface,
                        help='verify WIDTHxHEIGHTxSAMPLES at startup and in the captured log, without changing it')
    parser.add_argument('--msaa', type=int, choices=(4, 8), help='request and verify 4x or 8x for this run only')
    parser.add_argument('--report', action='store_true', help='analyze existing raw PERF160 logs without launching')
    parser.add_argument('--compare-terrain', type=Path, metavar='OTHER', help='verify and compare a map-only pair of runs')
    parser.add_argument('--compare-msaa', type=Path, metavar='OTHER', help='compare these two result folders, no launch')
    parser.add_argument('--warm', type=int, default=25)
    parser.add_argument('--seconds', type=int, default=150)
    parser.add_argument('--stacks', type=int, default=0)
    parser.add_argument('--busy-wait', type=float, default=busy_gate.BUSY_WAIT, metavar='S',
                        help='the most the sampling may pause for a machine too busy to measure on (tools/busy_gate.py)')
    parser.add_argument('--ini', action='append', default=[])
    parser.add_argument('--step', type=parse_step, action='append', default=[], metavar='S:KEY=VALUE[,KEY=VALUE]',
                        help='S seconds of the same battle with these settings hot reloaded, in the order given; replaces --seconds')
    parser.add_argument('--calls', type=int, choices=(0, 1, 2), default=0, help='D3D11 calls: off (default), counts, timing')
    parser.add_argument('--pve', action='store_true', help='build and verify all Steel Tide plugins on PVE before taking the game lease')
    parser.add_argument('--pve-config', type=Path, help='project remote-check.json override')
    parser.add_argument('--crew-build', type=Path, help='compare a saved EDF6VehicleCrew.dll against the same companion plugins')
    parser.add_argument('--presentmon', help='Optional path to a local PresentMon executable for this game PID')
    pose_options = parser.add_mutually_exclusive_group()
    pose_options.add_argument('--primer-lookahead', nargs='?', type=float, choices=(.5,1.), const=.5,
                              help='compare native precontact distance with the same private Primer frame')
    pose_options.add_argument('--primer-frame', action='store_true',
                              help='verify a private Primer collision rig using the source model frame')
    pose_options.add_argument('--primer-pose', action='store_true',
                        help='verify and temporarily restore the eight articulated body transforms of each Primer')
    parser.add_argument('--shared-terrain', action='store_true',
                        help='temporarily share retired plain models after checking every active streaming slot')
    parser.add_argument('--memory-map', action='store_true', help='capture commitment breakdown before and after the clean sample')
    parser.add_argument('--shots', action='store_true')
    parser.add_argument('--burrow', action='store_true')
    parser.add_argument('--audible', action='store_true', help='play the sound (default: silent); ask the user first')
    args = parser.parse_args()
    if sum(bool(v) for v in (args.report,args.compare_msaa,args.compare_terrain)) > 1:
        parser.error('choose one report mode')
    if args.step:
        args.seconds = sum(seconds for seconds, _ in args.step)
        if args.stacks or args.pve:
            parser.error('--step takes neither --stacks nor --pve')
    if args.report or args.compare_msaa or args.compare_terrain:
        if args.expect_surface or args.msaa is not None or args.ini or args.shared_terrain or args.primer_pose or args.primer_frame or args.primer_lookahead:
            parser.error('the report uses the settings that were actually recorded')
        if args.compare_terrain:
            print(json.dumps(compare_terrain(args.out, args.compare_terrain), indent=2))
            return 0
        if args.compare_msaa:
            print(json.dumps(compare_msaa(args.out, args.compare_msaa), indent=2))
            return 0
        return report160(args.out.resolve())
    if any(v.partition('=')[0].strip().lower() == 'perfmsaa' for v in args.ini):
        parser.error('use --msaa for the isolated sample count comparison')
    if args.msaa is not None:
        if args.burrow:
            parser.error('--msaa requires the full battle')
        for key in ('FrameRateFlip', 'FrameD3D12', 'NativePresent12'):
            values = [v for v in args.ini if v.partition('=')[0].strip().lower() == key.lower()]
            if any(v.partition('=')[2].strip() != '0' for v in values):
                parser.error(f'--msaa requires {key}=0')
            for value in values:
                args.ini.remove(value)
        args.ini.extend(('PerfMsaa=' + str(args.msaa), 'FrameRateFlip=0', 'FrameD3D12=0', 'NativePresent12=0'))
    if args.pve:
        if args.crew_build or args.out.exists():
            parser.error('--pve requires a new output directory and supplies its own crew build')
        import combat_remote
        combat_remote.execute(args, None, steel=True)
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
    # Mounting moves Mods-AllForces to Mods. A comparison requested by
    # installed DLL path must still use exactly the originally selected bytes.
    symbols = perfrun.keep_symbols(str(crew), str(out))
    if args.crew_build or args.stacks:
        saved = out / 'symbols' / crew.name
        saved.parent.mkdir(exist_ok=True)
        if not symbols:
            shutil.copy2(crew, saved)
        if digest(saved) != digest(crew):
            raise RuntimeError('crew build changed while taking the snapshot')
        if crew == Path(perfrun.DEFAULT_DLL).resolve() and (build / 'EDF6VehicleCrew.map').is_file():
            shutil.copy2(build / 'EDF6VehicleCrew.map', saved.with_suffix('.map'))
        crew = saved
        symbols = str(saved)
    drive.BELOW_NORMAL = False
    busy = busy_gate.Busy(args.busy_wait)   # paused for in the battle (perfrun._sample); nothing waits before the launch
    with gamelease.lease(game, 'Steel Tide 160Hz'), drive.test_mount(game):
        mods = Path(game) / 'Mods'
        if not (mods / 'MAP/AF_STEELTIDE.MAC').is_file():
            raise SystemExit('Steel Tide must already be installed')
        stock = rootcpk.Game(game)
        files = burrow_scene() if args.burrow else steel_tide.build(stock)
        map_name = f'MAP/{steel_tide.PLAIN}.MAC'
        installed_map = (mods / map_name).read_bytes()
        rebuild = not steel_airfield.aligned(installed_map)
        if args.shared_terrain and (args.burrow or rebuild):
            raise ValueError('--shared-terrain requires a full battle with the matching installed airfield')
        if rebuild:
            print('Installed airfield does not match the current mission. Building a temporary map with both navigation meshes.', flush=True)
            files.update(steel_tide.private_map(stock, mods/'MAP'))
        else:
            files.update(steel_tide.mission_units(stock))
        primer = None
        if args.primer_pose or args.primer_frame or args.primer_lookahead:
            import stage_steel_primer
            frame = args.primer_frame or args.primer_lookahead
            if args.primer_lookahead:
                trial = stage_steel_primer.stage_lookahead(mods, stock, distance=args.primer_lookahead)
            else:
                stage = stage_steel_primer.stage_frame if frame else stage_steel_primer.stage
                trial = stage(mods, stock)
            if args.burrow or files.keys() & trial.keys():
                raise ValueError('Primer experiment requires the full mission and distinct object paths')
            hashes = stage_steel_primer.frame_hashes if frame else stage_steel_primer.hashes
            primer = hashes(mods, trial)
            files.update(trial)
            print('Primer pose checked', len(primer), flush=True)
        terrain = None
        if args.shared_terrain:
            import stage_steel_terrain
            candidate = out / 'temporary' / map_name
            terrain = stage_steel_terrain.stage(mods/'MAP', candidate)
            data = candidate.read_bytes()
            if (terrain['source_sha256'] != hashlib.sha256(installed_map).hexdigest() or
                    terrain['candidate_sha256'] != hashlib.sha256(data).hexdigest() or
                    not terrain['definitions'] or map_name in files):
                raise ValueError('inconsistent temporary terrain input')
            files[map_name] = data
            print('Shared retired terrain:', terrain, flush=True)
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
        touched = [p.split('=', 1)[1] for p in place] + [perfrun.INI_DEST, 'Plugins/EDF6Autopilot.dll']
        before = {p: digest(mods / p) for p in touched}
        log = perfrun.plugin_log(game)
        start = perfrun.log_mark(log)
        gate = drive.Gate()
        settings = ('Debug=1', 'PerfProbe=1', *args.ini)
        mode = records.mode_of(args.calls, settings)
        settings = records.with_mode(settings, mode)
        effective = drive.ini_with(game, settings)
        common = drive.edit_ini(effective, ('PerfMsaa=0',)) if args.msaa is not None else effective
        content = {path: hashlib.sha256(data).hexdigest() for path, data in files.items()}
        marks = dict(scenario='burrow' if args.burrow else 'range:8', warm=args.warm, edf_dll=str(Path(game) / 'EDF.dll'),
                     expected_surface=args.expect_surface, requested_msaa=args.msaa, requested_s=args.seconds, shots=args.shots,
                     engine_sha256=digest(Path(game)/'EDF.dll'), autopilot_sha256=digest(Path(perfrun.AUTOPILOT)),
                     presentmon_enabled=bool(args.presentmon), setup_sha256=hashlib.sha256(common).hexdigest(),
                     content_sha256=hashlib.sha256(json.dumps(content, sort_keys=True).encode()).hexdigest(),
                     mission_sha256=hashlib.sha256(files[ca.SCRIPT]).hexdigest(),
                     points_sha256=hashlib.sha256(files[ca.POINTS]).hexdigest(),
                     dll=symbols, ini=args.ini, d3dCalls=mode,
                     measure_surface=os.environ.get('EDF6_MEASURE_SURFACE',''),
                     particle_ring=os.environ.get('EDF6_PARTICLE_RING',''),
                     ui12_mode=os.environ.get('EDF6_UI12',''),
                     mesh_colour_mode=os.environ.get('EDF6_MESH_COLOR12',''),
                     mesh12_mode=os.environ.get('EDF6_MESH12',''),
                     mesh12_clip=os.environ.get('EDF6_MESH12_CLIP',''),
                     mesh12_dense=os.environ.get('EDF6_MESH12_DENSE')=='1',
                     nonmap_sha256=hashlib.sha256(json.dumps({k:v for k,v in content.items() if k != map_name},
                                                            sort_keys=True).encode()).hexdigest(),
                     primer_pose=primer, primer_frame=bool(args.primer_frame or args.primer_lookahead),
                     primer_lookahead=bool(args.primer_lookahead), primer_distance=args.primer_lookahead or 0.,
                     nonprimer_sha256=hashlib.sha256(json.dumps({k:v for k,v in content.items() if k not in (primer or {})},
                                                               sort_keys=True).encode()).hexdigest(),
                     shared_terrain=terrain, map_rebuilt=rebuild, map_sha256=hashlib.sha256(mission_map).hexdigest(),
                     installed_map_sha256=hashlib.sha256(installed_map).hexdigest(),
                     plugins={dest: digest(Path(src)) for src, _, dest in (item.partition('=') for item in place)
                              if dest.lower().endswith('.dll')})
        def measure():
            try:
                perfrun.watch_busy(busy, game, gate)
                reason = perfrun.wait_next(game, 0, 0, 120, 'range:8', 1, gate)
                if reason:
                    raise RuntimeError(reason)
                marks['entered'] = time.time()
                for item in place:
                    src, _, dest = item.partition('=')
                    if digest(Path(src)) != digest(mods / dest):
                        raise RuntimeError('unexpected installed file ' + dest)
                marks['sha256'] = digest(mods / 'Plugins/EDF6VehicleCrew.dll')
                if (digest(mods/perfrun.INI_DEST) != hashlib.sha256(effective).hexdigest() or
                        digest(mods/'Plugins/EDF6Autopilot.dll') != marks['autopilot_sha256']):
                    raise RuntimeError('controller or active plugin settings differ from the requested run')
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
                if args.expect_surface:
                    launch_surface((perfrun.run_log(log,start) or b'').decode('utf8','replace'),args.expect_surface)
                drive.command(game, 'probe mushroom protect', gate)
                drive.key(game, 'enter', 350, gate)
                if not wait_log(b'COMBINED_ARMS deployed local player', 12):
                    raise RuntimeError('deployment did not complete')
                marks['deployed'] = time.time()
                print('Measuring', marks, flush=True)
                if args.memory_map:
                    drive.command(game, 'memmap', gate)
                if args.step:
                    time.sleep(args.warm)
                    run_steps(args, out, game, log, gate, effective, marks, busy)
                else:
                    perfrun.sample(str(out), args.warm, args.seconds, args.stacks, 3, marks, args.presentmon, busy=busy)
                if args.memory_map:
                    drive.command(game, 'memmap', gate)
                    time.sleep(1)
            except Exception as exc:
                marks['error'] = str(exc)
                print('measurement error', exc, flush=True)
        try:
            marks['drive_rc'] = drive.run(game, 'range:8', 1, args.warm+args.seconds+args.stacks+320+30*len(args.step)+int(busy.limit),
                str(out / 'autopilot.log'), place=tuple(place), extra=('running', 'cycle 1 800'), during=measure, gate=gate,
                ini=settings, calls=args.calls, calls_out=str(out / 'd3d-calls'), shots=str(out/'shots') if args.shots else None,
                every=.45 if args.burrow else 15., nudge=False, audible=args.audible)
        finally:
            busy.stop()
            perfrun.busy_ended(busy, [marks])
            marks['busy'] = busy.summary()
            (out/'vehiclecrew.log').write_bytes(perfrun.run_log(log, start) or b'')
            marks['unrestored'] = [p for p in touched if digest(mods/p) != before[p]]
            record_load(out, marks)
            machine = marks.get('machine', {})
            if 'game_cores' in machine:
                marks['contention'] = perfrun.contention(marks, machine['game_cores'] * 100)
            if 'cpu' in marks.get('windows', {}):
                sample_start = marks['windows']['cpu'][0]
                lt = time.localtime(sample_start)
                marks['start_tod'] = lt.tm_hour*3600 + lt.tm_min*60 + lt.tm_sec + sample_start%1
                marks['sample_offset_s'] = round(sample_start-marks['deployed'], 3)
            if args.step:
                steps_table(out, marks)
            (out/'run.json').write_text(json.dumps(marks, indent=2), encoding='utf8')
            for path in files:
                temp = out/'temporary'/path
                if digest(temp) == hashlib.sha256(files[path]).hexdigest():
                    temp.unlink()
        print(marks)
        if marks['busy']['pauses'] or busy.over:
            print(perfrun.paused_text(marks['busy']), 'The budgets below are of the longest stretch without a pause.')
        print('90 Hz:', summarize(out))
        print('170 Hz:', summarize170(out))
        status = 0 if args.burrow else report160(out)
        if args.presentmon:
            timing = perf_report.presentmon_summary(str(out / 'presentmon.csv'))
            print('Display:', timing or marks.get('presentmon', 'no display samples'))
            (out/'display.json').write_text(json.dumps(timing, indent=2), encoding='utf-8')
        return int(bool(status or marks.get('error') or marks['drive_rc'] or marks['unrestored'] or 'windows' not in marks))


if __name__ == '__main__':
    raise SystemExit(main())
