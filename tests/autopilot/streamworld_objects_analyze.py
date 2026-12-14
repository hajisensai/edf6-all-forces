"""The stream world objects probe's verdict (src/streamworld_objects.cpp, docs/streamworld-objects-re.md §4, §6): reads
the SWOBJ lines of one run (EDF6VehicleCrew.log, from its last `SWOBJ request queued` on) and prints a PASS / FAIL row an
unknown, with the costs the run measured.

  python tests/autopilot/streamworld_objects_analyze.py LOG [LABEL]

The plugin itself decides each unknown (src/streamworld_objects_logic.h, the `SWOBJ verdict` line); an unknown passes
when its value is one of PASS_VALUES below:
  u1 a model the map never referenced loads by name mid-mission (model b: rays hit it, its render is registered;
     not_in_pack: neither the open map's resource cache nor an extra pack has the model / collision, so nothing was
     built; pack_not_open: the pack expected (pack=) was not the one the indexes chose for b's names, or did not open);
  u2 the Preload (0x1169B0) made on a worker thread mid-mission without a fault (or, thread=game, on the game thread);
  u3 Delete -> expiry -> Preload release leaves none of the round's own Havok bodies in the world and no ray hit, and
     the respawn attaches no more than the first (the scene's body count moves with debris and the battle: logged only;
     own_uncounted: fewer own bodies counted at verify than buildings placed, so the count proves nothing);
  u4 the hit building took the stock destruction path, no stock map object went with it, the building runtime kept off;
  u5 no network group (the MapMgr +0xD8 entry is made, as the stock pass 2 does: the attach reads it): the run reached its end.
And one the analyzer decides itself, from the `cycles=N` part of the run (skipped when N is 0):
  u6 opening, using and closing the same pack N times leaks nothing: every cycle's pack closed (its dtor ran, after
     its Preloads, objects and debris let its resources go), and private memory after each close, less the idle
     baseline's growth over the same time (the test range grows by itself), does not grow with the cycle count (the
     least-squares slope over cycles 2..N at most LEAK_MB_PER_CYCLE; the first left out: one-off caches). Values:
     no_growth, grows, not_closed (a close missing, or its dtor did not run), incomplete (fewer cycles than asked, or no
     baseline).
No verdict line (the game died or the run stopped): every unknown FAILs, with the stop reason, whether the game process
died mid-run (the plugin's CRASH line, or drive.py's exit code when the caller passes it) and the last SWOBJ line.
Exit code 0 when every unknown asked passed, 1 otherwise (2: no SWOBJ run in the log).
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import os
import re
import sys

UNKNOWNS = ('u1', 'u2', 'u3', 'u4', 'u5')
LEAK_MB_PER_CYCLE = 4.0   # a whole pack left behind is ~9 MB private (EDF6SWPK_PARKBRIDGE's open, the fourth run)
PASS_VALUES = {
    'u1': {'yes', 'yes_after_build'},
    'u2': {'worker', 'game'},
    'u3': {'clean'},
    'u4': {'safe'},
    'u5': {'safe'},
}
SKIP_VALUES = {'skipped'}
TITLES = {
    'u1': 'unreferenced model by name',
    'u2': 'Preload on a worker',
    'u3': 'despawn / respawn clean',
    'u4': 'record-number couplings',
    'u5': 'no network group',
    'u6': 'pack cycles leak nothing',
}

_FIELD = re.compile(r'(\w+)=(\([^)]*\)|\S+)')


def _value(text: str):
    if text.startswith('('):
        try:
            return tuple(float(p) for p in text[1:-1].split(','))
        except ValueError:
            return text
    if text.startswith('0x'):
        try:
            return int(text, 16)
        except ValueError:
            return text
    try:
        return int(text)
    except ValueError:
        pass
    try:
        return float(text)
    except ValueError:
        return text


def parse(row: str) -> dict | None:
    """One `SWOBJ tag=...` or `SWOBJ verdict ...` line as a dict of its fields ('tag' = 'verdict' for the latter)."""
    at = row.find('SWOBJ tag=')
    if at >= 0:
        return {k: _value(v) for k, v in _FIELD.findall(row[at + len('SWOBJ '):])}
    at = row.find('SWOBJ verdict ')
    if at >= 0:
        fields = {k: _value(v) for k, v in _FIELD.findall(row[at + len('SWOBJ verdict '):])}
        fields['tag'] = 'verdict'
        return fields
    return None


def this_run(rows: list[str]) -> list[str]:
    """The rows from the last `SWOBJ request queued` on (the log is appended across launches)."""
    starts = [i for i, r in enumerate(rows) if 'SWOBJ request queued' in r]
    return rows[starts[-1]:] if starts else []


def log_size(path: str) -> int:
    """The log's size now (0 when there is none): where this launch's rows will start."""
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


def rows_since(path: str, start: int) -> list[str]:
    """The log's rows from byte `start` on (from its start when it is shorter now: renamed to .log.1 past its limit)."""
    try:
        with open(path, 'rb') as f:
            if os.fstat(f.fileno()).st_size >= start:
                f.seek(start)
            data = f.read()
    except OSError:
        return []
    return data.decode('utf-8', errors='replace').splitlines()


