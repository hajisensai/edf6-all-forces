"""Verify the 8-sample composition separately from the 1-sample mask and surveys."""
from __future__ import annotations

import re

from render_lifetime import _MAP, _RESET, by_mission


_ROWS = re.compile(r'\bUI12 (MS(?: |$)|(?=installed=))(.*)$')
_NUMBER = re.compile(r'(?:0|[1-9][0-9]{0,19})')
_ROWS_PER_BAND = 256


def _fields(body):
    fields = {}
    for token in body.split():
        key, separator, value = token.partition('=')
        if not key or not separator or not value or key in fields or '=' in value:
            raise ValueError('malformed or duplicate field')
        fields[key] = value
    return fields


def _number(fields, key):
    value = fields[key]
    if not _NUMBER.fullmatch(value) or int(value) > (1 << 64) - 1:
        raise ValueError(f'invalid {key}')
    return int(value)


def _dimensions(fields):
    value = fields['extent']
    if not re.fullmatch(r'[1-9][0-9]{0,3}x[1-9][0-9]{0,3}', value):
        raise ValueError('invalid extent')
    w, h = map(int, value.split('x'))
    if max(w, h) > 8192:
        raise ValueError('extent exceeds the supported target')
    return w, h


def _layout(w, h, batch):
    rows = min(_ROWS_PER_BAND, h)
    if not batch:
        return 64*w*rows, 0
    pitch = max(512, (w + 63)//64*64)
    maximum = min(w*h, 32*(w+h)+128)
    headers = 1 + (h+31)//32 + (8*maximum+pitch-1)//pitch
    return 32*w*rows + 4*pitch*(h+2*headers), maximum


def review(text: str, mode: str) -> dict:
    """Each scene must supply its own eight-sample proof and publication."""
    return by_mission(text, lambda part: _samples(part,mode),
                      install=r'\bUI12 (?:MS )?installed=', activity=r'\bUI12 MS (?!installed=)')


def _samples(text: str, mode: str) -> dict:
    """Read one plugin run. Native counters are cumulative, never additive per line."""
    problems = []
    hooks = set()
    proofs = []
    published = native_draws = requests = fallback = readback = 0
    changed = samples = pixels = different = resolved_diff = 0
    extent = None
    rows = size = 0
    last_proof = 0
    prior = 0
    witnessed = False
    batch = False
    source = None
    metadata = capacity = lists = imports = 0

    def fail(reason):
        if len(problems) < 24:
            problems.append(reason)

    if mode not in ('proof', 'native'):
        fail('expected proof or native mode')
    for line_no, line in enumerate(text.splitlines(), 1):
        match = _ROWS.search(line)
        if not match:
            continue
        sample = bool(match[1])
        body = match[2]
        try:
            if body.startswith('installed='):
                hook = 'MS' if sample else 'UI'
                f = _fields(body)
                if (hook in hooks or f['installed'] != '1' or f['verified'] != '1' or
                        f['mode'] != mode or (sample and _number(f, 'rows') != _ROWS_PER_BAND)):
                    raise ValueError(f'inconsistent {hook} installation')
                if sample:
                    flag = f.get('batch', '0')
                    if flag not in ('0', '1'):
                        raise ValueError('invalid one-list switch')
                    batch = flag == '1'
                hooks.add(hook)
                continue
            if hooks != {'UI', 'MS'}:
                raise ValueError('missing verified UI and MS hooks before use')
            if body.startswith('fallback=') or body.startswith('other program'):
                fallback += 1
                raise ValueError('stock fallback or unexpected program')
            f = _fields(body)
            if f.get('batch', '0') != str(int(batch)):
                raise ValueError('changed submission mode')
            w, h = _dimensions(f)
            bands = (h + _ROWS_PER_BAND - 1) // _ROWS_PER_BAND
            layout = None
            if any(k in f for k in ('input', 'directSource', 'sourceBytes')):
                sw, sh = _dimensions({'extent': f['input']})
                direct = _number(f, 'directSource')
                source_bytes = _number(f, 'sourceBytes')
                if direct not in (0, 1) or source_bytes != (0 if direct else sw*sh*8):
                    raise ValueError('invalid direct import or HDR snapshot byte count')
                layout = (f['input'], direct, source_bytes)
            logical, maximum = _layout(w, h, batch)
            expected_lists = 1 if batch else bands
            if extent and extent != f['extent']:
                raise ValueError('mixed output extents in one validation run')
            if body.startswith('proof='):
                n = _number(f, 'proof')
                total = _number(f, 'samples')
                count = _number(f, 'pixels')
                touched = _number(f, 'changed')
                diff = _number(f, 'different')
                resolved = _number(f, 'resolvedDifferent')
                different += diff
                resolved_diff += resolved
                if (n != last_proof + 1 or n > 5 or (mode == 'proof' and n != 1) or
                        count != w*h or total != 8*count or not 0 < touched <= total or
                        f['tiles'] != f'{bands}/{bands}' or diff or resolved or
                        f['accepted'] != '1' or f['consumed'] != '1' or
                        f['result'] != 'exact' or f['hr'] != '00000000'):
                    raise ValueError('incomplete, empty, out-of-order or unequal 8x comparison')
                if batch or any(s in f for s in ('lists', 'imports', 'metadataCount', 'metadataCapacity',
                                                  'overflow', 'transferBytes')):
                    exceptions = _number(f, 'metadataCount')
                    if (_number(f, 'metadataCapacity') != maximum or exceptions > maximum or
                            _number(f, 'overflow') or _number(f, 'transferBytes') != logical or
                            _number(f, 'lists') != expected_lists or _number(f, 'imports') != expected_lists):
                        raise ValueError('invalid sample storage or comparison commands')
                    metadata += exceptions
                    capacity = maximum
                source = layout
                last_proof = n
                witnessed = False
                extent = f['extent']
                rows = min(h, _ROWS_PER_BAND)
                size = logical
                samples += total
                pixels += count
                changed += touched
                detail = dict(number=n, extent=extent, samples=total, pixels=count,
                              changed=touched, tiles=bands, line=line_no)
                storage = ('proofStorage', 'proofBytes', 'checks', 'validated', 'mixed')
                if any(k in f for k in storage):
                    detail.update({k: _number(f, k) for k in storage})
                    layout_id = detail['proofStorage']
                    if (layout_id not in (0, 1, 2) or detail['checks'] != (3 if layout_id else 2) or
                            detail['proofBytes'] != count*(72 if layout_id == 2 else 40) or
                            detail['validated'] != (total if layout_id else 0) or detail['mixed'] > total or
                            bool(detail['mixed']) != (layout_id == 2)):
                        raise ValueError('unverified sample storage or partial comparison')
                proofs.append(detail)
            elif body.startswith('published='):
                count = _number(f, 'published')
                draws = _number(f, 'nativeDraws')
                calls = _number(f, 'requests')
                failed = _number(f, 'fallback')
                mapped = _number(f, 'readback')
                fallback = max(fallback, failed)
                readback = max(readback, mapped)
                if (layout != source or mode != 'native' or not last_proof or _number(f, 'proofs') != last_proof or
                        _number(f, 'samples') != 8 or _number(f, 'bandRows') != rows or
                        _number(f, 'transferBytes') != size or f['reused'] not in ('0', '1') or
                        failed or mapped or calls != count + last_proof or draws != count*bands or
                        count <= prior or (not prior and count != 1)):
                    raise ValueError('invalid or unproved native publication')
                if batch and count != prior+1:
                    raise ValueError('missing one-list publication')
                if batch or 'lists' in f or 'imports' in f:
                    lists, imports = _number(f, 'lists'), _number(f, 'imports')
                    if lists != count*expected_lists or imports != lists:
                        raise ValueError('incomplete command submission or transfer')
                published, native_draws, requests = count, draws, calls
                prior = count
                witnessed = True
            else:
                raise ValueError('unrecognised MS log row')
        except (KeyError, ValueError) as exc:
            fail(f'UI12 MS line {line_no} {exc}')
    if hooks != {'UI', 'MS'}:
        fail('missing verified UI and MS hooks')
    if not proofs:
        fail('no exact sample and resolve comparison')
    if mode == 'native' and not witnessed:
        fail('no publication following the last exact comparison')
    return dict(mode=mode, verified=not problems, problems=problems, installed=len(hooks) == 2,
                extent=extent, proofs=proofs, proof_count=len(proofs), published=published,
                submitted=published, requests=requests, nativeDraws=native_draws, samples=samples,
                pixels=pixels, changed=changed, different=different, resolvedDifferent=resolved_diff,
                bandRows=rows, transferBytes=size, readback=readback, fallback=fallback,
                batch=batch, lists=lists, imports=imports, metadataCount=metadata, metadataCapacity=capacity,
                source=source[0] if source else None, directSource=source[1] if source else None,
                sourceBytes=source[2] if source else 0)


def _mask_comparison(f):
    w, h = _dimensions(f)
    colour, depth = _number(f, 'colour'), _number(f, 'depth')
    cb = {2: 16, 10: 8, 16: 8, 24: 4, 26: 4, 28: 4, 29: 4, 34: 4, 41: 4,
          54: 2, 56: 2, 61: 1, 87: 4, 91: 4}[colour]
    db = {0: 0, 40: 4, 55: 2}[depth]
    size = _number(f, 'compared')
    changed = f['changed'].split('/')
    if len(changed) != 2:
        raise ValueError('missing mask colour or depth coverage')
    c, z = (_number(changed, i) for i in range(2))
    if (f['samples'] != '1' or f['different'] != '0' or f['approved'] != '1' or
            f['consumed'] != '1' or f['hr'] != '00000000' or f['result'] != 'identical' or
            size != w*h*(cb+db) or c > w*h*cb or z > w*h*db or not c+z):
        raise ValueError('uncertified mask output')
    if 'checks' in f or 'cpuBytes' in f:
        checks = _number(f, 'checks')
        if (checks not in (0, 2) or (checks and (colour, depth) != (10, 40)) or
                _number(f, 'cpuBytes') != (32 if checks else 3*size)):
            raise ValueError('invalid raw mask comparison count')


def _mask_group(rows, event, prior):
    """Check one complete report. Counters are per slot within (generation, set)."""
    first = rows[0]
    count = _number(first, 'active')
    group = dict(generation=_number(first, 'generation'), set=_number(first, 'set'),
                 phase=first['phase'], active=count, capacity=_number(first, 'capacity'))
    phase = group['phase']
    if group['capacity'] != 4 or not 1 <= count <= 4 or len(rows) != count:
        raise ValueError('incomplete or unbounded key report')
    if phase not in ('proof', 'published', 'retire') or phase != event[0]:
        raise ValueError('missing proof, publication or retirement')
    if prior and (prior['retired'] or count != prior['active'] + int(phase == 'proof')):
        raise ValueError('lost, reused or unproved material slot')
    if not prior and (phase != 'proof' or count != 1):
        raise ValueError('missing first key proof')
    keys = []
    totals = ('calls', 'proofs', 'submitted', 'reused', 'fallback')
    endpoints = set()
    for number, fields in enumerate(rows, 1):
        if any(fields[k] != str(v) for k, v in group.items()):
            raise ValueError('mixed key domains')
        item = {k: _number(fields, k) for k in ('key', 'first', 'last', 'depthFunc') + totals}
        item['blend'] = fields['blend']
        if (item['key'] != number or fields['approved'] != '1' or item['proofs'] != 1 or
                not re.fullmatch(r'[01]/\d+/\d+', item['blend']) or item['depthFunc'] > 8 or
                item['fallback'] or item['calls'] != item['submitted']+item['proofs'] or
                item['reused'] > item['submitted'] or not 0 < item['first'] <= item['last'] or
                item['calls'] > item['last']-item['first']+1 or
                (item['calls'] == 1) != (item['first'] == item['last']) or
                item['first'] in endpoints or item['last'] in endpoints):
            raise ValueError('invalid or overlapping per-key counts')
        endpoints.update((item['first'], item['last']))
        if prior and number <= prior['active']:
            old = prior['keys'][number-1]
            if (any(item[k] != old[k] for k in ('blend', 'depthFunc', 'first')) or
                    any(item[k] < old[k] for k in totals + ('last',)) or
                    (item['calls'] == old['calls']) != (item['last'] == old['last']) or
                    item['calls']-old['calls'] > item['last']-old['last']):
                raise ValueError('material identity changed or counters moved backwards')
        elif item['calls'] != 1 or (prior and item['first'] <= prior['last']):
            raise ValueError('late or missing first proof')
        keys.append(item)
    group.update({k: sum(item[k] for item in keys) for k in totals})
    group.update(keys=keys, first=min(endpoints), last=max(endpoints), retired=phase == 'retire')
    if group['last']-group['first']+1 != group['calls']:
        raise ValueError('missing draw in key interval')
    if phase == 'proof' and keys[-1]['last'] != group['last']:
        raise ValueError('proof belongs to another key')
    return group


def review_mask_keys(text: str, mode: str = 'native') -> dict:
    """Audit the mask cache without treating pre-key logs as slot evidence."""
    boundary = _MAP if _MAP.search(text) else _RESET
    available = 'UI12 maskKey ' in text
    scenes, publications = [], set()
    problems, domains, pending = [], [], []
    event = None
    installed = False
    legacy = fallback = last = reports = 0
    totals = dict(calls=0, proofs=0, submitted=0, reused=0)
    for index, line in enumerate(text.splitlines(), 1):
        if marker := boundary.search(line):
            if pending or event or (domains and not scenes):
                problems.append(f'UI12 line {index} mask operation outside its measured map')
            scenes.append(marker[1] if boundary is _MAP else 'mission')
            continue
        if 'UI12 ' not in line:
            continue
        body = line.split('UI12 ',1)[1]
        scene = max(0,len(scenes)-1)
        try:
            if body.startswith(('fallback ', 'stopped ', 'refused fullscreen')):
                fallback += 1
                raise ValueError('mask stopped or fell back')
            if not available:
                if body.startswith('fullscreen submitted='):
                    legacy = _number(_fields(body.split(' ', 1)[1]), 'submitted')
                continue
            if body.startswith('installed='):
                f = _fields(body)
                if (installed or f['verified'] != '1' or f['installed'] != '1' or
                        f['mode'] != mode or mode not in ('proof', 'native')):
                    raise ValueError('mask installation mismatch')
                installed = True
            elif body.startswith(('proof n=', 'fullscreen submitted=')):
                if not installed or event or pending:
                    raise ValueError('missing preceding mask report')
                f = _fields(body.split(' ', 1)[1])
                if body.startswith('proof n='):
                    _mask_comparison(f)
                    event = ('proof', f)
                else:
                    fallback = max(fallback, _number(f, 'fallback'))
                    if (mode != 'native' or f['readback'] != '0' or f['fallback'] != '0' or f['known'] != '1'):
                        raise ValueError('invalid published mask')
                    event = ('published', f)
            elif body.startswith('maskKey '):
                f = _fields(body.split(' ', 1)[1])
                fallback = max(fallback, _number(f, 'fallback'))
                if f['phase'] == 'retire' and not event:
                    event = ('retire', {})
                if not event:
                    raise ValueError('orphan mask key')
                pending.append(f)
                if len(pending) < _number(f, 'active') <= 4:
                    continue
                generation, domain = _number(f, 'generation'), _number(f, 'set')
                old = domains[-1] if domains else None
                same = old and (generation, domain) == (old['generation'], old['set'])
                group = _mask_group(pending, event, old if same else None)
                # A late retirement is a receipt for the old attachment.
                # It cannot qualify the new scene or open a new generation.
                if not generation or generation >= 1<<32:
                    raise ValueError('invalid mask generation')
                group['scene'] = old['scene'] if same and group['retired'] else scene
                if old and generation==old['generation'] and group['scene']!=old['scene']:
                    raise ValueError('reused mask generation across maps')
                if not same:
                    if not old or generation > old['generation']:
                        if domain or group['first'] != 1 or (old and not old['retired']):
                            raise ValueError('missing generation retirement or initial key')
                        last = 0
                    elif (generation != old['generation'] or domain != old['set']+1 or
                          old['retired'] or group['first'] != old['last']+1):
                        raise ValueError('stale attachment set')
                    else:
                        old['retired'] = True
                    domains.append(group)
                else:
                    domains[-1] = group
                current = [d for d in domains if d['generation'] == generation]
                proofs = sum(d['proofs'] for d in current)
                if event[0] == 'proof' and _number(event[1], 'n') != proofs:
                    raise ValueError('inconsistent material proof count')
                if event[0] == 'published':
                    n, hits = _number(event[1], 'submitted'), _number(event[1], 'reused')
                    if (n <= last or n+proofs != group['last'] or
                            not group['reused'] <= hits <= n-group['submitted']+group['reused']):
                        raise ValueError('publication does not match material counters')
                    last = n
                    publications.add(scene)
                    reports += 1
                pending, event = [], None
        except (KeyError, ValueError) as err:
            if len(problems) < 16:
                problems.append(f'UI12 record {index} {err}')
    scopes = []
    if available:
        for i,name in enumerate(scenes):
            owned = [d for d in domains if d['scene']==i]
            valid = bool(owned and (mode=='proof' or i in publications))
            if not valid:
                problems.append(f'UI12 {name}[{i}] no confirmed {mode} mask activity')
            scopes.append(dict(map=name,index=i,observed=valid,
                               **{k:sum(d[k] for d in owned) for k in totals}))
        if pending or event or not installed or not domains:
            problems.append('incomplete mask evidence')
        for k in totals:
            totals[k] = sum(group[k] for group in domains)
        if mode == 'native' and not (totals['submitted'] and reports):
            problems.append('no committed mask')
    else:
        totals['submitted'] = legacy
    return dict(available=available, legacy=not available, verified=available and not problems,
                problems=problems, mode=mode, domains=domains, fallback=fallback, scopes=scopes, **totals)
