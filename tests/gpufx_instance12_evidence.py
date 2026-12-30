"""Cross-check map-instance publications per pass and per actual DSV layer.

A logical draw on the host has one of two auditable call sites. The two
shadow lists may have different material seals. Never add the short RCOV
window to the cumulative per-pass counts or infer a GPU speedup from them.
"""
from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import re
import sys

if __name__ == '__main__':
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))

from render_coverage import parse


_SITES = ('0x10FF736', '0x10FF7AE')
_PASSES = (0, 1, 5, 3, 3, 3, 3)
_EXPECTED = ('0', '1', '3.0', '3.1', '5')
_ROW = re.compile(r'\bINSTANCE12 (chain|inspect|result)(?=[ =])(.+)')
_FLAG = re.compile(r'(?:^| )([A-Za-z0-9]+)=(.*?)(?= [A-Za-z0-9]+=|$)')


def _require(condition, problem):
    if not condition:
        raise ValueError(problem)


def _read(text):
    ledger = {}
    enabled = installed = None
    stops = Counter()
    for line, raw in enumerate(text.splitlines(), 1):
        marker = _ROW.search(raw)
        if not marker:
            continue
        kind, body = marker.groups()
        fields = _FLAG.findall(body.strip() if kind == 'result' else kind + body)
        obj = dict(fields)

        def number(name, base=10):
            value = obj[name]
            _require(re.fullmatch(r'[0-9]+' if base == 10 else r'[0-9A-Fa-f]+', value),
                     f'invalid {name}')
            return int(value, base)

        try:
            _require(len(fields) == len(obj), 'ambiguous field')
            if kind == 'chain':
                _require(enabled is None and not installed, 'more than one launch')
                enabled = number('enabled', 16)
                requested = number('requested', 16)
                _require(number('chain') == 1 and obj['writer'] in ('palette', 'stock') and
                         not number('errors', 16) and enabled == requested and enabled and not (enabled & ~0x2b),
                         'map-chain signature or installation failure')
                continue
            if kind == 'inspect':
                _require(enabled and installed is None and not number('inspect') and obj['checks'] == '1/1/1'
                         and all(number(k) == 1 for k in ('verified', 'groups', 'cached', 'material', 'offlineOnly',
                                                        'proof', 'wide')), 'missing ordered native hooks')
                flag = number('pass')
                _require((flag == 0xffffffff and enabled == 0x2b) or
                         (flag in _PASSES and enabled == 1 << flag), 'inconsistent installer selection')
                installed = number('native')
                _require(installed in (0, 1), 'unknown native mode')
                continue
            _require(installed is not None, 'result without installation')
            index = number('lane')
            stage = number('pass')
            epoch = number('epoch')
            _require(epoch & 1 and index < len(_PASSES) and _PASSES[index] == stage and
                     number('variant') == stage and number('hostPass') == (1 if stage == 5 else stage)
                     and enabled & (1 << stage), 'wrong view, pass or session')
            layer = index - 3 if stage == 3 else 0
            lane = f'3.{layer}' if stage == 3 else str(stage)
            row = ledger.setdefault((epoch, lane), dict(view=0, proofs=0, native=0, nativeDraws=0, cachedDraws=0,
                                                        materialDraws=0, replayed=0, witnessed=False, direct=0,
                                                        seal=None, alias=False, rounded=0, largest=0))
            _require(number('view') >= row['view'] and number('view'), 'stale view')
            row['view'] = number('view')
            changed = number('diff')
            mask = number('mask', 16)
            _require(not number('unsafe') and not number('visibility') and not number('alphaDiff'),
                     'unsafe colour, alpha or visibility mismatch')
            if mask or changed:
                _require(stage in (1, 5) and mask and not mask & ~(1 if stage == 5 else 0x1f)
                         and number('proof') and number('qualified') and number('maxSteps') == 1
                         and changed == number('roundedBytes') and 0 < number('rounded') <= changed,
                         'unqualified colour or depth difference')
            else:
                _require(not number('rounded') and not number('roundedBytes'), 'unexpected rounded pixels')
            for k in ('proof', 'published', 'qualified'):
                _require(number(k) in (0, 1), 'invalid ' + k)
            _require(number('nativeDraws') == number('cachedDraws') + number('materialDraws') and
                     number('replayed') == row['replayed'] + number('replay'),
                     'missing/duplicate terminal or replay')
            for k in ('native', 'nativeDraws', 'cachedDraws', 'materialDraws', 'replayed'):
                _require(number(k) >= row[k], f'decreasing {k}')
            attempts = number('native') - row['native']
            draws = number('nativeDraws') - row['nativeDraws']
            if attempts:
                _require(row['seal'] and draws == attempts * row['seal'][3], 'missing proof or native draw gap')
            else:
                _require(not draws, 'unexpected native draw increment')
            for k in ('native', 'nativeDraws', 'cachedDraws', 'materialDraws', 'replayed'):
                row[k] = number(k)
            if not (number('published') or number('qualified')):
                _require(not number('replay') if number('proof') else number('replay') == number('draws'),
                         'incomplete prefix fallback')
                _require(not number('issued') or
                         not int(obj.get('direct', 0)), 'unacknowledged live submission')
                status = obj['status']
                if number('hr', 16) != 0x887A000A:
                    row['seal'] = None
                    row['alias'] = False
                stops[status] += 1
                continue
            _require(number('slice') == layer and number('issued') == number('draws') > 0 and
                     number('instances') >= number('draws') and number('indices') >= number('instances') * 3 and
                     number('streams') in (1, 3) and not number('hr', 16) and not number('replay') and
                     0 < number('uploads') <= number('draws') and 0 < number('frozen') <= number('packed'),
                     'wrong slice or incomplete submission')
            if stage == 5:
                _require(number('lights') == 230912 and 6 <= number('faces') <= 2046 and number('faces') % 6 == 0
                         and number('shadows') in (1, 2), 'missing forward environment')
            identity = tuple(number(k) for k in ('width', 'height', 'slice', 'draws', 'instances',
                                                  'indices', 'streams', 'textures'))
            area = identity[0] * identity[1]
            _require(area > 0, 'empty render target')
            row['largest'] = max(row['largest'], number('draws'))
            if number('qualified'):
                _require(number('proof') and not number('published') and obj['status'] ==
                         ('colour rounding' if changed else 'identical'), 'invalid qualification')
                _require(number('compared') == area * {0: 4, 1: 40, 3: 4, 5: 12}[stage],
                         'incomplete proof surface')
                _require((0 < number('changed') <= area) if stage in (1, 5)
                         else 0 < number('depth11') == number('depth12') <= area, 'no visible contribution')
                row['proofs'] += 1
                row['rounded'] += int(bool(changed))
                row['seal'] = identity
                row['alias'] = bool(int(obj.get('sharedMRT', 0)))
            else:
                _require(installed and number('published') and not number('proof') and attempts and
                         row['seal'] == identity and obj['status'] == 'published', 'unapproved native publication')
                _require(not any(number(k) for k in ('compared', 'changed', 'depth11', 'depth12')),
                         'readback on publication')
                row['witnessed'] = True
            if 'samplerSets' in obj:
                sets = number('samplerSets')
                slots = number('samplerSlots') if 'samplerSlots' in obj else 5
                _require(slots in (5,7) and 0 < sets <= min(256, number('draws')) and number('samplerWrites') ==
                         (slots*sets if number('proof') else 0), 'sampler table mismatch')
                if number('proof'):
                    row['tables'] = sets
                else:
                    _require(row.get('tables') == sets, 'unknown sampler table')
            if 'direct' in obj:
                direct = number('direct')
                _require(direct in (0, 1) and number('sharedMRT') in (0, 1), 'unknown colour ownership')
                _require(not (direct or number('sharedMRT')) or stage == 1, 'wrong alias target')
                _require(not direct or (number('published') and row['alias']), 'unproved shared output')
                transfers = 1 if direct or stage in (0, 3) else 8 if stage == 1 else 2
                _require(number('targetsIn') == transfers and number('targetsOut') ==
                         (transfers if number('published') else 0), 'inconsistent ownership copies')
                row['direct'] += direct
        except (ValueError, KeyError) as err:
            raise ValueError(f'line {line}: {err}') from err
    _require(installed is not None, 'missing native instance installation')
    return ledger, stops


