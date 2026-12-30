"""Audit remaining D3D11 traffic in one or more bounded capture directories.

Each directory contains vehiclecrew.log and measurements.json. Raw API counts
stay separate from credited host inputs and from cumulative subsystem reports.
A --control is an independent run of the same fixture with replacement draws
disabled. Different profiles can be listed, never merged into a single rate.
"""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import sys

import _paths  # noqa: F401
import perf_surface
import render_coverage as rc


def _sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _signature(value) -> str:
    return _sha(json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode('utf-8'))


def _valid(value) -> bool:
    return isinstance(value, str) and bool(re.fullmatch('[0-9a-f]{64}', value))


def _tag(line: str) -> dict:
    return dict(re.findall(r'\b(\w+)=([^ \r\n]+)', line))


def _snapshots(text: str) -> list[dict]:
    # Never add subsystem summaries together or subtract them from RCOV.
    # Only preserve a last observation for each category of each pass.
    pattern = re.compile(
        r'\b(?:(?:MESH12 coverage|FIELDCOLOR12 batchSubmit|MESHCOLOR12 (?:coverage|summary)|'
        r'UI12 (?:hud|trails) summary|UI12 MS(?= published=)|INSTANCE12 result|DEBRIS12 summary|'
        r'(?:MARKS|PLANT)12 draw|(?:LAYER|LIGHTING|AO|LEAF)12 [\w-]+(?= generation=\d+ frames=)|'
        r'(?:SKY|CLUSTER|DECAL|FXAA)12(?= generation=\d+ frames=)|'
        r'RENDER DX12 post (?:full|plain))[\s=])')
    fields = {'calls', 'attempts', 'frames', 'lists', 'draws', 'views', 'reused', 'eligible',
              'attempted', 'seenDraws', 'fieldSeen', 'native', 'nativeDraws', 'drawn', 'submitted',
              'commands', 'nativeInstances', 'published', 'proof', 'proofs', 'approved', 'replayed',
              'replay', 'fallback', 'refused', 'stock', 'other', 'indirect', 'actualDraws',
              'checkedInputs', 'accepted', 'batches', 'committed', 'failed', 'checkedBatches',
              'occupiedCells', 'totalCells', 'fieldNative', 'merged', 'busy', 'extra','rejected'}
    latest = {}
    for line in text.splitlines():
        tag = pattern.search(line)
        if not tag:
            continue
        head = tag[0].rstrip(' =')
        detail = _tag(line[tag.start():])
        if not fields.intersection(detail):
            continue
        label = [head]
        for key in ('pass', 'lane', 'draw', 'slice'):
            if key in detail and re.fullmatch(r'[A-F0-9]{1,8}', detail[key]):
                label.append(key + '=' + detail[key])
        values = {k: int(v) for k, v in detail.items()
                  if k in fields | {'generation'} and re.fullmatch(r'[0-9]{1,20}', v)}
        if head == 'FIELDCOLOR12 batchSubmit':
            # 'committed' describes this single batch. 'draws' is cumulative.
            values.pop('committed', None)
        if any(k in values for k in ('native', 'published', 'submitted', 'replayed', 'fallback', 'stock', 'refused')):
            latest[' '.join(label)] = values
    return [dict(label=k, **v) for k, v in sorted(latest.items())]


