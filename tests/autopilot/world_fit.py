"""Whether the physics worlds keep what the game puts into them, from EDF6VehicleCrew.log rows (docs/re/bigworld-re.md §5):

  - worlds     every mission's `BIGWORLD world filter=1 events=1 modifiers=3 layers=32` (src/bigworld.cpp SayFit, its first frame):
               the group filter in both worlds with EDF.dll's own layer table, the debris event, the three contact modifiers; the
               size its map wants (stock: the run's ini BigWorld); one for each mission (`BIGWORLD standing` at its map's load, `MISSION
               start`), and no world built again after the scene's reset;
  - turns      a streamed map, a stock one and a streamed one again in one launch, each with its own size;
  - outer      `SWPTEST outer`: bodies at the far corners of a streamed map's worlds met, stood on and passed as anywhere;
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

STOCK_HALF, MOST_HALF = 3000.0, 20000.0      # m: EDF.dll's own box; the most ini BigWorld takes
STREAMED = {'stream': (65636.0, 32768.0), 'place': (20580.0, 32768.0)}   # half, top: src/bigworld_logic.h
UNCHANGED = re.compile(r'BIGWORLD.*(?:the physics world stays|physics world stays|fault while changing)')
OUTER_IN, OUTER_RAY, OUTER_REST, OUTER_FELL, OUTER_LAYER = 700.0, 0.1, 0.1, 5.0, 17   # m: src/streamworld_outer_logic.h; the ground's layer
RAN = re.compile(r'STREAMWORLD live on|SWPTEST|SWRUN (?:straight )?start|SWOBJ tag=|SWSHIFT (?:start|done)|SWBATTLE|SWWIN')   # its frames ran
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


def box(kind: str, ini: float) -> tuple[float, float] | None:
    """(half, top) a map of that kind wants (src/bigworld_logic.h BoxFor), `ini`: the run's BigWorld; None: no such kind."""
    if kind in STREAMED:
        return STREAMED[kind]
    h = max(STOCK_HALF, big_world(ini))
    return (h, h) if kind == 'stock' else None


def big_world(ini: float | str | bytes) -> float:
    """What the plugin takes of a BigWorld number, or of an EDF6VehicleCrew.ini's text (src/config.inc: 0 or 3000..20000)."""
    if isinstance(ini, bytes):
        ini = ini.decode('utf-8-sig', 'replace')
    if isinstance(ini, str):
        m = re.search(r'(?mi)^[ \t]*BigWorld[ \t]*=[ \t]*([-+.\d]+)', ini)
        ini = float(m[1]) if m else 0.0
    return min(max(ini, STOCK_HALF), MOST_HALF) if ini else 0.0


def _size(said: str, p: dict, named: str | None, ini: float | None) -> list[str]:
    """What is wrong with the size one row says, by the kind of its map and the run's own ini."""
    lack = [k for k in ('half', 'top', 'kind', 'want', 'want_top', 'ini') if k not in p]
    if lack:
        return [f'no {", ".join(lack)} in its row: {said}']
    want = box(p['kind'], p['ini'] if ini is None else ini)
    if want is None:
        return [f'worlds of no known kind of map: {said}']
    out = []
    if named and p['kind'] != named:
        out.append(f'the map is a {named} one, its worlds a {p["kind"]} one\'s: {said}')
    if ini is not None and big_world(p['ini']) != big_world(ini):
        out.append(f'the plugin read BigWorld={p["ini"]}, the run\'s ini has {ini:.0f}: {said}')
    if (p['half'], p['top']) != want or (p['want'], p['want_top']) != want:
        out.append(f'the physics worlds are not +-{want[0]:.0f} m, up to {want[1]:.0f}: {said}')
    return out


def _named(said: str) -> str | None:
    """The kind of map a `STREAMWORLD map NAME: ..` row tells of."""
    if not (m := re.match(r'STREAMWORLD map (\w+): ', said)):
        return None
    return 'stock' if 'not streamed' in said else 'place' if m[1].startswith('AF_PLACE_') else 'stream'


def worlds(rows: list[str], ini: float | None = None) -> list[str]:
    """What a launch's rows show of worlds without what the game put into them, or of another size than their map's; `ini`: the BigWorld
    the run had (None: as the rows say). Every mission has its own row, at its first frame: the last one asked for only if it ran."""
    out, seen, named = [], 0, None
    waiting, begun, ran = None, False, False      # the load or start with no `BIGWORLD world` since; its MISSION start came; a frame did

    def missed() -> str:
        return f'a mission whose worlds were never looked at (no BIGWORLD world of its own): {waiting}'
    for r in rows:
        said = r.partition(' ')[2]
        named = _named(said) or named
        if 'BIGWORLD the physics world built again' in r:
            out.append(f'the worlds were built again behind the game\'s back: {said}')
        elif UNCHANGED.search(r):
            out.append(f'the worlds did not get their map\'s size: {said}')
        elif 'BIGWORLD standing half=' in r:
            if waiting:
                out.append(missed())
            waiting, begun, ran = said, False, False
            p = base.parse(r, 'BIGWORLD standing')
            out += _size(said, p, named, ini)
            if p.get('why') != 'none':
                out.append(f'the worlds did not get their map\'s size (why={p.get("why")}): {said}')
        elif 'MISSION start:' in r:
            if waiting and begun:
                out.append(missed())
            if not waiting or begun:
                waiting, ran = said, False
            begun = True
        elif 'BIGWORLD world filter=' in r:
            seen, waiting, begun, ran = seen + 1, None, False, False
            p = base.parse(r, 'BIGWORLD world')
            out += [f'{WHAT[k]}: {said}' for k, want in WHOLE.items() if p.get(k) != want]
            out += _size(said, p, named, ini)
        elif waiting and RAN.search(r):
            ran = True
    if waiting and ran:
        out.append(missed())
    if not seen and not out:
        out.append('no mission\'s worlds were looked at (no BIGWORLD world)')
    return list(dict.fromkeys(out))


