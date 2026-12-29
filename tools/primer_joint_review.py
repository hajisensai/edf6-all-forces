"""Review a completed Steel Tide run without opening or changing an installation.

python -B tools/primer_joint_review.py build/steel-filter41 --control build/steel-bridge41
Add --strict to require the original filters and the late readbacks in newer captures.
Add --hull PATH to check recorded contacts against the local EDF6VC_LAND_BATTLESHIP.SHKT.
"""
from __future__ import annotations

import argparse
import collections
import json
import math
from pathlib import Path
import re

import _paths  # noqa: F401
import primer_momentum as momentum

PARENTS = (0, 1, 1, 3, 3, 3, 3, 1)
KINDS = {'7012': 'centipede', '7013': 'dragonfly', '7031': 'hawkmoth', '7032': 'emperor', '7033': 'butterfly'}
FIELDS = re.compile(r'(\w+)=(\S+)')


def _require(ok, message):
    if not ok:
        raise ValueError(message)


def _words(text):
    values = tuple(int(word, 16) for word in text.split(','))
    _require(len(values) == 8 and all(0 <= v <= 0xFFFFFFFF for v in values), 'invalid eight-part record')
    return values


def filters(words, repaired):
    group = (words[0] >> 15) & 65535
    _require(group and all(((v >> 15) & 65535) == group for v in words), 'missing or mixed collision groups')
    _require(all((v & 31) == 6 and ((v >> 5) & 31) == i+1 for i, v in enumerate(words)),
             'changed layer or subsystem')
    _require(tuple((v >> 10) & 31 for v in words) == (PARENTS if repaired else (0,)*8),
             'unexpected parent exclusion mask')
    return group


def _vector(s):
    xyz = tuple(float(v) for v in s.split(','))
    _require(len(xyz) == 3 and all(map(math.isfinite, xyz)), 'invalid spatial sample')
    return xyz


def _basis(s):
    axes = tuple(_vector(v) for v in s.split('/'))
    _require(len(axes) == 3, 'invalid basis')
    for i, a in enumerate(axes):
        for j, b in enumerate(axes):
            _require(abs(sum(x*y for x, y in zip(a, b))-int(i == j)) < .005, 'invalid body rotation')
    return axes


def local(row, point):
    delta = [x-y for x, y in zip(point, _vector(row['xyz']))]
    return tuple(sum(x*y for x, y in zip(delta, a)) for a in _basis(row['axes']))


def read_hull(path):
    import hkfile
    import hkshape

    system, = hkfile.Physics.read(path.read_bytes()).systems
    hull = system.bodies[0]
    _require(hull.name == 'e510_fortress.body' and hull.shape.type.full_name == 'hknpCompoundShape',
             'not a land battleship hull')
    leaves = hkshape.instances(hull.shape)
    bits = hull.shape.value['numShapeKeyBits'].int()
    _require(0 < bits < 32 and len(leaves) == hull.shape.value['estimatedNumShapeKeys'].int(),
             'invalid compound key table')
    return dict(parts=len(system.bodies), bits=bits, origin=hull.position, bounds=hkshape.compound_bounds(hull.shape)[0],
                boxes=[hkshape.instance_box(item) for item in leaves])


def peer_sample(row, hull):
    _basis(row['self_axes'])
    relative = local(row, _vector(row['self_xyz']))
    _require(math.dist(relative, _vector(row['relative'])) < .015, 'inconsistent relative position')
    observation = dict(body=row['body'], peer=row['peer'], actor=row['peer_owner'], vt=row['vt'], age=int(row['age']),
                       filter=row['filter'], velocity=_vector(row['velocity']), relative=relative)
    if hull is None or row['vt'] != '17C6900' or row['peer_root'] != row['peer']:
        return observation
    # Other MovingFortress variants share the vtable. Require the installed
    # compound's complete geometry signature before attributing a hull key.
    if (int(row['shape']) != 11 or int(row['key_bits']) != hull['bits'] or int(row['parts']) != hull['parts']
            or int(row['estimated_keys']) != len(hull['boxes'])
            or any(math.dist(_vector(row[name]), expected) > .005
                   for name, expected in zip(('lo', 'hi'), hull['bounds']))):
        return observation
    key, shift = int(row['peer_key'], 16), 32-hull['bits']
    index = key >> shift
    _require((key & ((1 << shift)-1)) == (1 << shift)-1 and 0 <= index < len(hull['boxes']), 'invalid hull key')
    _require(hull['boxes'][index] is not None, 'missing hull leaf')
    lo, hi = hull['boxes'][index]
    event = local(row, _vector(row['event10']))
    distance = math.sqrt(sum(max(a-x, 0., x-b)**2 for x, a, b in zip(event, lo, hi)))
    # The native event is generated during a sweep. The reported poses
    # are post-step. This residual is not a penetration depth.
    observation.update(hull_leaf=index, event_model=[x+y for x, y in zip(event, hull['origin'])],
                       event_to_end_box_m=distance, end_model=[x+y for x, y in zip(relative, hull['origin'])])
    return observation