def _trace_info(trace):
    """Keep legacy totals intact. Opaque API calls and input counts differ."""
    diagnostics = []
    totals, end = trace['totals'], trace['end'] or {}
    if not trace['finished'] or trace['partial_chunks'] or trace['sessions'] != 1:
        diagnostics.append('incomplete or ambiguous capture session')
    for key in ('failed', 'changed'):
        if trace['catalog'].get(key):
            diagnostics.append(f'{key} monitor sites')
    for key in ('unknown', 'untrusted', 'conflict', 'spill', 'other', 'badCredit'):
        if totals.get(key):
            diagnostics.append(f'{key}={totals[key]}')
    for key in ('losses', 'otherWorld', 'otherPresent', 'lateOwners', 'menu'):
        if end.get(key):
            diagnostics.append(f'{key}={end[key]}')
    if not totals['observed_main'] and not totals.get('replaced_inputs'):
        diagnostics.append('no observed main work')
    if any(f['worlds'] != 1 for f in trace['frames']):
        diagnostics.append('multi-view capture')
    if any(f['calls'] == 0 for f in trace['frames']):
        diagnostics.append('empty frame')
    host = trace.get('host11')
    if host and (host['failed_sync'] or host['excluded']):
        diagnostics.append('failed or untrusted host transfer calls')
    by_site = {}
    channels = trace.get('channels', {})
    tagged_main = {p: sum(s['by_path'][p] for s in channels.values()) for p in ('Game11','Native12')}
    for site in trace['sites']:
        api = site['by_path']
        rva = int(site['rva'], 16)
        activity = sum(api.values())
        if rva == 0 and any(api[p] != n for p,n in tagged_main.items()):
            diagnostics.append('unattributed main calls')
        elif site['family'] == 'other' and (api['Game11'] or api['Native12']):
            diagnostics.append('unrecognized main site ' + site['rva'])
        if any(op in rc.OPAQUE and (counts.get('Game11') or counts.get('Unknown'))
               for op, counts in site['by_op'].items()):
            diagnostics.append('opaque or unknown original work at ' + site['rva'])
        if activity and site['disposition'] in ('failed', 'changed'):
            diagnostics.append('activity at an unmonitored terminal')
        by_site[rva] = dict(site, activity=activity, host_frames=0, peak_host=0, native_frames=0,
                            indirect=site['by_op'].get('ExecuteIndirect', {}).get('Native12', 0))
    for f in trace['frames']:
        frame_host, frame_native = Counter(), set()
        for rva, path, op, n in f['events']:
            if path == 'Game11' and op not in rc.OPAQUE:
                frame_host[rva] += n
            if path == 'Native12':
                frame_native.add(rva)
        for rva, count in frame_host.items():
            site = by_site[rva]
            site['host_frames'] += 1
            site['peak_host'] = max(site['peak_host'], count)
        for rva in frame_native:
            by_site[rva]['native_frames'] += 1
    n = len(trace['frames'])
    for site in by_site.values():
        site['host_per_frame'] = site['game11']/n if n else None
        site['state'] = ('unmonitored' if site['disposition'] in ('failed', 'changed') else
                         'unknown' if site['unknown'] else 'deferred' if site['by_op'].get('CommandList') else
                         'mixed' if site['game11'] and site['by_path']['Native12'] else
                         'host' if site['game11'] else 'native_observed' if site['by_path']['Native12'] else
                         'support_only' if site['activity'] else 'unobserved')
    unresolved = sum(site.get('uncredited_native', site['by_path']['Native12'])
                     for addr, site in by_site.items() if addr not in rc.HOLDERS)
    holder = sum(site['by_path']['Native12'] for addr, site in by_site.items() if addr in rc.HOLDERS)
    info = dict(scope=trace['scope'], version=trace['begin']['version'], frames=n,
                goal=trace['begin']['goal'], delay=trace['begin'].get('delayMs'),
                end=end, catalog=trace['catalog'], totals=totals, sites=list(by_site.values()), channels=channels,
                host11=host,
                missing_original_counts=unresolved, chain_api=holder,
                support11=sum(totals['by_path'][k] for k in ('Extra11','Bridge11','Proof11')))
    return info, diagnostics


# These are dispatch/draw route selectors, not options such as creation of a
# different graphics device or display mode. The latter must remain identical.
_ROUTES = frozenset(name.lower() for name in (
    'NativeAO12', 'NativeFXAA12', 'NativeInterface12', 'NativeHud12', 'NativeTrails12',
    'NativeLayer12', 'NativeSky12', 'NativeLighting12', 'NativeCluster12', 'NativeLeaf12',
    'NativePlant12', 'NativeDecal12', 'NativeMarks12', 'NativeInstance12', 'NativeMesh12',
    'NativeField12', 'NativeFieldColor12', 'NativeFieldShadow12', 'NativeFieldMulti12',
    'NativePost12', 'NativePostShared12', 'NativeCloud12','NativeCompute12',
    'NativeScars12','NativeRayPack12'))