def no_verdict_detail(result: dict, rc: int | None = None) -> str:
    """Why there is no verdict: the stop reasons, the game process's death (its CRASH line; else drive.py's exit code
    `rc` when not 0), then the raw last SWOBJ line (the stop line itself not repeated)."""
    parts = [f'stop: {s}' for s in result['stops']]
    if result.get('crash'):
        parts.append(f'the game process died mid-run: {result["crash"]}')
    elif rc not in (None, 0) and not result['stops']:
        parts.append(f'the game process ended mid-run (drive.py rc {rc})')
    last = result['last']
    if not last:
        parts.append('no SWOBJ line in the log')
    elif 'SWOBJ stop:' not in last:
        parts.append(f'last SWOBJ line: {last}')
    return '; '.join(parts)


def analyze(rows: list[str]) -> dict:
    """{'verdict': {u: value} or None, 'done', 'stops', 'last', 'costs', 'lookups', 'verify', 'released'}."""
    lines = [f for f in (parse(r) for r in rows) if f]
    verdict = next((f for f in reversed(lines) if f['tag'] == 'verdict'), None)
    stops = [r[r.find('SWOBJ stop:') + len('SWOBJ stop: '):] for r in rows if 'SWOBJ stop:' in r]
    swobj_rows = [r for r in rows if 'SWOBJ ' in r and 'SWOBJ stop:' not in r]
    crashes = [r.strip() for r in rows if r.startswith('CRASH unhandled exception')]
    costs = {'build_us_max': {}, 'place_us_max': 0.0, 'frame_ms_max': 0.0, 'ws_mb': [], 'priv_mb': []}
    lookups = {}
    skips = {}
    verify = []
    released = []
    packs = []
    cycles = []
    baseline = {}
    start = next((r for r in reversed(rows) if 'SWOBJ start:' in r), '')
    m = re.search(r'\bcycles=(\d+)', start)
    asked = int(m.group(1)) if m else 0
    for f in lines:
        tag = f['tag']
        if isinstance(f.get('frame_ms_max'), (int, float)):
            costs['frame_ms_max'] = max(costs['frame_ms_max'], float(f['frame_ms_max']))
        for key in ('ws_mb', 'priv_mb'):
            if isinstance(f.get(key), (int, float)):
                costs[key].append(float(f[key]))
        if tag == 'built' and isinstance(f.get('us_max'), (int, float)):
            where = str(f.get('thread'))
            costs['build_us_max'][where] = max(costs['build_us_max'].get(where, 0.0), float(f['us_max']))
        elif tag == 'place' and isinstance(f.get('us'), (int, float)):
            costs['place_us_max'] = max(costs['place_us_max'], float(f['us']))
        elif tag == 'lookup':
            lookups.setdefault(str(f.get('model')), []).append(f)
        elif tag == 'skip':
            skips[str(f.get('model'))] = f
        elif tag == 'verify':
            verify.append(f)
        elif tag == 'released':
            released.append(f)
        elif tag in ('pack', 'pack_close', 'pack_left') and not f.get('cycle'):
            packs.append(f)
        elif tag == 'cycle':
            cycles.append(f)
        elif tag in ('baseline_start', 'baseline_end'):
            baseline[tag] = f
    return {
        'verdict': {u: str(verdict.get(u)) for u in UNKNOWNS} if verdict else None,
        'done': any(r.rstrip().endswith('SWOBJ done') for r in rows),
        'stops': stops,
        'last': swobj_rows[-1].strip() if swobj_rows else '',
        'crash': crashes[0] if crashes else '',
        'skips': skips,
        'costs': costs,
        'lookups': lookups,
        'verify': verify,
        'released': released,
        'packs': packs,
        'cycles': cycles_verdict(asked, baseline, cycles),
    }