def parse_world(rows: list[str]) -> list[dict]:
    """The `BIGWORLD world` rows' fields."""
    return [base.parse(r, 'BIGWORLD world') for r in rows if 'BIGWORLD world filter=' in r]


def turns(rows: list[str]) -> list[str]:
    """What is wrong with the way from a streamed map to a stock one and back: one of each, in that order, were looked at."""
    kinds = [p.get('kind') for p in parse_world(rows)]
    at = next((i for i, k in enumerate(kinds) if k == 'stock' and any(x in STREAMED for x in kinds[:i])), None)
    if at is None or not any(k in STREAMED for k in kinds[at:]):
        return [f'no streamed map, then a stock one, then a streamed one again: {" ".join(map(str, kinds)) or "none"}']
    return []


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
    """Every side of every building looked at has a wall the map's ray meets: none may be without. The ray goes 3 m from
    outside a side of its outline to the other side of the building, a metre over its foot, so an open door or a notch still ends at a wall."""
    looked = [p for p in (base.parse(r, 'SWPTEST side') for r in rows) if p]
    if not looked:
        return ['no layer\'s ray was cast at the building\'s walls (no SWPTEST side)']
    walls = {p.get('layer') for p in (base.parse(r, 'SWPTEST body') for r in rows) if p}
    wall = walls.pop() if len(walls) == 1 else None
    out = []
    for p in looked:
        name = f'building id {p.get("id")} side {p.get("side")}'
        if lack := [k for k in ('sides', 'fixed', 'wall', 'wrong', 'layers') if k not in p]:
            out.append(f'{name}: no {", ".join(lack)} in its row')
        if 'fixed' not in p:
            continue
        if not p['fixed'] >= 0:
            out.append(f'{name}: no ray of the map\'s met it')
            continue
        wrong = sorted({*side_wrong(p, wall), *(int(x) for x in str(p.get('wrong', 'none')).split(',') if x != 'none')})
        if wrong:
            out.append(f'{name}: the rays of layers {",".join(map(str, wrong))} are not as the game\'s layer table says')
    for who in dict.fromkeys(p.get('id') for p in looked):
        mine = [p for p in looked if p.get('id') == who]
        missing = set(range(int(mine[0].get('sides', 0)))) - {p.get('side') for p in mine}
        if missing:
            out.append(f'building id {who}: sides {",".join(map(str, sorted(missing)))} were not looked at')
    return out


def outer(rows: list[str], kind: str) -> list[str]:
    """`SWPTEST outer` (src/streamworld_outer.cpp): at two opposite corners of the map's own worlds a fixed slab, a box that has to land on
    it, one of a layer that passes it, and the group's rays at the landed one."""
    looked = [p for p in (base.parse(r, 'SWPTEST outer') for r in rows if 'SWPTEST outer spot=' in r) if p]
    if not looked:
        said = next((r.partition(' ')[2] for r in rows if 'SWPTEST outer' in r), 'no SWPTEST outer')
        return [f'nothing was put at the far corners: {said}']
    away = STREAMED[kind][0] - OUTER_IN
    out, corners = [], set()
    for p in looked:
        name = f'far corner ({p.get("x")}, {p.get("z")})'
        lack = [k for k in ('x', 'z', 'made', 'ray', 'want_ray', 'rest', 'want_rest', 'passed', 'other', 'own', 'forced', 'fixed', 'wall', 'wrong', 'layers') if k not in p]
        if lack:
            out.append(f'{name}: no {", ".join(lack)} in its row')
            continue
        if not min(abs(p['x']), abs(p['z'])) >= away:
            out.append(f'{name}: not {away:.0f} m out')
        else:
            corners.add((p['x'] > 0, p['z'] > 0))
        if p['made'] != 3:
            out.append(f'{name}: {p["made"]} of 3 bodies made')
            continue
        if not (p['ray'] >= 0 and abs(p['ray'] - p['want_ray']) <= OUTER_RAY):
            out.append(f'{name}: the map\'s ray met the slab at {p["ray"]} m, not {p["want_ray"]}')
        if not abs(p['rest'] - p['want_rest']) <= OUTER_REST:
            out.append(f'{name}: the box stands {p["rest"]} m over the slab, not {p["want_rest"]}: it did not land on it')
        if not p['passed'] >= OUTER_FELL:
            out.append(f'{name}: the box of a layer that passes the slab is {p["passed"]} m under it: the contacts do not ask the layers')
        wrong = sorted({*side_wrong(p, None), *(int(x) for x in str(p['wrong']).split(',') if x != 'none')})
        if p['wall'] != OUTER_LAYER or wrong:
            out.append(f'{name}: slab on layer {p["wall"]}, the rays of layers {",".join(map(str, wrong)) or "none"} are not as the layer table says')
        for key, want, what in (('other', 1, 'not met by a ray of another group'), ('own', 0, 'met by a ray of its own group that it does not touch'),
                                ('forced', 1, 'not met by a ray of its own group that it does touch')):
            if p[key] != want:
                out.append(f'{name}: the landed box {what}')
    if not any((not a, not b) in corners for a, b in corners) and not out:
        out.append('only one of the two far corners was looked at')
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