def _identity(meta, raw, trace, text, problems):
    capture = meta.get('render_capture', {})
    crew = meta.get('active_sha256')
    fleet = meta.get('fleet') or {}
    if not _valid(crew) or crew != meta.get('crew_sha256'):
        problems.append('unverified crew binary')
    if fleet and (not _valid(fleet.get('sha256')) or fleet['sha256'] != fleet.get('active_sha256') or
                  fleet.get('restored') is not True):
        problems.append('unverified fleet or restore')
    if (meta.get('ok') is not True or type(meta.get('rc')) is not int or meta.get('rc') != 0 or
            meta.get('unrestored') != [] or meta.get('game_running') is not False or
            meta.get('placed_files_remaining') is not False or meta.get('error') or meta.get('lifecycle_problems')):
        problems.append('driver, lifecycle or restoration failed')
    entries = meta.get('entries', [])
    targets = [e.get('target') for e in entries]
    if not targets or targets != meta.get('targets') or any(not e.get('entered') or e.get('problems') for e in entries):
        problems.append('unverified scene')
    index = 0 if len(entries) == 1 else None
    one_scene = None
    ini = {}
    for item in meta.get('ini', ()):
        key, sep, value = item.partition('=')
        if not sep or not re.fullmatch(r'\w+', key) or not value:
            problems.append('invalid INI override')
        ini[key.lower()] = value
    if ini.get('framed3d12') != '0':
        problems.append('D3D11On12 not explicitly disabled')
    options = {k:v for k,v in ini.items() if k not in _ROUTES}
    flags = sorted(k for k,v in ini.items() if k in _ROUTES and v == '1')
    if any(v not in ('0','1') for k,v in ini.items() if k in _ROUTES):
        problems.append('invalid route flag')
    if not capture:
        problems.append('legacy run lacks active configuration binding')
    else:
        if capture.get('version') != 1 or capture.get('log_sha256') != _sha(raw):
            problems.append('unverified log digest or schema')
        for key in ('active_ini_sha256','before_ini_sha256','expected_ini_sha256','environment_sha256',
                    'autopilot_sha256','fleet_sha256','turret_sha256','engine_sha256'):
            if not _valid(capture.get(key)):
                problems.append('missing capture hash ' + key)
        if capture.get('active_ini_sha256') != capture.get('expected_ini_sha256'):
            problems.append('observed INI differs from staged INI')
        if fleet and capture.get('fleet_sha256') != fleet.get('active_sha256'):
            problems.append('fleet changed during capture')
        offset = 0
        observed = []
        slots = capture.get('scenes', [])
        if len(slots) != len(entries):
            problems.append('missing scene receipts')
        for number, row in enumerate(slots):
            length = row.get('length')
            if type(length) is not int or length < 1 or offset + length > len(raw):
                problems.append('invalid scene length')
                break
            data = raw[offset:offset+length]
            offset += length
            if row.get('index') != number or row.get('log_sha256') != _sha(data):
                problems.append('scene segment mismatch')
            if row.get('final_ini_sha256') != capture.get('active_ini_sha256'):
                problems.append('in-session INI changed')
            if b'RCOV begin ' in data and b'RCOV end ' in data:
                observed.append(number)
                one_scene=data
        if len(observed) == 1 and observed[0] < len(entries):
            index = observed[0]
        else:
            problems.append('RCOV not confined to one verified scene')
    surface = perf_surface.review(text)
    direct = re.findall(r'\bPRESENT12 direct ([1-9]\d*x[1-9]\d*) source_samples=([1-9]\d*) format=(\d+) '
                        r'status=00000000 active\b', text)
    output = f'{direct[0][0]}x{direct[0][1]} fmt={direct[0][2]}' if len(direct) == 1 else None
    window = None
    # v5 ships both live edge checks. Deleting both cannot let a
    # damaged trace pass by falling back to the periodic whole-run gate.
    if 'RVIEW ' in text or (trace['begin']['version'] or 0) >= 5:
        # A later map cannot supply missing evidence for an earlier one.
        window = perf_surface.review_window(text)
        if one_scene is None or one_scene.count(b'RVIEW ') != 4:
            window['verified'] = False
            window['problems'].append('camera receipts outside this scene')
        if not window['verified']:
            problems.append('4K/8x RCOV surface witnesses invalid')
    elif not surface['verified']:
        problems.append('full 4K/8x surface evidence unavailable')
    target = (targets[index] or {}) if index is not None and targets else {}
    group = dict(crew=crew, fleet=capture.get('fleet_sha256') or fleet.get('active_sha256'),
                 turret=capture.get('turret_sha256'), autopilot=capture.get('autopilot_sha256'),
                 engine=capture.get('engine_sha256'))
    # Temporary map files may legitimately differ across maps. A stock
    # comparison of the same map must use identical assets. Common prop
    # and voxel libraries are also part of the cross-map profile.
    assets = meta.get('render_assets')
    files = {}
    if assets is not None:
        if (not isinstance(assets,dict) or assets.get('active') is not True or assets.get('restored') is not True or
                not _valid(assets.get('receipt')) or not isinstance(assets.get('files'),dict) or
                not assets['files'] or not all(_valid(v) for v in assets['files'].values())):
            problems.append('unverified temporary scene assets')
        else:
            files = assets['files']
    libraries = {k:v for k,v in files.items() if k.upper().startswith(('MAP/AF_FRINGE','MAP/VOXEL_'))}
    physical = {k:surface[k] for k in ('source','client','mode','isolated')}
    profile = dict(active=capture.get('active_ini_sha256'), environment=capture.get('environment_sha256'),
                   physical=physical, libraries=_signature(libraries),
                   window=(trace['begin']['goal'],trace['begin'].get('delayMs')),
                   output=output, surface=(window or surface)['verified'], version=trace['begin']['version'],
                   edge_checks=bool(window))
    if not target.get('map') or not target.get('mission'):
        problems.append('scene lacks map or mission identity')
    identity = dict(map=target.get('map'), mission=target.get('mission'), scene_index=index,
                scene_count=len(entries), fixture_sha256=_signature([target,files]), surface=surface['verified'], output=output,
                physical=physical, window_surface=window, builds=group, profile_sha256=_signature(profile), routes=flags,
                before_ini=capture.get('before_ini_sha256'), baseline_sha256=_signature(dict(
                    before=capture.get('before_ini_sha256'), settings=options,
                    environment=profile['environment'], window=profile['window'], surface=profile['surface'],
                    output=output, physical=physical, edge_checks=profile['edge_checks'], version=profile['version'])))
    # A later camera can reset the counters or reuse a lane number. Never
    # label its final cumulative record as an observation of the first.
    if len(entries) == 1:
        return identity,text
    if index is not None and one_scene and capture['scenes'][index].get('log_sha256') == _sha(one_scene):
        return identity,one_scene.decode('utf-8-sig',errors='replace')
    return identity,''


