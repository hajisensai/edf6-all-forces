'''Decode the bounded render-thread trace. All counts are software API calls.

The catalog lists audited terminals in a single EDF.dll. It is neither a census of
every graphics API call in the process nor evidence of work or visibility on a GPU.
'''
from __future__ import annotations

import argparse
from collections import Counter
from dataclasses import dataclass
import json
from pathlib import Path
import re
import sys


ROOT = Path(__file__).resolve().parents[1]
OPS = ('Draw', 'DrawIndexed', 'DrawInstanced', 'DrawIndexedInstanced', 'DrawAuto',
       'DrawIndexedInstancedIndirect', 'DrawInstancedIndirect', 'Dispatch', 'DispatchIndirect',
       'ExecuteIndirect', 'DispatchRays', 'DispatchMesh', 'CommandList', 'Unknown')
PATHS = ('Game11', 'Native12', 'Extra11', 'Extra12', 'Bridge11', 'Bridge12', 'Proof11', 'Proof12', 'Unknown')
OPAQUE = frozenset(('ExecuteIndirect', 'CommandList', 'Unknown'))
HOST_STAGES = ('effects', 'cloud', 'rays', 'present', 'flip', 'terrain', 'terrain_color', 'model', 'instances',
               'shared_pages', 'ui', 'hud', 'msaa', 'trails', 'compute', 'occlusion', 'cluster', 'decal', 'fxaa',
               'layer', 'leaf', 'lighting', 'marks', 'plant', 'sky', 'post', 'voxel', 'thermal', 'pip', 'skin',
               'retirement', 'world', 'material')
HOST_OPS = ('CopyResource', 'CopySubresourceRegion', 'CopyStructureCount', 'CopyTiles', 'ResolveSubresource',
            'UpdateSubresource', 'Signal', 'Wait', 'Flush')
SYNC = frozenset(('Signal','Wait','Flush'))
CHANNEL_PREFIX = 0xFF000000
CHANNELS = ('unknown', 'first_person', 'skin', 'thermal_capture', 'thermal_composite', 'night_vision',
            'scope_pip', 'overlay', 'voxel_range', 'voxel_surface', 'mech_worm', 'particles', 'weather',
            'geometry_pack', 'instance_pack', 'ambient_occlusion', 'clusters', 'ray_dispatch', 'scars',
            'ray_pack', 'cloud', 'haze', 'trails', 'gpufx_inline', 'particle_indirect', 'refraction', 'radar')


@dataclass(frozen=True)
class Site:
    rva: int
    op: str
    shape: str
    patch: int
    length: int
    guard: int
    extent: int
    signature: int
    family: str


def environment_digest(environ) -> str:
    """Only hash the renderer-related overrides. Never publish paths or credentials."""
    import hashlib
    prefixes = ('EDF6_UI12', 'EDF6_MESH', 'EDF6_FIELD_', 'EDF6_INSTANCE12', 'EDF6_DEBRIS12',
                'EDF6_GPUFX_', 'EDF6_MEASURE_SURFACE', 'EDF6_RENDER_', 'EDF6_DX', 'EDF6_NATIVE_',
                'EDF6_EFS12', 'EDF6_PARTICLE_RING', 'EDF6_WIND_WINDOW_PROBE', 'EDF6_SW_ISLANDS',
                'EDF6_TEST_CANOPY_KEY')
    values = sorted((k.upper(), v) for k, v in environ.items() if k.upper().startswith(prefixes))
    return hashlib.sha256(json.dumps(values, separators=(',', ':')).encode('utf-8')).hexdigest()


