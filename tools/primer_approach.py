"""Replay the short lead-in to first exhausted casts from a completed Steel Tide run.

python -B tools/primer_approach.py build/RUN
Add --game PATH and --hull PATH to measure overlap of the local original V506
against the recorded V506 or landship. All work is read-only. Geometry uses
NumPy and SciPy. Reported poses are end-of-step, not time-of-impact poses.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path

import _paths  # noqa: F401
import primer_joint_review as review
import primer_momentum as kin


def require(condition, message):
    if not condition:
        raise ValueError(message)


def bits(row, name):
    value = int(row[name], 16)
    require(0 <= value <= 0xFFFFFFFF, f'invalid {name}')
    return value


def flag(row, key):
    require(row[key] in ('0', '1'), f'invalid {key}')
    return row[key] == '1'


def intersection(a, b):
    """Minimum signed axis overlap. This is not a penetration depth."""
    return min(min(a[i+3], b[i+3])-max(a[i], b[i]) for i in range(3))


def excess(box, bounds):
    """How far a minXYZ/maxXYZ box lies outside another box."""
    return max(0., max(bounds[i]-box[i] for i in range(3)),
               max(box[i]-bounds[i] for i in range(3, 6)))


def enabled(a, b):
    """0xD932A3..EB. A pair ordered a,b uses bit a of row b."""
    x, y = bits(a, 'filter'), bits(b, 'filter')
    if x & 0x7fff8000 and not (x ^ y) & 0x7fff8000:
        return (x >> 5 & 31) != (y >> 10 & 31) and (x >> 10 & 31) != (y >> 5 & 31)
    return bool(bits(b, 'layers') & (1 << (x & 31))) if flag(b, 'known') else None


def observed(f):
    values = dict(flags=bits(f, 'flags'), motion=int(f['motion']), quality=int(f['quality']),
                  material=int(f['material']), filter=f['filter'], xyz=kin.vector(f['xyz']),
                  axes=review._basis(f['axes']), velocity=kin.vector(f['v']), spin=kin.vector(f['w']),
                  box=kin.vector(f['box'], 6), previous=kin.vector(f['previous'], 6) if flag(f, 'prior') else None,
                  called=flag(f, 'called'), checked=flag(f, 'checked'), partial=flag(f, 'partial'),
                  exhausted=flag(f, 'exhausted'), passes=int(f['passes']), phase=int(f['phase']),
                  first_contact=bits(f, 'contact'))
    require(0 < values['motion'] < 0x100000 and 0 <= values['quality'] < 256
            and 0 <= values['material'] < 65536 and 0 <= values['passes'] <= 65535
            and values['phase'] in (0, 1, 2), 'invalid motion sample')
    require(values['called'] or not (values['checked'] or values['passes'] or values['exhausted']),
            'inconsistent motion observation')
    require(values['checked'] or not (values['first_contact'] or values['partial']), 'unexamined event')
    values['active'] = bool(values['flags'] & 8)
    return values


def groups(rows):
    """Index by both complete generation-bearing IDs and the trigger age."""
    leads, contacts, steps = {}, {}, {}
    for name, f in rows:
        if name == 'PEER' and int(f['part']) != 0:
            continue
        src, dst, age = bits(f, 'first_body'), bits(f, 'peer'), int(f['age'])
        key = bits(f, 'owner'), src, dst, age
        require(0 < age <= 1200 and src and dst and src != dst, 'invalid lead identity')
        if name == 'PEER':
            require(bits(f, 'body') == src and key not in contacts, 'duplicate or foreign contact')
            contacts[key] = f
            continue
        side, ago = f['side'], int(f['ago'])
        require(side in ('self', 'peer') and 1 <= ago <= min(48, age), 'invalid history offset')
        require((src if side == 'self' else dst) == bits(f, 'id'), 'body generation changed')
        end = int(f['step']) + ago
        require(end > ago and steps.setdefault(key, end) == end, 'cross-step pairing')
        item = leads.setdefault(key, {}).setdefault(ago, {})
        require(side not in item, 'duplicate approach sample')
        item[side] = f
    return leads, contacts


def selected(path, periods):
    """Immediate records precede the PERF160 close of their scoring window."""
    pending = []
    with path.open(encoding='utf8', errors='replace') as file:
        for line in file:
            if '] PERF160 ' in line:
                if int(dict(review.FIELDS.findall(line))['period']) in periods:
                    yield from pending
                pending.clear()
            elif '] PERF PRIMER' in line:
                name, _, text = line.split('] PERF PRIMER', 1)[1].partition(' ')
                if name in ('PEER', 'APPROACH'):
                    pending.append((name, dict(review.FIELDS.findall(text))))


@dataclass
class Compound:
    vertices: list
    radii: list
    bits: int
    bounds: tuple
    boxes: tuple
    flat: tuple

    @staticmethod
    def read(blob, expected):
        import hkfile
        import hkshape
        import numpy as np
        system, = hkfile.Physics.read(blob).systems
        body = system.bodies[0]
        require(body.name == expected and body.shape.type.full_name == 'hknpCompoundShape', 'wrong main compound')
        sub = hkshape.instances(body.shape)
        bits = body.shape.value['numShapeKeyBits'].int()
        require(0 < bits < 32 and len(sub) == body.shape.value['estimatedNumShapeKeys'].int(),
                'inconsistent leaf array')
        vertices, radii = [], []
        for rotation, offset, scale, child in sub:
            require(tuple(scale) == (1., 1., 1.) and child is not None, 'missing or scaled child')
            radius, pts, _ = hkshape.convex_hull(child)
            require(pts and radius >= 0., 'invalid convex leaf')
            vertices.append(np.array([hkshape.rotate(rotation, p) for p in pts]) + offset)
            radii.append(radius)
        lower = np.stack([v.min(0)-r for v, r in zip(vertices, radii)])
        upper = np.stack([v.max(0)+r for v, r in zip(vertices, radii)])
        flat = np.vstack(vertices), np.repeat(radii, [len(leaf) for leaf in vertices])[:, None]
        return Compound(vertices, radii, bits, hkshape.compound_bounds(body.shape)[0], (lower, upper), flat)

    def world_bounds(self, pose):
        import numpy as np
        points, radii = self.flat
        world = points @ np.asarray(pose['axes']) + pose['xyz']
        return (world-radii).min(0).tolist() + (world+radii).max(0).tolist()

    def index(self, key):
        shift = 32-self.bits
        require(key & ((1 << shift)-1) == (1 << shift)-1 and key >> shift < len(self.vertices), 'wrong leaf key')
        return key >> shift

    def check(self, contact):
        require(int(contact['shape']) == 11 and int(contact['key_bits']) == self.bits and
                int(contact['estimated_keys']) == len(self.vertices) and
                all(math.dist(kin.vector(contact[key]), expected) <= .005
                    for key, expected in zip(('lo', 'hi'), self.bounds)), 'counterpart geometry signature mismatch')


def depth(a, b, radius):
    """Depth of a single convex pair including the convex radii, in metres.

    If the unrounded cores intersect, distance to the nearest supporting
    plane of the Minkowski difference is the minimum translation out.
    Otherwise a rounded edge can still meet another core or rounded edge.
    """
    import numpy as np
    from scipy.spatial import ConvexHull
    from shkt_check import gjk_distance
    cloud = (a[:, None, :] - b[None, :, :]).reshape(-1, 3)
    if len(cloud) >= 4 and np.linalg.matrix_rank(cloud-cloud[0], tol=1e-10) == 3:
        plane = float(ConvexHull(cloud).equations[:, 3].max())
        if plane <= 0:
            return radius-plane
        if plane >= radius:
            return 0.
    return max(0., radius-gjk_distance(a.tolist(), b.tolist()))


def overlaps(source, target, a, b, measured):
    import numpy as np
    rot = np.asarray(a['axes']) @ np.asarray(b['axes']).T
    offset = np.subtract(a['xyz'], b['xyz']) @ np.asarray(b['axes']).T
    lo, hi = target.boxes
    hits, peak, named, pair = 0, 0., 0., None
    for i, (leaf, r) in enumerate(zip(source.vertices, source.radii)):
        pts = leaf @ rot + offset
        outside = (lo > pts.max(0)+r) | (hi < pts.min(0)-r)
        for k in np.flatnonzero(~outside.any(axis=1)):
            j = int(k)
            d = depth(pts, target.vertices[j], r+target.radii[j])
            if d > 1e-6:
                hits += 1
                if d > peak:
                    peak, pair = d, [i, j]
            if (i, j) == measured:
                named = d
    return dict(intersecting_pairs=hits, deepest_pair=pair, max_pair_depth_m=peak, event_pair_depth_m=named)

def measure(key, frames, hit, rig=None, hull=None, details=False):
    _, src, dst, age = key
    kind = {'17C6900': 'fortress', '17DB238': 'v506'}.get(hit['vt'])
    target = hull if kind == 'fortress' else rig if kind == 'v506' else None
    result = dict(body=f'{src:X}', peer=f'{dst:X}', age=age, kind=kind, paired=0, missing=[],
                  inactive=[], disabled=[], outside=[], unobserved=[], resumed=[], contacts=[], unknown_layers=[],
                  prior_intersected=[], preceding_overlap=None, shape_outside_box_m=None)
    measured = None
    if rig and target:
        target.check(hit)
        if kind == 'fortress':
            require(bits(hit, 'peer_root') == dst and int(hit['parts']) == 77, 'not the hull root')
        measured = rig.index(bits(hit, 'self_key')), target.index(bits(hit, 'peer_key'))
        result['event_pair'] = measured
        a = dict(xyz=kin.vector(hit['self_xyz']), axes=review._basis(hit['self_axes']))
        b = dict(xyz=kin.vector(hit['xyz']), axes=review._basis(hit['axes']))
        result['trigger_pose'] = overlaps(rig, target, a, b, measured)
    detail, modes = [], set()
    max_excess = [0., 0.]
    for ago in range(min(48, age-1), 0, -1):
        f = frames.get(ago, {})
        if 'self' not in f or 'peer' not in f:
            result['missing'].append(ago)
            continue
        a, b = observed(f['self']), observed(f['peer'])
        require(a['motion'] != b['motion'], 'aliased motion ids')
        result['paired'] += 1
        modes.add((a['flags'], a['quality'], a['material'], a['filter'], b['flags'], b['quality'], b['material'], b['filter']))
        allow = enabled(f['self'], f['peer']), enabled(f['peer'], f['self'])
        extent = intersection(a['box'], b['box'])
        old = intersection(a['previous'], b['previous']) if a['previous'] and b['previous'] else None
        state = dict(ago=ago, self=a, peer=b, layer_enabled=allow, aabb_margin_m=extent, prior_margin_m=old)
        for field, condition in (('inactive', not a['active'] or not b['active']), ('disabled', False in allow),
                                 ('outside', extent < 0), ('unobserved', not a['called']),
                                 ('unknown_layers', None in allow), ('prior_intersected', old is not None and old >= 0),
                                 ('resumed', a['passes'] > 1), ('contacts', a['first_contact'] == dst)):
            if condition:
                result[field].append(ago)
        if measured:
            sample = overlaps(rig, target, a, b, measured)
            if result['preceding_overlap'] is None:
                result['preceding_overlap'] = []
            for index, (model, pose) in enumerate(((rig, a), (target, b))):
                outside = excess(model.world_bounds(pose), pose['box'])
                pose['shape_outside_box_m'] = outside
                max_excess[index] = max(max_excess[index], outside)
            if sample['intersecting_pairs']:
                result['preceding_overlap'].append(ago)
                if 'first_recorded_overlap' not in result:
                    result['first_recorded_overlap'] = dict(ago=ago, **sample)
            state.update(sample)
        detail.append(state)
    if measured and detail:
        result['shape_outside_box_m'] = dict(self=max_excess[0], peer=max_excess[1])
    if details:
        result['steps'] = detail
    result['modes'] = [dict(self_flags=f'{af:X}', self_quality=aq, self_material=am, self_filter=ag,
                            peer_flags=f'{bf:X}', peer_quality=bq, peer_material=bm, peer_filter=bg)
                       for af, aq, am, ag, bf, bq, bm, bg in sorted(modes)]
    return result


def run(folder, game=None, hull=None, details=False):
    checked, _ = review.review(folder, True, None)
    budget = json.loads((folder/'budget160.json').read_text(encoding='utf8'))
    leads, contacts = groups(selected(folder/'vehiclecrew.log', {w['period'] for w in budget['windows']}))
    valid = {(int(row['body'], 16), int(row['peer'], 16), row['age']) for row in checked['contacts']}
    rig = ship = None
    if game:
        import rootcpk
        import aircraft_collision
        raw = rootcpk.Game(str(game)).read('OBJECT', aircraft_collision.STOCK)
        rig = Compound.read(raw, 'RagDollProxys.body')
        require(len(rig.vertices) == 43 and rig.bits == 6, 'unknown V506 main compound')
        if hull:
            ship = Compound.read(hull.read_bytes(), 'e510_fortress.body')
    seen, results = set(), []
    for key, hit in contacts.items():
        _, src, dst, age = key
        if (src, dst, age) not in valid or (src, dst) in seen or hit['vt'] not in ('17C6900', '17DB238'):
            continue
        if not int(hit['flags'], 16) & 4 or hit['shape'] != '11':
            continue
        if hit['vt'] == '17C6900' and hit['peer_root'] != hit['peer']:
            continue
        # Other V506 parts (notably a two-leaf blade) have the same
        # scene owner. Never interpret their shape key as a root key.
        if hit['vt'] == '17DB238' and (hit['key_bits'], hit['estimated_keys']) != ('6', '43'):
            continue
        seen.add((src, dst))
        results.append(measure(key, leads.get(key, {}), hit, rig, ship, details))
    return dict(surface=checked['surface'], contacts=len(checked['contacts']), cases=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('--game', type=Path)
    parser.add_argument('--hull', type=Path)
    parser.add_argument('--details', action='store_true')
    args = parser.parse_args()
    if args.hull and not args.game:
        parser.error('--hull requires --game to read both sides of the pair')
    print(json.dumps(run(args.run, args.game, args.hull, args.details), indent=2, allow_nan=False))