def analyze(lines, periods, treatment, strict=False, hull=None):
    """Immediate motion and contact records precede the closing PERF160 marker."""
    pending, rows, seen = [], [], set()
    for line in lines:
        if '] PERF160 ' in line:
            period = int(dict(FIELDS.findall(line))['period'])
            if period in periods:
                _require(period not in seen, f'duplicate period {period}')
                seen.add(period)
                rows.extend(pending)
            pending = []
        elif '] PERF PRIMER' in line:
            name, _, data = line.split('] PERF PRIMER', 1)[1].partition(' ')
            if name in ('DEATH', 'JOINT', 'FILTER', 'MOTION', 'PEER', 'KIN'):
                pending.append((name, dict(FIELDS.findall(data))))
    _require(seen == periods and seen, 'missing measurement periods')
    tracks, decisions = {}, {}
    for name, row in rows:
        root = row['bodies'].split(',')[0] if name == 'DEATH' else row['first_body']
        key = row['owner'], root
        if name == 'JOINT':
            _require(treatment and key not in decisions and row['status'] == 'applied', f'unverified change for {key}')
            decisions[key] = row
        elif name == 'DEATH':
            _require(key not in tracks and KINDS.get(row['mark']) == row['kind'], f'ambiguous death {key}')
            ids = _words(row['bodies'])
            _require(row['parts'] == '8' and len({v & 0xFFFFFF for v in ids}) == 8 and
                     all(v and v & 0xFFFFFF != 0xFFFFFF for v in ids), f'invalid body set {key}')
            tracks[key] = dict(ids=ids, mark=row['mark'], samples={}, filters={}, contacts=[], states={})
        elif key in tracks:
            t, age = tracks[key], int(row['age'])
            _require(t['mark'] == row['mark'], f'changed actor mark {key}')
            if name == 'KIN':
                i, side = int(row['part']), row['side']
                slot = (side, i)
                states = t['states'].setdefault(age, {})
                _require(0 <= i < 8 and side in ('peer', 'self') and slot not in states, 'invalid kinematics slot')
                state = momentum.Motion.read(row)
                _require(side == 'peer' or t['ids'][i] == state.id, 'different body generation in motion record')
                states[slot] = state
            elif name == 'PEER':
                i = int(row['part'])
                _require(0 <= i < 8 and t['ids'][i] == int(row['body'], 16), f'changed body generation {key}')
                t['contacts'].append(row)
            else:
                target = t['samples' if name == 'MOTION' else 'filters']
                _require(age not in target and row['live'] == 'FF', f'duplicate age or incomplete body set {key}')
                target[age] = row
    _require(tracks and (not treatment or decisions.keys() == tracks.keys()), 'missing death or change decisions')
    observations, classes, groups = [], collections.Counter(), []
    counts = collections.Counter()
    for key, track in tracks.items():
        samples, snapshots = track['samples'], track['filters']
        _require(0 in snapshots and 0 in samples, f'missing handoff {key}')
        first = _words(snapshots[0]['filters'])
        group = filters(first, treatment)
        if treatment:
            change = decisions[key]
            _require(group == int(change['group']), f'wrong group for {key}')
            if 'before' in change:
                old = _words(change['before'])
                filters(old, False)
                _require(all((a ^ b) & ~0x7C00 == 0 for a, b in zip(old, first)), f'unexpected field changed {key}')
                counts['verified_before'] += 1
            else:
                _require(not strict, f'missing original filters {key}')
        for age, row in snapshots.items():
            _require(age in samples and _words(row['filters']) == first, f'filter drift {key} at age {age}')
            peer = int(row['peer'], 16)
            expected = track['ids'].index(peer) if peer in track['ids'] else (-1 if peer else -2)
            _require(expected == int(row['peer_part']), f'unverified collision peer {key}')
            if int(samples[age]['events']) & 4:
                flags = int(row['peer_flags'], 16)
                classes['self' if expected >= 0 else 'static' if flags & 1 else
                        'keyframed' if flags & 4 else 'unknown'] += 1
        for age, row in samples.items():
            _require(row['quality'] == '13', f'changed quality {key}')
            if int(row['events']):
                _require(age in snapshots, f'missing event filter {key}')
            if age in (900, 1200):
                counts['late_samples'] += 1
                counts['late_readbacks'] += int(age in snapshots)
                _require(not strict or age in snapshots, f'missing late readback {key}')
        for age, states in track['states'].items():
            _require(age in samples, f'orphan kinematics {key}')
            if all(('self', i) in states for i in range(8)):
                values = [states['self', i] for i in range(8)]
                group = momentum.totals(values)
                groups.append(dict(body=key[1], owner=key[0], age=age, **group))
        for row in track['contacts']:
            age = int(row['age'])
            _require(age in samples, f'missing motion {key}')
            sample = samples[age]
            label = 'peer' if row['part'] == '0' else 'least_peer'
            _require(row['peer'] == sample[label] and int(row['peer'], 16), f'unpaired contact {key}')
            observation = peer_sample(row, hull)
            part = int(row['part'])
            states = track['states'].get(age, {})
            source = states.get(('self', part))
            if source:
                observation['speeds'] = momentum.point_measurements(row, source, states.get(('peer', part)))
                prior = track['states'].get(age-1, {}).get(('self', part))
                if source.cast_phase is not None:
                    _require(part == 0, 'unexpected incoming velocity on a helper')
                    observation['root_energy'] = momentum.cast_energy(source, prior)
                if prior and prior.id == source.id and prior.motion == source.motion:
                    travel = momentum.difference(source.com, prior.com)
                    step = [v*source.dt for v in source.step_v]
                    observation['measured_step_m'] = math.hypot(*travel)
                    observation['step_residual_m'] = math.dist(step, travel)
            observations.append(observation)
        counts['motion_records'] += len(samples)
        counts['filter_records'] += len(snapshots)
        counts['spinning'] += any(int(row['events']) & 2 for row in samples.values())
        counts['limit_steps'] += int(samples[max(samples)]['limit_steps'])
    return dict(treatment=treatment, periods=len(periods), deaths=len(tracks), applied=len(decisions),
                counts=dict(counts), first_limits=dict(classes), contacts=observations, momentum=groups)