def audit(metadata, raw: bytes) -> dict:
    """One trace, at most one credited scene. Failed captures remain inspectable."""
    text = raw.decode('utf-8-sig', errors='replace')
    if 'RCOV begin ' not in text and metadata.get('ok') is False:
        # A load failure has no denominator. Retain a diagnostic entry in
        # a multi-run review instead of fabricating a zero-traffic frame.
        problems = ['no RCOV sample before driver failure']
        identity,_ = _identity(metadata,raw,{'begin':{'goal':None,'version':None}},text,problems)
        return dict(identity=identity, source_sha256=_sha(raw), trace=None,
                    latest_counters=[], problems=problems, verified=False)
    trace = rc.parse(text.splitlines())
    facts, problems = _trace_info(trace)
    identity,scene_text = _identity(metadata, raw, trace, text, problems)
    if trace['begin']['version'] < 3:
        problems.append('no independent replacement receipts')
    if facts['missing_original_counts']:
        problems.append('uncounted native-to-original mapping')
    return dict(identity=identity, source_sha256=_sha(raw), trace=facts,
                latest_counters=_snapshots(scene_text), problems=problems, verified=not problems)


def load_run(path: Path) -> dict:
    meta = json.loads((path/'measurements.json').read_text(encoding='utf-8-sig'))
    result = audit(meta, (path/'vehiclecrew.log').read_bytes())
    # No absolute paths or unfiltered player input in the handoff.
    result['name'] = path.name if re.fullmatch(r'[a-zA-Z0-9_.-]{1,96}', path.name) else result['source_sha256'][:12]
    return result


