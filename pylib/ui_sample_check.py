"""Verify the 8-sample composition separately from the 1-sample mask and surveys."""
from __future__ import annotations

import re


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
                last_proof = n
                witnessed = False
                extent = f['extent']
                rows = min(h, _ROWS_PER_BAND)
                size = logical
                samples += total
                pixels += count
                changed += touched
                proofs.append(dict(number=n, extent=extent, samples=total, pixels=count,
                                   changed=touched, tiles=bands, line=line_no))
            elif body.startswith('published='):
                count = _number(f, 'published')
                draws = _number(f, 'nativeDraws')
                calls = _number(f, 'requests')
                failed = _number(f, 'fallback')
                mapped = _number(f, 'readback')
                fallback = max(fallback, failed)
                readback = max(readback, mapped)
                if (mode != 'native' or not last_proof or _number(f, 'proofs') != last_proof or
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
                batch=batch, lists=lists, imports=imports, metadataCount=metadata, metadataCapacity=capacity)