def catalog() -> dict[int, Site]:
    result = {}
    last_end = 0
    for line in (ROOT / 'src/render_coverage_sites.inc').read_text(encoding='utf-8-sig').splitlines():
        if not line or line.startswith('//'):
            continue
        item = re.fullmatch(r'COVER_SITE\(([^)]+)\)', line)
        if not item:
            raise ValueError(f'Bad site entry {line!r}')
        raw = [word.strip() for word in item[1].split(',')]
        rva = int(raw[0], 0)
        site = Site(rva, raw[1], raw[2], *(int(x, 0) for x in raw[3:8]), raw[8])
        if (rva in result or site.patch < last_end or site.op not in OPS or
                not 5 <= site.length <= 7 or not site.guard <= site.patch <= rva < site.guard + site.extent):
            raise ValueError(f'Invalid site at {rva:X}')
        result[rva] = site
        last_end = site.patch + site.length
    if not 0 < len(result) < 64 or list(result) != sorted(result):
        raise ValueError('Invalid catalog length or order')
    return result

FIELDS = {
    'begin': 'version goal sites tap owner changed failed thread',
    'ops': 'frame part data',
    'published': 'frame part data',
    'host11': 'frame part data',
    'frame': 'id worlds calls rows parts untrusted other spill conflict',
    'end': 'frames goal reason losses menu otherWorld otherPresent lateOwners',
}
MASKS = ('tap', 'owner', 'changed', 'failed')
MAX_U64 = (1 << 64) - 1
HOLDERS = {0x1131660: 'postFull', 0x1175A50: 'postPlain'}


def require(ok, text):
    if not ok:
        raise ValueError(text)


def fields(record, version=None):
    tag, *pairs = record.split()
    expected = FIELDS.get(tag, '').split()
    if tag == 'begin' and pairs and pairs[0] in ('version=2', 'version=3', 'version=4', 'version=5'):
        expected += ['delayMs', 'waitedMs']
    if tag == 'frame' and version in (3, 4, 5):
        expected += ['credits', 'creditParts', 'badCredit']
        if version == 5:
            expected += ['transfers','hostRows','hostParts','failedSync','otherHost']
    require(expected and [p.partition('=')[0] for p in pairs] == expected,
            'Unexpected or truncated RCOV fields')
    values = {}
    for pair in pairs:
        key, _, value = pair.partition('=')
        if key in ('reason', 'data'):
            values[key] = value
            continue
        base = 16 if key in MASKS else 10
        require(re.fullmatch(r'[0-9A-Fa-f]{1,16}' if base == 16 else r'[0-9]{1,20}', value),
                f'Invalid {key}')
        values[key] = int(value, base)
        require(values[key] <= MAX_U64, f'{key} is out of range')
    return tag, values


def decode_rows(packet):
    require(packet.endswith(',') and len(packet) < 780, 'Truncated or oversized RCOV chunk')
    for entry in packet[:-1].split(','):
        match = re.fullmatch(r'([0-9A-Fa-f]{1,8})\.(\d{1,2})\.(\d{1,2})\.([1-9][0-9]{0,19})', entry)
        require(match, 'Invalid RCOV row')
        rva = int(match[1], 16)
        path, op, count = map(int, match.groups()[1:])
        require(path < len(PATHS) and op < len(OPS) and count <= MAX_U64, 'Invalid path, op or count')
        yield [rva, PATHS[path], OPS[op], count]


def decode_publications(packet):
    require(packet.endswith(',') and len(packet) < 780, 'Truncated or oversized publication chunk')
    for entry in packet[:-1].split(','):
        match = re.fullmatch(r'([0-9A-Fa-f]{1,8})\.([0-9]{1,2})\.([1-9][0-9]{0,19})\.([1-9][0-9]{0,19})', entry)
        require(match, 'Invalid RCOV publication')
        rva = int(match[1], 16)
        op, inputs, issued = map(int, match.groups()[1:])
        require(op < len(OPS) and OPS[op] not in ('CommandList', 'Unknown') and
                max(inputs, issued) <= MAX_U64, 'Invalid publication operation or counts')
        yield [rva, OPS[op], inputs, issued]