def compare(candidate: dict, control: dict) -> dict:
    """Count a separate baseline. Never define a stock denominator by summing native APIs."""
    a, b = candidate['identity'], control['identity']
    problems = []
    if not candidate['verified'] or not control['verified']:
        problems.append('uncertified capture')
    if candidate['source_sha256'] == control['source_sha256']:
        problems.append('reused control log')
    for key in ('builds', 'fixture_sha256', 'baseline_sha256'):
        if a[key] != b[key]:
            problems.append(f'unmatched {key}')
    if not candidate['trace'] or not control['trace']:
        return dict(control=control.get('name'),control_sha256=control['source_sha256'],matched=False,problems=problems)
    if control['trace']['totals']['by_path']['Native12']:
        problems.append('control also issued native replacements')
    if not control['trace']['totals']['game11']:
        problems.append('empty control workload')
    if not candidate['trace']['totals'].get('replaced_inputs'):
        problems.append('no live publication')
    comparison = dict(control=control.get('name'), control_sha256=control['source_sha256'],
                      matched=not problems, problems=problems)
    if problems:
        return comparison
    baseline = {row['rva']:row for row in control['trace']['sites']}
    sites = []
    for site in candidate['trace']['sites']:
        ref = baseline.get(site['rva'])
        if not ref or not site['stock_op']:
            continue
        # A separate live run is not deterministic. Any workload delta
        # remains explicit; replacing an idle site is never a measured saving.
        host = site['game11']
        replaced = site['replaced_inputs']
        stock = ref['game11']
        if not (host or replaced or stock):
            continue
        sites.append(dict(rva=site['rva'], control=stock, host=host, replaced=replaced,
                          input_delta=host + replaced - stock, stock_observed=stock > 0))
    comparison.update(sites=sites, control_game11=control['trace']['totals']['game11'])
    return comparison


def summary(runs: list[dict], controls=()) -> dict:
    if not runs:
        raise ValueError('at least one capture is required')
    if controls and len(controls) != len(runs):
        raise ValueError('supply one control per run, in the same order')
    identities = [run['identity'] for run in runs]
    issues = []
    if not all(r['verified'] for r in runs):
        issues.append('one or more captures cannot establish a matched profile')
    if len(set(run['source_sha256'] for run in runs)) != len(runs):
        issues.append('duplicate capture')
    if any(meta['builds'] != identities[0]['builds'] for meta in identities):
        issues.append('different builds')
    if any(meta['profile_sha256'] != identities[0]['profile_sha256'] for meta in identities):
        issues.append('different active profiles')
    pairs = [compare(run, control) for run,control in zip(runs,controls)]
    if controls and any(not p['matched'] for p in pairs):
        issues.append('control pair failed')
    distinct = len({m['map'] for m in identities if m['map']})
    if len(runs) > 1 and distinct < 2:
        issues.append('multiple captures but not multiple maps')
    return dict(scope='observed_terminals_only', verified=not issues, problems=issues,
                maps=distinct, runs=runs, controls=controls, pairs=pairs)


