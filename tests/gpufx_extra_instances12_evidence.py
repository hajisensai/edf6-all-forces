"""Review rigid fragments and EFS quads, separating cumulative and RCOV evidence.

The short software counter window is never extrapolated or added to scene
snapshots. Missing views, expired receipts and unobserved EFS variants
remain visible. No graphics API or game interaction is required.
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import re
import sys

if __name__ == '__main__':
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))

from render_coverage import parse

_ROLES = ('depth', 'colour', 'forward', 'shadow0', 'shadow1')
_PATTERN = re.compile(r'\b(DEBRIS12|EFS12) (installed|summary|batch|draw)(?=[ =])(.+)$')
_FIELD = re.compile(r'(?:^| )([A-Za-z]\w*)=(.*?)(?= [A-Za-z]\w*=|$)')
_SITES = {'debris': ('0x10FF9EC', '0x10FFA6C'), 'quad': ('0x10DD87E',)}


def need(check, message):
    if not check:
        raise ValueError(message)


def integer(values, key, radix=10):
    x = values[key]
    need(re.fullmatch('[0-9]+' if radix == 10 else '[0-9a-fA-F]+', x), f'bad number {key}')
    return int(x, radix)


def ints(values, keys):
    return tuple(integer(values, key) for key in keys.split())


def roll(record, fields, keys):
    for key in keys.split():
        value = integer(fields, key)
        need(value >= record.get(key, 0), f'{key} ran backwards')
        record[key] = value


def debris(group, lane, fields, native):
    role = _ROLES[lane]
    if 'frames' in fields:
        roll(group, fields, 'frames groups calls proof native submitted replayed rejected busy extra interruptions '
                            'uploads instances indices receipts publishedReceipt')
        need(group['native'] + group['proof'] + group['replayed'] <= group['calls'], 'draws double-counted')
        need(group['uploads'] <= group['native'] and group['submitted'] <= group['native'] <= group['instances']
             and group['indices'] >= 3 * group['instances'], 'impossible submission totals')
        need(group['publishedReceipt'] <= group['receipts'] == group.get('approved', 0),
             'unrecorded debris approval')
        need(group['publishedReceipt'] == group.get('active', 0), 'missing first publication')
        need(0 <= integer(fields, 'halted') <= 1, 'invalid stop')
        group['halted'] = bool(integer(fields, 'halted'))
        return

    proof, approved, published = ints(fields, 'proof qualified published')
    need(max(proof, approved, published) <= 1 and not (proof and published), 'invalid publication')
    need(integer(fields, 'inputPass') == (0, 1, 2, 0, 0)[lane], 'material pass differs from manager')
    serial = integer(fields, 'receipt')
    need(serial == group.get('approved', 0) + approved, 'approval gap')
    if not approved and not published:
        group['rejections'] = group.get('rejections', 0) + 1
        return
    n, issued, replay, copies, uploads, frozen, packed = ints(
        fields, 'draws submitted replayed copies uploads frozen packed')
    need(n == issued and copies >= n >= uploads > 0 and not replay and integer(fields, 'indices') >= copies * 3,
         'partial group')
    need(uploads * 32 <= frozen <= copies * 32 and not frozen % 32 and 0 < packed <= 64 << 20 and
         not packed % 65536, 'invalid frozen stream')
    width, height = map(int, fields['extent'].split('x'))
    targets, layer = ints(fields, 'targets slice')
    need(width > 0 and height > 0 and not integer(fields, 'hr', 16), 'failed surface')
    need(targets in ((5, 7) if role == 'colour' else (1,) if role == 'forward' else (0,)), 'target count')
    need(layer == (1 if lane == 4 else 0), 'different shadow layer')
    need(not any(ints(fields, 'visibility alpha unsafe')), 'visibility or alpha mismatch')
    delta, steps, rounded = ints(fields, 'delta steps rounded')
    mask = integer(fields, 'mask', 16)
    need((not delta and not mask and not rounded and not steps) or
         (approved and delta == rounded and 0 < mask < (2 if lane == 2 else 32) and steps == 1),
         'unverified rounding')
    seed, returned = map(int, fields['bridges'].split('/'))
    need(seed == targets + 1 and returned == (seed if published else 0), 'incomplete target handoff')
    z11, z12 = map(int, fields['z'].split('/'))
    changed, compared = ints(fields, 'changed compared')
    signature = (width, height, layer, targets, n)
    if approved:
        need(proof and not published and fields['status'] == 'checked' and compared == width * height *
             {0: 4, 1: 12, 5: 32, 7: 40}[targets], 'unverified coverage area')
        need((0 < changed <= width * height) if targets else (0 < z11 == z12 <= width * height),
             'invisible debris')
        group.update(approved=serial, signature=signature)
    else:
        need(native and not proof and published and serial and fields['status'] == 'active' and
             group.get('signature') == signature and not (z11 or z12 or changed or compared), 'stale debris seal')
        group.update(active=serial)


def quad(group, fields, native):
    roll(group, fields, 'calls original native proofs approved fallback extra instances')
    n, proof, submitted, published, checked = ints(fields, 'profile proof submitted published checked')
    need(max(proof, submitted, published, checked) <= 1 and group['original'] + group['native'] == group['calls'],
         'quad terminal count mismatch')
    need(group['native'] <= group['instances'] and group['approved'] <= group['proofs'] <= group['original'],
         'invalid quad approval counts')
    if not published and fields['status'] not in ('exact', 'bounded'):
        need(group['approved'] == group.get('confirmed', 0), 'unverified new quad approval')
        return
    w, h = ints(fields, 'width height')
    need(0 <= n < 4 and w > 0 and h > 0 and fields['mask'] == '1' and integer(fields, 'format') == 10,
         'invalid HDR target or mode')
    need(submitted and not integer(fields, 'hr', 16) and integer(fields, 'ib') in (2, 4) and
         integer(fields, 'topology') in (4, 5) and integer(fields, 'copies') > 0 and integer(fields, 'count') >= 3,
         'invalid quad draw')
    need(fields['streams'] == '16/48/64/16' and fields['lights'] ==
         ('64/260/260/260' if n & 1 else '0/0/0/0'), 'invalid structured input')
    cb = tuple(map(int, fields['constants'].split('/')))
    minimum = (576, 160, 608, (0, 192, 160, 192)[n], 400 if n & 1 else 0)
    need(len(cb) == 5 and all(m <= got <= 65536 and not got % 16 for m, got in zip(minimum, cb)) and
         cb[-1] == minimum[-1], 'constant range')
    depth = integer(fields, 'depth', 16)
    need(not (depth & 256 and depth & 16), 'effect wrote depth')
    signature = (n, w, h, depth, fields['blend'], fields['ib'], fields['topology'])
    if not published:
        need(proof and checked and integer(fields, 'checks') == 1 and integer(fields, 'pixels') == w*h and
             not any(ints(fields, 'missing added alpha nonfinite leaks overflow')), 'quad coverage fault')
        changed, drawn, delta, visible, energy, cluster = ints(fields, 'changed drawn delta noticeable energy cluster')
        need(0 < changed == drawn <= w*h and delta <= min(changed, max(1, changed//16)) and
             visible <= min(delta, max(1, changed//400)) and cluster <= min(visible, 4) and
             energy/4096 <= .0625 + .0004*changed, 'quad visibility or colour fraction')
        for key, peak in (('peak', .5), ('peakAbs', .25), ('peakRel', .025)):
            val = float(fields[key])
            need(math.isfinite(val) and 0 <= val <= peak, 'quad colour bound')
        need(fields['status'] == ('bounded' if delta else 'exact') and
             group['approved'] == group.get('confirmed', 0) + 1, 'quad comparison status')
        group.update(confirmed=group['approved'], signature=signature)
    else:
        need(native and fields['status'] == 'active' and not proof and not checked and
             group['native'] and group.get('signature') == signature and
             group['approved'] == group.get('confirmed') and not any(ints(fields, 'checks pixels changed delta')),
             'quad publication without the same verified material')
        if n not in group['profiles']:
            group['profiles'].append(n)


def review(text, *, rcov=True, required=('depth', 'colour'), require_quad=False):
    records, settings, tile, errors = {}, {}, {}, []
    try:
        for index, row in enumerate(text.splitlines(), 1):
            match = _PATTERN.search(row)
            if not match:
                continue
            module, kind, body = match.groups()
            name = 'debris' if module == 'DEBRIS12' else 'quad'
            tokens = _FIELD.findall((kind if kind == 'installed' else '')+body)
            fields = dict(tokens)
            try:
                need(len(tokens) == len(fields), 'ambiguous receipt field')
                if kind == 'installed':
                    need(name not in settings and ints(fields, 'installed verified offlineOnly') == (1, 1, 1)
                         and fields['mode'] in ('native','proof','inspect'), 'invalid installation')
                    settings[name] = fields['mode']
                    continue
                epoch = integer(fields, 'epoch')
                need(name in settings and epoch & 1, 'no confirmed offline generation')
                if name == 'debris':
                    lane = integer(fields, 'lane')
                    need(lane < 5 and integer(fields,'pass') == (0,1,2,3,3)[lane], 'invalid manager pass')
                    group = records.setdefault((epoch,_ROLES[lane]), dict(epoch=epoch, lane=_ROLES[lane]))
                    debris(group,lane,fields,settings[name]=='native')
                else:
                    group = records.setdefault((epoch,'quad'), dict(epoch=epoch, lane='quad',profiles=[]))
                    quad(group,fields,settings[name]=='native')
            except (KeyError, ValueError, IndexError) as exc:
                raise ValueError(f'line {index}: {exc}') from exc
        if rcov:
            window = parse(text.splitlines())
            need(window['sessions']==1 and window['finished'] and not window['partial_chunks'] and
                 window['begin']['version']>=3 and not window['totals']['badCredit'],'invalid RCOV window')
            for family, sites in _SITES.items():
                subset = [r for r in window['sites'] if r['rva'] in sites]
                need(len(subset)==len(sites), 'missing original terminal')
                for r in subset:
                    need(r['native12']==r['credited_native']==r['replaced_inputs'] and
                         not r['uncredited_native'], 'unaccounted instanced terminal')
                tile[family]={k:sum(r[k] for r in subset) for k in ('game11','native12','replaced_inputs')}
                if family in settings:
                    need(all(r['disposition']=='owner' for r in subset), 'conflicting terminal owner')
            need(len({ep for ep, _ in records})==1,'do not credit multiple generations from a single window')
            if required:
                need(tile['debris']['native12']>0,'no native debris in RCOV window')
            if require_quad:
                need(tile['quad']['native12']>0,'no native quad in RCOV window')
        approved={name for (_,name), row in records.items() if row.get('active') and row.get('native')}
        for key in required:
            need(key in approved,'unpublished stage '+str(key))
        if require_quad:
            need(any(g.get('profiles') for g in records.values()),'unpublished EFS quad')
    except (KeyError, ValueError, IndexError) as exc:
        errors.append(str(exc))
    values=list(records.values())
    reported={g['lane'] for g in values if g.get('native') and g.get('active')}
    variants=sorted({v for g in values for v in g.get('profiles',())})
    return dict(verified=not errors,problems=errors,observed=sorted(reported),quad_profiles=variants,
                complete=not errors and reported==set(_ROLES) and len(variants)==4,
                installed=settings,selection=list(required),window=tile,groups=values)


if __name__ == '__main__':
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument('path',type=Path)
    cli.add_argument('--require',choices=_ROLES,nargs='+',default=['depth','colour'])
    cli.add_argument('--quad',action='store_true')
    cli.add_argument('--json',type=Path)
    args=cli.parse_args()
    f=args.path/'vehiclecrew.log' if args.path.is_dir() else args.path
    data=review(f.read_text(encoding='utf8',errors='replace'),required=args.require,require_quad=args.quad)
    output=json.dumps(data,indent=2)+'\n'
    if args.json:
        args.json.write_text(output,encoding='utf8')
    print(output)
    raise SystemExit(0 if data['verified'] else 1)