def decode_transfers(packet):
    require(packet.endswith(',') and len(packet) < 780, 'Truncated or oversized transport chunk')
    for entry in packet[:-1].split(','):
        match = re.fullmatch(r'([0-9]{1,2})\.([0-9]{1,2})\.([1-9][0-9]{0,19})', entry)
        require(match, 'Invalid D3D11 transport record')
        stage, op, count = map(int, match.groups())
        require(stage < len(HOST_STAGES) and op < len(HOST_OPS) and count <= MAX_U64,
                'Invalid transport stage, API or count')
        yield [HOST_STAGES[stage], HOST_OPS[op], count]


def measure(rows):
    by_path = dict.fromkeys(PATHS, 0)
    by_op = {}
    main = {'Game11': 0, 'Native12': 0}
    opaque = unattributed = unknown = 0
    for rva, path, op, count in rows:
        by_path[path] += count
        counts = by_op.setdefault(op, {})
        counts[path] = counts.get(path, 0) + count
        if op in OPAQUE:
            opaque += count
        elif path in main:
            main[path] += count
        if not rva:
            unattributed += count
        if path == 'Unknown' or op == 'Unknown':
            unknown += count
    return dict(by_path=by_path, by_op=by_op, observed_main=sum(main.values()), game11=main['Game11'],
                native12=main['Native12'], unknown=unknown, opaque=opaque, no_rva=unattributed)