def _cell(value):
    return '—' if value is None else f'{value:,}' if isinstance(value, int) else value


def _name(value):
    return re.sub(r'[^A-Za-z0-9_.:-]', '_', str(value))[:96] if value else '—'


def _table(head, rows):
    yield '| ' + ' | '.join(head) + ' |'
    yield '|---|' + '---:|' * (len(head)-1)
    for row in rows:
        yield '| ' + ' | '.join(_cell(value) for value in row) + ' |'


def markdown(report):
    yield '# 原生渲染调用核查'
    yield ''
    yield ('同版与配置核验' + ('通过。' if report['verified'] else '未通过，各场独立列示。'))
    yield '仅统计采样帧中观测的入口。结果不代表耗时、可见像素、批次内实际执行的 GPU 工作或全引擎迁移率。'
    yield '“原输入”只计同一提交窗口内确认替代的原版操作。一笔输入可拆成多个图块，多笔输入也可合批。历史记录缺少独立依据时显示 —。'
    yield ''
    rows = []
    for run in report['runs']:
        f = run['trace']
        if not f:
            rows.append([_name(run.get('name')), _name(run['identity']['map']), '无记录', *([None]*7)])
            continue
        t = f['totals']
        rows.append([_name(run.get('name')), _name(run['identity']['map']), f['frames'], t['game11'],
                     t['native12'], t['by_op'].get('ExecuteIndirect',{}).get('Native12',0),
                     t.get('replaced_inputs'), t['by_path']['Bridge11'], t['by_path']['Extra11'], t['by_path']['Proof11']])
    yield from _table(['场次', '地图', '帧数', '原版 DX11', '原生 DX12¹', '间接提交', '原输入', '交接 DX11', '附加 DX11', '对照 DX11'],rows)
    yield ''
    yield '¹ 沿用旧口径，ExecuteIndirect 单列，既不展开，也不重复计数。未识别上下文和命令列表单列。'
    yield ''
    yield '### 全部实测 API · 含交接与对照'
    yield ''
    yield from _table(['场次', *rc.PATHS, '合计'],[[_name(r.get('name')),
                        *(r['trace']['totals']['by_path'][p] for p in rc.PATHS),r['trace']['totals']['calls']]
                       for r in report['runs'] if r['trace']])
    yield ''
    for index,run in enumerate(report['runs']):
        f,ident = run['trace'],run['identity']
        yield '## ' + _name(run.get('name')) + ' · ' + _name(ident['mission'])
        yield ''
        surface = ident.get('output') or '未识别'
        yield f"实际呈现源 {surface}。完整 4K/8× 核验{'通过' if ident['surface'] else '未通过或缺少记录'}。"
        if ident.get('window_surface'):
            yield '同场调用窗口前后独立设备与视口核验' + ('通过。' if ident['window_surface']['verified'] else '未通过。')
        if not f:
            yield '启动或加载中断，未记录完整调用窗口。'
            yield ''
            continue
        t=f['totals']
        yield f"主插件 {_name(ident['builds']['crew'])[:12]}，配对插件 {_name(ident['builds']['fleet'])[:12]}，RCOV v{f['version']}，{f['frames']}/{f['goal']} 帧。"
        yield f"未知 {t['unknown']}，不透明调用 {t['opaque']}，无地址 {t['no_rva']}，未关联输入的原生调用 {f['missing_original_counts']}，另有整链后处理 API {f['chain_api']}。"
        if f['chain_api']:
            yield '整链后处理只记录提交次数，没有按内部分支折算原版操作。'
        if ident['scene_count'] > 1:
            yield f"本次运行含 {ident['scene_count']} 个场景，调用窗口只覆盖表中标注的单个场景。"
        if run['problems']:
            yield '核验提示　' + ' / '.join(run['problems'])
        pair=report['pairs'][index] if report['pairs'] else {}
        if pair:
            if pair['matched']:
                yield f"原版对照 {_name(pair['control'])}。两场为独立运行，负载差为实测原版剩余加已替代输入减去对照。"
            else:
                yield '原版对照未配对　' + ' / '.join(pair['problems'])
        yield ''
        baseline = {s['rva']:s for s in pair.get('sites',())}
        head = ['原入口','分类','原版剩余','有原绘制的帧','每帧峰值','原生 API²','其中间接','原输入','交接 DX11']
        if baseline:
            head += ['原版对照','负载差']
        rows=[]
        for site in f['sites']:
            if not site['activity'] and site['state'] != 'unmonitored':
                continue
            rva=site['rva']
            uncertain=site['state']=='unmonitored'
            original='?' if uncertain else site['game11']
            native='?' if uncertain else site['by_path']['Native12']
            current=[rva,site['family'],original,site['host_frames'],site['peak_host'],native,
                     site['indirect'],site.get('replaced_inputs'),site['by_path']['Bridge11']]
            if baseline:
                other=baseline.get(rva,{})
                current += [other.get('control'),other.get('input_delta')]
            rows.append(current)
        yield from _table(head,rows)
        yield ''
        yield '² 此列包含间接提交。? 表示该入口未被成功监测。无活动记录的入口不推断为已迁移。'
        if f['channels']:
            yield ''
            yield '### 无原版地址的插件通道'
            yield ''
            yield '下表按来源拆开上表 0x0 的记录，已包含在全部 API 计数中。'
            yield ''
            yield from _table(['通道',*rc.PATHS],
                              [[k, *(s['by_path'][p] for p in rc.PATHS)] for k,s in f['channels'].items()])
        host=f['host11']
        if host is not None:
            yield ''
            yield '### D3D11 上下文 · 搬运与同步'
            yield ''
            yield (f"显式搬运 {host['data']:,} 次，同步 {host['synchronization']:,} 次，其中围栏错误 "
                   f"{host['failed_sync']:,} 次，另有其他线程或上下文 {host['excluded']:,} 次。")
            yield '这些调用已从 D3D11 API 返回。只含已标记入口，不推算字节量或 GPU 完成时间，不与绘制和派发重复累计。'
            yield ''
            yield from _table(['通道', *rc.HOST_OPS],
                              [[name, *(values.get(op,0) for op in rc.HOST_OPS)]
                               for name,values in host['by_stage'].items()])
            yield ''
        else:
            yield '旧版没有独立的 D3D11 搬运与同步记录。'
            yield ''
        snapshots=run['latest_counters']
        if snapshots:
            yield ''
            yield '### 各模块最后一次独立读数'
            yield ''
            yield '累计窗口与 RCOV 不同，原版回放已在主调用中出现，下表不与其相加。'
            yield ''
            yield from _table(['通道','原生','回退','回放','拒绝','保留原绘制','原生绘制','已测输入','实际绘制'],
                              [[s['label'],s.get('native',s.get('published')),s.get('fallback'),s.get('replayed'),
                                s.get('refused',s.get('rejected')),s.get('stock'),s.get('nativeDraws'),s.get('checkedInputs'),
                                s.get('actualDraws')] for s in snapshots])
        yield ''


def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('runs',nargs='+',type=Path)
    p.add_argument('--control',action='append',type=Path,help='independent baseline for each capture in order')
    p.add_argument('--strict',action='store_true',help='fail when evidence cannot support matched comparisons')
    p.add_argument('--json',type=Path,help='structured per-site and per-run audit')
    p.add_argument('--markdown',type=Path,help='readable audit')
    args=p.parse_args(argv)
    try:
        result=summary([load_run(r) for r in args.runs],[load_run(r) for r in args.control or ()])
        if args.json:
            args.json.write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n',encoding='utf8')
        doc='\n'.join(markdown(result))
        if args.markdown:
            args.markdown.write_text(doc,encoding='utf8')
        else:
            sys.stdout.write(doc)
    except (ValueError,OSError,KeyError,TypeError) as problem:
        p.error(str(problem))
    return int(args.strict and not result['verified'])


if __name__ == '__main__':
    raise SystemExit(main())
