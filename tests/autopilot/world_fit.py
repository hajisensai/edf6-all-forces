"""Whether the physics worlds keep what the game puts into them, from EDF6VehicleCrew.log rows (docs/bigworld-re.md §5):

  - worlds     every mission's `BIGWORLD world filter=1 events=1 modifiers=3 layers=32` (src/bigworld.cpp SayFit, its first frame):
               the group filter in both worlds with EDF.dll's own layer table, the debris event, the three contact modifiers; one
               for each streamed map loaded (`BIGWORLD standing`), and no world built again after the scene's reset;
  - sides      `SWPTEST side`: a ray of every layer at a house's walls against the layer table (src/edf41_hitlayer.h kEdf6Pairs, the
               pairs EDF.dll's 0x105510 enables; selftest compares them with the DLL). Judged here anew from `layers=`, the plugin's
               own `wrong=` as well; rows of before 2026-12-23 give no layer of what was met (the wall's is `SWPTEST body`'s then);
  - groups     `SWPTEST groups`: a body of a system group met by a ray out of its group, passed by one in it, met by one in it
               that touches on a layer that does not meet it."""
from __future__ import annotations

import functools
import os
import re

import streamworld_analyze as base

LAYERS, SAME = 32, 0.05 + 0.05   # m: at the wall, and the row's own rounding
WHOLE = {'filter': 1, 'events': 1, 'modifiers': 3, 'layers': LAYERS}
WHAT = {'filter': 'the group filter is not in both worlds (every ray and contact takes everything)', 'events': 'nobody listens for the debris impacts',
        'modifiers': 'contact modifiers are missing', 'layers': 'the layer table is not the game\'s'}


@functools.cache
def table() -> tuple[frozenset[int], ...]:
    """What each layer meets: 0 everything; 1..29 what the pairs say; 30 and 31 themselves and each other (edf41_hitlayer.h BuildTable)."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'edf41_hitlayer.h')
    with open(path, encoding='utf-8') as f:
        body = re.search(r'kEdf6Pairs\[\]\[2\]=\{(.*?)\n\};', f.read(), re.S)[1]
    pairs = [(int(a), int(b)) for a, b in re.findall(r'\{(\d+),(\d+)\}', body)]
    out = [set(range(LAYERS)) if n == 0 else {0} if n < 30 else {0, 30, 31} for n in range(LAYERS)]
    for a, b in pairs:
        out[a].add(b)
        out[b].add(a)
    return tuple(frozenset(s) for s in out)


def worlds(rows: list[str]) -> list[str]:
    """What a launch's rows show of worlds without what the game put into them."""
    out, seen, waiting = [], 0, None
    for r in rows:
        said = r.partition(' ')[2]
        if 'BIGWORLD the physics world built again' in r:
            out.append(f'the worlds were built again behind the game\'s back: {said}')
        elif 'BIGWORLD standing half=' in r:
            if waiting:
                out.append(f'a map loaded, its worlds never looked at (no BIGWORLD world): {waiting}')
            waiting = said
        elif 'BIGWORLD world filter=' in r:
            seen, waiting = seen + 1, None
            p = base.parse(r, 'BIGWORLD world')
            out += [f'{WHAT[k]}: {said}' for k, want in WHOLE.items() if p.get(k) != want]
    if waiting:
        out.append(f'a map loaded, its worlds never looked at (no BIGWORLD world): {waiting}')
    if not seen and not out:
        out.append('no mission\'s worlds were looked at (no BIGWORLD world)')
    return list(dict.fromkeys(out))


def _hits(text) -> dict[int, tuple[float, int | None]]:
    out = {}
    for part in str(text).split(',') if text not in (None, 'none') else ():
        f = part.split(':')
        out[int(f[0])] = (float(f[1]), int(f[2]) if len(f) > 2 else None)
    return out


def side_wrong(row: dict, wall: int | None) -> list[int]:
    """The layers of one `SWPTEST side` row whose ray is not as the table says; `wall`: the wall's layer when the row has none."""
    meets, at = table(), row.get('fixed', -1.0)
    wall = row.get('wall', wall)
    hits = _hits(row.get('layers'))
    out = []
    for n in range(LAYERS):
        d, layer = hits.get(n, (None, None))
        if d is not None and layer is None and wall is not None and abs(d - at) <= SAME:
            layer = wall
        bad = d is not None and layer is not None and layer not in meets[n]
        missed = wall is not None and at >= 0 and wall in meets[n] and (d is None or d > at + SAME)
        if bad or missed:
            out.append(n)
    return out


def sides(rows: list[str]) -> list[str]:
    looked = [p for p in (base.parse(r, 'SWPTEST side') for r in rows) if p]
    if not looked:
        return ['no layer\'s ray was cast at the building\'s walls (no SWPTEST side)']
    walls = {p.get('layer') for p in (base.parse(r, 'SWPTEST body') for r in rows) if p}
    wall = walls.pop() if len(walls) == 1 else None
    if not any(p.get('fixed', -1) >= 0 for p in looked):
        return ['no ray of the map\'s met any side of the building (SWPTEST side fixed=)']
    out = []
    for p in looked:
        if lack := [k for k in ('fixed', 'wall', 'wrong', 'layers') if k not in p]:
            out.append(f'building id {p.get("id")} side {p.get("side")}: no {", ".join(lack)} in its row')
        wrong = sorted({*side_wrong(p, wall), *(int(x) for x in str(p.get('wrong', 'none')).split(',') if x != 'none')})
        if wrong:
            out.append(f'building id {p.get("id")} side {p.get("side")}: the rays of layers {",".join(map(str, wrong))} are not as the game\'s layer table says')
    return out


def groups(rows: list[str]) -> list[str]:
    p = next((p for p in (base.parse(r, 'SWPTEST groups') for r in rows) if p), None)
    if not p:
        return ['no body of a collision group was looked at (no SWPTEST groups)']
    if not p.get('other'):
        return [f'no body of a collision group was met by a ray of another group ({p.get("tried")} tried)']
    return [f'body {p.get("body")} (filter {p.get("filter")}): {what}' for key, want, what in
            (('own', 0, 'met by a ray of its own group that it does not touch'),
             ('forced', 1, 'not met by a ray of its own group that it does touch')) if p.get(key) != want]