def surfaces(run, report):
    source, swap = report.get('surface'), report.get('swap_surface')
    _require(isinstance(source, list) and len(source) == 3 and all(type(n) is int and n > 0 for n in source)
             and swap == [*source[:2], 1], 'missing or inconsistent render surface')
    expected = run.get('expected_surface')
    _require(expected is None or source == expected, 'observed render surface differs from request')
    return source, swap


def review(path, strict, hull):
    run = json.loads((path/'run.json').read_text(encoding='utf8'))
    report = json.loads((path/'budget160.json').read_text(encoding='utf8'))
    _require(report['valid'] and run['scenario'] == 'range:8' and run['unrestored'] == [], 'incomplete or unrestored run')
    _require(run['sha256'] and run['sha256'] == report['sha256'], 'unverified build')
    source, swap = surfaces(run, report)
    flags = [s for s in run['ini'] if s.lower().startswith('primerjointfilter=')]
    _require(len(flags) <= 1 and all(s.endswith(('=0', '=1')) for s in flags), 'ambiguous trial switch')
    periods = {w['period'] for w in report['windows']}
    _require(len(periods) == len(report['windows']), 'duplicate selected periods')
    with (path/'vehiclecrew.log').open(encoding='utf8', errors='replace') as lines:
        result = analyze(lines, periods, bool(flags and flags[0].endswith('=1')), strict, hull)
    result.update(surface=source, swap_surface=swap)
    signature = {k: run[k] for k in ('scenario', 'mission_sha256', 'points_sha256', 'plugins', 'engine_sha256',
                                     'autopilot_sha256', 'map_sha256', 'primer_pose', 'requested_s', 'warm')}
    signature['ini'] = [s for s in run['ini'] if s not in flags]
    signature.update(surface=source, swap_surface=swap)
    return result, signature


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('--control', type=Path)
    parser.add_argument('--strict', action='store_true')
    parser.add_argument('--hull', type=Path, help='local EDF6VC_LAND_BATTLESHIP.SHKT')
    args = parser.parse_args()
    model = read_hull(args.hull) if args.hull else None
    result, signature = review(args.run, args.strict, model)
    if args.control:
        control, baseline = review(args.control, args.strict, model)
        _require(result['treatment'] and not control['treatment'] and signature == baseline and
                 result['periods'] == control['periods'], 'not a matched control')
        result = dict(control=control, treatment=result)
    print(json.dumps(result, indent=2, allow_nan=False))