def _slope(xs: list[float], ys: list[float]) -> float:
    mx, my = sum(xs) / len(xs), sum(ys) / len(ys)
    den = sum((x - mx) ** 2 for x in xs)
    return sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / den if den else 0.0


def cycles_verdict(asked: int, baseline: dict, cycles: list[dict]) -> dict:
    """u6 (the module docstring): {'value', 'detail'}."""
    if not asked:
        return {'value': 'skipped', 'detail': 'no cycles asked'}
    b0, b1 = baseline.get('baseline_start'), baseline.get('baseline_end')
    if len(cycles) < asked or not b0 or not b1:
        return {'value': 'incomplete', 'detail': f'{len(cycles)} of {asked} cycles, baseline {"yes" if b0 and b1 else "no"}'}
    bad = [c.get('i') for c in cycles if c.get('closed') != 1 or c.get('dtor') != 1]
    if bad:
        return {'value': 'not_closed', 'detail': f'cycles {bad} not closed / no dtor'}
    span = float(b1['t_ms']) - float(b0['t_ms'])
    rate = {k: (float(b1[k]) - float(b0[k])) / span if span > 0 else 0.0 for k in ('priv', 'heap')}
    use = cycles[1:] if len(cycles) > 2 else cycles
    xs = [float(c['i']) for c in use]
    slopes = {}
    for k in ('priv', 'heap'):
        ys = [float(c[f'{k}_after']) - float(b0[k]) - rate[k] * float(c['t_ms']) for c in use]
        slopes[k] = _slope(xs, ys) if len(xs) > 1 else 0.0
    drain = max(float(c.get('drain_ms', 0)) for c in cycles)
    refs = sorted({c.get('archive_refs') for c in cycles}, key=str)
    detail = (f'{len(cycles)} cycles: private {slopes["priv"]:+.2f} MB/cycle, heap {slopes["heap"]:+.2f} MB/cycle after the '
              f'baseline ({rate["priv"] * 1000:+.2f} / {rate["heap"] * 1000:+.2f} MB/s); drain max {drain:.0f} ms, '
              f'archive refs at close {refs}')
    return {'value': 'no_growth' if slopes['priv'] <= LEAK_MB_PER_CYCLE else 'grows', 'detail': detail}


def _detail(u: str, result: dict) -> str:
    if u == 'u1':
        rows = [v for v in result['verify'] if v.get('model') == 'b' and v.get('round') == 0]
        parts = [f'lookup {b.get("name")} {b.get("type")} hit={b.get("hit")} {b.get("us")} us'
                 for b in result['lookups'].get('b', []) if b.get('round', 0) == 0]
        for pk in result['packs']:
            if pk['tag'] == 'pack' and pk.get('state') != 'opening':
                parts.insert(0, f'pack {pk.get("name")} {pk.get("state")} open {pk.get("open_us")} us '
                                f'warm {pk.get("warm_us")} us')
        skip = result['skips'].get('b')
        if skip:
            parts.append(f'skipped: {skip.get("reason")}')
        if rows:
            v = rows[0]
            parts.append(f'placed={v.get("placed")} ray_down={v.get("ray_down")} umbra={v.get("umbra")}')
        return '; '.join(parts)
    if u == 'u2':
        return ', '.join(f'{k} build max {v:.0f} us' for k, v in sorted(result['costs']['build_us_max'].items()))
    if u == 'u3':
        return ', '.join(f'{r.get("model")}{r.get("round")}: own {r.get("own_attached")} -> {r.get("own_left")}, '
                         f'rays {r.get("ray_down")}' for r in result['released'])
    return ''