def session(records, sites):
    begin = end = None
    frames, rows, credits, host = [], [], [], []
    part = credit_part = host_part = 0
    for line, record in records:
        try:
            require(end is None, 'Records after RCOV end')
            tag, f = fields(record, begin and begin['version'])
            if tag == 'begin':
                if f['version'] == 1:
                    # The register-indirect ExecuteCommandList is absent in v1.
                    # Remove it before interpreting subsequent site mask bits.
                    sites = {rva: site for rva, site in sites.items() if site.op != 'CommandList'}
                elif f['version'] in (2, 3, 4, 5):
                    require(f['delayMs'] <= 600000 and f['waitedMs'] >= f['delayMs'],
                            'Trace began before the requested delay')
                else:
                    raise ValueError('Unsupported RCOV version')
                require(begin is None and f['sites'] == len(sites) and
                        1 <= f['goal'] <= 600 and f['thread'], 'Unknown format, goal or catalog')
                flags = 0
                for mask in MASKS:
                    require(not flags & f[mask], 'Overlapping site masks')
                    flags |= f[mask]
                require(flags == (1 << len(sites)) - 1, 'Missing or out-of-range sites')
                begin = f
                continue
            require(begin is not None, 'Missing RCOV begin')
            if tag == 'end':
                require(part == credit_part == host_part == 0 and len(frames) == f['frames'] and begin['goal'] == f['goal'] and
                        f['reason'] in ('complete', 'stopped', 'offline_exit') and
                        (f['reason'] == 'complete') == (len(frames) == f['goal']), 'Inconsistent RCOV end')
                end = f
                continue
            require(len(frames) < begin['goal'], 'Extra frame')
            if tag == 'ops':
                require(not host_part and not credit_part and f['frame'] == len(frames) + 1 and f['part'] == part + 1,
                        'Missing, reordered or duplicate chunk')
                rows.extend(decode_rows(f['data']))
                require(len(rows) <= 256 + len(OPS) * len(PATHS), 'Too many rows in one frame')
                part += 1
                continue
            if tag == 'published':
                require(begin['version'] >= 3 and not host_part and part and f['frame'] == len(frames) + 1 and
                        f['part'] == credit_part + 1, 'Missing or duplicate publication chunk')
                credits.extend(decode_publications(f['data']))
                require(len(credits) <= min(256, len(rows)), 'Too many publication rows')
                credit_part += 1
                continue
            if tag == 'host11':
                require(begin['version'] == 5 and f['frame'] == len(frames) + 1 and f['part'] == host_part+1,
                        'Missing or duplicate transport chunk')
                host.extend(decode_transfers(f['data']))
                require(len(host) <= len(HOST_OPS)*len(HOST_STAGES), 'Too many transport rows')
                host_part += 1
                continue
            require(f['id'] == len(frames) + 1 and f['worlds'] and f['rows'] == len(rows) and
                    part == f['parts'] and f['calls'] == sum(r[3] for r in rows), 'Incomplete frame')
            seen = set()
            for rva, path, op, _ in rows:
                key = (rva, path, op)
                require(key not in seen or (not rva and f['spill']), 'Duplicate site row')
                seen.add(key)
                if path == 'Game11' and rva in sites:
                    require(op == sites[rva].op, f'Unexpected D3D11 op at {rva:X}')
            if begin['version'] >= 3:
                require(f['credits'] == len(credits) and f['creditParts'] == credit_part,
                        'Incomplete publication receipts')
                issued = {(rva, op): n for rva, path, op, n in rows if path == 'Native12'}
                priced = set()
                for rva, op, _, calls in credits:
                    key = (rva, op)
                    require(rva in sites and key not in priced and calls <= issued.get(key, 0),
                            'Unknown, repeated or unfunded publication')
                    priced.add(key)
                f['publications'] = credits
            if begin['version'] == 5:
                require(f['hostRows'] == len(host) and f['hostParts'] == host_part and
                        f['transfers'] == sum(n for _,_,n in host) and
                        f['failedSync'] <= sum(n for _,op,n in host if op in ('Signal','Wait')),
                        'Incomplete transport record')
                require(len({(stage,op) for stage,op,_ in host}) == len(host), 'Duplicate transport row')
                f['host11'] = host
            if begin['version'] >= 4:
                # The uniqueness check above sees the original wire keys.
                # Multiple plugin channels can report identical APIs.
                f['channels'] = []
                for row in rows:
                    if row[0] < CHANNEL_PREFIX:
                        continue
                    channel = row[0]-CHANNEL_PREFIX
                    require(0 < channel < len(CHANNELS), 'Unknown plugin channel')
                    f['channels'].append([CHANNELS[channel], *row[1:]])
                    row[0] = 0
            summary = measure(rows)
            require(f['untrusted'] <= summary['by_path']['Unknown'] and f['spill'] <= summary['no_rva'],
                    'Missing untrusted or unattributed rows')
            frames.append({**f, **summary, 'events': rows})
            rows, part, credits, credit_part, host, host_part = [], 0, [], 0, [], 0
        except ValueError as e:
            raise ValueError(f'line {line}: {e}') from e
    require(begin is not None, 'Missing RCOV begin')
    # Do not consume the partially logged next frame, even if it has data chunks.
    all_rows = [row for frame in frames for row in frame['events']]
    grouped = {}
    for rva, path, op, n in all_rows:
        grouped.setdefault(rva, Counter())[(path, op)] += n
    disposition = {rva: next(k for k in MASKS if begin[k] & (1 << i)) for i, rva in enumerate(sites)}
    details = []
    inputs, covered = Counter(), Counter()
    for frame in frames:
        for rva, _, logical, issued in frame.get('publications', []):
            inputs[rva] += logical
            covered[rva] += issued
    for rva in sorted(grouped.keys() | sites.keys()):
        site = sites.get(rva)
        family = site.family if site else HOLDERS.get(rva, 'other' if rva else 'unattributed')
        amounts = grouped.get(rva, {})
        stats = measure((rva, path, op, n) for (path, op), n in amounts.items())
        if begin['version'] >= 3:
            stats.update(replaced_inputs=inputs[rva], credited_native=covered[rva],
                         uncredited_native=stats['by_path']['Native12']-covered[rva])
        details.append(dict(rva=f'0x{rva:X}', family=family, disposition=disposition.get(rva, 'explicit'),
                            stock_op=site.op if site else None, **stats))
    details.sort(key=lambda item: (-item['game11'], -item['native12'], item['rva']))
    evidence = {}
    if begin['version'] >= 3:
        evidence = dict(badCredit=sum(f['badCredit'] for f in frames), replaced_inputs=sum(inputs.values()),
                        credited_native=sum(covered.values()),
                        uncredited_native=sum(s['uncredited_native'] for s in details))
    channels = {}
    if begin['version'] == 5:
        by_stage = {}
        by_api = Counter()
        for f in frames:
            for stage,op,n in f['host11']:
                by_api[op] += n
                by_stage.setdefault(stage, Counter())[op] += n
        channels['host11'] = dict(by_stage={k:dict(v) for k,v in sorted(by_stage.items())},
                                 by_api=dict(by_api),
                                 data=sum(v for k,v in by_api.items() if k not in SYNC),
                                 synchronization=sum(v for k,v in by_api.items() if k in SYNC),
                                 failed_sync=sum(f['failedSync'] for f in frames),
                                 excluded=sum(f['otherHost'] for f in frames))
    if begin['version'] >= 4:
        tagged = {}
        for frame in frames:
            for channel, path, op, n in frame['channels']:
                tagged.setdefault(channel, Counter())[(path, op)] += n
        channels['channels'] = {
            name: measure((0, path, op, n) for (path, op), n in counts.items())
            for name, counts in sorted(tagged.items())}
        evidence['tagged'] = sum(sum(t.values()) for t in tagged.values())
    return {
        **channels, 'scope': 'observed_calls_only',
        'finished': bool(end and end['reason'] == 'complete'),
        'begin': begin, 'end': end, 'partial_chunks': part + credit_part + host_part, 'frames': frames,
        'catalog': dict(Counter(disposition.values())), 'sites': details,
        'totals': {**measure(all_rows), **evidence,
                   **{k: sum(f[k] for f in frames) for k in ('calls', 'untrusted', 'other', 'spill', 'conflict')}},
    }