def _window_epoch(text, epochs):
    # The independent census is deliberately shorter than a scene and
    # may end before a later mission starts. It cannot credit that mission.
    if len(epochs) == 1:
        return next(iter(epochs))
    start = text.find('RCOV begin ')
    stop = text.find('RCOV end ', start)
    _require(0 <= start < stop, 'no complete coverage boundaries')
    hits = [(m.start(), int(m[1])) for m in
            re.finditer(r'\bINSTANCE12 result [^\n]*?\bepoch=(\d+)', text)]
    inside = {n for where, n in hits if start <= where <= stop}
    if not inside:
        before = [n for where, n in hits if where < start]
        after = [n for where, n in hits if where > stop]
        if before and after and before[-1] == after[0]:
            inside.add(before[-1])
    _require(len(inside) == 1, 'ambiguous coverage epoch')
    return next(iter(inside))


def review(text: str, required=_EXPECTED, *, publication=True, direct=False, receipt=True, epoch=None):
    errors, campaigns, spans = [], [], {}
    window_epoch = None
    stops = Counter()
    try:
        ledger, stops = _read(text)
        for (recorded, lane), summary in sorted(ledger.items()):
            campaigns.append(dict(epoch=recorded, lane=lane, **summary))
        _require(campaigns, 'no proof attempts')
        if receipt:
            records = parse(text.splitlines())
            _require(records['sessions'] == 1 and records['finished'] and not records['partial_chunks'] and
                     records['begin']['version'] >= 3 and not records['totals']['badCredit'],
                     'incomplete independent coverage record')
            window_epoch = _window_epoch(text, {c['epoch'] for c in campaigns})
            _require(epoch in (None,window_epoch), 'selected epoch has no independent census')
            for site in records['sites']:
                if site['rva'] not in _SITES:
                    continue
                spans[site['rva']] = {k: site[k] for k in ('game11', 'native12', 'credited_native',
                                                           'uncredited_native', 'replaced_inputs')}
                _require(site['by_path']['Native12'] == site['replaced_inputs'] == site['credited_native']
                         and not site['uncredited_native'], 'unequal map API and replacement counts')
            _require(len(spans) == 2, 'missing instance terminal')
            if publication:
                _require(sum(r['replaced_inputs'] for r in spans.values()) > 0, 'no publication inside RCOV')
    except (ValueError, KeyError) as err:
        errors.append(str(err))
    epochs = sorted({c['epoch'] for c in campaigns})
    if epoch is None:
        epoch = window_epoch if receipt else (epochs[-1] if epochs else None)
    selected = [c for c in campaigns if c['epoch'] == epoch]
    if not selected:
        errors.append('selected epoch unavailable')
    active = {c['lane'] for c in selected if c['proofs'] and (not publication or c['witnessed'])}
    missing = set(required) - active
    if missing:
        errors.append('missing qualified lanes: ' + ', '.join(sorted(missing)))
    if direct and not any(c['direct'] for c in selected):
        errors.append('missing direct MRT submission')
    return dict(verified=not errors, problems=errors, observations=campaigns, fallback=dict(stops),
                active=sorted(active), coverage=spans,
                epoch=epoch, coverage_epoch=window_epoch,
                native_draws=sum(row['nativeDraws'] for row in selected),
                replayed=sum(row['replayed'] for row in selected))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('--lanes', default=','.join(_EXPECTED), help='e.g. 0,1,3.0,3.1,5')
    parser.add_argument('--direct', action='store_true')
    parser.add_argument('--proof', action='store_true')
    parser.add_argument('--json', type=Path)
    parser.add_argument('--epoch', type=int)
    parser.add_argument('--without-census', action='store_true', help='Only inspect the per-stage receipts')
    args = parser.parse_args()
    source = args.source / 'vehiclecrew.log' if args.source.is_dir() else args.source
    reviewed = review(source.read_text(encoding='utf8', errors='replace'), args.lanes.split(','),
                      publication=not args.proof, direct=args.direct, epoch=args.epoch, receipt=not args.without_census)
    payload = json.dumps(reviewed, ensure_ascii=False, indent=2)
    if args.json:
        args.json.write_text(payload + '\n', encoding='utf8')
    print(payload)
    raise SystemExit(0 if reviewed['verified'] else 1)
