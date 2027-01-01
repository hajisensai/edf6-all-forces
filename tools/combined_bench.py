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
from statistics import mean
import threading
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
import live_place
import perfrun
import perf_report
import picture_receipts
import render_stacks
import rootcpk
import steel_tide
import steel_airfield


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.exists() else None


def burrow_scene(*, rows=2):
    """Isolate rows of native ants and the deployment trigger, without vehicle or fleet combat."""
    base = steel_tide
    name, rescue, _ = next(row for row in ca.FRIENDLY_VEHICLES if row[2])
    field = base.Field(lambda x, z: 0.)
    field.point('player', -60, -420, 14.)
    field.point(name, 120, -3260, 17.5)
    events = ['Wait(1.0f);']
    for i, kind in enumerate((base.ANT, base.RED, 'giantant04') * rows):
        # Ground units fall onto the actual map; initial height deliberately clears the rolling field.
        point = field.point(f'probe{i}', -68 + 8*(i%3), -370+12*(i//3), 18., False)
        events.append(f'CreateEnemy("{point}", "{base.asset(kind)}", 1.0f, true);')
        events.append('Wait(0.45f);')
    events.append('Wait(300.0f);')
    # The fleet routines reference generated battle groups even when never
    # called. Compile only the common deployment and the requested spawn events.
    source = (base.HEADER + base.DEPLOYMENT_SCRIPT).replace('@map', base.PLAIN)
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
            game = total / perf_report.sampled_s(run) / 1000
            machine['game_cores'] = round(game, 2)
            machine['other_cores'] = round(machine['busy_cores'] - game, 2)
    except OSError:
        pass
    machine.update(memory_context(out))


def _cpu_spans(windows):
    """The clean spans between pauses, or the CPU sample itself if there were no pauses."""
    if 'spans' in windows:
        return windows['spans']
    return [windows['cpu']] if 'cpu' in windows else []


def _relative_spans(run):
    windows = run['windows']
    start = windows['cpu'][0]
    return [(lo-start, hi-start) for lo, hi in _cpu_spans(windows)]


def _period(spans, previous, end):
    """Index of the single clean span containing this entire log period."""
    if previous is not None and previous < end:
        for index, (lo, hi) in enumerate(spans):
            if lo <= previous and end <= hi:
                return index
    return None


def _hud_inside(spans, previous, end):
    """A HUD row covers the time since the preceding HUD row, including before sampling started."""
    return _period(spans, previous, end) is not None


def summarize(out):
    """Only complete five-second periods in the CPU sample, not menu/loading or stack collection."""
    run = json.loads((out/'run.json').read_text(encoding='utf8'))
    if 'cpu' not in run.get('windows', {}):
        return None
    begin = run['windows']['cpu'][0]
    spans = _relative_spans(run)
    base = run.get('start_tod', perfrun.tod(begin))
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
            if _period(spans, previous, elapsed) is not None:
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
    start = run['windows']['cpu'][0]
    spans = _relative_spans(run)
    previous_hud = None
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
                    if _hud_inside(spans, previous_hud, elapsed):
                        scopes.append((elapsed+start-run['deployed'], values))
                    previous_hud = elapsed
                continue
            h, minute, seconds, count, late, ms, stepped, missed, step_ms, catchup, worst = map(float, m.groups())
            elapsed = (h*3600+minute*60+seconds-base+43200)%86400-43200
            if _period(spans, previous, elapsed) is not None and count and ms:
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
_RESOLVED = re.compile(r'FLIP resolved (\d+)x(\d+) MSAA (\d+) to presentation buffer')
_MSAA = re.compile(r'PERF MSAA requested=(\d+) original=(\d+) actual=(\d+) quality=(\d+)')


def parse_surface(value):
    match = re.fullmatch(r'([1-9][0-9]{1,4})x([1-9][0-9]{1,4})x(1|2|4|8|16|32)',value)
    if not match:
        raise argparse.ArgumentTypeError('expected WIDTHxHEIGHTxSAMPLES, for example 3840x2160x8')
    return tuple(map(int,match.groups()))


def render_surface(swaps, resolved):
    if len(swaps) != 1 or len(resolved) > 1:
        return None
    chain = next(iter(swaps))
    if not resolved:
        return chain
    colour = next(iter(resolved))
    if colour[2] not in (2, 4, 8, 16, 32) or chain != (*colour[:2], 1):
        return None
    return colour


def launch_surface(text, expected):
    """Verify startup logging before deployment, never change desktop resolution or in-game settings."""
    resolved, swaps = set(), set()
    for raw in text.splitlines():
        m = _STAMP.match(raw)
        if not m:
            continue
        body = m.groups()[-1]
        for pattern, observed in ((_RESOLVED, resolved), (_SWAP, swaps)):
            if hit := pattern.fullmatch(body):
                observed.add(tuple(map(int, hit.groups())))
    if render_surface(swaps, resolved) != tuple(expected):
        raise RuntimeError(f'render surface mismatch: expected {expected}, resolved {resolved}, swap chain {swaps}')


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
    start = run['windows']['cpu'][0]
    spans = _relative_spans(run)
    previous_hud = None
    local = time.localtime(start)
    base = run.get('start_tod', local.tm_hour*3600+local.tm_min*60+local.tm_sec+start%1)
    rows, scopes, surfaces, msaa = [], [], [], []
    issues = _picture_problems(run, out/'vehiclecrew.log')
    resolved = set()
    primer_actors, primer_samples = set(), {}
    surface_trial = bool(run.get('measure_surface'))
    previous = row = None
    covered = [0.0] * len(spans)
    last_period = [None] * len(spans)
    with (out/'vehiclecrew.log').open(encoding='utf8', errors='replace') as log:
        for raw in log:
            if not (m := _STAMP.match(raw)):
                continue
            h, minute, seconds, body = m.groups()
            elapsed = (int(h)*3600+int(minute)*60+float(seconds)-base+43200)%86400-43200
            rel = elapsed+start-run['deployed']
            if body.startswith('PERF SURFACE '):
                surface_trial = True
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
                index = _period(spans, previous, elapsed)
                if index is not None:
                    row = _budget160(matched, rel)
                    covered[index] += row['ms'] / 1000
                    if not 4.75 <= elapsed-previous <= 5.25:
                        issues.append(f'period {row["period"]}: unexpected report interval')
                    if last_period[index] is not None and row['period'] != last_period[index]+1:
                        issues.append('missing or duplicate interval')
                    last_period[index] = row['period']
                    rows.append(row)
                previous = elapsed
            elif match := _RESOLVED.fullmatch(body):
                resolved.add(tuple(map(int, match.groups())))
            elif match := _SWAP.fullmatch(body):
                surfaces.append(tuple(map(int, match.groups())))
            elif body.startswith('PERF MSAA '):
                if match := _MSAA.fullmatch(body):
                    msaa.append(tuple(map(int, match.groups())))
                else:
                    issues.append('invalid MSAA measurement: ' + body[:150])
            elif sample := _PHASES.fullmatch(body):
                if _hud_inside(spans, previous_hud, elapsed):
                    scopes.append((rel, list(map(float, sample.groups()))))
                previous_hud = elapsed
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
    if any(seconds < hi-lo-10.5 for seconds, (lo, hi) in zip(covered, spans)):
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
    colour = render_surface(set(surfaces), resolved)
    if resolved and colour is None:
        issues.append('invalid multisample resolve or presentation dimensions')
    if surface_trial:
        import perf_surface
        check = perf_surface.review((out/'vehiclecrew.log').read_text(encoding='utf8', errors='replace'))
        result['surface_probe'] = check
        if not check['verified'] or (run.get('measure_surface') and run['measure_surface'] != '3840x2160x8'):
            issues.append('incomplete 4K surface or viewport proof')
        if colour != (3840,2160,8) or chain != (3840,2160,1):
            issues.append('4K trial did not use 8x colour and a flip presentation chain')
    if expected := run.get('expected_surface'):
        if len(expected)!=3 or tuple(expected)!=colour:
            issues.append('measured render surface differs from the requested profile')
    # Keep the original two frame-budget decisions reproducible. Reject a
    # nominal pass obtained by thinning simulation or particle workloads.
    # A window can lose one tick at its boundaries (native 59.94 Hz clock).
    result['slow_sim_periods'] = [r['period'] for r in rows if (r['steps'] + 1)*hz*100 < 5994*r['ticks']]
    result.update(valid=not issues, issues=issues, surface=colour,
                  swap_surface=chain,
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
    record = json.loads((out/'run.json').read_text(encoding='utf8'))
    if any(step.get('invalid') for step in record.get('steps', [])):
        print('160 Hz: 有测量段无效（见 steps.md），不给判定。')
        return 1
    result = summarize160(out)
    if not result:
        print('160 Hz: no full raw 160 Hz window. Use the instrumented build.')
        return 1
    print('160 Hz:', result)
    p = result.get('present', {})
    status = '数据不完整' if not result['valid'] else '全部达标' if result['stable160'] else '存在超预算窗口'
    device = result.get('surface')
    surface = f'{device[0]}×{device[1]}，{device[2]}× MSAA' if device else '交换链缺测'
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
    if terrain := result.get('shared_terrain'):
        rows.extend(['', f'临时地图保留 {terrain.get("slots")} 个活动地块，去掉 '
                     f'{len(terrain.get("removed", []))} 项停用地形预载。'])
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

# The --step picture of the full battle (src/bench_view.h), metres in the plain's own coordinates: from 70 m over the
# empty ground between the middle and the western carrier's lanes, north-east over the middle lane and the fields where
# both sides meet. No carrier, escort or helicopter passes within 150 m of the eye; the plain nowhere reaches 21 m and
# its trees 35 m. The player waits on the same empty ground, in the picture: his deployment point is where the middle
# carrier comes over.
BENCH_VIEW = dict(eye=(-420., 80., -760.), look=(-180., 0., 60.), stand=(-450., -420.))
VIEW_GAP = 3.        # s without a BENCHVIEW line (one a second): the view is not known
VIEW_AFTER = 10.     # s after a step: a mission that ends this soon was already clearing its field
VIEW_EYE = 1.        # m
VIEW_TURN = 1.       # degrees
VIEW_OFF = 10.       # m from his place at the line itself: he is put back the step after a blast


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


def parse_view(text):
    """eye=X,Y,Z look=X,Y,Z stand=X,Z"""
    try:
        view = {k: tuple(float(n) for n in v.split(',')) for k, _, v in (item.partition('=') for item in text.split())}
        sizes = {k: len(v) for k, v in view.items()}
    except ValueError:
        sizes = None
    if sizes != dict(eye=3, look=3, stand=2):
        raise argparse.ArgumentTypeError(f'{text!r}: eye=X,Y,Z look=X,Y,Z stand=X,Z')
    return view


def view_command(view):
    return 'probe benchview on ' + ' '.join(f'{k}=' + ','.join(f'{n:g}' for n in view[k]) for k in ('eye', 'look', 'stand'))


_BENCHVIEW = re.compile(r'\[(\d+):(\d+):([\d.]+)\] BENCHVIEW t=\S+ (.*)')
_PLAYERS = re.compile(r'\[(\d+):(\d+):([\d.]+)\] PERF OBJECTS enemies \d+, player team (\d+)')


def view_rows(log):
    """(second of the day, the BENCHVIEW line's numbers), and the seconds at which PERF OBJECTS found no player."""
    rows, gone = [], []
    for line in log.splitlines():
        if m := _BENCHVIEW.match(line):
            fields = {k: float(v) for k, v in re.findall(r'(\w+)=(-?[\d.]+)', m[4])}
            rows.append((int(m[1])*3600 + int(m[2])*60 + float(m[3]), fields))
        elif (m := _PLAYERS.match(line)) and m[4] == '0':
            gone.append(int(m[1])*3600 + int(m[2])*60 + float(m[3]))
    return rows, gone


def _view_wrong(row):
    if not row.get('alive'):
        return '主角已阵亡'
    if not row.get('running'):
        return '任务已结束（结算或失败画面）'
    if not row.get('shown'):
        return '固定镜头没有在显示'
    if not (row.get('eyeoff', 1e9) <= VIEW_EYE and row.get('turn', 1e9) <= VIEW_TURN):
        return f'镜头不在预定机位（偏 {row.get("eyeoff")} 米、{row.get("turn")} 度）'
    if not row.get('off', 1e9) <= VIEW_OFF:
        return f'主角离开站位 {row.get("off")} 米'
    return None


def view_problem(step, rows, gone, fixed, until=None):
    """Why this step's picture is not the battle asked for, or None. `fixed`: the run held the bench view. `until`: the
    time the run itself was over: what the game shows after it says nothing about the steps."""
    windows = step.get('windows', {})
    if 'cpu' not in windows:
        return None
    first = windows['cpu'][0]
    last = max([hi for _, hi in _cpu_spans(windows)] + [windows[k][1] for k in ('cpu', 'stacks') if windows.get(k)])
    base, length = perfrun.tod(first), last-first
    after = length+VIEW_AFTER if until is None else min(length+VIEW_AFTER, max(length, until-first))

    def seconds(at):
        return (at-base+43200) % 86400 - 43200
    inside = [(seconds(at), row) for at, row in rows if 0 <= seconds(at) <= after]
    if fixed:
        for at, row in inside:
            if at <= length and (why := _view_wrong(row)):
                return f'第 {at:.0f} 秒{why}'
    if dead := [at for at in map(seconds, gone) if 0 <= at <= length]:
        return f'第 {dead[0]:.0f} 秒主角已阵亡（PERF OBJECTS 主角方人数为 0）'
    if fixed:
        for at, row in inside:
            if at > length and not row.get('running'):
                return f'段后 {at-length:.0f} 秒任务即结束，本段已在收尾'
        times = [0.] + [at for at, _ in inside if at <= length] + [length]
        gap, at = max((b-a, a) for a, b in zip(times, times[1:]))
        if gap > VIEW_GAP:
            return f'第 {at:.0f} 秒起 {gap:.0f} 秒没有机位记录，主角和镜头状态不明'
    return None


def plan_steps(args, marks):
    marks['planned_steps'] = len(args.step)
    marks['steps'] = [dict(ini=settings, target_s=seconds, stack_target_s=args.step_stacks, complete=False)
                      for seconds, settings in args.step]


def _clean_seconds(spans):
    # The sampler reports integer microseconds. Subtracting epoch floats can put an
    # exact 80% window just below the threshold.
    return sum(round(hi*1_000_000) - round(lo*1_000_000) for lo, hi in spans) / 1_000_000


def _step_problem(step):
    if step.get('invalid'):
        return step['invalid']
    if step.get('error') or step.get('ended'):
        return step.get('error') or step['ended']
    spans = _cpu_spans(step.get('windows', {}))
    target = step.get('target_s')
    if not target or not spans or _clean_seconds(spans) < target * 4 / 5:
        return 'insufficient clean CPU time'
    if step.get('stack_target_s'):
        stack = step['windows'].get('stacks')
        if not stack or stack[0] < spans[-1][1] or stack[1] <= stack[0]:
            return 'missing or overlapping stack window'
    return None


def steps_complete(marks):
    steps = marks.get('steps', [])
    return bool(steps and len(steps) == marks.get('planned_steps') and marks.get('worker_done')
                and marks.get('drive_rc') == 0 and not marks.get('unrestored')
                and not marks.get('error') and not marks.get('ended')
                and all(s.get('complete') and not _step_problem(s) for s in steps))


def _finish_steps(marks, worker):
    worker_done = worker is not None and not worker.is_alive()
    if not worker_done:
        marks = json.loads(json.dumps(marks))
        marks.setdefault('error', 'sampling worker did not finish before driver exit')
    marks['worker_done'] = worker_done
    return marks


def run_steps(args, out, game, log, gate, effective, marks, busy):
    """The ini hot reloaded once a step inside the same battle, each step sampled on its own."""
    fixed = bool(marks.get('bench_view'))
    for i, step in enumerate(marks['steps']):
        seconds, settings = step['target_s'], step['ini']
        if not busy.wait() or not gate.started or not gate.started.alive():
            raise RuntimeError(busy.over or 'the game is gone')
        mark = perfrun.log_mark(log)
        with gate.writing():
            drive.replace_placed(game, perfrun.INI_DEST, drive.edit_ini(effective, settings))
        if why := perfrun.wait_reload(log, mark, perfrun.RELOAD_TIMEOUT, gate):
            raise RuntimeError(why)
        folder = out / f'step-{i + 1:02d}'
        folder.mkdir()
        perfrun.sample(str(folder), STEP_WARM, seconds, step['stack_target_s'], 3, step, args.presentmon,
                       started=gate.started, busy=busy)
        spans = _cpu_spans(step.get('windows', {}))
        step['clean_s'] = _clean_seconds(spans)
        if spans:
            # cpu anchors start_tod only. Never enclose gaps, warm-up or stack walks.
            windows = marks.setdefault('windows', {'cpu': spans[0], 'spans': []})
            windows['spans'].extend(spans)
        if fixed:   # a dead player or a lost camera stays so: the rest of the battle is not worth its time
            text = (perfrun.run_log(log, mark) or b'').decode('utf8', 'replace')
            if why := view_problem(step, *view_rows(text), fixed, time.time()):
                step['invalid'] = why
        if why := _step_problem(step):
            raise RuntimeError(f'step {i + 1}: {why}')
        step['complete'] = True
    if fixed:
        time.sleep(VIEW_AFTER)   # the last step's own "was the mission ending" (view_problem)


_STEP_COLUMNS = {
    'frames': 'frames', 'frame_ms': 'frame ms', 'views_wall_ms': 'views wall ms',
    'submits': 'submits a view', 'requests': 'requested a view',
    'views_cpu_ms': 'views CPU ms', 'before': 'before', 'fence': 'fence',
    'visible_view_0': 'visible view 0', 'pass0': 'pass0', 'pass1': 'pass1',
    'query_reads': 'query reads', 'query_wait_ms': 'query wait ms',
    'gpu_process_ms': 'gpu process ms', 'occl_hidden': 'occl hidden',
}
_STEP_PATTERNS = {
    'limit': re.compile(r'\] PERF LIMIT .*? n=(\d+) .*? ms=([\d.]+) .*? views=(\d+)/([\d.]+)/([\d.]+)?'),
    'flush': re.compile(r'\] PERF FLUSH views=(\d+) requested=(\d+) submitted=(\d+) queries=(\d+)'),
    'visible': re.compile(r'\] PERF VISIBLE .*?view 0 ([\d.]+)'),
    'passes': re.compile(r'\] PERF RENDER .*?submits a frame by pass ([\d.]+) ([\d.]+)'),
    'queries': re.compile(r'\] PERF GPU a frame: occlusion query reads ([\d.]+) \([^)]*\), [\d.]+ ms \(waiting ([\d.]+)'),
    'gpu': re.compile(r'\] PERF GPU CHECK .*?\bprocess=([\d.]+|\?)'),
    'occl': re.compile(r'\bOCCL .*?\btested=(\d+).*?\bhidden=(\d+)'),
}


def _step_rows(log):
    stamp = re.compile(r'\[(\d+):(\d+):([\d.]+)\]')
    for line in log.splitlines():
        t = stamp.match(line)
        if not t:
            continue
        for kind, pattern in _STEP_PATTERNS.items():
            if m := pattern.search(line):
                number = int if kind == 'flush' else float
                values = tuple(number(v) if v not in (None, '?') else None for v in m.groups())
                if kind == 'limit':
                    fields = dict(re.findall(r'\b(before|fence)=([\d.]+)', line))
                    values += tuple(float(fields[k]) if k in fields else None for k in ('before', 'fence'))
                yield int(t[1])*3600 + int(t[2])*60 + float(t[3]), kind, values
                break


def _weighted(rows, weight, value):
    samples = [(r[weight], r[value]) for r in rows if r[value] is not None]
    total = sum(w for w, v in samples)
    return sum(w*v for w, v in samples)/total if total else None


def _average(values):
    return mean(values) if values else None


def _table_row(*cells):
    def display(cell):
        if isinstance(cell, float):
            return str(round(cell, 4))
        return '' if cell is None else str(cell)
    return '| ' + ' | '.join(map(display, cells)) + ' |'


def _paired_table(steps):
    settings = [tuple(s['ini']) for s in steps]
    if not steps or len(steps) % 2 or settings != settings[::-1] or any('windows' not in s for s in steps):
        return []
    half = len(steps) // 2
    lines = ['', '## Paired steps (delta = setting minus first setting)', '',
             '| ini | metric | first half | second half | mean | delta first | delta second | delta mean | verdict |',
             '|---|---|---:|---:|---:|---:|---:|---:|---|']
    pairs = {}
    for i, ini in enumerate(settings[:half]):
        pairs.setdefault(ini, []).append((steps[i], steps[-1-i]))
    for key, label in _STEP_COLUMNS.items():
        by_ini = {}
        for ini, matches in pairs.items():
            values = []
            for side in zip(*matches):
                samples = [s[key] for s in side]
                values.append(_average(samples) if None not in samples else None)
            values.append(_average(values) if None not in values else None)
            by_ini[ini] = values
        baseline = by_ini[settings[0]]
        for ini, values in by_ini.items():
            delta = [v-b if v is not None and b is not None else None for v, b in zip(values, baseline)]
            unclear = None not in delta and (delta[0] < 0 < delta[1] or delta[1] < 0 < delta[0])
            lines.append(_table_row(' '.join(ini), label, *values, *delta, 'unclear' if unclear else ''))
    return lines


def _picture_problems(marks, log, effective=None):
    """Use the original launch as the baseline of each independent hot reload."""
    steps = marks.get('steps') or []
    requests = picture_receipts.profiles(marks.get('ini', ()), [s['ini'] for s in steps] or [()], effective)
    if not requests:
        return []
    timeline = picture_receipts.Timeline(log.splitlines()) if isinstance(log, str) else picture_receipts.Timeline.read(log)
    anchor = None
    if 'start_tod' in marks and 'cpu' in marks.get('windows', {}):
        anchor = (marks['windows']['cpu'][0], marks['start_tod'])
    problems = []
    for i, (row, wanted) in enumerate(zip(steps or [marks], requests), 1):
        if effective is None:
            # An offline report can be read on a machine with another ini.
            wanted = row.get('picture', {}).get('request', wanted)
        if why := timeline.attach(wanted, row, field='invalid' if steps else 'error', anchor=anchor):
            problems.append(f'step {i}: {why}' if steps else why)
    return problems


def steps_table(out, marks, effective=None):
    """Use whole reporting periods inside each clean CPU window."""
    log = (out/'vehiclecrew.log').read_text(encoding='utf8', errors='replace')
    rows = list(_step_rows(log))
    steps = marks.get('steps', [])
    views = view_rows(log)
    _picture_problems(marks, log, effective)
    for step in steps:
        if why := view_problem(step, *views, bool(marks.get('bench_view')), marks.get('steps_end')):
            step.setdefault('invalid', why)
    invalid = [f'- 第 {i} 段无效：{step["invalid"]}' for i, step in enumerate(steps, 1) if step.get('invalid')]
    reported = list(steps)
    lines = [_table_row('step', 'ini', *_STEP_COLUMNS.values()), '|---|---|' + '---:|'*len(_STEP_COLUMNS)]
    for i, step in enumerate(steps, 1):
        if 'windows' not in step:
            continue
        spans = _relative_spans(step)
        base = perfrun.tod(step['windows']['cpu'][0])
        inside = {kind: [] for kind in _STEP_PATTERNS}
        previous_gpu = None
        for timestamp, kind, values in rows:
            elapsed = (timestamp-base+43200) % 86400 - 43200
            # GPU CHECK has an independent clock. Even an unavailable result starts the next period.
            if kind == 'gpu':
                previous, previous_gpu = previous_gpu, elapsed
                if values[0] is None:
                    continue
            else:
                previous = elapsed - 5.1
            if _period(spans, previous, elapsed) is not None:
                inside[kind].append(values)
        lim, flu = inside['limit'], inside['flush']
        n = sum(v[0] for v in lim)
        step['frames'] = int(n)
        step['frame_ms'] = _weighted(lim, 0, 1)
        step['views_wall_ms'] = _weighted(lim, 2, 3)
        views = sum(v[0] for v in flu)
        step['submits'] = sum(v[2] for v in flu)/views if views else None
        step['requests'] = sum(v[1] for v in flu)/views if views else None
        step['views_cpu_ms'] = _weighted(lim, 2, 4)
        step['before'] = _weighted(lim, 0, 5)
        step['fence'] = _weighted(lim, 0, 6)
        step['visible_view_0'] = _average([v[0] for v in inside['visible']])
        step['pass0'] = _average([v[0] for v in inside['passes']])
        step['pass1'] = _average([v[1] for v in inside['passes']])
        step['query_reads'] = _average([v[0] for v in inside['queries']])
        step['query_wait_ms'] = _average([v[1] for v in inside['queries']])
        step['gpu_process_ms'] = _average([v[0] for v in inside['gpu']])
        step['occl_hidden'] = _average([hidden/tested for tested, hidden in inside['occl'] if tested])
        # Keep the frame count in run.json while distinguishing missing rows from measured zeroes.
        if not lim:
            reported[i-1] = dict(step, frames=None)
        cells = []
        for key in _STEP_COLUMNS:
            value = reported[i-1][key]
            cells.append(round(value, 2) if key in ('submits', 'requests') and value is not None else value)
        lines.append(_table_row(i, ' '.join(step['ini']), *cells))
    marks['complete'] = steps_complete(marks)
    if marks['complete']:
        lines.extend(_paired_table(reported))
    else:
        head = ['# 未完成', '']
        if invalid:
            head += ['测量段的视角或画面模式无效，不给判定。', '', *invalid, '']
        lines[:0] = head
        picture_failed = any((s.get('picture') or {}).get('problem') for s in steps)
        reason = 'invalid picture mode' if picture_failed else 'invalid step view' if invalid else 'incomplete step capture'
        marks.setdefault('error', reason)
    for i, step in enumerate(steps, 1):
        path = out / f'step-{i:02d}' / 'stacks.txt'
        if path.is_file() and (marks.get('worker_done') or step.get('complete')):
            lines.extend(['', f'## Step {i} render stacks ({" ".join(step["ini"])})', ''])
            lines.extend(render_stacks.group_table(render_stacks.read_files([path])))
    text = '\n'.join(lines) + '\n'
    (out/'steps.md').write_text(text, encoding='utf8')
    print(text)


def _parse_args(argv):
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
    parser.add_argument('--step-stacks', type=int, choices=(0, *range(3, 11)), metavar='S',
                        help='sample stacks after each --step CPU window (0 or 3-10 seconds, default 0)')
    parser.add_argument('--busy-wait', type=float, default=busy_gate.BUSY_WAIT, metavar='S',
                        help='the most the sampling may pause for a machine too busy to measure on (tools/busy_gate.py)')
    parser.add_argument('--ini', action='append', default=[])
    parser.add_argument('--step', type=parse_step, action='append', default=[], metavar='S:KEY=VALUE[,KEY=VALUE]',
                        help='S seconds of the same battle with these settings hot reloaded, in the order given; replaces --seconds')
    parser.add_argument('--bench-view', type=parse_view, metavar='"eye=X,Y,Z look=X,Y,Z stand=X,Z"',
                        help='another fixed camera and player position for --step (default: BENCH_VIEW)')
    parser.add_argument('--no-bench-view', action='store_true',
                        help='--step with the player\'s own camera and armour: he dies early, the picture is then the crater he lies in')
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
    args = parser.parse_args(argv)
    if args.step_stacks is not None and not args.step:
        parser.error('--step-stacks requires --step')
    args.step_stacks = args.step_stacks or 0
    if args.bench_view and (args.no_bench_view or args.burrow or not args.step):
        parser.error('--bench-view requires --step in the full battle')
    if args.step and not args.no_bench_view and not args.burrow:
        args.bench_view = args.bench_view or BENCH_VIEW
    if sum(bool(v) for v in (args.report,args.compare_msaa,args.compare_terrain)) > 1:
        parser.error('choose one report mode')
    if args.step:
        # A step never re-enters the mission, even when several settings change.
        keys = perfrun.switch_names([setting for _, changes in args.step for setting in changes])
        blocked = keys.intersection(k.lower() for k in perfrun.FIXED | perfrun.REENTRY)
        if blocked:
            parser.error('--step needs hot-reloadable settings, cannot change ' + ', '.join(sorted(blocked)))
        args.seconds = sum(seconds + args.step_stacks for seconds, _ in args.step)
        if args.stacks or args.pve:
            parser.error('--step takes neither --stacks nor --pve')
    return parser, args


def _exit_status(status, marks):
    return int(bool(status or marks.get('error') or marks.get('drive_rc', 1) or marks.get('unrestored')
                    or 'windows' not in marks or ('planned_steps' in marks and not steps_complete(marks))))


def main():
    parser, args = _parse_args(None)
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
    why = live_place.refusal()
    if why:
        parser.error('an absolute frame rate is measured on this machine only: ' + why)
    if any(v.partition('=')[0].strip().lower() == 'perfmsaa' for v in args.ini):
        parser.error('use --msaa for the isolated sample count comparison')
    if args.msaa is not None:
        if args.burrow:
            parser.error('--msaa requires the full battle')
        values = [v for v in args.ini if v.partition('=')[0].strip().lower() == 'framerateflip']
        if any(v.partition('=')[2].strip() != '0' for v in values):
            parser.error('--msaa requires FrameRateFlip=0')
        for value in values:
            args.ini.remove(value)
        args.ini.extend(('PerfMsaa=' + str(args.msaa), 'FrameRateFlip=0'))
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
    perfrun.check_sampler()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    game = gamedir.find_or_dev()
    build = Path(perfrun.ROOT) / 'build'
    # Mounting moves Mods-AllForces to Mods. A comparison requested by
    # installed DLL path must still use exactly the originally selected bytes.
    symbols = perfrun.keep_symbols(str(crew), str(out))
    if args.crew_build or args.stacks or args.step_stacks:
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
        if args.step:
            plan_steps(args, marks)
            marks['bench_view'] = args.bench_view
        worker = None

        def measure(marks=marks):
            nonlocal worker
            worker = threading.current_thread()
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
                if args.bench_view:
                    drive.command(game, view_command(args.bench_view), gate)
                    if not wait_log(b'BENCHVIEW on stand=', 10):
                        raise RuntimeError('the bench view did not start, see BENCHVIEW in vehiclecrew.log and PROBE benchview in autopilot.log')
                if args.step:
                    time.sleep(args.warm)
                    try:
                        run_steps(args, out, game, log, gate, effective, marks, busy)
                    finally:
                        marks['steps_end'] = time.time()
                else:
                    perfrun.sample(str(out), args.warm, args.seconds, args.stacks, 3, marks, args.presentmon,
                                   started=gate.started, busy=busy)
                if args.memory_map:
                    drive.command(game, 'memmap', gate)
                    time.sleep(1)
            except Exception as exc:
                marks['error'] = str(exc)
                print('measurement error', exc, flush=True)
        # Do not let the autopilot withdraw at 800 s during a long pause. AskCycle accepts up to 3600 s.
        timeout = args.warm+args.seconds+args.stacks+320+30*len(args.step)+int(busy.limit)
        stay = min(3600, max(800, timeout)) if args.step else 800
        try:
            marks['drive_rc'] = drive.run(game, 'range:8', 1, timeout,
                str(out / 'autopilot.log'), place=tuple(place), extra=('running', f'cycle 1 {stay}'), during=measure, gate=gate,
                ini=settings, calls=args.calls, calls_out=str(out / 'd3d-calls'), shots=str(out/'shots') if args.shots else None,
                every=.45 if args.burrow else 15., nudge=False, audible=args.audible)
        finally:
            if args.step:
                # A driver failure can leave its daemon running. Freeze the partial record and
                # never wait indefinitely for, or kill, a sampler holding another thread.
                marks = _finish_steps(marks, worker)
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
                if busy.over:
                    marks['ended'] = busy.over
                steps_table(out, marks, effective)
            else:
                _picture_problems(marks, out/'vehiclecrew.log', effective)
            (out/'run.json').write_text(json.dumps(marks, indent=2), encoding='utf8')
            for path in files:
                temp = out/'temporary'/path
                if digest(temp) == hashlib.sha256(files[path]).hexdigest():
                    temp.unlink()
        print(marks)
        if marks['busy']['pauses'] or busy.over:
            print(perfrun.paused_text(marks['busy']), 'Budgets include whole periods inside clean spans only.')
        if not (marks.get('picture') or {}).get('problem') and not any(
                step.get('invalid') for step in marks.get('steps', [])):
            print('90 Hz:', summarize(out))
            print('170 Hz:', summarize170(out))
        status = 0 if args.burrow else report160(out)
        if args.presentmon:
            timing = perf_report.presentmon_summary(str(out / 'presentmon.csv'))
            print('Display:', timing or marks.get('presentmon', 'no display samples'))
            (out/'display.json').write_text(json.dumps(timing, indent=2), encoding='utf-8')
        return _exit_status(status, marks)


if __name__ == '__main__':
    raise SystemExit(main())