def parse(lines, which=-1):
    # Multiple launches can append to the same rotating log. Never merge
    # sessions or silently pick an older complete session over a new partial one.
    streams = []
    for i, line in enumerate(lines, 1):
        _, marker, payload = line.partition('RCOV ')
        if not marker:
            continue
        if payload.startswith('begin '):
            streams.append([])
        if streams:
            streams[-1].append((i, payload.strip()))
    require(streams, 'No RCOV begin found')
    require(-len(streams) <= which < len(streams), 'Session index out of range')
    result = session(streams[which], catalog())
    result.update(session=which % len(streams), sessions=len(streams))
    return result


def report(result):
    totals = result['totals']
    paths = totals['by_path']
    start, end = result['begin'], result['end']
    reason = end['reason'] if end else 'truncated'
    masks = result['catalog']
    yield '# Rendering API calls observed on the render thread'
    yield ''
    yield f"Frames {len(result['frames'])}/{start['goal']} ({reason}). Session {result['session'] + 1}/{result['sessions']}."
    yield (f"Catalog {start['sites']} sites. " +
           ', '.join(f'{m} {masks.get(m, 0)}' for m in MASKS) + '.')
    if start['version'] >= 2:
        yield f"Start delay {start['delayMs']} ms, elapsed {start['waitedMs']} ms before the first eligible world."
    else:
        yield 'Version 1 omitted the register-indirect ExecuteCommandList site.'
    yield 'Only calls at instrumented terminals are included. Unobserved code has no inferred count.'
    yield 'Indirect methods count once. Work inside opaque command lists, timing and pixel coverage are not measured.'
    yield 'Game11 includes D3D11-on-12. Native12 counts submitted replacement commands only.'
    yield ''
    yield (f"Observed game draw/dispatch calls {totals['observed_main']} = "
           f"{totals['game11']} Game11 + {totals['native12']} Native12.")
    if start['version'] >= 3:
        yield (f"Independent publication receipts: {totals['replaced_inputs']} original inputs replaced by "
               f"{totals['credited_native']} Native12 calls (including reported ExecuteIndirect submissions). "
               f"Native calls without input counts {totals['uncredited_native']}, invalid receipts {totals['badCredit']}.")
    yield 'Additional paths ' + ', '.join(f'{key} {paths[key]}' for key in PATHS[2:]) + '.'
    yield (f"All recorded calls {totals['calls']}, opaque {totals['opaque']}, unknown {totals['unknown']}, "
           f"untrusted contexts {totals['untrusted']}, no RVA {totals['no_rva']}, spilled {totals['spill']}.")
    yield f"Excluded other-thread events {totals['other']}, suppressed duplicate reports {totals['conflict']}."
    if end:
        yield (f"Discarded intervals {end['losses']}, menu {end['menu']}, other world threads {end['otherWorld']}, "
               f"other Present threads {end['otherPresent']}, late owners {end['lateOwners']}.")
    if not result['finished']:
        yield f"Incomplete trace. Ignored chunks from an unfinished frame {result['partial_chunks']}."
    yield ''
    yield '| Method | ' + ' | '.join(PATHS) + ' |'
    yield '|---|' + '---:|' * len(PATHS)
    for op, counts in totals['by_op'].items():
        yield f'| {op} | ' + ' | '.join(str(counts.get(p, 0)) for p in PATHS) + ' |'
    yield ''
    if 'host11' in result:
        api = result['host11']
        yield (f"Separate D3D11 transport sample: {api['data']} data calls, "
               f"{api['synchronization']} synchronization calls, {api['failed_sync']} failed fence calls, "
               f"{api['excluded']} other contexts/threads. No completion or byte counts inferred.")
        yield '| Stage | ' + ' | '.join(HOST_OPS) + ' |'
        yield '|---|' + '---:|' * len(HOST_OPS)
        for name, values in api['by_stage'].items():
            yield '| ' + name + ' | ' + ' | '.join(str(values.get(op,0)) for op in HOST_OPS) + ' |'
        yield ''
    if result.get('channels'):
        yield 'Plugin channels below are included in the zero-RVA totals, not additional calls.'
        yield '| Channel | ' + ' | '.join(PATHS) + ' |'
        yield '|---|' + '---:|' * len(PATHS)
        for name, values in result['channels'].items():
            yield '| ' + name + ' | ' + ' | '.join(str(values['by_path'][p]) for p in PATHS) + ' |'
        yield ''
    yield '| Original RVA | Family | Stock method | Monitor | Game11 | Native12 | Unknown | Opaque | All calls |'
    yield '|---|---|---|---|---:|---:|---:|---:|---:|'
    for s in result['sites']:
        missing = s['disposition'] in ('changed', 'failed')
        counts = [s['game11'], s['native12'], s['unknown'], s['opaque'], sum(s['by_path'].values())]
        values = ' | '.join(str(n) if n or not missing else '?' for n in counts)
        yield f"| {s['rva']} | {s['family']} | {s['stock_op'] or '-'} | {s['disposition']} | {values} |"
    yield ''
    yield 'An untrusted command list is both unknown and opaque. It appears only once in All calls.'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+', help='Rotated logs, oldest first')
    parser.add_argument('--session', type=int, default=-1, help='Zero-based, defaults to the latest session')
    parser.add_argument('--json', type=Path, help='Write detail for each frame and site')
    parser.add_argument('--markdown', type=Path)
    args = parser.parse_args()

    def lines():
        for path in args.logs:
            with path.open(encoding='utf-8-sig', errors='replace') as handle:
                yield from handle
    try:
        result = parse(lines(), args.session)
        if args.json:
            args.json.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        text = '\n'.join(report(result)) + '\n'
        if args.markdown:
            args.markdown.write_text(text, encoding='utf-8')
        else:
            sys.stdout.write(text)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    return 0 if result['finished'] else 1


if __name__ == '__main__':
    sys.exit(main())