def table(result: dict, label: str = '', rc: int | None = None) -> tuple[list[str], bool]:
    """The printed rows and whether the run passed (every unknown asked, the run done, no stop). `rc`: drive.py's exit
    code (None: not known), said when the run has no verdict."""
    lines = [f'SWOBJ {label}'.rstrip(), f'{"unknown":4} {"result":6} {"value":16} {"what":28} detail']
    verdict = result['verdict']
    ok = verdict is not None and result['done'] and not result['stops']
    for u in UNKNOWNS:
        if verdict is None:
            lines.append(f'{u:4} {"FAIL":6} {"no_verdict":16} {TITLES[u]:28} '
                         f'{no_verdict_detail(result, rc)}')
            continue
        value = verdict[u]
        state = 'SKIP' if value in SKIP_VALUES else 'PASS' if value in PASS_VALUES[u] else 'FAIL'
        ok = ok and state != 'FAIL'
        lines.append(f'{u:4} {state:6} {value:16} {TITLES[u]:28} {_detail(u, result)}')
    cy = result['cycles']
    state = 'SKIP' if cy['value'] == 'skipped' else 'PASS' if cy['value'] == 'no_growth' else 'FAIL'
    ok = ok and state != 'FAIL'
    lines.append(f'{"u6":4} {state:6} {cy["value"]:16} {TITLES["u6"]:28} {cy["detail"]}')
    c = result['costs']
    mem = ''
    if c['priv_mb']:
        mem = f', private {c["priv_mb"][0]:.0f} -> {c["priv_mb"][-1]:.0f} MB (peak {max(c["priv_mb"]):.0f})'
    lines.append(f'cost: worst frame {c["frame_ms_max"]:.2f} ms, worst place {c["place_us_max"]:.0f} us{mem}')
    for pk in result['packs']:
        if pk['tag'] == 'pack' and pk.get('state') not in ('opening', None):
            lines.append(f'pack {pk.get("name")}: {pk.get("state")}, open {pk.get("open_us")} us + warm '
                         f'{pk.get("warm_us")} us (waited {pk.get("wait_ms")} ms), private {pk.get("priv_before")} -> '
                         f'{pk.get("priv_after")} MB')
        elif pk['tag'] == 'pack_close':
            lines.append(f'pack {pk.get("name")} closed: {pk.get("close_us")} us, private {pk.get("priv_before")} -> '
                         f'{pk.get("priv_after")} MB, heap {pk.get("heap_before")} -> {pk.get("heap_after")} MB, dtor '
                         f'{pk.get("dtor")}, archive refs {pk.get("archive_refs")}, after {pk.get("drain_ms")} ms held')
        elif pk['tag'] == 'pack_left':
            lines.append(f'pack {pk.get("name")} let go when the run stopped (closed once nothing holds it)')
    if not result['done']:
        lines.append('run not done (no `SWOBJ done`)')
    if result['crash']:
        lines.append(f'game died: {result["crash"]}')
    for s in result['stops']:
        lines.append(f'stopped: {s}')
    return lines, ok


def main(argv: list[str]) -> int:
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__)
        return 0 if argv else 2
    with open(argv[0], encoding='utf-8', errors='replace') as f:
        rows = this_run(f.read().splitlines())
    if not rows:
        print('no SWOBJ run in', argv[0])
        return 2
    lines, ok = table(analyze(rows), argv[1] if len(argv) > 1 else '')
    print('\n'.join(lines))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
