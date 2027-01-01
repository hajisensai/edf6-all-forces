"""Temporary offline camera/listener tour on stock or installed EDF 4.1 rows.

python tests/autopilot/atmosphere_run.py build/air-tour --rows 14,51,120
The game lease, muted background mode, temporary files and restoration
are those of drive.py. Evidence comes only from this launch.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import os
import hashlib
import json
import math
from pathlib import Path
import re
import time

import _paths_autopilot  # noqa: F401
import drive
import gamedir
import gamelease
import perfrun
import live_place


def digest(path: Path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None


def sealed_evidence(entry: dict) -> bool:
    """Require a live probe and a nonzero outside comparison at a measured sealed volume."""
    if not (entry.get('listener_updates', 0) > 0 and entry.get('field_samples', 0) > 0):
        return False
    compared = False
    for cell in entry.get('air', ()):
        sample = cell.get('sealed_sample')
        halls = cell.get('sealed_halls', 0)
        if not halls and sample is None:
            continue
        if not (sample and 0 < halls <= cell.get('bounded_rooms', 0) <= cell.get('rooms', 0)
                and cell.get('sealed_panes', 0) >= halls and cell.get('sealed_m3', 0) > 0
                and cell.get('serial', 0) > 0 and cell.get('surveyed', 0) > 0
                and not cell.get('failures', 1) and not cell.get('lost', 1)):
            return False
        if sample['isolated'] != 1 or any(sample['room']):
            return False
        if cell.get('speed', 0) > 0 and any(sample['ambient']):
            compared = True
    return compared


@contextmanager
def observation(enabled: bool, player: bool = False, visit: bool = False, trace: bool = False, hitch: bool = False, tour: bool = False):
    key = 'EDF6_WIND_WINDOW_PROBE'
    old = os.environ.get(key)
    trace_key = 'EDF6_DXR_TRACE'
    prior_trace = os.environ.get(trace_key)
    prior_hitch = os.environ.get("EDF6_WIND_HITCH")
    try:
        if hitch:
            os.environ["EDF6_WIND_HITCH"] = "1"
        if trace:
            os.environ[trace_key] = '1'
        if enabled or player:
            os.environ[key] = '4' if tour else '3' if visit else '2' if player else '1'
        else:
            os.environ.pop(key, None)
        yield
    finally:
        if prior_hitch is None:
            os.environ.pop("EDF6_WIND_HITCH", None)
        else:
            os.environ["EDF6_WIND_HITCH"] = prior_hitch
        if prior_trace is None:
            os.environ.pop(trace_key, None)
        else:
            os.environ[trace_key] = prior_trace
        if old is None:
            os.environ.pop(key, None)
        else:
            os.environ[key] = old


FACE_SAMPLES = ('closed_axes', 'nx', 'nz', 'px', 'pz', 'rx', 'rz')


def face_vectors(m, pre, residual):
    """Raw horizontal components at one secondary-domain cell, if recorded."""
    if not any(k in m for k in FACE_SAMPLES):
        return None  # legacy evidence never supplied occluded components
    closed = int(m['closed_axes'])
    nx, nz, px, pz, rx, rz = (float(m[k]) for k in FACE_SAMPLES[1:])
    if (closed not in (0, 1, 2, 3) or not all(map(math.isfinite, (nx, nz, px, pz, rx, rz)))
            or not .99 < nx*nx+nz*nz < 1.01 or (closed & 1 and px) or (closed & 2 and pz)
            or not math.isclose(nx*px+nz*pz, pre, rel_tol=1.e-6, abs_tol=.000015)
            or not math.isclose(nx*rx+nz*rz, residual, rel_tol=1.e-6, abs_tol=.000015)):
        raise ValueError('inconsistent raw GPU face vectors')
    return closed, (nx, nz), (px, pz), (rx, rz)


def window_readbacks(rows: list[str]) -> dict:
    """Pair only readbacks from the same probe cell and immutable pressure publication."""
    groups = {}
    samples = natural = invalid_vectors = 0
    for line in rows:
        if 'WIND gpu_window ' not in line:
            continue
        m = dict(re.findall(r'(\w+)=([^\s]+)', line))
        try:
            if (m['source'] != 'offline_secondary' or m['player_domains'] != '1' or
                    m['masked'] != '0' or m['ready'] != '1' or m['clean'] != '1'):
                continue
            mode = m['mode']
            center = tuple(map(float, m['center'].strip('()').split(',')))
            serial, owner, part, paired = (int(m[key]) for key in ('serial', 'building', 'part', 'paired'))
            nearby, count, refs = (int(m[key]) for key in ('nearby', 'unique', 'refs'))
            expected, pre, post, when = (float(m[key]) for key in ('expected', 'pre', 'residual', 'time'))
            if (serial <= 0 or owner <= 0 or part < 0 or len(center) != 3 or
                    not all(map(math.isfinite, (*center, expected, pre, post, when))) or
                    abs(expected) <= .005 or nearby < 1 or mode not in ('live', 'control')):
                continue
            if mode == 'live' and not (0 < count <= nearby and refs >= count):
                continue
            if mode == 'control' and (count or refs):
                continue
            natural = max(natural, int(m['natural']))
            samples += 1
            key = (serial, owner, part, center, paired, expected, nearby)
            audit = None
            if m.get('audit') == '1':
                gain, target = float(m['gain']), float(m['weighted'])
                if (not 0 < gain <= 1.01 or not math.isfinite(target) or int(m['contributing']) < 1):
                    continue
                audit = (gain, target)
            try:
                vectors = face_vectors(m, pre, post)
            except (KeyError, ValueError, OverflowError):
                invalid_vectors += 1
                continue
            groups.setdefault(key, {})[mode] = (pre, post, when, count, refs, audit, vectors)
        except (KeyError, ValueError):
            continue
    matches = []
    compared = mismatches = partial_compared = 0
    for key, pair in groups.items():
        if len(pair) != 2:
            continue
        serial, owner, part, center, paired, expected, nearby = key
        live, off = pair['live'], pair['control']
        delta, projected = live[0] - off[0], live[1] - off[1]
        if not 0 < abs(live[2]-off[2]) < .25 or live[5] != off[5]:
            continue
        prediction = None
        desired = expected
        reference = off[0]
        raw = {}
        visible = 1.
        if live[6] is not None or off[6] is not None:
            if live[6] is None or off[6] is None or live[6][:2] != off[6][:2]:
                invalid_vectors += 1
                continue
            closed, normal, transport, residual = off[6]
            if closed == 3 or live[5] is None:
                continue
            # Only a clean, reset secondary cell starts with zero local
            # anomaly. On each closed positive face CsProject zeroes the
            # projected component and then subtracts Background. Its raw
            # residual is therefore exactly the negative ambient velocity.
            # This reconstruction affects the prediction alone. The two
            # measured velocities above are never modified.
            blocked = [i for i in (0, 1) if closed & (1 << i)]
            if any(residual[i] != live[6][3][i] for i in blocked):
                invalid_vectors += 1
                continue
            visible = sum(normal[i]**2 for i in (0, 1) if i not in blocked)
            if not visible > 0:
                continue
            reference -= sum(normal[i]*residual[i] for i in blocked)
            raw = dict(closed_axes=closed, normal=normal, control_transport=transport, live_transport=live[6][2],
                       control_residual=residual, live_residual=live[6][3], inferred_control_normal=reference)
        if live[5] is not None:
            gain, desired = live[5]
            if raw and gain > visible+.000001:
                invalid_vectors += 1
                continue
            # Bound the complete change before face masking, since
            # CsAdvect clamps each local component to 12 m/s.
            predicted = gain * (desired-reference)
            if abs(predicted) < 11.9*visible:
                prediction = predicted
                compared += 1
                partial_compared += int(bool(raw.get('closed_axes')))
                if not math.isclose(delta, predicted, abs_tol=.000025, rel_tol=.00005):
                    mismatches += 1
                    continue
        if raw and prediction is None:
            continue
        if (abs(delta) <= .00001 or delta*(desired-reference) <= 0 or abs(projected) <= .000001):
            continue
        matches.append(dict(serial=serial, building=owner, part=part, center=center, paired=paired,
                            nearby=nearby, unique=live[3], references=live[4], expected=expected,
                            control_pre=off[0], live_pre=live[0], projected_delta=projected,
                            predicted_delta=prediction, measured_delta=delta, **raw))
    paired_serials = {m['serial'] for m in matches if m['paired'] == 1}
    return dict(source='offline_secondary', readbacks=samples, natural_player_peak=natural,
                paired_serials=len(paired_serials), compared=compared, partial_compared=partial_compared,
                invalid_vectors=invalid_vectors, mismatches=mismatches, matches=matches)


def window_gpu_evidence(entry: dict, partial: bool = False) -> bool:
    if partial:
        matched = {m['serial'] for m in entry.get('window_probe', {}).get('matches', ())
                   if m['paired'] and m.get('closed_axes') in (1, 2) and m.get('predicted_delta') is not None}
        if len(matched) < 2:
            return False
    return (entry.get('window_probe', {}).get('paired_serials', 0) >= 2
            and not entry['window_probe'].get('mismatches', 0)
            and not entry['window_probe'].get('invalid_vectors', 0)
            and entry.get('field_samples', 0) > 0
            and any(c.get('through_pairs', 0) > 0 and c.get('through_kg_s', 0) > 0
                    and c.get('flowing', 0) > 0 for c in entry.get('air', ())))


def player_readbacks(rows: list[str]) -> dict:
    """One primary-domain advection pass and one control at the exact same state."""
    compared = mismatches = 0
    matches = []
    surveyed = supported = 0
    for line in rows:
        if 'WIND player_survey ' in line:
            surveyed += 1
            supported += int(' supported=1' in line)
        if 'WIND gpu_player ' not in line:
            continue
        m = dict(re.findall(r'(\w+)=([^\s]+)', line))
        try:
            if (m['source'] != 'player_primary' or m['player_domains'] != '1' or
                    m['masked'] != '0' or m['ready'] != '1' or m['audit'] != '1'):
                continue
            serial, owner, part, paired = (int(m[k]) for k in ('serial', 'building', 'part', 'paired'))
            nearby, count, refs, hits = (int(m[k]) for k in ('nearby', 'unique', 'refs', 'contributing'))
            expected, control, live, residual, gain, target, when = (
                float(m[k]) for k in ('expected', 'control', 'pre', 'residual', 'gain', 'weighted', 'time'))
            base, center, (nx, nz), (width, height) = (
                tuple(map(float, m[k].strip('()').split(','))) for k in ('base', 'center', 'normal', 'half'))
            cell = tuple(map(int, m['cell'].strip('()').split(',')))
            if (serial <= 0 or owner <= 0 or part < 0 or paired not in (0, 1) or
                    not 0 < hits <= count <= nearby or refs < count or
                    not 0 < gain <= 1.01 or not .99 < nx*nx+nz*nz < 1.01 or
                    width <= 0 or height <= 0 or abs(expected) <= .0001 or
                    not all(map(math.isfinite, (*base, *center, nx, nz, width, height, expected, control,
                                               live, residual, gain, target, when))) or
                    len(base) != 3 or len(center) != 3 or len(cell) != 3 or
                    any(not 0 <= v < n for v, n in zip(cell, (32, 16, 32)))):
                continue
            # The recorded cell really must intersect this window's kernel.
            x, y, z = (b+i-c for b, i, c in zip(base, cell, center))
            if (abs(x*nx+z*nz) > abs(nx)+abs(nz)+.001 or abs(y) > height+.501 or
                    abs(x*nz-z*nx) > width+abs(nx)+abs(nz)+.001):
                continue
            prediction, actual = gain*(target-control), live-control
            if not .00001 < abs(prediction) < 11.9:
                continue
            compared += 1
            if actual*prediction <= 0 or not math.isclose(actual, prediction, abs_tol=.000025, rel_tol=.00005):
                mismatches += 1
                continue
            matches.append(dict(serial=serial, building=owner, part=part, paired=paired, center=center,
                                base=base, cell=cell, nearby=nearby, unique=count, references=refs,
                                control=control, live=live, projected_residual=residual,
                                predicted_delta=prediction, measured_delta=actual, time=when))
        except (KeyError, ValueError):
            continue
    # A step, a readback and an opening are different units. Keep the
    # measured centers explicit; moving parts can visit several positions.
    centers = {(m['building'], m['part'], m['center']) for m in matches}
    return dict(source='player_primary', surveys=surveyed, supported=supported,
                matched_centers=len(centers), matched_buildings=len({c[0] for c in centers}),
                matched_serials=len({m['serial'] for m in matches}), compared=compared,
                mismatches=mismatches, matches=matches)


def player_window_evidence(entry: dict) -> bool:
    probe = entry.get('player_window', {})
    return (probe.get('matched_serials', 0) >= 2 and not probe.get('mismatches', 0)
            and entry.get('field_samples', 0) > 0 and entry.get('listener_updates', 0) > 0
            and any(c.get('flowing', 0) > 0 and c.get('open', 0) > 0 for c in entry.get('air', ())))


def scene_ready(data: bytes) -> bool:
    start = data.rfind(b'GPUFX world map ')
    return start >= 0 and data.find(b'WIND listener=', start) >= 0


RAMP_FIELD = ('width', 'height', 'run', 'ux', 'uz', 'rising', 'v0', 'v1', 't0', 't1', 'vx', 'vy', 'vz', 'excess')


def ramp_field(link: dict) -> bool:
    """Check a real query against the linked half-speeds and the fitted slope."""
    if not all(k in link and math.isfinite(link[k]) for k in RAMP_FIELD):
        return False
    width, height, run, ux, uz, sign, low, high, t0, t1, x, y, z, heat = (link[k] for k in RAMP_FIELD)
    if (not min(width, height, run) > 0 or abs(sign) != 1 or max(abs(low), abs(high)) > 36.0001
            or not math.isclose(ux*ux+uz*uz, 1., abs_tol=1.e-5)):
        return False
    if ((link.get('up_kg', 0) > 1.e-7 and max(low, high) <= 0)
            or (link.get('down_kg', 0) > 1.e-7 and min(low, high) >= 0)):
        return False
    rise = link['high_roof']-link['low_roof']
    length = math.hypot(run, rise)
    if not math.isclose(width*height*run/length, link['area'], rel_tol=1.e-5, abs_tol=.00001):
        return False
    # The profile is symmetric at the middle of the two equal-area
    # halves. Counterflow has a zero central crossing.
    centre = 3.75*low*high/(low+high) if low*high > 0 else 0.
    expected = (-uz*sign*run*centre/length, rise*centre/length, ux*sign*run*centre/length, .5*(t0+t1))
    return all(math.isclose(a, b, rel_tol=.00005, abs_tol=.00002)
               for a, b in zip(expected, (x, y, z, heat)))


def deck_evidence(entry: dict, require_player: bool = False, require_field: bool = False) -> bool:
    """Confirm a repeated signed transfer between two actually vented decks."""
    if not (entry.get('listener_updates', 0) and entry.get('field_samples', 0)):
        return False
    samples = {}
    players = {(m['serial'], m['building'], m['part'])
               for m in entry.get('player_window', {}).get('matches', ())} if require_player else set()
    for cell in entry.get('air', ()):
        count = cell.get('ramp_links', 0)
        links = cell.get('ramps', ())
        if not count and not links:
            continue
        if not (count == len(links) and 2 <= cell.get('deck_zones', 0) <= cell.get('rooms', 0)
                and 0 <= cell.get('imbalance', 1) < .0001 and cell.get('serial', 0) > 0
                and not cell.get('failures', 1) and not cell.get('lost', 1)):
            return False
        total = area = 0.
        seen = set()
        for link in links:
            identity = (link['building'], link['part'], link['x'], link['z'], link['low'], link['high'])
            if (identity in seen or link['serial'] != cell['serial'] or link['building'] <= 0 or link['part'] < 0
                    or not link['low'] < link['low_roof'] <= link['high'] < link['high_roof']
                    or not link['area'] > 0 or min(link['up_kg'], link['down_kg']) < 0
                    or min(link['low_open'], link['high_open']) < 0
                    or link['low_open']+link['high_open'] > cell.get('open', 0)):
                return False
            if require_field and not ramp_field(link):
                return False
            seen.add(identity)
            area += link['area']
            total += link['up_kg']+link['down_kg']
            if require_field and abs(link['vy']) < 1.e-6:
                continue
            if require_player and (link['serial'], link['building'], link['part']) not in players:
                continue
            if (link['low_open'] and link['high_open'] and cell.get('flowing', 0)
                    and link['up_kg']+link['down_kg'] > 1e-7):
                samples.setdefault(identity, set()).add(link['serial'])
        if (not math.isclose(area, cell.get('ramp_m2', 0), abs_tol=1.e-6+count*1.e-8)
                or not math.isclose(total, cell.get('ramp_kg', 0), abs_tol=1.e-8+count*1.e-10)):
            return False
    return any(len(s) >= 2 for s in samples.values())


def wind_numbers(line: str) -> dict:
    result = {}
    for key, raw in re.findall(r'(\w+)=(\S+)', line):
        try:
            if key in ('previous', 'bounds', 'point', 'floor') and raw.startswith('(') and raw.endswith(')'):
                values = tuple(map(float, raw[1:-1].split(',')))
                if all(map(math.isfinite, values)):
                    result[key] = values
            elif key == 'known' and '/' in raw:
                result[key] = tuple(map(int, raw.split('/')))
            elif math.isfinite(value := float(raw)):
                result[key] = int(raw) if raw.isdecimal() else value
        except (ValueError, OverflowError):
            pass
    return result


SEAM_DETAIL = ('seam_pairs', 'seam_debit_J', 'seam_credit_J', 'seam_leg_J',
               'seam_float_error_J', 'seam_low_change_J', 'seam_return_J',
               'seam_peak_J', 'seam_clipped_J', 'seam_recovery_error_J')


def seam_problem(s: dict) -> str | None:
    """Check actual paired energies in J. Legacy float-only measurements retain their original limit."""
    nominal, error = s['seam_J'], s['seam_error_J']
    limit = .001*s['steps'] + .00001*nominal
    if error > limit:
        return 'unbalanced shared-face heat'
    if 'seam_precision' not in s and not any(k in s for k in SEAM_DETAIL):
        return None
    if s.get('seam_precision') != 2 or not all(
            isinstance(s.get(k), (int, float)) and math.isfinite(s[k]) and s[k] >= 0 for k in SEAM_DETAIL):
        return 'incomplete shared-face precision evidence'
    count, debit, credit, leg, raw, correction, _, _, clipped, recovery = (s[k] for k in SEAM_DETAIL)
    if not isinstance(count, int) or (not count and any((nominal, error, debit, credit, leg, raw, correction))):
        return 'inconsistent shared-face transfer count'
    # Each reported quantity is rounded to 1e-9 J. Allow only the
    # arithmetic precision of accumulating the measured legs as doubles,
    # never an increase of the physical acceptance limit above.
    eps = min(limit, 3.e-9 + 2*(count+1)*math.ulp(max(1., nominal, debit, credit, raw, correction)))
    if max(leg, recovery, clipped) > limit:
        return 'unbalanced shared-face leg or recovery'
    if (abs(debit-credit) > error+eps or max(abs(debit-nominal), abs(credit-nominal)) > leg+eps
            or abs(raw-correction) > error+eps):
        return 'inconsistent shared-face debit, credit or low word'
    return None


def wind_continuity(rows: list[str], fields: list[dict], sources: list[dict]) -> dict:
    """Keep positive evidence, missing time and contradictory measurements separate."""
    growth = [wind_numbers(r) for r in rows if 'WIND expanded ' in r]
    rejected = [wind_numbers(r) for r in rows if 'WIND receiver ' in r]
    schema = 1 if any(s.get('continuity') == 1 for s in sources) else None
    reports = [s for s in sources if s.get('continuity') == 1 and s.get('streamed') == 1]
    # Summed observations remain useful on old logs, but cannot certify
    # completeness or the portion of the launch outside these windows.
    observed = {k: sum(s[k] for s in sources if k in s) for k in (
        'steps', 'eligible', 'overflow', 'no_receiver', 'uncovered', 'expired', 'source_J', 'applied_J', 'limited_J',
        'seam_J', 'seam_error_J', 'seam_pairs', 'seam_debit_J', 'seam_credit_J', 'seam_leg_J',
        'seam_float_error_J', 'seam_low_change_J', 'seam_return_J', 'seam_clipped_J', 'seam_recovery_error_J')
        if any(k in s for s in sources)}
    result = dict(schema=schema, reports=len(reports), expansions=growth, rejected=rejected, observed=observed,
                  verified_intervals=0, verified_steps=0, verified_growth=0, verified_nonzero_carry=0, limited_growth=0,
                  unverified=[], errors=[], source_windows=0, heat_windows=0, overflow_windows=0)
    if not schema:
        result['status'] = 'legacy' if sources or growth else 'unobserved'
        return result

    errors, absent = result['errors'], result['unverified']
    maps = {m['serial']: m for m in fields if m.get('serial', 0) > 0}
    if any(s.get('continuity') != 1 or s.get('streamed') not in (0, 1) for s in sources):
        absent.append('source report version or stream marker missing')
    source_keys = ('serial', 'steps', 'generation', 'eligible', 'overflow', 'uncovered', 'no_receiver',
                   'source_J', 'applied_J', 'limited_J', 'roundoff_J', 'unprocessed', 'expired', 'seam_J', 'seam_error_J')
    previous = None
    assigned = set()
    for s in reports:
        serial = s.get('serial')
        if (not all(isinstance(s.get(k), (float, int)) for k in source_keys) or serial not in maps
                or s['generation'] < 1 or s['steps'] <= 0 or len(maps[serial]['bounds']) != 4):
            absent.append(f'incomplete source or field report at {serial}')
            previous = None
            continue
        prior_errors = len(errors)
        if s['eligible']:
            result['source_windows'] += 1
        if s['source_J'] > 0 and s['applied_J'] > 0:
            result['heat_windows'] += 1
        if s['overflow']:
            if s.get('peak_blocks', 0) > 0 and s.get('peak_state_bytes', 0) > 0:
                result['overflow_windows'] += 1
            else:
                absent.append(f'overflow without measured resident blocks at {serial}')
        if (min(s[k] for k in source_keys if k != 'roundoff_J') < 0 or
                max(s['overflow'], s['no_receiver'], s['uncovered']) > s['eligible']):
            errors.append(f'inconsistent source counts at {serial}')
        remainder = s['source_J']-s['applied_J']-s['limited_J']
        if abs(remainder-s['roundoff_J']) > .000005 or abs(remainder) > .00001*(1+s['source_J']):
            errors.append(f'unbalanced source heat at {serial}')
        if reason := seam_problem(s):
            errors.append(f'{reason} at {serial}')
        if s['uncovered'] or s['unprocessed'] or s['expired']:
            errors.append(f'uncovered, unprocessed or expired impulse at {serial}')
        if s['no_receiver']:
            # A measured solid, vacuum or underground impulse may be
            # physically unreceivable. Report it, never infer its cause.
            absent.append(f"{s['no_receiver']} impulses had no receiving cell at {serial}")
        if len(errors) != prior_errors:
            previous = None
            continue
        prior, previous = previous, s
        if prior is None:
            continue
        start = prior['serial']
        if prior['generation'] != s['generation']:
            absent.append(f'generation boundary {start}..{serial}')
            continue
        if serial-start != s['steps']:
            absent.append(f"serial interval {start}..{serial} covers {s['steps']} reported steps")
            continue
        current = maps[start]['bounds']
        matched = []
        for index, event in enumerate(growth):
            step = event.get('serial')
            if (event.get('generation') != s['generation'] or not isinstance(step, int)
                    or not start < step <= serial):
                continue
            assigned.add(index)
            before, after = event.get('previous'), event.get('bounds')
            if (not isinstance(before, tuple) or len(before) != 2 or not isinstance(after, tuple) or len(after) != 4
                    or not all(isinstance(event.get(k), (float, int)) for k in
                               ('carry_in_J', 'carry_out_J', 'carry_limited_J', 'carry_absolute_J',
                                'active', 'surveyed', 'asleep', 'restored', 'retained'))):
                absent.append(f'incomplete expansion at {step}')
                current = None
                break
            if event['active'] <= 0 or event['surveyed'] <= 0:
                absent.append(f'no active surveyed tiles in expansion at {step}')
                current = None
                break
            if (min(event['asleep'], event['restored'], event['retained']) < 0
                    or event['restored']+event['retained'] > event['active']
                    or event['surveyed'] > 256*event['active']):
                errors.append(f'inconsistent tile coverage at {step}')
                current = None
                break
            if (max(abs(before[i]-current[i+2]) for i in range(2)) > .6 or
                    (matched and step <= matched[-1]['serial']) or not (after[2] > before[0] or after[3] > before[1])
                    or any(after[i] > current[i]+.6 or after[i]+after[i+2] < current[i]+current[i+2]-1.1
                           for i in range(2))):
                errors.append(f'invalid growth bounds or order at {step}')
                current = None
                break
            incoming, outgoing, limited, absolute = (event[k] for k in
                ('carry_in_J', 'carry_out_J', 'carry_limited_J', 'carry_absolute_J'))
            tolerance = 1.e-6*(1+absolute)
            if (absolute < 0 or max(abs(incoming), abs(outgoing)+abs(limited)) > absolute+tolerance
                    or abs(incoming-outgoing-limited) > tolerance):
                errors.append(f'unbalanced signed heat during expansion at {step}')
                current = None
                break
            matched.append(event)
            current = after
        if current is None:
            continue
        if any(abs(a-b) > .6 for a, b in zip(current, maps[serial]['bounds'])):
            absent.append(f'no complete expansion trace for {start}..{serial}')
            continue
        result['verified_intervals'] += 1
        result['verified_steps'] += s['steps']
        result['verified_growth'] += len(matched)
        result['limited_growth'] += sum(abs(e['carry_limited_J']) > 1.e-6*(1+e['carry_absolute_J']) for e in matched)
        result['verified_nonzero_carry'] += sum(
            e['carry_absolute_J'] > 0 and abs(e['carry_out_J']) > 0 and
            abs(e['carry_limited_J']) <= 1.e-6*(1+e['carry_absolute_J']) for e in matched)
    if len(assigned) != len(growth):
        absent.append('expansions outside complete same-generation report intervals')
    if len(reports) < 2:
        absent.append('fewer than two streaming reports')
    if errors:
        result['status'] = 'failed'
    elif absent:
        result['status'] = 'partial'
    elif result['limited_growth']:
        result['status'] = 'limited'
    elif result['verified_nonzero_carry'] and result['heat_windows']:
        result['status'] = 'verified'
    else:
        result['status'] = 'intervals_only'
    return result


def wind_growth_evidence(entry: dict, require_overflow: bool = False) -> bool:
    w = entry.get('wind_continuity', {})
    return (w.get('schema') == 1 and w.get('status') == 'verified' and w.get('verified_intervals', 0) > 0
            and w.get('verified_growth', 0) > 0 and w.get('verified_nonzero_carry', 0) > 0
            and w.get('source_windows', 0) > 0 and w.get('heat_windows', 0) > 0
            and (not require_overflow or w.get('overflow_windows', 0) > 0))


def window_sweep_summary(rows: list[str]) -> dict:
    def time_of(line):
        m = re.search(r'\[(\d\d):(\d\d):(\d\d\.\d+)\]', line)
        return int(m[1])*3600+int(m[2])*60+float(m[3]) if m else None

    start = next((time_of(r) for r in rows if 'GPUFX world map ' in r), None)
    observed = [(time_of(r), wind_numbers(r)) for r in rows if 'AIR passages ' in r]
    sweeps = [wind_numbers(r) for r in rows if 'AIR sweep ' in r]
    keys = ('pending', 'invalid', 'jamb_missing', 'jamb_offset', 'blocked', 'partial', 'clear')
    sizes = [(t, p, sum(p[k] for k in keys)) for t, p in observed if all(isinstance(p.get(k), int) for k in keys)]
    peak = max((n for _, _, n in sizes), default=0)
    done = next((t for t, p, n in sizes if n and n == peak and p['pending'] == 0), None)
    warm = sum(q.get('warm', 0) for q in sweeps)
    return dict(largest_candidate_set=peak,
                first_full_report_s=round((done-start) % 86400, 3) if start is not None and done is not None else None,
                regular=sum(q.get('regular', 0) for q in sweeps), extra=sum(q.get('extra', 0) for q in sweeps),
                warm_ticks=warm, warm_mean_us=sum(q.get('mean_us', 0)*q.get('warm', 0) for q in sweeps)/warm if warm else None,
                warm_peak_us=max((q.get('peak_us', 0) for q in sweeps), default=None),
                records=[wind_numbers(r) for r in rows if 'AIR records ' in r])


def summary(rows: list[str]) -> dict:
    # A mission command is issued while the previous map can still
    # publish readbacks. Preserve transition failures but only accept
    # measurements after the most recent actual world-map boundary.
    all_rows = rows
    start = next((i for i in range(len(rows)-1, -1, -1) if 'GPUFX world map ' in rows[i]), None)
    if start is not None:
        rows = rows[start:]
        first = next((int(m[1]) for row in rows if (m := re.search(r'WIND map serial=(\d+)\b', row))), None)
        if first is not None:
            # Also reject a delayed GPU copy from an older publication.
            rows = [row for row in rows if not (
                (m := re.search(r'WIND (?:gpu_window|gpu_player|player_survey|sources|ramp) .*?\bserial=(\d+)\b', row))
                and int(m[1]) < first)]

    def values(key):
        return [float(m[1]) for row in rows if 'WIND listener=' in row and
                (m := re.search(r'\b' + key + r'=(-?[\d.]+)', row))]
    rays = [(int(m[1]), int(m[2]), int(m[3]), int(m[4])) for row in rows
            if (m := re.search(r'GPUFX DXR mode=\d+ view=\d+ frames=(\d+) queued=(\d+) composed=(\d+) ageSum=\d+ extra=(\d+)', row))]
    geometry = [tuple(map(int, m.groups())) for row in rows
                if (m := re.search(r'GPUFX DXR buildings: (\d+) candidates, (\d+) parts checked, (\d+) MDB matches, (\d+) triangles', row))]
    fields = []
    current = None
    for row in rows:
        if 'GPUFX world map ' in row:
            current = None
        if 'WIND ramp serial=' in row and current is not None:
            raw = dict(re.findall(r'(\w+)=([^\s]+)', row))
            try:
                link = {k: int(raw[k]) for k in ('serial', 'building', 'part', 'low_open', 'high_open')}
                link.update({k: float(raw[k]) for k in ('x', 'z', 'low', 'low_roof', 'high', 'high_roof',
                                                       'area', 'up_kg', 'down_kg')})
                if any(k in raw for k in RAMP_FIELD):
                    link.update({k: float(raw[k]) for k in RAMP_FIELD})
                if all(map(math.isfinite, link.values())):
                    current.setdefault('ramps', []).append(link)
            except (KeyError, ValueError, OverflowError):
                pass
            continue
        if 'WIND sealed center=' in row and current is not None:
            probe = re.search(r'WIND sealed center=\(([^)]+)\) isolated=(\d+) room=\(([^)]+)\) '
                              r'ambient=\(([^)]+)\) dT=(\S+)', row)
            if probe:
                try:
                    vectors = [list(map(float, probe[i].split(','))) for i in (1, 3, 4)]
                    heat = float(probe[5])
                    if math.isfinite(heat) and all(len(v) == 3 and all(map(math.isfinite, v)) for v in vectors):
                        current['sealed_sample'] = dict(center=vectors[0], isolated=int(probe[2]),
                                                        room=vectors[1], ambient=vectors[2], dT=heat)
                except ValueError:
                    pass
            current = None
        if 'WIND map serial=' not in row:
            continue
        current = None
        m = re.search(r'grid=(\d+)x(\d+)x(\d+) bounds=\(([^)]*)\) terrain=(\d+)/(\d+) obstacles=(\d+) '
                      r'houses=(\d+) open=(\d+)/(\d+) flowing=(\d+)',row)
        if not m:
            continue
        data = dict(nx=int(m[1]),ny=int(m[2]),nz=int(m[3]),bounds=[float(t) for t in m[4].split(',')],
                    surveyed=int(m[5]),total=int(m[6]),obstacles=int(m[7]),buildings=int(m[8]),
                    open=int(m[9]),ports=int(m[10]),flowing=int(m[11]))
        for key in ('serial','jet','imbalance','speed','heated','dT','impulses','lost','failures','work_ms','collect_us','peak_us','intake_m3','out_m3'):
            number=re.search(r'\b'+key+r'=([0-9.]+)',row)
            if number:
                data[key]=float(number[1])
        # A pressure zone can be an estimate. Confirmed room bounds,
        # dual-open passages and actual shared mass flow are independent
        # observations. Keep absent counters absent on older builds.
        for key in ('rooms', 'internal', 'pressure_rows', 'spatial_rooms', 'spatial_faces',
                    'irregular_rooms', 'bounded_rooms', 'through_pairs', 'sealed_halls', 'sealed_panes',
                    'deck_zones', 'ramp_links'):
            number = re.search(r'\b' + key + r'=(\d+)(?=\s|$)', row)
            if number:
                data[key] = int(number[1])
        for key in ('transferred_kg', 'datum', 'coeff_kib', 'through_kg_s', 'sealed_m3', 'ramp_m2', 'ramp_kg'):
            number = re.search(r'\b' + key + r'=(-?\d+(?:\.\d+)?)(?=\s|$)', row)
            if number:
                data[key] = float(number[1])
        pairs = re.search(r'\bclear_pairs=(\d+)/(\d+)(?=\s|$)', row)
        if pairs:
            data['clear_pairs'], data['aligned_pairs'] = map(int, pairs.groups())
        divergence=re.search(r'\bdivergence=([0-9.]+)/([0-9.]+)',row)
        if divergence:
            data['divergence_before'],data['divergence_after']=map(float,divergence.groups())
        fields.append(data)
        current = data
    wind_sources = [wind_numbers(row) for row in rows if 'WIND sources serial=' in row]
    continuity = wind_continuity(rows, fields, wind_sources)
    sweep = window_sweep_summary(rows)
    return {
        'air': fields,
        'window_probe': window_readbacks(rows),
        'player_window': player_readbacks(rows),
        'wind_sources': wind_sources, 'wind_continuity': continuity, 'window_sweep': sweep,
        'passages': [{k:int(v) for k,v in re.findall(r'([a-z_]+)=(\d+)',row)} for row in rows if 'AIR passages ' in row],
        'vents': [line for line in rows if 'WIND opening building=' in line],
        'sealed_samples': [line for line in rows if 'WIND sealed center=' in line],
        'geometry': [{'candidates': c, 'parts': p, 'matches': m, 'triangles': n} for c,p,m,n in geometry],
        'models': [row for row in rows if 'GPUFX DXR map surfaces:' in row],
        'maps': [m[1] for row in rows if (m := re.search(r'GPUFX world map (\w+):', row))],
        'listener_updates': len(values('rel')), 'field_samples': sum(values('gpu')),
        'range': {key: (min(arr), max(arr)) for key in ('rel', 'velocity', 'q', 'side', 'front', 'roof', 'wake', 'rain', 'blast', 'fire', 'excess')
                  if (arr := values(key))},
        'dxr_observed': sum(c for _, _, c, _ in rays),
        'offscreen_triangles': max([n for _, _, _, n in rays], default=0),
        'foliage': [row for row in rows if 'FOLIAGE ' in row],
        'problems': continuity['errors'] + [row for row in all_rows if any(x in row for x in ('CRASH unhandled', 'WIND source voice unavailable',
                     'WIND stream submission refused', 'GPUFX GPU particles off:', 'DXR device lost'))],
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('out', type=Path)
    ap.add_argument('--rows', default='14,51,120',help='stock indexes, edf41:ROW or edf5:ROW, separated by commas')
    ap.add_argument('--require-air',action='store_true', help='check that every map has an active whole-map solver')
    ap.add_argument('--require-vent',action='store_true', help='the tour must contain a measured, flowing building aperture')
    windows = ap.add_mutually_exclusive_group()
    windows.add_argument('--require-window-gpu', action='store_true',
                         help='use a spare offline air domain and require matched real-window and control GPU readbacks')
    windows.add_argument('--require-player-window', action='store_true',
                         help='leave the player at spawn and verify real primary-domain window transport against a same-step control')
    ap.add_argument('--require-partial-face', action='store_true',
                    help='require repeated raw secondary-domain window samples with one blocked horizontal face')
    ap.add_argument('--require-decks', action='store_true',
                    help='require repeatable mass exchange on a measured ramp connecting two ventilated decks')
    ap.add_argument('--require-ramp-field', action='store_true',
                    help='also check sampled 3D velocity and donor temperature at the measured ramp centres')
    ap.add_argument('--require-sealed', action='store_true',
                    help='require an isolated six-face room with live air sampling and nonzero outside wind')
    ap.add_argument('--crew', type=Path, default=Path(perfrun.DEFAULT_DLL))
    ap.add_argument('--require-geometry', action='store_true',
                    help='require active ray composition and a resolved MDB building for each selected urban map')
    ap.add_argument('--stay', type=int, default=22)
    ap.add_argument('--ini', action='append', default=[])
    ap.add_argument('--vent-hitch', action='store_true', help='hold one solver submission for 1.2 s after real deck flow starts')
    ap.add_argument('--trace-residency', action='store_true', help='record per-submission DXR fence and supersession evidence')
    ap.add_argument('--visit-window', action='store_true', help='move the offline soldier beside a flowing window once per scene')
    ap.add_argument('--visit-buildings', action='store_true', help='visit up to eight distinct buildings and require GPU evidence at two or more')
    args = ap.parse_args()
    if args.visit_buildings and (not args.require_player_window or args.visit_window):
        ap.error('--visit-buildings requires --require-player-window and excludes --visit-window')
    if args.visit_window and not args.require_player_window:
        ap.error('--visit-window requires --require-player-window')
    if args.require_partial_face and args.require_player_window:
        ap.error('--require-partial-face observes the reset secondary domain only')
    args.require_window_gpu |= args.require_partial_face
    args.require_decks |= args.require_ramp_field
    missions = args.rows.split(',')
    def valid(row):
        if re.fullmatch(r'\d{1,3}',row):
            return int(row)<147
        if re.fullmatch(r'edf5:\d{1,3}',row):
            return int(row.split(':')[1])<110
        return bool(re.fullmatch(r'edf41:\d{1,2}',row)) and int(row.split(':')[1])<89
    if not all(valid(row) for row in missions) or not args.crew.is_file():
        ap.error('Expected stock, EDF 4.1 or EDF 5 zero-based rows and the built crew DLL')
    out = args.out.resolve()
    game = gamedir.find_or_dev()
    with gamelease.lease(game, 'Atmosphere verification'), observation(args.require_window_gpu, args.require_player_window, args.visit_window, args.trace_residency, args.vent_hitch, args.visit_buildings):
        if drive.game_pids():
            raise RuntimeError('another game is running')
        out.mkdir(parents=True, exist_ok=False)
        with drive.test_mount(game):
            for row in missions:
                if ':' in row and not drive.mission_target(game, row)[1]:
                    raise ValueError(f'no installed content id for {row}')
            paths = [Path(drive.plugins(game)) / name for name in ('EDF6VehicleCrew.dll', 'EDF6VehicleCrew.ini', 'EDF6Autopilot.dll')]
            before = list(map(digest, paths))
            log = perfrun.plugin_log(game)
            start = perfrun.log_mark(log)
            gate = drive.Gate()
            result = {'sha256': digest(args.crew), 'entries': []}

            def during():
                try:
                    for i, row in enumerate(missions):
                        mark = perfrun.log_mark(log) if i else start
                        if i:
                            drive.command(game, drive.next_command(row, 0), gate)
                        deadline = time.monotonic()+115
                        while gate.state == drive.Gate.OPEN and time.monotonic() < deadline:
                            data = perfrun.run_log(log, mark) or b''
                            if scene_ready(data):
                                break
                            time.sleep(.5)
                        else:
                            raise RuntimeError(f'no new map and listener on row {row}')
                        print(f'row {row}: scene and listener active', flush=True)
                        if args.require_player_window:
                            time.sleep(max(7, args.stay))
                        else:
                            time.sleep(2)
                            drive.key(game, 'stick_up', 2300, gate)
                            drive.key(game, 'look_right', 450, gate)
                            drive.key(game, 'stick_right', 1700, gate)
                            time.sleep(max(2, args.stay-7))
                        data = (perfrun.run_log(log, mark) or b'').decode('utf-8', errors='replace')
                        evidence = summary(data.splitlines())
                        if args.require_geometry:
                            if not evidence['dxr_observed'] or not evidence['offscreen_triangles']:
                                evidence['problems'].append('no DXR frames or offscreen triangles')
                            if not any(g['matches'] for g in evidence['geometry']):
                                evidence['problems'].append('no exact MDB matches for this map')
                        if (args.require_air or args.require_vent or args.require_sealed or
                                args.require_window_gpu or args.require_player_window or args.require_decks):
                            cells=evidence['air']
                            if len(cells)<2 or not any(c['surveyed'] and c['total']==c['nx']*c['nz'] for c in cells):
                                evidence['problems'].append('missing whole-map velocity field or ground survey')
                            if any(c.get('failures',1) or c['flowing']>c['open'] or c['open']>c['ports'] for c in cells):
                                evidence['problems'].append('solver failure or inconsistent opening count')
                        if args.vent_hitch:
                            delay = [wind_numbers(r) for r in data.splitlines() if 'WIND delayed serial=' in r]
                            resume = [wind_numbers(r) for r in data.splitlines() if 'WIND resumed serial=' in r]
                            evidence['vent_hitch'] = dict(delay=delay, resume=resume)
                            if not (len(delay)==len(resume)==1 and delay[0]['elapsed_ms']>=1200 and
                                    delay[0]['serial']==resume[0]['serial'] and resume[0]['zones']>=2 and
                                    resume[0]['links']>=1 and resume[0]['mass']>0 and 0<=resume[0]['imbalance']<.0001):
                                evidence['problems'].append('unverified ventilation after delayed dispatch')
                        result['entries'].append({'row': int(row) if row.isdecimal() else row, **evidence})
                        print(row, evidence['maps'], evidence['range'], flush=True)
                except Exception as exc:
                    result['error'] = str(exc)

            try:
                result['rc'] = drive.run(game, missions[0], 0, (130+args.stay)*len(missions), str(out/'autopilot.log'),
                    extra=('running',), place=(f'{args.crew.resolve()}=Plugins/EDF6VehicleCrew.dll',),
                    ini=('Debug=1', 'GpuFxProbe=1', 'WindSound=1', 'PerfProbe=1', *args.ini), during=during,
                    gate=gate, shots=str(out/'shots'), every=5, audible=False, nudge=False)
            finally:
                if args.require_window_gpu and not any(window_gpu_evidence(entry, args.require_partial_face)
                                                       for entry in result['entries']):
                    result.setdefault('error', 'no repeated matched GPU response at a verified through-flow window')
                if args.visit_buildings and not all(player_window_evidence(entry) and
                        entry['player_window']['matched_buildings'] >= 2 for entry in result['entries']):
                    result.setdefault('error', 'missing multi-building player window evidence')
                if args.require_player_window and not any(player_window_evidence(entry) for entry in result['entries']):
                    result.setdefault('error', 'no repeated verified GPU window response in the actual primary player field')
                if args.require_decks and not any(
                        deck_evidence(entry, args.require_player_window, args.require_ramp_field)
                        for entry in result['entries']):
                    result.setdefault('error', 'no repeated balanced transfer between two verified ventilated decks')
                if args.require_sealed and not any(sealed_evidence(entry) for entry in result['entries']):
                    result.setdefault('error', 'no measured sealed volume isolated a live nonzero outdoor air sample')
                if args.require_vent and not any(entry['vents'] and any(c['flowing'] and c.get('jet',0)>0 and c.get('intake_m3',0)+c.get('out_m3',0)>0
                                                 for c in entry['air']) for entry in result['entries']):
                    result.setdefault('error','no verified open aperture carried air')
                result['unrestored'] = [p.name for p, old in zip(paths, before) if digest(p)!=old]
                (out/'vehiclecrew.log').write_bytes(perfrun.run_log(log, start) or b'')
                (out/'measurements.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(out/'measurements.json')
    return int(bool(result.get('rc', 1) or result.get('error') or result['unrestored'] or
                    len(result['entries'])!=len(missions) or any(row['problems'] for row in result['entries'])))


if __name__ == '__main__':
    raise SystemExit(live_place.run(main, __file__))
