"""Silent range launches to exercise players, NPC weapons, enemy attacks and particles together.

python tools/combat_bench.py --out tmp/combat
python tools/combat_bench.py --collect-only --out tmp/combat
python tools/combat_bench.py --report tmp/combat
python tools/combat_bench.py --pve --quick --headroom
python tools/combat_bench.py --pve --quick --headroom --soldier all --repeat 2

A capture is not a pass. Report missing activity, contention and the frame budget separately.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import threading
import time

import _paths  # noqa: F401
import busy_gate
import perfrun
import live_place

ROOT = Path(perfrun.ROOT)
# Stock shootable targets at short range on the level test apron. Names are fixed, never script input.
GROUPS = (
    ('giantant01', 42, -32, 65, .8),
    ('giantspider01', 26, 28, 77, .8),
    ('giantbee01charge', 16, 2, 92, 20),
    ('e506_biggrey_af', 5, -10, 102, .8),
    ('e507_goldufo', 8, 39, 110, 30),
)
# Keep the original mixed benchmark independently repeatable. Same total
# population, spawn timings, squads and terrain, different attack families.
ROSTERS = {
    'mixed': GROUPS,
    'colonists': (
        ('e650_giantant01', 42, -32, 65, .8),
        ('e651_spider01_light', 26, 28, 77, .8),
        ('e650_giantant02b', 16, 2, 92, .8),
        ('e503_frog_lc', 5, -10, 102, .8),
        ('e503_frog_af', 8, 39, 110, .8),
    ),
}
SETTINGS = ('Debug=1', 'PerfProbe=1', 'PerfHud=1', 'DamageStats=1', 'GpuFxProbe=1', 'GpuFxTest=0')
FIELDS = ('rounds_player', 'rounds_squad', 'rounds_support', 'rounds_enemy', 'enemy_hits')
LOADOUTS = {'ranger': ('ranger_rifle', 'pad_rt'), 'wing': ('wingdiver_fp', 'pad_rt'),
            'fencer': ('fencer_gallic', 'pad_lt')}
COMBAT = re.compile(rb'(?m)^\[[^\]\r\n]+\] PERFCOMBAT [^\r\n]*?enemies=(\d+)\b')


def mission(scale=1, roster='mixed'):
    """Use the installed pack and its map. Only the range script and named points change for this run."""
    import combined_arms_mission
    import gen
    import rmpa
    import streamworld
    from dataclasses import replace

    points = {'player': ((0., .8, 0.), (0., .8, 80.))}
    plan = gen.Plan(vehicles={}, waves=gen.Waves(enabled=False))
    layout = gen.Layout(rmpa.Point('player', *points['player']), [], [])
    tank = 'app:/object/vehicle403_tank_mission.sgo'
    leader, follower = gen.GRAND_SOLDIERS
    preload = [tank, leader, follower]
    events = ['    SetObjectInvincible(GetPlayerObject(0), true);']
    for i, x in enumerate((-24, 24)):
        points[f'tank{i}'] = ((x, .8, -12.), (x, .8, 70.))
        events.append(f'    CreateFriend("tank{i}", "{tank}", 1.0, false);')
    for i, x in enumerate((-16, -8, 8, 16)):
        points[f'unit{i}'] = ((x, .8, 12.), (x, .8, 70.))
        events.append(f'    CreateFriendSquad("unit{i}", 5, "{leader}", "{follower}", 6, 1.0, false);')
    events.append('    Wait(3.0);')
    for i, (enemy, count, x, z, y) in enumerate(ROSTERS[roster]):
        sgo = f'app:/object/{enemy}.sgo'
        preload.append(sgo)
        points[f'wave{i}'] = ((x, y, z), (0., y, 0.))
        events += [f'    CreateEnemyGroup("wave{i}", 12, "{sgo}", {count * scale}, 1.0, true);', '    Wait(0.4);']
    text = gen.script(plan, layout, arena=replace(gen.site_of(plan.site), map=streamworld.RANGE_PATH),
                      resources=tuple(preload), events=tuple(events))
    return {'MISSION.AC': text.encode('utf-8-sig'), 'MISSION.RMPA': combined_arms_mission.mission_rmpa(points)}


def dump(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + '\n', encoding='utf8')


def digest(path):
    return perfrun.sha256(path) if path.is_file() else None


def range_files():
    import streamworld as sw
    return {f'MAP/{sw.RANGE_MAP}{ext}' for ext in (
        '.STREAM', '.MAC', '.MAD', '.RAB', '_CLOUDY.MAE', '_CLOUDY.RAB',
        '.NAVMESH.HKT', '.NAVMESH.NVMD', '.NAVMESH_H.HKT', '.NAVMESH_H.NVMD')
    } | {'MAP/' + sw.file_name(i) for i in range(sw.POOL)}


def prepare_range(folder):
    """On the build host, using its own game archives. Never put map assets in the repository."""
    import gamedir
    import streamworld
    files = streamworld.range_assets(gamedir.find_or_dev())
    if set(files) != range_files():
        raise RuntimeError('Unexpected range asset list')
    folder.mkdir(exist_ok=False, parents=True)
    (folder / 'MAP').mkdir()
    for name, raw in files.items():
        (folder / name).write_bytes(raw)
    dump(folder / 'manifest.json', {k: dict(sha256=hashlib.sha256(v).hexdigest(), length=len(v)) for k, v in files.items()})


def range_overlay(game, folder):
    """The script and DLL require the same terrain pool. Supply a complete generated set or fail before boot."""
    import streamworld as sw
    if not folder:
        if why := sw.range_problem(game):
            raise RuntimeError(why + ' Or pass --range-assets from --prepare-range.')
        return []
    manifest = json.loads((folder / 'manifest.json').read_text(encoding='utf8'))
    if set(manifest) != range_files() or sw.parse_stream((folder / 'MAP' / (sw.RANGE_MAP + '.STREAM')).read_bytes()) != sw.default_stream():
        raise RuntimeError('Mismatched terrain pool in ' + str(folder))
    place = []
    for name, info in manifest.items():
        source = folder / name
        if not source.is_file() or digest(source) != info['sha256']:
            raise RuntimeError('Range asset missing or changed: ' + name)
        if digest(Path(game) / 'Mods' / name) != info['sha256']:
            place.append(f'{source.resolve()}={name}')
    return place


def ground_fault(text):
    if re.search(r'STREAMWORLD map AF_STREAM_RANGE: .*?(?:not streamed|unusable)|STREAMWORLD refused', text):
        return '测试场地图未被插件接受'
    if 'STREAMWORLD live on AF_STREAM_RANGE' not in text:
        return '未确认测试场地形已加载'
    heights = re.findall(r'VEH v=\S+ 403_Tank [^\r\n]*?pos=\([^,]+,(-?[\d.]+),', text)
    if not heights:
        return '未采到测试坦克高度'
    if any(float(y) < -30 for y in heights):
        return '测试坦克掉出地面'
    return None


def collect(game, out, seconds, crew, *, quick=False, scale=1, stacks=0, headroom=False, assets=None, soldier='ranger',
            lean=False, scene_workers=None, havok_workers=None, cap=None, normal_priority=False, flip=False, roster='mixed',
            prefer_cores=False, calls=0):
    import drive
    import gen

    if drive.game_pids():
        raise RuntimeError('Game already running, untouched')
    mods = Path(game) / 'Mods'
    if not gen.installed(game):
        raise RuntimeError('The installed All Forces range and its level map are required')
    if Path(gen.scenario_backup(game)).exists() or drive.anything_left(game):
        raise RuntimeError('An earlier run still has a backup. Restore that run first.')
    if not perfrun.turret_alongside(str(crew)) or not crew.is_file():
        raise RuntimeError('Build both plugins together before measuring')
    for exe in (perfrun.SAMPLER, perfrun.AUTOPILOT):
        if not Path(exe).is_file():
            raise RuntimeError(f'Missing {exe}')
    started = time.time()
    out.mkdir(parents=True, exist_ok=False)
    patch = out / 'scenario'
    patch.mkdir()
    place = list(perfrun.placements(str(crew)))
    place.extend(range_overlay(game, assets))
    for name, data in mission(scale, roster).items():
        source = patch / name
        source.write_bytes(data)
        place.append(f'{source}=MISSION/EDF6/{gen.RANGE_MISSION}/{name}')
    preset, button = LOADOUTS[soldier]
    loadout = ROOT / 'tests/autopilot/loadouts' / (preset + '.ini')
    targets = {dest: digest(Path(src)) for src, _, dest in (item.partition('=') for item in place)}
    targets['Plugins/' + drive.LOADOUT] = digest(loadout)
    before = {name: digest(mods / name) for name in [*targets, perfrun.INI_DEST]}
    log = perfrun.plugin_log(game)
    mark = perfrun.log_mark(log)
    gate = drive.Gate()
    busy = busy_gate.Busy()   # paused for in the battle (perfrun._sample); nothing waits before the launch
    sampled = threading.Event()
    settings = SETTINGS + ('PerfCombat=1',)
    if lean:
        settings = tuple(s for s in settings if not s.startswith(('GpuFxProbe=', 'PerfProbe=', 'PerfHud=')))
        settings += ('GpuFxProbe=0', 'PerfProbe=0', 'PerfHud=0')
    if scene_workers is not None:
        settings += (f'SceneWorkers={scene_workers}',)
    if havok_workers is not None:
        settings += (f'HavokWorkers={havok_workers}',)
    if quick:
        # The scripted actors do not need the interactive placement menu. Keep all combat preloads.
        settings += ('RangePlace=0', 'DebugSpawn=0', 'PreloadMode=0')
    if cap is not None or headroom:
        settings += (f'FrameRateCap={cap if cap is not None else 200}',)
    if flip:
        settings += ('FrameRateFlip=1',)
    if prefer_cores:
        settings += ('PerfPreferCores=1',)
    data = dict(scenario='combat', checks=4, roster=roster, groups={g[0]: g[1]*scale for g in ROSTERS[roster]}, requested_s=seconds,
                ini=settings, d3dCalls=calls, quick=quick, headroom=headroom, lean=lean, sha256=targets['Plugins/EDF6VehicleCrew.dll'], files=targets,
                started=started, drive_rc=-1, soldier=soldier, engine_sha256=digest(Path(game) / 'EDF.dll'),
                normal_priority=normal_priority, flip=flip, prefer_cores=prefer_cores)
    # Release the trigger before leaving, even on a sampler error. Only the autopilot's virtual pad is used.
    def fire():
        try:
            drive.key(game, button, 1000 * seconds, gate)
            while busy.log and not sampled.is_set():   # a pause drew the sampling out: fired through to its end
                drive.key(game, button, 1000, gate)
        except Exception as exc:
            data['key_error'] = str(exc)

    def measure():
        try:
            perfrun.watch_busy(busy, game, gate)
            error = perfrun.wait_next(game, 0, 0, 100, 'range', 1, gate)
            if error:
                raise RuntimeError(error)
            data['entered'] = time.time()
            for name, expected in targets.items():
                if not expected or digest(mods / name) != expected:
                    raise RuntimeError('Wrong file on launch: ' + name)
            # First half-second sample with a populated battlefield, not a fixed 30-45 s warm-up.
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline and gate.state == drive.Gate.OPEN:
                current = perfrun.run_log(log, mark) or b''
                if b'STREAMWORLD refused' in current or re.search(rb'STREAMWORLD map AF_STREAM_RANGE: .*not streamed', current):
                    raise RuntimeError('Terrain unavailable')
                if b'STREAMWORLD live on AF_STREAM_RANGE' in current and any(
                        int(m[1]) >= sum(data['groups'].values()) * .8 for m in COMBAT.finditer(current)):
                    break
                time.sleep(.2)
            else:
                raise RuntimeError('No populated battle on live terrain within 60 seconds')
            data['deployed'] = time.time()
            print('Battle ready. Measuring', seconds, 'seconds', flush=True)
            trigger = threading.Thread(target=fire, daemon=True)
            trigger.start()
            perfrun.sample(str(out), 0, seconds, stacks, 2, data, started=gate.started, busy=busy)
            sampled.set()
            trigger.join()
            if 'cpu' in data.get('windows', {}):
                data['start_tod'] = perfrun.tod(data['windows']['cpu'][0])
            data['done'] = time.time()
        except Exception as exc:
            data['error'] = str(exc)

    drive.BELOW_NORMAL = not normal_priority
    try:
        data['launch'] = time.time()
        data['drive_rc'] = drive.run(game, 'range', 1, seconds + stacks + 165 + int(busy.limit), str(out / 'autopilot.log'),
                                     place=tuple(place), ini=settings, loadout=str(loadout), extra=('running',),
                                     calls=calls, calls_out=str(out / 'd3d-calls'),
                                     during=measure, gate=gate, nudge=False, audible=False)
    finally:
        busy.stop()
        perfrun.busy_ended(busy, [data])
        data['busy'] = busy.summary()
        data['returned'] = time.time()
        data['unrestored'] = [name for name, old in before.items() if digest(mods / name) != old]
        data['game_running'] = bool(drive.game_pids())
        dump(out / 'run.json', data)
        (out / 'vehiclecrew.log').write_bytes(perfrun.run_log(log, mark) or b'')
        print('Capture:', out, 'unrestored:', data['unrestored'], 'elapsed:', round(time.time() - started, 1), flush=True)
    return int(bool(data['drive_rc'] or data['game_running'] or data['unrestored'] or data.get('error')
                    or data.get('key_error') or 'start_tod' not in data))


STAMP = re.compile(r'^\[(\d+):(\d+):([\d.]+)\] (.*)$')
VIEW = re.compile(r'GPUFX view=.*?rt (\d+)x(\d+).*?drawn=(\d+).*?cpu=([\d.]+) ms gpu=(-?[\d.]+) ms')
LAYERS = re.compile(r'GPUFX +layers on: shots (\d+) blasts (\d+) -> particles (\d+), queue full (\d+)')
PARTICLE = re.compile(r'PERF PARTICLE (\d+) frames: (\d+) updates \([\d.]+/frame, peak (\d+)/step\), '
                      r'(\d+) ran, (\d+) skipped \([\d.]+%\), (\d+) emitters capped')
UPLOAD = re.compile(r'GPUFX +upload: instances=(\d+) capacity=(\d+)')
UPDATE = re.compile(r'PERF SLOT5 update=\S+ rva=([\dA-Fa-f]+) samples=(\d+) sampled_ms=([\d.]+)')
LIMIT = re.compile(r'PERF LIMIT step=(\d) late=(\d) n=(\d+) crossed=(\d+)/(\d+)/(\d+) '
                   r'ms=([\d.]+) before=([\d.]+) fence=([\d.]+) tail=([\d.]+) app=([\d.]+) draw=([\d.]+) '
                   r'step_ms=([\d.]+) phases=([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)'
                   r'(?: game_cpu=(\d+)/(\d+)/([\d.]+) views=(\d+)/([\d.]+)/([\d.]+))?'
                   r'(?: detail=([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+))?')
LIMIT_FIELDS = ('ms', 'before', 'fence', 'tail', 'app', 'draw', 'step_ms', 'ai', 'pre', 'physics', 'objects', 'camera')
DETAIL_FIELDS = ('bullet_batch', 'nan_watch', 'modules', 'animation_pool', 'scene_pool', 'perf_report')


def _hit_sources(body, values):
    """Decode one complete combat row. A lost or truncated list cannot be used for attribution."""
    field = re.search(r' sources=(\S+)$', body)
    if not field or 'unlisted' not in values or not values['unlisted'].isdigit():
        return None
    sources = {}
    if field[1] != '-':
        for entry in field[1].split(','):
            pair = re.fullmatch(r'([a-z0-9_]{1,39}):([1-9][0-9]{0,9})', entry)
            if not pair or pair[1] in sources:
                return None
            sources[pair[1]] = int(pair[2])
    return sources if sum(sources.values()) + int(values['unlisted']) == int(values['enemy_hits']) else None


def activity(lines, start_tod, duration):
    """Only whole combat intervals. A cumulative particle count alone is not evidence of new particles."""
    import perf_report
    periods, views, layers, slow, uploads = [], [], [], [], []
    updates, limits = {}, {}
    pending_hits, hits = {}, {}
    invalid_hits = batched = 0
    last_period = None
    native_fx = dict(frames=0, total=0, peak=0, ran=0, skipped=0, capped=0)
    previous_budget = None
    full_period = False
    last = None
    for line in lines:
        row = STAMP.match(line)
        if not row:
            continue
        end = (int(row[1])*3600 + int(row[2])*60 + float(row[3]) - start_tod + 43200) % 86400 - 43200
        if row[4].startswith('PERF170 '):
            full_period = previous_budget is not None and 0 <= previous_budget < end <= duration
            previous_budget = end
        if end < 0 or end > duration:
            continue
        body = row[4]
        # Before checks=4 the plugin wrote individual hit rows, and a
        # short-lived build wrote n events per row. Never mix formats.
        if m := re.fullmatch(r'PERFHIT enemy=(\S+)(?: n=([1-9][0-9]{0,9}))?', body):
            kind = m[1].replace('\\', '/').split('/')[-1].lower().removesuffix('.sgo')
            if re.fullmatch('[a-z0-9_]+', kind):
                pending_hits[kind] = pending_hits.get(kind, 0) + int(m[2] or 1)
        elif body.startswith('PERFCOMBAT '):
            values = dict(re.findall(r'(\w+)=(-?[\d.]+)', body))
            period = int(values['period']) if values.get('period', '').isdigit() else None
            if last is not None and 0 < end - last < 1.5 and all(k in values for k in (*FIELDS, 'enemies', 'frames', 'steps', 'ms', 'worst')):
                p = {k: int(values[k]) for k in (*FIELDS, 'enemies', 'frames', 'steps')}
                p.update(end_s=round(end, 3), ms=float(values['ms']), worst=float(values['worst']))
                if all(k in values for k in ('late','cpu','other')) and float(values['other']) >= 0:
                    p.update(late=int(values['late']), game_cores=float(values['cpu']), other_cores=float(values['other']))
                if p['frames'] > 0 and p['ms'] > 0 and p['steps'] > 0 and p['enemies'] >= 0:
                    if period is not None:
                        sources = _hit_sources(body, values)
                        if last_period is None or period != last_period + 1:
                            # A lost boundary makes this interval incomplete.
                            invalid_hits += 1
                            pending_hits.clear()
                            last, last_period = end, period
                            continue
                        batched += 1
                    else:
                        sources = pending_hits
                    periods.append(p)
                    if sources is None or sum(sources.values()) > p['enemy_hits']:
                        invalid_hits += 1
                    else:
                        for kind, count in sources.items():
                            hits[kind] = hits.get(kind, 0) + count
            pending_hits.clear()
            last, last_period = end, period
        elif m := VIEW.match(body):
            views.append(dict(end_s=round(end, 3), size=f'{m[1]}x{m[2]}', drawn=int(m[3]), cpu_ms=float(m[4]), gpu_ms=float(m[5])))
        elif m := LAYERS.match(body):
            layers.append(tuple(map(int, m.groups())))
        elif m := UPLOAD.match(body):
            uploads.append(dict(end_s=round(end, 3), instances=int(m[1]), capacity=int(m[2])))
        elif (m := perf_report.SLOW.match(body)) and m[5] and float(m[3]) <= end * 1000:
            slow.append(dict(end_s=round(end, 3), ms=float(m[3]), steps=int(m[4]), app_ms=float(m[5]),
                             draw_ms=float(m[6]), simulation_ms=float(m[7]), fence_ms=float(m[8]), tail_ms=float(m[9])))
        elif full_period and (m := PARTICLE.match(body)):
            for key, value in zip(native_fx, map(int, m.groups())):
                native_fx[key] = max(value, native_fx[key]) if key == 'peak' else native_fx[key] + value
        elif full_period and (m := LIMIT.match(body)):
            step, late, count, game, wait, tail = map(int, m.groups()[:6])
            key = ('step' if step else 'draw') + ('_late' if late else '_on_time')
            item = limits.setdefault(key, dict(n=0, game_late=0, fence_late=0, tail_late=0))
            item['n'] += count
            item['game_late'] += game
            item['fence_late'] += wait
            item['tail_late'] += tail
            for name, value in zip(LIMIT_FIELDS, m.groups()[6:]):
                item[name] = item.get(name, 0.0) + float(value)*count
            if m[19] is not None:
                for name, value in (('game_samples', m[19]), ('game_cpu_late', m[20]), ('view_samples', m[22])):
                    item[name] = item.get(name, 0) + int(value)
                for name, value, samples in (('game_cpu', m[21], m[19]), ('view_wall', m[23], m[22]),
                                             ('view_cpu', m[24], m[22])):
                    item[name] = item.get(name, 0.) + float(value)*int(samples)
            if m[25] is not None:
                item['detailed'] = item.get('detailed', 0) + count
                for name, value in zip(DETAIL_FIELDS, m.groups()[24:]):
                    item[name] = item.get(name, 0.) + float(value)*count
        elif end >= 5 and (m := UPDATE.match(body)):
            rva = int(m[1], 16)
            if rva < 0x10000000:  # ignore redirected addresses outside the executable image
                u = updates.setdefault(rva, dict(rva=rva, samples=0, sampled_ms=0.0))
                u['samples'] += int(m[2])
                u['sampled_ms'] += float(m[3])
    for item in limits.values():
        for key in LIMIT_FIELDS:
            item[key] = round(item[key] / max(1, item['n']), 4)
        if item.get('detailed'):
            for key in DETAIL_FIELDS:
                item[key] = round(item[key] / item['detailed'], 4)
        for name, samples in (('game_cpu', 'game_samples'), ('view_wall', 'view_samples'), ('view_cpu', 'view_samples')):
            if name in item:
                item[name] = round(item[name] / item[samples], 4) if item[samples] else None
    changes = [sum(max(0, b[k] - a[k]) for a, b in zip(layers, layers[1:])) for k in range(4)]
    return dict(periods=periods, views=views, slow=slow, uploads=uploads, limits=limits, native_fx=native_fx,
                enemy_hits_by_kind=hits, hit_batches=batched, invalid_hit_batches=invalid_hits,
                unlisted_hits=sum(p['enemy_hits'] for p in periods)-sum(hits.values()),
                updates=sorted(updates.values(), key=lambda u: -u['sampled_ms']),
                layers=dict(zip(('shots', 'blasts', 'particles', 'overflow'), changes)),
                events={key: sum(p[key] for p in periods) for key in FIELDS},
                measured_s=round(sum(p['ms'] for p in periods)/1000, 3),
                enemies_max=max((p['enemies'] for p in periods), default=0))


def stack_report(out, run, image):
    """Stacks are taken *after* the timing window. Report shares, never convert them using the earlier FPS."""
    import perf_report as perf
    samples = perf.read_samples(out / 'stacks.txt')
    if not samples:
        return False
    plugin = perf.Plugins(perfrun.DEFAULT_DLL, run['sha256'])
    rows = ['# 战斗后的独立调用栈采样', '', '下列比例包含等待时间。各层可能重叠，不能相加。', '']
    if not plugin.dll:
        rows += ['当前构建与采样版本不匹配，插件地址不解析为函数名。', '']
    for tid, frames in sorted(samples.items(), key=lambda entry: -len(entry[1]))[:6]:
        role = perf.thread_role(image, frames)
        rows += [f'## {role} ({tid}, {len(frames)})', '']
        if role.startswith('game thread'):
            rows.extend(perf.phases(image, frames, 12, plugin, None, None))
            rows.extend(perf.plugin_functions(plugin, frames, 12, None))
        rows.extend(perf.thread_detail(image, frames, 8))
    (out / 'stacks.md').write_text('\n'.join(rows) + '\n', encoding='utf8')
    return True


def covers_budget(limits, budget):
    steps, late = budget['stepped'], budget['late_stepped']
    expected = dict(step_late=late, step_on_time=steps-late, draw_late=budget['late']-late,
                    draw_on_time=budget['frames']-steps-budget['late']+late)
    return all(limits.get(key, {}).get('n', 0) == count for key, count in expected.items()) and all(
        sum(item[k] for k in ('game_late', 'fence_late', 'tail_late')) == (item['n'] if key.endswith('_late') else 0)
        for key, item in limits.items())


def load_profile(periods, cores):
    """Describe load without dropping a single frame from the acceptance window."""
    bins = {}
    for p in periods:
        if 'other_cores' not in p or not 0 <= p['late'] <= p['frames']:
            continue
        key = 'light' if p['other_cores'] < cores/5 else 'medium' if p['other_cores'] < cores/3 else 'busy'
        row = bins.setdefault(key, dict(frames=0, late=0, ms=0., worst=0., samples=0, enemies=0))
        for name in ('frames', 'late', 'ms', 'enemies'):
            row[name] += p[name]
        row['worst'] = max(row['worst'], p['worst'])
        row['samples'] += 1
    for row in bins.values():
        row['fps'] = round(row['frames']*1000/row['ms'], 2)
        row['missed_pct'] = round(row['late']*100/row['frames'], 2)
        row['avg_enemies'] = round(row.pop('enemies')/row['samples'], 1)
    return bins


def _core_hints(text):
    """Read the two successful startup hints from the input and Present threads."""
    hints = {}
    for row in re.findall(r'^(?:\[\d\d:\d\d:\d\d\.\d{3}\] )?PERF CORE ([^\r\n]*)', text, re.M):
        match = re.fullmatch(r'(game|render)=([0-9]{1,2}) previous=[0-9]{1,3}', row)
        if not match:
            return {}  # includes "no hint for ..." and truncated records
        role, logical = match.groups()
        if role in hints or int(logical) >= 64:
            return {}  # ambiguous capture or outside the single group supported by ChooseCores
        hints[role] = int(logical)
    return hints


def core_hints_confirmed(settings, hints):
    requested = [s for s in settings if s.startswith('PerfPreferCores=')]
    return requested == ['PerfPreferCores=1'] and set(hints) == {'game', 'render'} and hints['game'] != hints['render']


def render_setup(text):
    """Measure the presentation surface separately from the single-sample effects target."""
    mode = re.findall(r'FRAMERATE display (\d+) Hz, cap (-?\d+)', text)
    samples = re.findall(r'PERF RENDER swap chain .*?windowed \d+, samples (\d+)', text)
    resolve = re.findall(r'FLIP resolved \d+x\d+ MSAA (\d+) to presentation buffer', text)
    scene = re.findall(r'SCENEPOOL installed: (\d+) worker threads', text)
    havok = re.findall(r'HAVOKMT (?:worker threads \d+ -> (\d+)|(\d+) worker threads process)', text)
    hints = _core_hints(text)
    return dict(display_hz=int(mode[-1][0]) if mode else None, cap=int(mode[-1][1]) if mode else None, hints=hints,
                swap_samples=int(samples[-1]) if samples else None, resolve_samples=int(resolve[-1]) if resolve else None,
                scene_workers=int(scene[-1]) if scene else None, havok_workers=int(''.join(havok[-1])) if havok else None)


def report(out):
    import combined_bench
    import perf_report

    run = json.loads((out / 'run.json').read_text(encoding='utf8'))
    log = out / 'vehiclecrew.log'
    missing = []
    if run.get('drive_rc') != 0 or run.get('game_running', True) or run.get('unrestored') != []:
        missing.append('运行、静音或文件恢复未通过')
    for key in ('error', 'key_error'):
        if run.get(key):
            missing.append(run[key])
    if 'start_tod' not in run or not log.is_file() or not (out / 'cpu.txt').is_file():
        dump(out / 'combat.json', dict(valid=False, missing=missing + ['没有完整的战斗采样']))
        print('Capture incomplete', missing)
        return 1
    start, end = run['windows']['cpu']
    seconds = end - start
    # perf_report's readers expect local wall times. Shift by the capture machine's offset, also over midnight.
    offset = run['start_tod'] - perfrun.tod(start)
    window = (start + offset, end + offset)
    text = log.read_text(encoding='utf8', errors='replace')
    if fault := ground_fault(text):
        missing.append(fault)
    if run.get('flip') and ('FLIP kept blt' in text or 'FLIP the flip swap chain was refused' in text
                            or 'FLIP resolved ' not in text):
        missing.append('未确认多重采样画面已用翻转模式呈现')
    if any(int(failed) or int(occluded) for failed, occluded in
           re.findall(r'PRESENT calls [\d.]+/s; failed (\d+), occluded (\d+)', text)):
        missing.append('存在呈现失败或窗口被遮挡')
    raw = text.splitlines()
    observed = activity(raw, run['start_tod'], seconds)
    setup = render_setup(text)
    if run.get('prefer_cores') and not core_hints_confirmed(run['ini'], setup['hints']):
        missing.append('未确认游戏和渲染线程收到不同的首选处理器提示')
    for setting, field in (('SceneWorkers','scene_workers'), ('HavokWorkers','havok_workers'), ('FrameRateCap','cap')):
        want = next((int(s.split('=', 1)[1]) for s in run['ini'] if s.startswith(setting+'=')), None)
        if want and setup[field] != want:
            missing.append(f'未确认 {setting}={want} 生效')
    fx = observed['native_fx']
    if fx['ran'] + fx['skipped'] != fx['total']:
        missing.append('原生粒子更新计数不符')
    if fx['skipped'] or fx['capped']:
        missing.append('原生粒子已触发既有跳步或发射限额，不能作为全效果结果')
    evt = observed['events']
    census = perf_report.read_census(log, window)
    actual = {name.lower().split('/')[-1]: top for name, (_, top) in census.get('teams', {}).get(1, {}).items()}
    for kind in run['groups']:
        if not actual.get(kind):
            missing.append(f'未检测到 {kind}')
    if run.get('checks', 0) >= 4 and (observed['invalid_hit_batches'] or observed['hit_batches'] != len(observed['periods'])):
        missing.append('伤害来源记录缺失或与当期总数不符')
    if observed['measured_s'] < .85*seconds:
        missing.append('战斗计数覆盖不足')
    if not evt['rounds_player']:
        missing.append('未检测到玩家发射')
    if not evt['rounds_squad']:
        missing.append('未检测到 NPC 步兵发射')
    if not evt['rounds_support']:
        missing.append('未检测到 NPC 载具发射')
    if not evt['enemy_hits'] and not evt['rounds_enemy']:
        missing.append('未检测到敌方发射或造成伤害')
    if not observed['layers']['particles'] or not any(view['drawn'] for view in observed['views']):
        missing.append('未检测到新增分层粒子和特效绘制')
    cpu_ms = perf_report.read_cpu(out / 'cpu.txt').get('total')
    others = None
    if cpu_ms is None or not run.get('machine'):
        missing.append('缺少 CPU 负载采样')
    else:
        others = round(max(0, run['machine']['busy_cores'] - cpu_ms / (1000 * perf_report.sampled_s(run))), 2)
        if why := perfrun.contention(run, cpu_ms / (10 * perf_report.sampled_s(run))):
            missing.append(why)
    budget = combined_bench.summarize170(out)
    if not budget:
        missing.append('没有完整的 5 秒帧率窗口')
    elif run.get('lean') and not covers_budget(observed['limits'], budget):
        missing.append('轻量帧耗时分解与完整窗口帧数不符')
    if run.get('checks', 0) >= 2 and budget:
        if not fx['total'] or fx['frames'] != budget['frames']:
            missing.append('原生粒子更新记录未覆盖完整窗口')
        if not setup['swap_samples']:
            missing.append('缺少交换链采样数')
    npc = perf_report.read_npc_parallel(log, window)
    if npc.get('faults') or npc.get('differs'):
        missing.append('NPC 并行决策存在异常或与主线程结果不符')
    if observed['updates'] or 'stacks' in run['windows']:
        engine = Path(perf_report.edf_dll())
        if not engine.is_file() or (run.get('engine_sha256') and digest(engine) != run['engine_sha256']):
            missing.append('分析机游戏版本不匹配，未解析对象更新函数')
        else:
            image = perf_report.Image(str(engine), names='stacks' in run['windows'])
            for item in observed['updates']:
                item['name'] = image.name(item['rva'])
            if 'stacks' in run['windows'] and (not (out / 'stacks.txt').is_file() or not stack_report(out, run, image)):
                missing.append('缺少请求的调用栈采样')
    if any('TARGETGRID MISMATCH' in line or 'TARGETGRID SEARCH MISMATCH' in line for line in raw):
        missing.append('原生目标搜索与索引结果不一致')
    if observed['layers']['overflow']:
        missing.append('粒子事件队列溢出')
    if any(sample['instances'] > sample['capacity'] for sample in observed['uploads']):
        missing.append('粒子上传容量异常')
    times = {key: round(run[b] - run[a], 2) for key, a, b in (
        ('launch', 'launch', 'entered'), ('load_and_spawn', 'entered', 'deployed'),
        ('sample', 'deployed', 'done'), ('restore', 'done', 'returned'), ('total', 'started', 'returned')) if a in run and b in run}
    load = load_profile(observed['periods'], run['machine']['cores']) if run.get('machine') else {}
    data = dict(valid=not missing, missing=missing, load_profile=load, setup=setup,
                stable170=bool(not missing and budget and budget['periods']==budget['passed_periods']),
                timings_s=times, budget=budget, sha256=run['sha256'], enemies=actual, other_busy_cores=others, **observed,
                gpu=perf_report.gpu_summary(out / 'gpu.csv'), scene=census.get('scene', {}),
                npc=npc, frame=perf_report.read_frame_split(log, window), render=perf_report.read_render(log, window),
                work_ms_per_step={f'{kind}/{name}': round(ms/steps, 5)
                                  for (kind, name), (_, ms, _, steps) in perf_report.read_plugin_work(log, window).items() if steps})
    dump(out / 'combat.json', data)
    summary = ['# 混合战斗快测', '', '本轮无效，' + '、'.join(missing) if missing else '本轮检测项目均有实测记录。', '']
    cap = re.findall(r'FRAMERATE display \d+ Hz, cap (-?\d+)', text)
    sizes = sorted({v['size'] for v in observed['views']})
    summary += [f"分辨率 {', '.join(sizes) or '未知'}，限帧设置 {cap[-1] if cap else '未知'}，"
                f"兵种 {run.get('soldier', 'ranger')}，敌群 {run.get('roster', 'mixed')}，快测预加载{'开启' if run.get('quick') else '关闭'}。",
                f"插件 SHA-256 `{run['sha256']}`。", '']
    if setup['display_hz']:
        summary += [f"显示器报告 {setup['display_hz']} Hz。帧率按引擎输入间隔计。交换链采样数 {setup['swap_samples'] or '未知'}，"
                    f"场景线程 {setup['scene_workers'] or '未知'}，物理线程 {setup['havok_workers'] or '未知'}。", '']
    if run.get('prefer_cores'):
        hints = setup['hints']
        summary += [f"首选逻辑处理器提示记录为游戏线程 {hints.get('game', '未确认')}，渲染线程 {hints.get('render', '未确认')}。"
                    "调度器仍可迁移线程。", '']
    if fx['total']:
        summary += ['原生粒子在完整窗口内更新 {ran}/{total} 次，跳过 {skipped} 次，单步峰值 {peak}，限制发射器 {capped} 次。'.format(**fx), '']
    else:
        summary += ['缺少完整窗口的原生粒子更新计数。', '']
    summary += [f"采样模式{'轻量' if run.get('lean') else '详细'}，游戏优先级{'普通' if run.get('normal_priority') else '低于普通'}。"
                + '本轮临时设置 ' + '、'.join(run['ini']) + '。', '']
    if others is not None:
        note = '后台负载偏高，避免与空闲时的成绩直接比较。' if others * 3 >= run['machine']['cores'] else ''
        summary += [f"实测期间其他进程平均占用约 {others} 个逻辑核。{note}", '']
    if budget and not missing:
        summary += [f"完整窗口平均 {budget['fps']} FPS，最长帧 {budget['worst_ms']} ms。"
                    f"超过 170 Hz 帧预算的比例为 {budget['missed_pct']}%，达标窗口 {budget['passed_periods']}/{budget['periods']}。", '']
    summary += [f"战斗计数覆盖 {observed['measured_s']} 秒，玩家发射 {evt['rounds_player']}，NPC 步兵发射 {evt['rounds_squad']}，"
                f"友方载具发射 {evt['rounds_support']}，敌方有效伤害事件 {evt['enemy_hits']}。",
                f"两个或更多特效采样点间新增分层粒子 {observed['layers']['particles']}，队列溢出 {observed['layers']['overflow']}。",
                '', '| 敌方种类 | 计划数量 | 采样峰值 | 可归属的伤害事件 |', '|---|---:|---:|---:|']
    for key, n in run['groups'].items():
        hits = observed['enemy_hits_by_kind'].get(key, 0) if run.get('checks', 0) >= 3 else '未采集'
        summary.append(f'| {key} | {n} | {actual.get(key, 0)} | {hits} |')
    summary += ['', '只归类有明确攻击者且确实扣血的记录。零次表示未确认该类型造成伤害，无法由此推断它没有攻击。']
    if run.get('checks', 0) >= 4:
        summary += [f"有效伤害中有 {observed['unlisted_hits']} 次未能归类，来源记录异常 {observed['invalid_hit_batches']} 期。"]
    if load:
        summary += ['', '## 后台负载与帧时间', '',
                    '按约半秒的战斗记录分组，和完整 5 秒窗口的起止时间不同。只用于观察，所有窗口仍参与验收。', '',
                    '| 其他进程 CPU 占比 | 秒 | 平均敌数 | FPS | 超预算比例 | 最长帧（毫秒） |', '|---|---:|---:|---:|---:|---:|']
        for key, label in (('light', '低于 20%'), ('medium', '20% 至不足 1/3'), ('busy', '至少 1/3')):
            if key in load:
                row = load[key]
                summary.append(('| ' + label + ' | ' + f"{row['ms']/1000:.2f}" +
                                ' | {avg_enemies} | {fps} | {missed_pct}% | {worst:.2f} |').format(**row))
    if data['frame'] and not missing:
        if observed['limits']:
            summary += ['', '## 超过 170 FPS 帧预算的位置', '',
                        '按首次超出预算的阶段计数。各行耗时是相应帧的平均值，单位为毫秒。', '',
                        '| 类型 | 帧数 | 等待前超时 | 等渲染时超时 | 帧尾超时 | 总计 | 模拟 | 等渲染 | 帧尾 |',
                        '|---|---:|---:|---:|---:|---:|---:|---:|---:|']
            for key, label in (('step_late','模拟超时'), ('draw_late','纯渲染超时'),
                               ('step_on_time','模拟按时'), ('draw_on_time','纯渲染按时')):
                if key in observed['limits']:
                    summary.append(('| ' + label + ' | {n} | {game_late} | {fence_late} | {tail_late} | '
                                    '{ms:.3f} | {step_ms:.3f} | {fence:.3f} | {tail:.3f} |').format(**observed['limits'][key]))
            if any(item.get('game_samples') for item in observed['limits'].values()):
                summary += ['', '## 线程占用', '',
                            'CPU 毫秒数根据线程周期估算。视图指相邻两次渲染同步之间的场景绘制，与主线程重叠。', '',
                            '| 类型 | 主线程样本 | 等待前耗时 | 主线程 CPU | CPU 超时帧 | 视图样本 | 视图耗时 | 视图 CPU |',
                            '|---|---:|---:|---:|---:|---:|---:|---:|']
                for key, label in (('step_late','模拟超时'), ('draw_late','纯渲染超时'),
                                   ('step_on_time','模拟按时'), ('draw_on_time','纯渲染按时')):
                    item = observed['limits'].get(key, {})
                    if item.get('game_samples'):
                        summary.append(('| ' + label + ' | {game_samples} | {before:.3f} | {game_cpu:.3f} | '
                                        '{game_cpu_late} | {view_samples} | {view_wall} | {view_cpu} |').format(**item))
            if any(item.get('detailed') for item in observed['limits'].values()):
                summary += ['', '## 主线程分项耗时', '',
                            '单位为毫秒。各项可能嵌套，已包含在上面的阶段时间内。', '',
                            '| 类型 | 弹道批处理 | 异常数值检查 | 插件更新 | 动画池 | 场景池 | 计时与统计 |',
                            '|---|---:|---:|---:|---:|---:|---:|']
                for key, label in (('step_late','模拟超时'), ('step_on_time','模拟按时'),
                                   ('draw_late','纯渲染超时'), ('draw_on_time','纯渲染按时')):
                    item = observed['limits'].get(key, {})
                    if item.get('detailed'):
                        summary.append('| ' + label + ' | ' + ' | '.join(f'{item[k]:.3f}' for k in DETAIL_FIELDS) + ' |')
        if observed['uploads']:
            summary.extend(['', '## 粒子上传采样', '', '| 时间（秒） | 实例数 | 映射容量（KiB） |', '|---:|---:|---:|'])
            for sample in observed['uploads']:
                summary.append(f"| {sample['end_s']} | {sample['instances']} | {sample['capacity']*48/1024:g} |")
            summary.extend(['', '表中容量是动态缓冲区的大小。实际传输量和驱动分配量未测。'])
        summary += ['', '## 游戏线程耗时', '', '| 阶段 | 毫秒/帧 |', '|---|---:|']
        for field, label in (('steps', '模拟步合计'), ('draw', '录制绘制命令'), ('fence wait', '等待渲染线程'), ('tail', '帧尾及限帧等待')):
            summary.append(f"| {label} | {data['frame'][field]:.3f} |")
        if data['render']:
            render = data['render']
            summary += ['', f"Present 平均 {render['call_ms']:.3f} ms，最长 {render['call_worst']:.2f} ms。"
                        '它和游戏线程等待可能重叠。']
        if observed['slow']:
            summary += ['', '## 采样内的长帧', '', '按耗时列出最长的 10 帧，各阶段单位为毫秒。', '',
                        '| 结束时间（秒） | 整帧 | 步数 | 应用 | 绘制 | 模拟 | 等渲染 | 帧尾 |',
                        '|---:|---:|---:|---:|---:|---:|---:|---:|']
            for item in sorted(observed['slow'], key=lambda p: -p['ms'])[:10]:
                summary.append('| {end_s} | {ms} | {steps} | {app_ms} | {draw_ms} | {simulation_ms} | {fence_ms} | {tail_ms} |'.format(**item))
    if observed['updates'] and not missing:
        summary += ['', '## 对象更新采样', '', '每 16 次更新约抽查 1 次，每期只记录耗时最高的 12 个入口。'
                    '名称依据虚表推断，共用同一函数的对象会合计。样本合计不代表整帧耗时。', '',
                    '| 更新入口 | 样本 | 合计（ms） | 单次均值（μs） |', '|---|---:|---:|---:|']
        for item in observed['updates'][:12]:
            n, ms = item['samples'], item['sampled_ms']
            if n:
                summary.append(f"| {item['name']} | {n} | {ms:.3f} | {1000*ms/n:.2f} |")
    summary += ['', '## 场景内弹体和粒子', '', '| 类型 | 平均数量 | 峰值 |', '|---|---:|---:|']
    for name, (mean, peak) in data['scene'].items():
        if re.search('bullet|particle|shellcase|explosion|debris', name, re.I):
            summary.append(f'| {name} | {mean:.1f} | {peak} |')
    summary += ['', '## 流程耗时', '', '| 环节 | 秒 |', '|---|---:|']
    for key, label in (('launch','启动到任务入口'), ('load_and_spawn','读盘至战斗就绪'), ('sample','采样及可选调用栈'),
                       ('restore','退出和还原'), ('total','合计（不含排队和编译）')):
        if key in times:
            summary.append(f'| {label} | {times[key]} |')
    summary += ['', '玩家在测试场受保护。敌方命中统计只计造成生命损失的事件。不同种类的峰值可能不在同一帧。',
                '快测仅覆盖本次配置及场景。检测通过与稳定 170 FPS 分开判定。']
    (out / 'summary.md').write_text('\n'.join(summary) + '\n', encoding='utf8')
    print('\n'.join(summary))
    return int(bool(missing))



def _batch_write(out, plan, rows, analyzed):
    """Checkpoint after each restored run. Interrupted and capture-only series never count as passes."""
    complete = len(rows) == len(plan)
    captured = complete and all(row['captured'] for row in rows)
    valid = complete and all(row['valid'] for row in rows) if analyzed else None
    stable = valid and all(row['stable170'] for row in rows) if analyzed else None
    lines = ['# 混合战斗批次', '',
             f'已记录 {len(rows)}/{len(plan)} 轮。' + (
                 '仅采集，尚未分析。' if not analyzed else '全部窗口达到 170 FPS。' if stable else
                 '存在未达标窗口。' if valid else '存在未完成或无效采样，不能确认稳定性。'),
             '', '| 轮次 | 兵种 | 平均 FPS | 最长帧 ms | 超预算 | 通过窗口 | 结果 |',
             '|---|---|---:|---:|---:|---:|---|']
    for row in rows:
        b = row.get('budget') or {}
        link = row['folder']
        target = f'{link}/summary.md'
        if (out/target).is_file():
            link = f'[{link}]({target})'
        reason = '、'.join(row['missing']).replace('|','/').replace('\n',' ')
        state = reason or ('待分析' if not analyzed else '达标' if row['stable170'] else '未达标')
        lines.append(f"| {link} | {row['soldier']} | {b.get('fps', '—')} | {b.get('worst_ms', '—')} | "
                     f"{str(b['missed_pct'])+'%' if b else '—'} | {b.get('passed_periods', 0)}/{b.get('periods', 0)} | {state} |")
    lines += ['', '每个完整窗口都必须达到 170 FPS，且每个窗口超过 5.88 毫秒的帧不多于 1%。'
              '每轮独立验证，保留无效样本和未达标窗口。']
    batch = dict(plan=plan, runs=rows, complete=complete, captured=captured, valid=valid,
                 stable170=stable, remaining=plan[len(rows):])
    for name, content in (('batch.json', json.dumps(batch, ensure_ascii=False, indent=2)), ('summary.md', '\n'.join(lines))):
        temp = out / (name + '.tmp')
        temp.write_text(content + '\n', encoding='utf8')
        temp.replace(out/name)
    return valid if analyzed else captured


def sample_batch(out, plan, capture, analyze):
    """Each launch keeps its own lease, restoration checks, logs and five-second budget windows."""
    if not plan or any(s not in LOADOUTS for s in plan):
        raise ValueError('Invalid combat batch plan')
    if capture:
        out.mkdir(exist_ok=False, parents=True)
    rows = []
    fingerprints = None
    _batch_write(out, plan, rows, analyze is not None)
    for i, soldier in enumerate(plan, 1):
        folder = out / f'{i:02d}-{soldier}'
        print(f'Combat {i}/{len(plan)}: {soldier} -> {folder}', flush=True)
        row = dict(folder=folder.name, soldier=soldier, captured=False, valid=False, stable170=False, missing=[])
        rows.append(row)
        try:
            rc = capture(folder, soldier) if capture else 0
            run = json.loads((folder/'run.json').read_text(encoding='utf8'))
            if run.get('unrestored') != [] or run.get('game_running', True) or run.get('drive_rc') != 0:
                raise RuntimeError('未确认游戏正常退出、静音和原文件还原，停止后续测试')
            if run.get('soldier') != soldier:
                raise RuntimeError('实测兵种与本轮计划不符')
            same = (run['sha256'], run['files']['Plugins/EDF6AutoTurret.dll'], run['engine_sha256'])
            if not all(same) or run['files']['Plugins/EDF6VehicleCrew.dll'] != same[0]:
                raise RuntimeError('未核实游戏和插件版本')
            if fingerprints is not None and same != fingerprints:
                raise RuntimeError('批次内游戏或插件版本发生变化')
            fingerprints = same
            row['sha256'] = same[0]
            row['captured'] = not rc and not run.get('error') and not run.get('key_error')
            if not row['captured']:
                row['missing'].append(run.get('error') or run.get('key_error') or '采集失败')
            if analyze is not None:
                status = analyze(folder)
                data = json.loads((folder/'combat.json').read_text(encoding='utf8'))
                row['missing'].extend(data['missing'])
                budget = data.get('budget')
                if budget:
                    detail = json.loads((folder/'budget170.json').read_text(encoding='utf8'))
                    windows = detail['windows']
                    passed = sum(w['passed'] for w in windows)
                    if not windows or len(windows) != budget['periods'] or passed != budget['passed_periods']:
                        raise RuntimeError('明细窗口与报告汇总不符')
                    row.update(budget=budget, failed_windows=[j for j, w in enumerate(windows, 1) if not w['passed']])
                if data.get('sha256') != same[0] or not budget or not (folder/'summary.md').is_file():
                    row['missing'].append('缺少与本次版本匹配的完整报告')
                if (status or not data.get('valid')) and not row['missing']:
                    row['missing'].append('本轮验证失败')
                row['valid'] = not row['missing']
                row['stable170'] = bool(row['valid'] and data.get('stable170') and not row['failed_windows'])
        except Exception as exc:
            row['missing'].append(str(exc))
            print('Combat batch stopped:', exc, flush=True)
            _batch_write(out, plan, rows, analyze is not None)
            return 1
        passed = _batch_write(out, plan, rows, analyze is not None)
    print('Batch summary:', out/'summary.md', flush=True)
    return 0 if passed else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_mutually_exclusive_group()
    actions.add_argument('--report', type=Path, help='analyze a captured run without starting the game')
    actions.add_argument('--collect-only', action='store_true', help='capture only, analysis can run on a separate host')
    actions.add_argument('--dry-run', action='store_true', help='build the mission in memory only')
    actions.add_argument('--prepare-range', type=Path, help='build matching test assets into a new folder without installing')
    parser.add_argument('--range-assets', type=Path, help='temporarily place the matching assets prepared on a build host')
    parser.add_argument('--soldier', choices=(*LOADOUTS, 'all'), default='ranger',
                        help='all runs one separate game per soldier')
    parser.add_argument('--repeat', type=int, default=1, metavar='N', help='repeat the chosen soldier(s) N times')
    parser.add_argument('--roster', choices=ROSTERS, default='mixed')
    parser.add_argument('--pve', action='store_true', help='build committed files and analyze on PVE, no local compile fallback')
    parser.add_argument('--pve-config', type=Path, help='remote-check.json for --pve')
    parser.add_argument('--out', type=Path)
    parser.add_argument('--dll', type=Path, default=Path(perfrun.DEFAULT_DLL))
    parser.add_argument('--seconds', type=int, default=15)
    parser.add_argument('--calls', type=int, choices=(0, 1, 2), default=0, help='D3D11 calls: off (default), counts, timing')
    parser.add_argument('--stacks', type=int, default=0, choices=range(0, 31), metavar='0..30',
                        help='additional seconds of stack sampling after the clean measurement')
    parser.add_argument('--scale', type=int, choices=(1, 2, 3, 4), default=1, help='enemy count multiplier')
    parser.add_argument('--quick', action='store_true', help='skip placement-menu preloads for this fixture only')
    parser.add_argument('--headroom', action='store_true', help='use a temporary 200 FPS cap for this measurement')
    parser.add_argument('--cap', type=int, choices=range(170, 241), metavar='170..240', help='override the cap for this test')
    parser.add_argument('--normal-priority', action='store_true', help='measure at normal game priority, never above normal')
    parser.add_argument('--prefer-cores', action='store_true', help='hint separate game/render cores for this process only')
    parser.add_argument('--flip', action='store_true', help='test the developer flip swap chain with MSAA resolve')
    parser.add_argument('--lean', action='store_true', help='keep frame/attack counts, omit detailed task and GPU timing')
    parser.add_argument('--scene-workers', type=int, choices=range(0, 65), metavar='0..64')
    parser.add_argument('--havok-workers', type=int, choices=range(0, 16), metavar='0..15')
    args = parser.parse_args()
    if args.repeat < 1:
        parser.error('--repeat must be positive')
    if args.report or args.prepare_range:
        if args.repeat != 1 or args.soldier == 'all':
            parser.error('--repeat and --soldier all apply to captures')
    if args.report:
        if (args.report/'batch.json').is_file():
            batch = json.loads((args.report/'batch.json').read_text(encoding='utf8'))
            return sample_batch(args.report, batch['plan'], None, report)
        return report(args.report)
    if args.prepare_range:
        prepare_range(args.prepare_range)
        return 0
    plan = (tuple(LOADOUTS) if args.soldier == 'all' else (args.soldier,)) * args.repeat
    if args.dry_run and not args.pve:
        if len(plan) > 1:
            print('Sample order:', ', '.join(plan))
        print({name: len(blob) for name, blob in mission(args.scale, args.roster).items()})
        return 0
    if args.seconds < 12 or args.seconds > 120:
        parser.error('--seconds must be 12..120')
    import drive
    import gamedir
    import gamelease
    game = gamedir.find_or_dev()
    out = (args.out or ROOT / 'tmp' / 'perf' / time.strftime('combat-%m%d-%H%M%S')).resolve()
    if not args.dry_run and out.exists():
        parser.error(f'output directory already exists: {out}')

    def run_samples(assets, analyze, expected=None):
        def capture(folder, soldier):
            with gamelease.lease(game, 'combat_bench (silent)'), drive.test_mount(game):
                # A concurrent build must never silently replace one member of a PVE batch.
                if expected and any(digest(ROOT/'build'/file) != sha for file, sha in expected.items()):
                    raise RuntimeError('PVE binaries changed after verification')
                return collect(game, folder, args.seconds, args.dll.resolve(), calls=args.calls, quick=args.quick, scale=args.scale,
                               stacks=args.stacks, headroom=args.headroom, assets=assets, soldier=soldier, roster=args.roster,
                               lean=args.lean, scene_workers=args.scene_workers, havok_workers=args.havok_workers,
                               cap=args.cap, normal_priority=args.normal_priority, flip=args.flip, prefer_cores=args.prefer_cores)
        if len(plan) > 1:
            return sample_batch(out, plan, capture, analyze)
        rc = capture(out, plan[0])
        if not (out/'run.json').is_file():
            return rc or 1
        return rc if analyze is None else analyze(out) or rc

    if args.pve:
        if live_place.refusal():
            parser.error('--pve captures on this machine, and tests belong on the laptops: build, then run it without --pve')
        if args.range_assets or args.collect_only or args.dll != Path(perfrun.DEFAULT_DLL):
            parser.error('--pve supplies its own map and binaries and includes analysis')
        import combat_remote
        return combat_remote.execute(args, run_samples)
    return run_samples(args.range_assets, None if args.collect_only else report)


if __name__ == '__main__':
    raise SystemExit(live_place.run(main, __file__, lambda a: '--pve' not in a))
