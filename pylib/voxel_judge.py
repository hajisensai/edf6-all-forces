"""What the voxel buildings' probe and acceptance rows say (docs/plan-2026-12-22-voxel-buildings.md §10, §11, §13).

The rows are tests/autopilot/voxel_probe.cpp's (`VXPROBE ...`, `VXACC ...`) and the plugin's own ledger (`VOXEL ledger ...`);
the photos are the driver's (tests/autopilot/voxel_probe_run.py), as RGB arrays. Nothing here opens the game or a file.

Three answers: YES, NO (measured and it is not so: `why` says what to do instead), NODATA (not measured: the item faulted, was cut
short, what it needed was not there, or what happened did not put the question: nobody touched the wall, the building in front
hides nothing). NODATA is never taken for either of the others.
"""
from __future__ import annotations

import itertools
import math
import re
import statistics
from dataclasses import dataclass, field, replace

import numpy as np

YES, NO, NODATA = 'YES', 'NO', 'NODATA'
GATES = ('P1', 'P2')
ITEMS = ('P2', 'P1', 'P3', 'P2B', 'P6', 'A1', 'P4', 'A2', 'P7', 'P8', 'P5')
RUNS = {'P1': ('P1', 'P1V', 'P1B'), 'P3': ('P3', 'P3C'), 'A2': ('A2', 'A2M')}                      # an item measured in parts that run at the same time
NEEDS = {'P2B': ('P3',), 'A1': ('P3',)}                                      # an item asked for alone brings these
ASKS = {
    'P1': 'a compound changed in place answers rays, people, vehicles and rounds by its new shape',
    'P2': 'a draw unit of our own is drawn, in the building\'s colours',
    'P3': 'the vertices can be read back without a stall and are the model file\'s; compute runs',
    'P2B': 'the unit is drawn from a vertex buffer of our own',
    'A1': 'fallback 1, its first half: geometry exchanged in a model\'s own records is drawn',
    'P4': 'large dynamic compounds fall and come to rest without being thrown',
    'A2': 'fallback 2: a body we move ourselves lands and is hit where it lies',
    'P5': 'a hit on a body of ours reaches the building it belongs to',
    'P6': 'what stands behind a taken-over building is still drawn',
    'P7': 'the world holds 2000 more static bodies',
    'P8': 'soldiers walk through a hole in their way',
}


@dataclass
class Verdict:
    item: str
    answer: str
    why: str
    facts: list[str] = field(default_factory=list)
    parts: list[tuple[str, str, str]] = field(default_factory=list)      # (part, its answer, what was seen)

    def line(self) -> str:
        return f'{self.item:<8} {self.answer:<6} {self.why}'


@dataclass
class Row:
    words: list[str]
    kv: dict[str, str]
    text: str

    def num(self, key: str) -> float:
        """A number, NaN when it is missing or none (every comparison with it is then false)."""
        try:
            return float(self.kv[key])
        except (KeyError, ValueError):
            return float('nan')

    def has(self, *words: str, **kv: str) -> bool:
        return all(w in self.words for w in words) and all(self.kv.get(k) == v for k, v in kv.items())


class Rows:
    def __init__(self, lines: list[str], mark: str) -> None:
        self.all: list[Row] = []
        for line in lines:
            m = re.search(rf'\b{mark} (.*)$', line)
            if m:
                parts = m[1].split()
                self.all.append(Row([p for p in parts if '=' not in p], dict(p.split('=', 1) for p in parts if '=' in p), m[1]))

    def of(self, item: str) -> list[Row]:
        return [r for r in self.all if r.words[:1] == [item]]

    def one(self, item: str, *words: str, **kv: str) -> Row | None:
        """The last such row."""
        return next((r for r in reversed(self.of(item)) if r.has(*words, **kv)), None)

    def fate(self, item: str) -> str | None:
        """How the item ended: None when all its parts were over by themselves, else why not."""
        why = {run: self._fate(run) for run in RUNS.get(item, (item,))}
        return '; '.join(w if run == item else f'{run}: {w}' for run, w in why.items() if w) or None

    def _fate(self, item: str) -> str | None:
        begun = any(r.has('begin', item) for r in self.all)
        end = next((r for r in reversed(self.all) if r.has('end', item)), None)
        if end is None:
            return 'it was begun and the launch ended in it' if begun else 'it was never begun'
        if end.kv.get('why') == 'done':
            return None
        faults = [r.text for r in self.all if r.words[:1] == ['fault'] and r.kv.get('in') == item]
        return f'why={end.kv.get("why")} phase={end.kv.get("phase")}' + (f' ({faults[-1]})' if faults else '')


# ---- photos: (h, w, 3) uint8, a box as fractions of the picture, 0..1 from the top left ----
def _cut(img: np.ndarray, box: tuple[float, float, float, float], grow: float = 0) -> tuple[slice, slice]:
    h, w = img.shape[:2]
    x0, y0, x1, y1 = box
    dx, dy = (x1 - x0) * grow, (y1 - y0) * grow
    def at(v: float, n: int) -> int:
        return int(round(min(max(v, 0.0), 1.0) * n))
    return slice(at(y0 - dy, h), at(y1 + dy, h)), slice(at(x0 - dx, w), at(x1 + dx, w))


def _difference(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    return np.abs(a.astype(np.int32) - b.astype(np.int32)).max(axis=2)


def changed(off: np.ndarray, on: np.ndarray, box: tuple[float, float, float, float], least: int = 18) -> float:
    """The share of the box's pixels that differ between two photos of one view; NaN with no box on the picture."""
    if off.shape != on.shape:
        return float('nan')
    d = _difference(off, on)[_cut(off, box)]
    return float((d > least).mean()) if d.size else float('nan')


def relit(img: np.ndarray, to: np.ndarray, box: tuple[float, float, float, float]) -> np.ndarray:
    """`img` under the light of `to`: each channel scaled by the middle ratio of the two over the box. Exposure and sky go on between two
    photos, and move everything the sun is on by one factor; what is missing from one of them is not made up for by any."""
    if img.shape != to.shape:
        return img
    a, b = (x[_cut(x, box)].reshape(-1, x.shape[2]).astype(np.float64) for x in (img, to))
    lit = (np.minimum(a, b) >= 16) & (np.maximum(a, b) <= 250)          # neither black, where a ratio says nothing, nor burnt out
    gain = [float(np.median(b[lit[:, c], c] / a[lit[:, c], c])) if lit[:, c].sum() >= 100 else 1.0 for c in range(a.shape[1])]
    return np.clip(np.rint(img * np.array(gain)), 0, 255).astype(img.dtype)


def colour_apart(a: np.ndarray, box_a: tuple, b: np.ndarray, box_b: tuple) -> float:
    """How far the mean colours of two boxes are, 0..255 a channel (the middle halves: less of what is behind an edge)."""
    pa, pb = a[_cut(a, box_a, -0.25)], b[_cut(b, box_b, -0.25)]
    if not pa.size or not pb.size:
        return float('nan')
    return float(np.abs(pa.reshape(-1, 3).mean(axis=0) - pb.reshape(-1, 3).mean(axis=0)).max())


def shadowed(off: np.ndarray, on: np.ndarray, box: tuple[float, float, float, float]) -> float:
    """Pixels round the box (not in it) that got at least 12% darker, as a share of the box's own."""
    if off.shape != on.shape:
        return float('nan')
    big, small = _cut(off, box, 1.0), _cut(off, box, 0.06)
    dark = (on.astype(np.float32).sum(axis=2) < off.astype(np.float32).sum(axis=2) * 0.88)
    dark[small] = False
    inside = off[_cut(off, box)][:, :, 0].size
    return float(dark[big].sum() / inside) if inside else float('nan')


def right_angles(off: np.ndarray, on: np.ndarray, box: tuple[float, float, float, float]) -> float:
    """Of the edges the damage made (strong in `on`, where the photos differ), the share within 4 degrees of upright or level: a
    staircase of cells is near 1, a break of its own is not. NaN with no such edge."""
    if off.shape != on.shape:
        return float('nan')
    cut = _cut(on, box)
    grey = on[cut].astype(np.float32).mean(axis=2)
    if min(grey.shape) < 5:
        return float('nan')
    smooth = grey.copy()
    smooth[1:-1, 1:-1] = sum(grey[1 + i:grey.shape[0] - 1 + i, 1 + j:grey.shape[1] - 1 + j] for i in (-1, 0, 1) for j in (-1, 0, 1)) / 9
    gy, gx = np.gradient(smooth)
    size = np.hypot(gx, gy)
    mine = (size > 10) & (_difference(off, on)[cut] > 18)
    if mine.sum() < 50:
        return float('nan')
    angle = np.degrees(np.arctan2(np.abs(gy[mine]), np.abs(gx[mine])))
    return float(((angle < 4) | (angle > 86)).mean())


def _box(rows: Rows, item: str, name: str) -> tuple | None:
    """The named box; None when it was not found or less than half of it is on the picture."""
    r = rows.one(item, 'box', name)
    if r is None or 'x0' not in r.kv:
        return None
    x0, y0, x1, y1 = box = tuple(r.num(k) for k in ('x0', 'y0', 'x1', 'y1'))
    seen = max(min(x1, 1.) - max(x0, 0.), 0.) * max(min(y1, 1.) - max(y0, 0.), 0.)
    return box if seen >= 0.5 * (x1 - x0) * (y1 - y0) > 0 else None


# ---- the items: each a list of (part, YES / NO / NODATA, what was seen) ----
Part = tuple[str, str, str]


def _sum(item: str, parts: list[Part], instead: str = '') -> Verdict:
    """NO when any part is, else NODATA when any part is, else YES."""
    facts = [f'{n}: {a} {s}' for n, a, s in parts]
    for answer in (NO, NODATA):
        bad = [f'{name}: {seen}' for name, a, seen in parts if a == answer]
        if bad:
            return Verdict(item, answer, '; '.join(bad) + (f' -> {instead}' if answer == NO and instead else ''), facts, parts)
    return Verdict(item, YES if parts else NODATA, '; '.join(f'{n} {s}' for n, _, s in parts) or 'no rows', facts, parts)


def _says(ok: bool) -> str:
    return YES if ok else NO


# Somebody at a wall is judged by the furthest point of what of them collides, never by where their object says it is.
EDGE_SHARE = 0.05                                # of the rays, within 2 cm of an outline: twice what the probe's mix gives (tests/voxel_probe_logic_test.cpp)
INTO_M, TOUCH_M = 0.1, 0.3                       # further in than the first: through it; further off than the second: never at it


FOOT_M = {'person': 1.5, 'vehicle': 3.0}           # their own place is at their feet, a vehicle's up to so much over them


def _astray(r: Row) -> str | None:
    """Why a walk says nothing of the wall, whatever the edges say: not on its ground, past its end, or not begun before it."""
    off = r.num('off')
    if not off <= FOOT_M[r.words[1]]:
        return f'{off:+.1f} m off the foot of the wall: it was not on the wall\'s ground'
    if not r.num('aside') <= r.num('half'):
        return f'it went round the wall ({r.kv.get("aside")} m from its middle, half of it is {r.kv.get("half")} m)'
    if 'face' in r.kv and not r.num('from') < r.num('face'):
        return f'it did not start before the wall (from {r.kv.get("from")}, the face {r.kv["face"]})'
    return None


def _pressed(name: str, r: Row | None, into: float, astray=None) -> Part:  # noqa: ANN001
    if r is None or not r.num('parts') > 0 or into != into:
        return name, NODATA, f'no part of it that meets a wall ({r.text})' if r else 'none'
    lost = astray(r) if astray else None
    if lost:
        return name, NODATA, lost
    if into > INTO_M:
        return name, NO, f'{into:+.2f} m from its face'
    return (name, YES, f'{into:+.2f} m from its face') if into >= -TOUCH_M else (name, NODATA, f'never touched it ({into:+.2f} m)')


def _through(name: str, r: Row | None, touched: bool, astray=None) -> Part:  # noqa: ANN001
    if r is None:
        return name, NODATA, 'none'
    lost = astray(r) if astray else None
    if lost:
        return name, NODATA, lost
    if r.kv.get('passed') == '1':
        return name, YES, 'passed'
    return (name, NO, f'stopped ({r.text})') if touched else (name, NODATA, 'it never got to the whole wall either')


def _rays(rows: Rows, holed: str, name: str) -> Part:
    r = rows.one('P1', 'rays', holed=holed)
    if r is None:
        return name, NODATA, 'none'
    counted = r.num('same') + r.num('wrong')
    seen = f'{r.kv["wrong"]} wrong of {counted:.0f}, worst {r.kv["worst"]} m, {r.num("edge") / max(r.num("all"), 1):.1%} at an edge, {r.kv["other"]} at something else'
    if r.num('wrong') > 0:
        return name, NO, seen
    if not counted >= 1000 or not r.num('edge') <= EDGE_SHARE * r.num('all') or not r.num('other') <= 0.15 * r.num('all'):
        return name, NODATA, 'too few that count: ' + seen
    if holed == '1' and not r.num('open') >= 1000:
        return name, NODATA, f'only {r.kv["open"]} through the hole'
    return name, YES, seen


def _p1_parts(rows: Rows) -> list[Part]:
    out = [_rays(rows, '0', 'rays at the whole wall'), _rays(rows, '1', 'rays at the holed wall')]
    swaps = next((r for r in rows.of('P1') if 'swaps' in r.kv), None)
    out.append(('200 changes', YES if swaps is not None and swaps.num('swaps') >= 200 else NODATA, f'{swaps.kv["swaps"]}, worst {swaps.kv["worst"]} ms' if swaps else 'none'))
    r = rows.one('P1', 'person', wall='whole')
    at = _pressed('person at the wall', r, r.num('edge') - r.num('face') if r else float('nan'), _astray)
    out.append(at)
    free = rows.one('P1', 'person', after='200')
    name = 'person after 200 changes'
    holed = rows.one('P1', 'person', wall='holed')           # the same walk: where it was says where he was in that second
    lost = _astray(holed) if holed else 'no row says where he was'
    out.append((name, NODATA, 'none') if free is None else (name, NODATA, lost) if lost else (name, YES, f'{free.kv["moved"]} m in a second') if free.num('moved') > 0.3 else
               (name, NO if at[1] != NODATA else NODATA, f'{free.kv["moved"]} m in a second'))
    out.append(_through('person through the hole', holed, at[1] != NODATA, _astray))
    r = rows.one('P1V', 'vehicle', wall='whole')
    at = _pressed('vehicle at the wall', r, r.num('edge') - r.num('face') if r else float('nan'), _astray)
    out += [at, _through('vehicle through the hole', rows.one('P1V', 'vehicle', wall='holed'), at[1] != NODATA, _astray)]
    out += [_bullets(rows.one('P1B', 'bullets', wall=w), where, 'on_wall', w == 'whole')
            for w, where in (('whole', 'rounds at the wall'), ('holed', 'rounds at the hole'))]
    return out


def _bullets(r: Row | None, name: str, on: str, stop: bool) -> Part:
    """One round on the wrong side is a NO; rounds lost (seen on neither side), or somebody in their line, are no answer."""
    if r is None or not r.num('fired') >= 50:
        return name, NODATA, r.text if r else 'none'
    fired, wall, behind = r.num('fired'), r.num(on), r.num('behind')
    seen = f'{fired:.0f} fired, {wall:.0f} on it, {behind:.0f} behind it'
    if r.num('inline') != 0:
        return name, NODATA, f'{seen}, {r.kv.get("inline")} in their line'
    if r.kv.get('fallen', '0') != '0':           # it has the building's owner too: a round it stops is not the wall's
        return name, NODATA, f'{seen}, a fallen block before it for {r.kv["fallen"]} ticks'
    right, wrong = (wall, behind) if stop else (behind, wall)
    return name, NO if wrong > 0 else YES if right >= 0.95 * fired else NODATA, seen


def p1(rows: Rows, photos: dict, more: dict) -> Verdict:
    v = _sum('P1', _p1_parts(rows), 'exchange the body: make the new one ready, add it and remove the old one in the same tick (plan §10 P1)')
    v.facts += [r.text for r in rows.of('P1') if 'blocked' in r.words]
    made = {r.kv.get('thread'): r for r in rows.of('P1') if 'shapes' in r.words}
    for t, r in made.items():
        v.facts.append(f'shapes made on {t}: {r.text}')
    worker = made.get('worker')
    if worker is not None and v.answer == YES:
        ok = worker.kv.get('router') == '1' and worker.kv.get('refused') == '0' and worker.num('made') > 0
        v.why += '; a worker makes the shapes' if ok else '; NOT on a worker: make the shapes on the game thread'
    return v


def p2(rows: Rows, photos: dict, more: dict) -> Verdict:
    instead = 'give each damaged building a model object of its own with its geometry exchanged (plan §13 1; item A1)'
    r = next((x for x in rows.of('P2') if x.kv.get('pass') == '1'), None)
    if r is None or not r.num('small') > 0:
        return Verdict('P2', NODATA, 'the building was never seen in the main pass: ' + (r.text if r else 'no draws'))
    c = next((x for x in rows.of('P2') if 'copies' in x.kv), None)
    if c is None:
        return Verdict('P2', NODATA, 'no copy was tried')
    there = _drawn(photos, 'p2-off', 'p2-copy', _box(rows, 'P2', 'copy'))
    parts = [('pass 1 has colour targets', YES if r.num('coloured') > 0 else NODATA, r.kv.get('coloured', '?')), *_tried(c), *there]
    copy, real = _box(rows, 'P2', 'copy'), _box(rows, 'P2', 'real')
    off, on = photos.get('p2-off'), photos.get('p2-copy')
    apart = colour_apart(on, copy, on, real) if on is not None and copy and real else float('nan')
    if there[0][1] == YES:                       # else there is nothing to have a colour
        parts.append(('its colours', NODATA, 'not on the picture side by side') if apart != apart else
                     ('its colours', _says(apart <= 40), f'{apart:.0f} of 255 from the building\'s'))
    v = _sum('P2', parts, instead)
    if on is not None and off is not None and copy:
        dark = shadowed(off, on, copy)
        v.facts.append(f'shadow {dark:.3f} of its picture, {c.kv.get("p3")} draws in the shadow pass')
        if v.answer == YES:
            v.why += '; ' + ('casts a shadow' if dark > 0.02 and c.num('p3') > 0 else 'NO shadow seen')
    return v


def _tried(c: Row) -> list[Part]:
    """A copy's own row: that it was drawn at all in the main pass, without a fault."""
    return [('faults', _says(c.num('faults') == 0), c.kv['faults']), ('drawn in pass 1', YES if c.num('p1') > 0 else NODATA, c.kv.get('p1', '?'))]


def _drawn(photos: dict, off: str, on: str, box: tuple | None) -> list[Part]:
    a, b = photos.get(off), photos.get(on)
    if a is None or b is None or box is None:
        return [('photo', NODATA, 'missing' if box else 'its place is not on the picture')]
    share = changed(a, b, box)
    if share != share:
        return [('photo', NODATA, 'its place is not on the picture')]
    ground = changed(a, b, (0.0, 0.0, 1.0, 1.0))
    if share < 0.6 and ground > 0.5 * share and ground > 0.1:
        return [('photo', NODATA, f'the whole view changed ({ground:.2f} of it)')]
    return [('there on the photo', _says(share >= 0.3), f'{share:.2f} of its place changed')]


def p3(rows: Rows, photos: dict, more: dict) -> Verdict:
    back = rows.one('P3', 'readback')
    read = [r for r in rows.of('P3') if 'read' in r.words]
    parts: list[Part] = []
    if back is None or not read:
        parts.append(('read back', NODATA, 'none'))
    else:
        bad = [r for r in read if not r.num('used') > 0]             # `bytes` is known before a byte is read
        parts.append(('read back', _says(not bad), f'{back.kv.get("geometries")} buffers after {back.kv.get("frames")} frames' + (f', empty: {len(bad)}' if bad else '')))
    same = more.get('vertices')                  # {geometry: the mesh it equals, or None}
    parts.append(('the model file\'s bytes', NODATA, 'not compared') if not same else
                 ('the model file\'s bytes', _says(all(same.values())), f'{sum(1 for v in same.values() if v)} of {len(same)} equal a mesh of the pack'))
    runs = [r for r in rows.of('P3') if 'compute' in r.words and r.num('runs') > 0]
    refused = any(r.has('compute', 'refused') for r in rows.of('P3'))
    parts.append(('compute', NO if refused else YES if len(runs) == 3 else NODATA,
                  'refused' if refused else ', '.join(f'{r.kv["chunks"]} chunks {r.kv["p95"]} ms' for r in runs) or 'none'))
    v = _sum('P3', parts, 'only take over buildings whose vertex layout is known; copy the vertices from the model file instead')
    v.facts += [r.text for r in rows.of('P3') if 'layout' in r.kv]
    return v


def p2b(rows: Rows, photos: dict, more: dict) -> Verdict:
    c = next((x for x in rows.of('P2B') if 'copies' in x.kv), None)
    if c is None:
        return Verdict('P2B', NODATA, 'no copy was tried')
    made = next((x for x in rows.of('P2B') if 'meshes' in x.kv), None)
    whole = made is not None and made.num('meshes') > 0 and made.num('without') == 0
    tried, ours = _tried(c), c.num('replaced') > 0
    parts: list[Part] = [('buffers of our own', YES if whole else NODATA, made.text if made else 'none'), *tried,
                         ('replaced by them in pass 1', YES if ours else NODATA, c.kv.get('replaced', '?'))]
    if whole and ours and tried[1][1] == YES:                        # else the photos show something, but not this
        parts += _drawn(photos, 'p2b-off', 'p2b-own', _box(rows, 'P2B', 'top'))
    return _sum('P2B', parts, 'as P2: a private model object with its geometry exchanged (item A1)')


def a1(rows: Rows, photos: dict, more: dict) -> Verdict:
    r = next((x for x in rows.of('A1') if 'swapped' in x.kv), None)
    if r is None or not r.num('swapped') > 0:
        return Verdict('A1', NODATA, r.text if r else 'nothing was exchanged')
    drawn = _drawn(photos, 'a1-off', 'a1-on', _box(rows, 'A1', 'above'))
    if r.num('without') != 0 and drawn[0][1] == NO:
        drawn = [(drawn[0][0], NODATA, f'{drawn[0][2]}, but {r.kv.get("without")} meshes had no geometry of ours')]
    v = _sum('A1', drawn, 'neither way of drawing works: the shards go, the stock collapse stays (plan §13, §14)')
    if v.answer == YES:
        v.why += '; exchanged in the model\'s own records, so every building of that model changed: a private model object is not yet shown'
    return v


# What a block that has settled is to be (plan §7): it says nothing of whether Havok can move what falls.
SETTLED = {'same': 'two of one building, both moving, meet as any two do', 'frozen': 'onto a settled one, its layer kept',
           'frozen0F': 'onto a settled one, in the walls\' layer'}


def p4(rows: Rows, photos: dict, more: dict) -> Verdict:
    def find(key: str, value: str) -> Row | None:
        return next((x for x in rows.of('P4') if x.kv.get(key) == value and 'rise' in x.kv), None)

    def fell(r: Row) -> bool:
        return (r.num('rise') <= 0.05 and r.num('lost') == 0 and r.num('nan') == 0 and r.num('rest') == r.num('bodies') and
                r.num('energy_most') <= r.num('energy_first') * 1.02 + 0.5 and r.kv.get('through', '0') == '0')
    parts: list[Part] = []
    m = next((x for x in rows.of('P4') if 'mass' in x.kv), None)
    parts.append(('mass', NODATA, 'none') if m is None else
                 ('mass', _says(m.num('mass') > 0 and all(float(v) > 0 for v in m.kv['inertia'].split(','))), f'{m.kv["mass"]} kg, inertia {m.kv["inertia"]}'))
    e = rows.one('P4', 'extents')                 # the shape's own vertices, the way the acceptance reads a body, against the boxes it was made of
    parts.append(('the way heights are read', YES if e is not None and e.num('apart') <= 0.02 else NODATA, f'{e.kv.get("apart")} m apart' if e else 'none'))
    for n in ('8', '16', '24'):
        r = next((x for x in rows.of('P4') if x.kv.get('bodies') == n and 'step_p95' in x.kv), None)
        parts.append((f'{n} bodies', NODATA, 'none') if r is None else
                     (f'{n} bodies', _says(fell(r)), f'rise {r.kv["rise"]} m, {r.kv["rest"]} at rest, {r.kv["lost"]} lost, step p95 {r.kv["step_p95"]} ms'))
    for pile, name in (('wreck', 'onto a standing wreck'), ('pair', 'one block onto another, both moving')):
        r = find('pile', pile)
        if r is None:
            parts.append((name, NODATA, 'none'))
            continue
        seen = f'rise {r.kv["rise"]} m, {r.kv["rest"]} of {r.kv["bodies"]} at rest, energy {r.kv["energy_first"]} -> {r.kv["energy_most"]} at most'
        parts.append((name, NO, seen + (', it went through' if r.kv.get('through') == '1' else '')) if not fell(r) else
                     (name, NODATA, f'it slid off or missed: {seen}') if r.kv.get('on_top') != '1' else
                     (name, NODATA, f'they never met while both moved: {seen}') if pile == 'pair' and not r.num('met') > 1 else (name, YES, seen))
    core = parts[:]
    for pile, name in SETTLED.items():
        r = find('pile', pile)
        if r is None:
            parts.append((name, NODATA, 'none'))
            continue
        on, through = r.kv.get('on_top') == '1', r.kv.get('through') == '1'
        seen = f'on top {on:d}, through {through:d}, rise {r.kv["rise"]} m'
        parts.append((name, NODATA, f'they never came to the same place: {seen}') if on == through else (name, _says(on), seen))
    v = _sum('P4', parts, 'bodies we move ourselves, keyframed, landed by rays (plan §13 2; item A2)' if any(a == NO for _, a, _ in core) else
             'the layers a block takes have to be others; Havok moves what falls all the same')
    v.facts += [r.text for r in rows.of('P4') if 'settled' in r.words]
    return v


def _matrix(rows: Rows) -> list[str]:
    """A2M: which layers' rays meet a body of each layer, as measured, and where the layer table says otherwise."""
    def names(bits: int) -> str:
        return ','.join(f'{i:x}' for i in range(32) if bits >> i & 1) or 'none'
    by: dict[str, dict[tuple[int, int, int], list[str]]] = {}
    for r in rows.of('A2M'):
        if {'layer', 'asked', 'hit', 'table'} <= r.kv.keys():
            asked, hit, table = (int(r.kv[k], 16) for k in ('asked', 'hit', 'table'))
            by.setdefault(r.kv['layer'], {}).setdefault((asked, hit, table), []).append(('static', 'keyframed', 'dynamic')[int(r.kv['motion'])])
    return [f'a body on layer {layer} ({"/".join(motions)}): met by rays on {names(hit)}' + (f'; NOT as the table has it: {names(table & asked)}' if hit != table & asked else '; as the table has it')
            for layer, seen in by.items() for (asked, hit, table), motions in seen.items()]


def a2(rows: Rows, photos: dict, more: dict) -> Verdict:
    if any('never' in r.words for r in rows.of('A2')):
        return Verdict('A2', NO, 'it never landed')
    r = next((x for x in rows.of('A2') if 'landed' in x.kv), None)
    if r is None:
        return Verdict('A2', NODATA, 'no body')
    ours = r.kv.get('side_ours') == '1'
    hit = (NODATA, 'no layer of the rays asked meets the fallen ones\', by the table and in the world') if not ours and r.kv.get('ray_meets') != '1' else \
        (_says(ours and abs(r.num('side') - 3) <= 0.05), f'at {r.kv["side"]} m of 3')
    v = _sum('A2', [('on the ground', _says(abs(r.num('gap')) <= 0.05), f'{r.kv["gap"]} m over it'),
                    ('follows', _says(r.num('follows') <= 0.02), f'{r.kv["follows"]} m behind'), ('hit where it lies', *hit)])
    v.facts += _matrix(rows)
    return v


def p5(rows: Rows, photos: dict, more: dict) -> Verdict:
    got = {(r.kv['body'], r.kv['by']): r for r in rows.of('P5') if {'body', 'by', 'damage'} <= r.kv.keys()}
    parts: list[Part] = []
    for by in ('bullet', 'rocket'):
        stock, ours = got.get(('stock', by)), got.get(('ours', by))
        if stock is None or ours is None:
            parts.append((by, NODATA, 'none'))
        elif not stock.num('message') + stock.num('damage') + stock.num('root'):
            parts.append((by, NODATA, 'the stock body was not hit either: the shot missed'))
        elif not ours.num('before') > 0:         # slot 13 is not asked of a building that is down
            parts.append((by, NODATA, f'the building was down before the shot (strength {ours.kv.get("before", "?")})'))
        elif ours.kv.get('sight') != 'ours':
            parts.append((by, NODATA, f'our body was not what stood in the line of fire: {ours.kv.get("sight", "?")}'))
        else:
            hits = f'message {ours.kv["message"]}, slot 13 {ours.kv["damage"]}, slot 16 {ours.kv["root"]} (stock body: {stock.kv["message"]}, {stock.kv["damage"]}, {stock.kv["root"]})'
            parts.append((by, _says(ours.num('damage') + ours.num('root') > 0), hits))
    reshaped = got.get(('reshaped', 'bullet'))
    kept = reshaped is not None and reshaped.kv.get('sight') == 'stock' and reshaped.num('damage') + reshaped.num('root') > 0
    told = [r for (body, _), r in got.items() if body == 'ours' and r.num('message') > 0]
    found = sum(1 for r in told if r.num('found') > 0)
    way = f'slot 9: measured, {found} of {len(told)} shots named our body and it gave the building' if told else 'slot 9: not measured'
    v = _sum('P5', parts, 'keep the stock body and change its shape: its hits still arrive' if kept else f'find the building by the hit body where the hit comes in ({way})')
    v.facts.append(f'the building by the hit body: {way}')
    if reshaped is not None:
        v.facts.append(f'the stock body with our shape: {reshaped.text}')
    final = next((r for r in rows.of('P5') if 'there' in r.kv), None)
    v.facts.append(f'after the final state was written: {final.text}' if final else 'the final state was not tried')
    v.facts.append('no mission script call reads a count of destroyed buildings (static finding): nothing to keep in step there')
    return v


def p6(rows: Rows, photos: dict, more: dict) -> Verdict:
    seen = {r.kv['view']: r for r in rows.of('P6') if 'view' in r.kv}
    alone, shown, hidden, uncut = (seen.get(f'p6-{k}') for k in ('alone', 'shown', 'hidden', 'uncut'))
    if alone is None or shown is None or hidden is None or uncut is None:
        return Verdict('P6', NODATA, 'views missing')
    counts = (f'draws of it: front whole {shown.kv["behind_p1"]}, front taken away {hidden.kv["behind_p1"]}, culling off {uncut.kv["behind_p1"]}, '
              f'from the side {alone.kv["behind_p1"]}')
    if not alone.num('behind_p1') > 0:
        return Verdict('P6', NODATA, f'the building behind was not drawn from the side either; {counts}')
    if not alone.num('behind_colour') > 0:
        return Verdict('P6', NODATA, f'pass 1 was not seen to draw colours; {counts}')
    if not shown.num('front_p1') > 0:
        return Verdict('P6', NODATA, f'the building in front was not drawn; {counts}')
    if shown.num('behind_p1') > 0:                # nothing was hidden, so nothing could come out from behind it
        return Verdict('P6', NODATA, f'the building in front does not hide it, so this puts no question (drawn {shown.kv["front_p0"]} times as an occluder); {counts}')
    if hidden.num('behind_p1') > 0:
        return Verdict('P6', YES, counts)
    if uncut.num('behind_p1') > 0:
        return Verdict('P6', NO, counts + ' -> occlusion hides it: clear bit 1 of the camera\'s properties while a taken-over building is in view, or take it out of the occluders')
    return Verdict('P6', NODATA, counts + ': not the occlusion, something else hides it (the frustum or the view distance)')


def _hit_by_rays(added: float, r: Row | None) -> list[Part]:
    """The last round of rays at them. A body whose box is not where it was put is not in the broadphase as asked: its rays say nothing."""
    if r is None:
        return [('hit by rays', NODATA, 'none were cast')]
    if r.num('box') != added:
        return [('hit by rays', NODATA, f'only {r.kv["box"]} have their box where they were put, {r.kv.get("tick")} ticks later')]
    return [(name, NODATA, 'no such layer was found') if r.num(key) < 0 else (name, _says(r.num(key) == added), f'{r.kv[key]} of {added:.0f}')
            for key, name in (('build', 'hit by rays'), ('round', 'hit on the rounds\' layer'), ('person', 'hit on the player\'s layer'))]


def p7(rows: Rows, photos: dict, more: dict) -> Verdict:
    r = next((x for x in rows.of('P7') if 'added' in x.kv), None)
    if r is None:
        return Verdict('P7', NODATA, 'none were added')
    step, after = next((x for x in rows.of('P7') if 'step_p95' in x.kv), None), rows.one('P7', 'after')
    parts: list[Part] = [('added', _says(r.num('added') == r.num('asked')), f'{r.kv["added"]} of {r.kv["asked"]} in {r.kv["ms"]} ms, slots {r.kv["slots"]} of {r.kv["capacity"]}'),
                         *_hit_by_rays(r.num('added'), next((x for x in reversed(rows.of('P7')) if 'rays' in x.words), None))]
    parts.append(('gone again', NODATA, 'not counted') if after is None else
                 ('gone again', _says(after.num('ours') == 0), f'{after.kv["ours"]} left of them; {after.kv["live"]} live, {after.kv["was"]} before'))
    v = _sum('P7', parts, 'join the chunks of a building far from every player into one body')
    v.facts += [x.text for x in rows.of('P7') if 'rays' in x.words]
    before = rows.one('P7', 'before')
    if step is not None and before is not None:
        v.facts.append(f'physics step p95 {step.kv["step_p95"]} ms with them, {before.kv.get("step")} ms before')
    return v


def p8(rows: Rows, photos: dict, more: dict) -> Verdict:
    lanes = {r.kv['lane']: r for r in rows.of('P8') if 'people' in r.kv}
    parts: list[Part] = []
    for lane, name in (('0', 'hole on their way'), ('1', 'hole 3 m beside it')):
        r = lanes.get(lane)
        if r is None or not r.num('near') > 0 or r.num('late') != 0:
            parts.append((name, NODATA, f'nobody came near, or some were past it when first seen ({r.text})' if r else 'none'))
            continue
        ok = r.num('through') >= 0.8 * r.num('near') if lane == '0' else r.num('through') + r.num('around') >= 0.8 * r.num('near')
        parts.append((name, _says(ok), f'{r.kv["near"]} came, {r.kv["through"]} through, {r.kv["around"]} round the wall'))
    v = _sum('P8', parts, 'open the cells under a hole in the way finder\'s map')
    v.facts += [r.text for r in rows.of('P8') if 'path' in r.words][:40]
    v.facts.append('only bodies stood in the way here: what a map bakes into its own nodes is not covered')
    return v


JUDGES = {'P1': p1, 'P2': p2, 'P3': p3, 'P2B': p2b, 'A1': a1, 'P4': p4, 'A2': a2, 'P5': p5, 'P6': p6, 'P7': p7, 'P8': p8}


def with_needs(items: tuple[str, ...]) -> tuple[str, ...]:
    """The asked items and what they need, in ITEMS' order."""
    asked = set(items) | {n for i in items for n in NEEDS.get(i, ())}
    return tuple(i for i in ITEMS if i in asked)


def runs(items: tuple[str, ...]) -> tuple[str, ...]:
    """What voxel_probe.cpp runs for them (its kItems)."""
    return tuple(run for i in items for run in RUNS.get(i, (i,)))


def _guard(item: str, judge, *args) -> Verdict:  # noqa: ANN001, ANN002
    try:
        return judge(*args)
    except Exception as e:  # noqa: BLE001 - a row cut short must not take the other items' answers with it
        return Verdict(item, NODATA, f'its rows could not be read: {type(e).__name__}: {e}')


def probe(lines: list[str], photos: dict[str, np.ndarray], more: dict | None = None, asked: tuple[str, ...] = ITEMS) -> list[Verdict]:
    rows = Rows(lines, 'VXPROBE')
    out = []
    for item in asked:
        v = _guard(item, JUDGES[item], rows, photos, more or {})
        fate = rows.fate(item)
        if fate and v.answer != NO:              # a NO measured before it was cut short stands
            v = Verdict(item, NODATA, f'{fate}; {v.why}', v.facts, v.parts)
        out.append(v)
    return out


def gates_answered(verdicts: list[Verdict]) -> bool:
    """Whether P1 and P2 have a plain yes or no."""
    by = {v.item: v.answer for v in verdicts}
    return all(by.get(g) in (YES, NO) for g in GATES)


def ruling(verdicts: list[Verdict]) -> str:
    """What follows for the plan from what was measured, and only from that; for the rest, the launch that would answer it."""
    of = {v.item: v for v in verdicts}

    def said(item: str) -> str:
        return of[item].answer if item in of else NODATA

    def ask(item: str, what: str) -> str:
        got = [f'{name} {a}' for name, a, _ in of[item].parts if a != NODATA] if item in of else []
        return f'{what}: 没有结论, run again with --items {item}' + (f' (answered of it: {", ".join(got)})' if got else '')

    def fallback() -> str:
        return {YES: 'draw with private model objects (fallback 1): geometry exchanged in a model\'s records was drawn, a private model object is still to be shown',
                NO: 'NEITHER way of drawing works: plan §14'}.get(said('A1'), 'our own units are out; ' + ask('A1', 'fallback 1'))
    shapes = {YES: 'change shapes in place', NO: 'exchange bodies'}.get(said('P1'), ask('P1', 'changing shapes in place'))
    draw = fallback() if NO in (said('P2'), said('P2B')) else ask('P2', 'drawing a unit of our own') if said('P2') == NODATA else \
        ask('P2B', 'our own vertex buffers') if said('P2B') == NODATA else 'draw with units of our own'
    falling = {YES: 'move what falls ourselves (fallback 2)', NO: 'what falls: neither way is shown to work'}.get(said('A2'), ask('A2', 'moving what falls ourselves (fallback 2)'))
    fall = {YES: 'let Havok move what falls', NO: falling}.get(said('P4'), ask('P4', 'what falls'))
    core = [a for name, a, _ in of['P4'].parts if name not in SETTLED.values()] if 'P4' in of else []
    if said('P4') == NO and core and NO not in core:       # only what a settled block is to be was refuted
        fall = ask('P4', 'what falls') if NODATA in core else 'let Havok move what falls; what a settled block is to be is still open (P4)'
    return '; '.join([shapes, draw, fall])


# ---- the acceptance (§11) ----
FALL_M, WALL_M, LATE_FRAMES, IDLE_MS, TEN_P95_MS, TEN_WORST_MS = 0.05, 0.05, 3, 0.02, 2.0, 8.0
VISTA_MS = 2.0                                        # ten damaged buildings, 0.05 ms each in each of about four passes (plan §9)
FLAT_M, BREAK_M = 0.05, 0.35                           # the depth's points against Havok's, p99: on a plane, at a break or on a fallen block
FLAT_MOST_M, BREAK_MOST_M = 0.15, 0.5                  # and no single one of them further (voxel_probe_logic.h kFlatMost, kRoughMost)
SEEN_FROM = ('close', 'mid', 'away')
SIDES = ('side', 'roof', 'corner', 'walls', 'pitch')   # voxel_probe.cpp kSides
STATES, SENT = ('moving', 'landed', 'hard'), ('bullet', 'rocket', 'person', 'vehicle')
# Named so that no one takes their absence for a pass.
NOT_HERE = {
    'coverage': 'the share of stock buildings that can be taken over: offline (pylib/voxel_bake.py)',
    'kept.origin': 'the origin does not move on the test field: offline, the moves of tests/voxel_yard_test.cpp, voxel_collision_test.cpp and voxel_motion_test.cpp',
}
ELSEWHERE = ('reload', 'break')                       # what this run cannot show and another must: counts neither way
# Of a break's edges upright or level on a photo from square on: at most. 21 runs from 2026-12-22 on had 0.22 to 0.40 (the columns, floors and
# door posts behind are square); the same photos with the break in squares of 10 and of 20 pixels, a cell and two, 0.68 to 0.86.
EDGES_MOST = 0.5


def ledger(lines: list[str]) -> tuple[dict[tuple[str, str], str], list[str], dict[str, int]]:
    """The plugin's `VOXEL ledger key=HEX seq=N hash=HEX why=commit|reload|origin` rows (a step committed; a kept state taken up
    again; the room's origin moved): {(key, seq): hash}, those that say two things of one state, and how often a state already
    committed was said again, with the same hash, by reason."""
    seen: dict[tuple[str, str], str] = {}
    bad: list[str] = []
    committed: set[tuple[str, str]] = set()
    again: dict[str, int] = {}
    for r in Rows(lines, 'VOXEL').of('ledger'):
        at, have, why = (r.kv.get('key', '?').lower(), r.kv.get('seq', '?')), r.kv.get('hash', '?').lower(), r.kv.get('why', '?')
        if seen.setdefault(at, have) != have:
            bad.append(f'{at[0]} seq {at[1]}: {seen[at]} and {have} ({why})')
        elif why == 'commit':
            committed.add(at)
        elif at in committed:
            again[why] = again.get(why, 0) + 1
    return seen, bad, again


def _uncapped(plugin: list[str], base: float) -> str | None:
    """Why the frames' lengths say nothing (a cap hides what a frame really took), or None."""
    row = next((ln for ln in reversed(plugin) if re.search(r'FRAMERATE FrameRateCap=-?\d+: frame gate=', ln)), '')
    if 'FrameRateCap=-1: frame gate=1' not in row:
        return f'the frames were not known to run without a cap ({row.split("FRAMERATE ")[-1] or "no FRAMERATE row"})'
    return f'the frames sit at 60 a second ({base:.2f} ms): what one really took is hidden' if abs(base - 1000 / 60) < 0.35 else None


def world_filter(plugin: list[str]) -> Verdict:
    """The game's collision filter in the world our bodies went into (src/voxel_havok.cpp, once a world): without it no layer means
    anything, and nothing measured in such a launch does."""
    said = [m[1] for ln in plugin if (m := re.search(r'VOXEL havok: world filter=(\d)', ln))]
    if not said:
        return Verdict('filter', NODATA, 'the plugin never said whether the world has the game\'s collision filter')
    # It says so from the world's first frame on, and again when that changes: put in after a first row without it is as good; taken out is not.
    good = said == sorted(said) and said[-1] == '1'
    return Verdict('filter', _says(good), f'world filter={",".join(said)}' + ('' if good else ': the layers do not count there, the whole launch is void'))


def self_check(plugin: list[str]) -> list[Verdict]:
    """src/voxel_selfcheck.cpp's rows, a verdict each: 0 is no; what could not be asked, for another had failed, is no answer."""
    rows = [m for ln in plugin if (m := re.search(r'VXSELF name=(\S+) ok=([01-]) why=(.*)', ln))]
    done = next((int(m[1]) for ln in reversed(plugin) if (m := re.search(r'VXSELF done rows=(\d+)', ln))), None)
    whole = done is not None and done == len(rows) and done > 0
    return [Verdict('self', YES if whole else NODATA, f'{len(rows)} questions answered' if whole else f'it did not come to its end: {len(rows)} rows, done={done}'),
            *(Verdict(f'self.{m[1]}', {'1': YES, '0': NO, '-': NODATA}[m[2]], m[3]) for m in rows)]


def _off(plugin: list[str], ends: bool = True) -> str | None:
    """The row that says the runtime went off while the game was still being played. The game's own end is none, nor is its world's
    (src/voxel_runtime.cpp VoxelBuildingsWorldOver), if nothing of the runtime's comes after it but the marks' own closing count
    (src/voxel_mark.cpp MarkClear). `ends`: the rows go to the game's end; a stage's are cut while its world is there."""
    last = max((i for i, ln in enumerate(plugin) if 'VOXEL ' in ln and 'VOXEL MARK kept off: ' not in ln), default=-1)
    return next((ln for i, ln in enumerate(plugin) if re.search(r'VOXEL off: (?!a new mission|the scene is over)', ln)
                 and not (ends and i == last and re.search(r'VOXEL off: (the game is over|its world goes)', ln))), None)


def _takeover(rows: Rows) -> Verdict:
    """Both buildings the runtime's after the first damage: the probe asks nothing more of a launch in which they are not."""
    r = next(iter(rows.of('takeover')), None)
    lost = next((x for x in rows.of('takeover') if x.kv.get('ok') == '0'), None)
    heard = next((x.text for x in reversed(rows.of('heard'))), 'nothing said of what it heard')
    return Verdict('takeover', NODATA, 'none') if r is None else Verdict('takeover', _says(lost is None), r.text if lost is None else f'{lost.text}; {heard}')


def _ways(rows: Rows) -> list[Verdict]:
    """A round, a blast and the damage told straight to it, each at a building of its own: whichever does not open one is its own no."""
    said = {r.kv.get('name'): r for r in rows.of('way') if 'name' in r.kv}
    return [Verdict(f'way.{w}', _says(said[w].kv.get('ok') == '1'), said[w].text) if w in said else Verdict(f'way.{w}', NODATA, 'none') for w in ('blast', 'round', 'damage')]


def _numbers(probed: Rows, plugin: list[str]) -> Verdict:
    """No place or speed that is not a number was asked for, by the probe or in the plugin (either refuses it; before, it stopped the game)."""
    bad = [r.text for r in probed.of('numberless')] + [ln for ln in plugin if re.search(r'(VOXEL havok: refused .* not finite|BULLET .* refused: not finite|WARP refused:)', ln)]
    return Verdict('numbers', NO, f'{len(bad)}: {bad[0]}', bad[:12]) if bad else Verdict('numbers', YES if probed.of('begin') else NODATA, 'none asked for' if probed.of('begin') else 'nothing ran')


def _grid_rays(item: str, r: Row | None) -> Verdict:
    if r is None or not r.num('open') >= 50 or not r.num('all') - r.num('open') >= 50:
        return Verdict(item, NODATA, f'too few through the hole or on the wall ({r.text})' if r else 'none')
    return Verdict(item, _says(r.num('same') == r.num('all') and r.num('apart_p99') <= WALL_M),
                   f'{r.kv["same"]} of {r.kv["all"]} agree with the grids, p99 {r.kv["apart_p99"]} m apart; not counted: {r.kv["fallen"]} stopped by what fell, {r.kv["other"]} by others')


def _moved(rows: Rows) -> Verdict:
    """After the origin has moved and the buildings are back: where Havok has the walls against the grids at the building's place."""
    away = next((r for r in rows.of('away') if 'flown' in r.words), None)
    if away is None or not away.num('epoch') > away.num('was'):
        return Verdict('moved', NODATA, 'the origin never moved' if away else 'none')
    got = [_grid_rays(f'building {i}', r) for i, r in enumerate(r for r in rows.of('rays') if r.kv.get('when') == 'back')]
    if len(got) < 2:
        return Verdict('moved', NODATA, f'{len(got)} of 2 buildings asked after it')
    v = _sum('moved', [(v.item, v.answer, v.why) for v in got])
    v.facts += [r.text for r in rows.of('ray') if r.kv.get('when') == 'back']
    return v


def _gap(r: Row | None) -> Verdict:
    """Rays at the walls on every tick of the takeover; the change's own and the two after it must have been among them (each has the
    physics' two steps in it), for that is when a body just added is not met yet (kOverlap)."""
    if r is None or not r.num('rays') >= 50 or not r.num('after') >= 3:
        return Verdict('gap', NODATA, f'the takeover was not watched ({r.text})' if r else 'none')
    seen = r.kv.get('seen', '').split(',')
    if r.num('missed') == 0 and (len(seen) != 3 or '0' in seen):
        return Verdict('gap', NODATA, f'not watched on the change\'s tick and the first and second after it: seen={r.kv.get("seen")}')
    return Verdict('gap', _says(r.num('missed') == 0), f'ticks 0, 1, 2 after the change: {r.kv.get("step0")}, {r.kv.get("step1")}, {r.kv.get("step2")} missed; '
                   f'{r.kv["rays"]} rays on each of {r.kv["ticks"]} ticks, {r.kv["after"]} of them from the takeover on: '
                   f'{r.kv["missed"]} met nothing' + (f', the first on tick {r.kv["first"]}' if r.num('missed') else ''))


def _seams(rows: Rows) -> Verdict:
    """Where two boxes of the collision meet, inside a whole wall. Exactly in that plane a ray may belong to neither, and nothing has that
    width; a tenth of a millimetre beside it there is no excuse."""
    seen = [r for r in rows.of('seams') if r.num('all') >= 50]
    beside = [r for r in seen if r.num('beside') > 0]
    said = '; '.join(f'{r.kv["met"]} of {r.kv["all"]} met {r.num("beside") * 1000:g} mm beside it' for r in seen)
    if len(beside) < 3 or len(beside) == len(seen):
        return Verdict('seams', NODATA, said or 'none')
    return Verdict('seams', _says(all(r.num('met') == r.num('all') for r in beside)), said)


def _least(stage: str, at: str) -> dict[str, int]:
    """How many pixels of each kind an answer needs."""
    if stage in ('fallen', 'heap'):
        return {'flat': 40, 'rough': 100}             # it has whole faces as well as breaks: unlooked at, they are not right
    side = at in SIDES
    return {'flat': 100 if side else 200, 'rough': 0} if stage == 'whole' else {'flat': 50 if side else 200, 'rough': 30 if side else 50}


def _depth(rows: Rows, name: str, stages: tuple[str, ...]) -> Verdict:
    """The points of the scene's depth against Havok's rays, from three places and at every kind of face; both ways, and no pixel too far."""
    parts: list[Part] = []
    for stage in stages:
        for at in SEEN_FROM if stage in ('fallen', 'heap') else (*SEEN_FROM, *SIDES):
            r = next((x for x in rows.of('depth') if x.kv.get('stage') == stage and x.kv.get('at') == at), None)
            where = f'{stage} from {at}'
            if r is None or not {'flat', 'rough', 'bare', 'ghost'} <= set(r.kv):
                parts.append((where, NODATA, r.text if r else 'none'))
                continue
            least = _least(stage, at)
            for kind, limit, most in (('flat', FLAT_M, FLAT_MOST_M), ('rough', BREAK_M, BREAK_MOST_M)):
                n, p99, worst = (r.num(k) for k in (kind, f'{kind}_p99', f'{kind}_worst'))
                if n == 0 and least[kind] == 0:       # a whole building has no break
                    continue
                fits = p99 <= limit and worst <= most
                # One pixel too far is one too many however few there are; that they fit takes enough of them.
                says = NO if worst > most else NODATA if n < max(least[kind], 1) else _says(fits)
                parts.append((f'{where}, {kind}', says, f'{r.kv[kind]} pixels, p99 {p99:.3f} m of {limit}, worst {worst:.3f} of {most}'))
            parts.append((f'{where}, both ways', _says(r.num('bare') == 0 and r.num('ghost') == 0),
                          f'{r.kv["bare"]} seen and not met, {r.kv["ghost"]} met and not seen'))
    v = _sum(name, parts)
    v.facts += [r.text for r in rows.of('foreign')] if 'whole' in stages else []
    v.facts += [r.text for r in (*rows.of('pixel'), *rows.of('again')) if r.kv.get('stage') in stages]
    return v


def _slots(r: Row | None, probed: Rows) -> Verdict:
    """Whether a round at a body of ours is told to the building's slot 13 (where the runtime takes it) once each, and does nothing of the
    stock's to it: no durability gone, not destroyed. Slot 16 is no step of the damage's: slot 9 asks it of every hit whether the root was
    spared, and it changes nothing (docs/voxel-havok-re.md)."""
    if r is None or not r.num('on_block') >= 50:
        return Verdict('slots', NODATA, f'too few rounds at the wall ({r.text})' if r else 'none')
    hits = [x for x in probed.of('hit') if x.kv.get('building') == '1']
    bodies: dict[str, dict[str, int]] = {}
    for h in hits:
        by = bodies.setdefault(h.kv.get('body', '?'), {})
        by[h.kv.get('slot', '?')] = by.get(h.kv.get('slot', '?'), 0) + 1
    seen = f'{r.kv["fired"]} rounds: slot 9 {r.kv["on_block"]}, slot 13 {r.kv.get("slot13")}, slot 16 {r.kv.get("slot16")}; the stock\'s durability {r.kv.get("hp_lost")} less, destroyed={r.kv.get("gone")}'
    v = Verdict('slots', NODATA if not hits or not r.num('slot13') >= 0 or not abs(r.num('hp_lost')) >= 0 else
                _says(0.95 * r.num('on_block') <= r.num('slot13') <= r.num('on_block') and r.num('hp_lost') == 0 and r.kv.get('gone') == '0'), seen)
    v.facts = [f'body {b}: ' + ', '.join(f'slot {s} x{n}' for s, n in sorted(by.items())) for b, by in bodies.items()]
    return v


SQUARE_DEG = 5.                                       # to the plate, both times, or it is not the same thing that was pushed in


PILE = 0.5                                            # of a razed building's height: more than that of its blocks still stand on each other


def _kept_off(x: Row, limit: float) -> bool:
    """Whether other programs made it long: without the time in which they had the processors, all of them taken, while one of the two threads
    (`robbed`) or, both of these waiting, another of the game's (`starved`) stood ready without one, it is within the limit (`Robbed`)."""
    return x.num('robbed') >= 0 and x.num('starved') >= 0 and x.num('ms') - x.num('robbed') - x.num('starved') <= limit


# What the machine did before anything broke is what all of it is held against, so that has to be a measure. Its long frames begin at
# `limit`, 8 ms past the game's own 95th: beyond one frame of 60 Hz a break that costs a whole one is no long frame. And with more than
# 1 of 100 past it, twice as often, the least that is a NO, is 1 of 50: ten breaks with a long one each time are no more than that. The
# fifteenth to the nineteenth run had 11.3 to 11.7 ms and at most 1 of 480; the 20th 1 of 67, the 21st 174.7 ms and 1 of 12.
LIMIT_MOST_MS, USUAL_MOST = 1000 / 60, 0.01
# A stretch is as little of a measure where the other programs had the machine: so much of all its processors by their own accounts
# (`cpu_others`, ours is not in it), and more than in any of the stretches it would be held against. Of 16 processors that leaves 1.6 to a
# game whose two threads want one each. vxrun23: 0.45 to 0.80 with 1 to 3 long frames a stretch, 0.97 with 51 of 121.
TAKEN = 0.9
SURE = 0.05                                           # of the exact test of the stretches with long frames


def _ours_at_most(x: Row, limit: float) -> float:
    """Of a long frame, what can be ours, ms: by the clock, so what they waited for is in it, our tick, our part of the drawing and the
    whole of the physics' steps, whoever's bodies they were for (no more of one than its threads had of the processor: `stepped` is it by the clock); the graphics card's worst for us; and the time in which a worker of ours
    may have held one of the two threads up (from a processor: no longer than ours had one). The rest passed outside all of that. In the frames after a building's first bodies, once in its
    life, what the threads ran may be the engine's work for them. Without those clocks: anything."""
    first = x.num('run') if x.kv.get('taking') != '0' else 0
    # Where other programs had the processors, our part of the drawing is what it took of one and what its thread stood waiting for: not the
    # time in which that was ready and had none.
    of = [float(v) for v in x.kv.get('render', '').split(',') if v]
    drawn = min(x.num('drawn'), x.num('own') + sum(of[2:])) if len(of) == 5 and _kept_off(x, limit) else x.num('drawn')
    if not all(x.num(k) >= 0 for k in ('step', 'drawn', 'tick')):
        return math.inf
    # Of the step, the time in which others had the processors is nobody's work. It is taken off the step by the clock (`stepped`): `step` is no
    # more than its threads had of a processor, so without that time already. The less of the two.
    step, robbed = x.num('step'), x.num('step_robbed')
    if robbed > 0:
        step = max(min(step, max([step, *(v for v in [x.num('stepped')] if v >= 0)]) - robbed), 0)
    return max(x.num('own'), drawn + x.num('tick')) + x.num('held') + x.num('gpu') + step + first


def _seldom(some: list[Row], others: list[Row]) -> float:
    """How likely `some` had as few long frames as they did were such frames twice as frequent in them as in `others` (the least that is a NO).
    By stretches, not by frames: long frames come in bursts, and those of one stretch are no witnesses apart. Exact: with the shares of `some`
    halved the two are alike, then any choice of as many stretches of all is as likely as this one, and those as low are counted. 1: nothing
    is told apart, as when the others had none at all."""
    mine, all_ = [x.num('over') / x.num('frames') / 2 for x in some], [x.num('over') / x.num('frames') for x in others]
    sums = [sum(c) for c in itertools.combinations([*mine, *all_], len(mine))]
    return sum(s <= sum(mine) + 1e-12 for s in sums) / len(sums)


def _ten(rows: Rows, r: Row, least: int = 4, first: bool = True) -> Verdict:
    """Ten houses in ten ticks, four times over, each followed by as long a look at them lying there broken; three stretches before any of it.
    Ours by measurement (the runtime's tick and its draws, by the processor's time) past the limit: NO. NO too when nearly every time something
    breaks, or lies there broken, there is a long frame, and more often than before any of it, whatever the measurements say: not counting those
    in which other programs had the processors (`_kept_off`); and what breaks is held against the same blasts with nothing there to break too,
    where there were such. Any other long frame, those of the other programs too, is acquitted one by one: all of it that can be ours together (`_ours_at_most`) must be within the limit. One that is not is acquitted if it were as long without that,
    where such frames are, beyond doubt (`_seldom`, SURE, against the stretches before any of it and against those with the blasts as well), not
    twice as frequent as where nothing broke. One that neither holds for, or that nobody kept: no answer. Nor is there one but by what is
    measured ours where the machine was no measure before any of it (LIMIT_MOST_MS, USUAL_MOST). Stretches in which it was none either (TAKEN) are
    left out, whatever they were like, but for what is measured ours in them; with fewer than three left of a kind: no answer. The first time
    anything breaks everything is taken over and is a question of its own (`first`: the first of the stretches here is that): left out, none
    of the others answers it. Of a long frame that is not measured ours and was not made by other programs it is said that it was, however few
    they are: what we only slow down is among those."""
    parts = {k: [x for x in rows.of('ten') if x.kv.get('kind') == k] for k in ('whole', 'breaks', 'lies')}
    whole, breaks, lies = parts.values()
    every, limit = [*whole, *breaks, *lies], r.num('limit')
    if len(whole) < 3 or min(len(breaks), len(lies)) < least or not limit > 0 or not all(x.num('frames') >= 30 and x.num('own_worst') >= 0 and x.num('over') >= 0 and x.num('p95') >= 0 for x in every):
        return Verdict('ten', NODATA, 'not every stretch was measured', [x.text for x in every])
    long = rows.of('long')
    facts = [x.text for x in (*every, *long, *rows.of('late'), *rows.of('others'))]
    def often(some: list[Row]) -> float:
        return sum(x.num('over') for x in some) / sum(x.num('frames') for x in some)
    more = max(*([breaks[0].num('p95')] if first else []), *(statistics.median(x.num('p95') for x in some) for some in (breaks, lies))) - r.num('base_p95')
    own = max(x.num('own_worst') for x in (*breaks, *lies))
    blasts = [x for x in rows.of('ten') if x.kv.get('kind') == 'blasts' and x.num('frames') >= 30]
    usual, hit = often(whole), {k: [x for x in parts[k] if x.num('over') > 0] for k in ('breaks', 'lies')}
    common = {'breaks': max(usual, often(blasts)) if blasts else usual, 'lies': usual}
    theirs = {(x.kv.get('kind'), x.kv.get('seg')): sum(y.kv.get('seg') == x.kv.get('seg') and y.num('ms') > limit and _kept_off(y, limit) for y in long) for x in every}
    def left(x: Row) -> float:
        return x.num('over') - theirs[x.kv.get('kind'), x.kv.get('seg')]
    said = (f'p95 {more:+.2f} ms; ours {own:.2f} ms of the processor in the worst frame; past {limit:.1f} ms ' + ', '.join(
            f'{sum(x.num("over") for x in parts[k]):.0f} frames in {len(hit[k])} of {len(parts[k])} stretches in which {what}, {often(parts[k]):.2%} of them'
            for k, what in (('breaks', 'something broke'), ('lies', 'it lay there broken'))) + f'; {usual:.2%} before' + (f', {often(blasts):.2%} when the same blasts broke nothing' if blasts else '')
            + (f'; in {sum(theirs.values())} of them other programs had the processors' if any(theirs.values()) else ''))
    slowed = [x for x in long if x.num('ms') > limit and x.kv.get('seg') in {y.kv.get('seg') for y in (*breaks, *lies)} and not _kept_off(x, limit) and _ours_at_most(x, limit) <= TEN_WORST_MS]
    if slowed:
        worst = max(slowed, key=lambda x: x.num('ms'))
        said += f'; {len(slowed)} long frames that neither other programs nor what is measured ours made, the longest {worst.num("ms"):.1f} ms in stretch {worst.kv.get("seg")}, ours at most {_ours_at_most(worst, limit):.1f}'
        facts = [f'slowed: {x.text}' for x in slowed] + facts
    if own > TEN_WORST_MS:
        return Verdict('ten', NO, said, facts)
    if limit > LIMIT_MOST_MS or usual > USUAL_MOST:
        return Verdict('ten', NODATA, f'{said}: before anything broke the machine was no measure (a long frame may begin at {LIMIT_MOST_MS:.1f} ms at most, {USUAL_MOST:.0%} of them be long)', facts)
    free = max(x.num('cpu_others') if 'cpu_others' in x.kv else 1. for x in whole)
    taken = [x for x in every if x.num('cpu_others') >= TAKEN and x.num('cpu_others') > free]
    if taken:
        segs = {x.kv.get('seg') for x in taken}
        if any(x.num('own') + x.num('gpu') > TEN_WORST_MS for x in long if x.num('ms') > limit and x.kv.get('seg') in segs):
            return Verdict('ten', NO, f'{said}: ours, with the graphics card\'s', facts)
        told = ', '.join(f'{x.kv["kind"]} {x.kv.get("seg")} ({x.num("cpu_others"):.0%}, {x.kv["over"]} long of {x.kv["frames"]})' for x in taken)
        told = f'other programs had the machine, {free:.0%} of it at most before any of it, in {told}'
        if min(len(breaks) - sum(x in taken for x in breaks), len(lies) - sum(x in taken for x in lies)) < 3:
            return Verdict('ten', NODATA, f'{said}: {told}; too few stretches are left', facts)
        rest = Rows([], '')
        rest.all = [x for x in rows.all if not (x.words[:1] in (['ten'], ['long']) and x.kv.get('seg') in segs)]
        lost = breaks[0] in taken
        v = _ten(rest, r, 3, first and not lost)
        if lost and v.answer == YES:
            return Verdict('ten', NODATA, f'{v.why}; the first time anything broke is not measured: {told}', facts)
        return Verdict('ten', v.answer, f'{v.why}; not counted: {told}', facts)
    if not more <= TEN_P95_MS:
        return Verdict('ten', NO, said, facts)
    for k, costs in (('breaks', 'breaking them'), ('lies', 'what lies there broken')):
        if sum(left(x) > 0 for x in parts[k]) * 4 >= len(parts[k]) * 3 and sum(map(left, parts[k])) / sum(x.num('frames') for x in parts[k]) > 2 * common[k]:
            return Verdict('ten', NO, f'{said}: it is what {costs} costs', facts)
    asked = [x for k in hit if often(parts[k]) > common[k] for x in hit[k]]
    if not asked:
        return Verdict('ten', YES, said, facts)
    over = [x for x in long if x.num('ms') > limit and x.kv.get('seg') in {a.kv.get('seg') for a in asked}]
    if len(over) < sum(x.num('over') for x in asked):
        return Verdict('ten', NODATA, f'{said}: nothing says what those frames were', facts)
    if any(x.num('own') + x.num('gpu') > TEN_WORST_MS for x in over):
        return Verdict('ten', NO, f'{said}: ours, with the graphics card\'s', facts)
    most = [_ours_at_most(x, limit) for x in over]
    if not all(m <= TEN_WORST_MS for m in most):
        doubt = max(_seldom(parts[k], than) for k in hit if often(parts[k]) > common[k] for than in (whole, [*whole, *blasts]))
        may = sum(x.num('ms') - m <= limit for x, m in zip(over, most) if m > TEN_WORST_MS)
        told = f'chance alone would make them so few, were they twice as frequent there, with p={doubt:.3f} (at most {SURE}), and ours may be what made {may} of them long'
        if doubt > SURE or may:
            return Verdict('ten', NODATA, f'{said}: whose they were cannot be told: {told}', facts)
        return Verdict('ten', YES, f'{said}: {told}', facts)
    return Verdict('ten', YES, f'{said}: at most {max(most):.1f} ms of one can be ours', facts)


MAN_DARKER, OPEN_DARKER = 0.85, 0.97                  # of the light before: soot must leave people alone; the stock's mark far off must be there
SOOT_DARKER = 0.85                                    # ours on sunlit ground: plain to be seen, or it is not there for whoever plays


def _light(before: np.ndarray, after: np.ndarray, box: tuple[float, float, float, float]) -> float:
    """How much of its light the box kept, by the middle of its pixels, against the whole picture's (the sun goes on)."""
    if before.shape != after.shape or not before[_cut(before, box)].size:
        return float('nan')
    def of(a: np.ndarray, b: np.ndarray) -> float:
        return float(np.median(b.mean(axis=2))) / max(float(np.median(a.mean(axis=2))), 1.0)
    cut = _cut(before, box)
    return of(before[cut], after[cut]) / max(of(before, after), 1e-6)


def _marks(rows: Rows, photos: dict, plugin: list[str]) -> Verdict:
    """The stock's blast mark is kept off what is ours, and off nothing else; ours in its place does not darken people (src/voxel_mark.cpp)."""
    text = '\n'.join(plugin)
    calls, last = re.search(r'HOOK voxel marks installed: (\d+) calls', text), re.search(r'VOXEL MARK kept off: (\d+) blast marks, left as the stock\'s: (\d+)', text)
    first = all(re.search(rf'VOXEL MARK the first blast mark {w}', text) for w in ('kept off a building', 'left as the stock\'s'))
    out: list[Part] = [
        ('hooked', NODATA if not calls and 'HOOK voxel marks NOT' not in text else _says(bool(calls) and calls[1] == '5'), calls[0] if calls else 'not installed'),
        ('kept off', NODATA if not last or not first else _says(int(last[1]) > 0 and int(last[2]) > 0), last[0] if last else 'the plugin never said how many')]
    done = next(iter(rows.of('marks')), None)
    if 'no soot is drawn' in text:
        out.append(('soot', NO, 'it cannot tell people from the ground there, and is not drawn'))
    else:
        out.append(('soot', NODATA if done is None or 'soot' not in done.kv else YES if done.num('soot') >= 0 else NO, done.text if done else 'none'))
    # Before a sunlit wall that was hit: ours, against the same view a moment later without it: the rubble there, its shadow and the sun are
    # in both. With somebody in the picture, and with nobody: a view of the map alone draws no model.
    for name, box, was, now in (('soot to be seen', 'soot', 'acc-marks-man-bare', 'acc-marks-man'), ('and with nobody in view', 'alone', 'acc-marks-ground-bare', 'acc-marks-ground')):
        at = _box(rows, 'ACC', box)
        lit = _light(photos[was], photos[now], at) if at and {was, now} <= photos.keys() else float('nan')
        out.append((name, NODATA if lit != lit else _says(lit <= SOOT_DARKER), 'no photos' if lit != lit else f'{lit:.2f} of the light without it left on the ground there, at most {SOOT_DARKER}'))
    for name, box, was, now in (('somebody by it', 'man', 'acc-marks-man-before', 'acc-marks-man'), ('far from any', 'open', 'acc-marks-open-before', 'acc-marks-open')):
        at = _box(rows, 'ACC', box)
        kept = _light(photos[was], photos[now], at) if at and {was, now} <= photos.keys() else float('nan')
        good = kept >= MAN_DARKER if box == 'man' else kept <= OPEN_DARKER
        out.append((name, NODATA if kept != kept else YES if good else NO if box == 'man' else NODATA, 'no photos' if kept != kept else f'{kept:.2f} of its light left'))
    return _sum('marks', out)


def _deep(name: str, passed: bool, r: Row, ours: Row | None, stock: Row | None, there: Row | None) -> Part:
    """The vehicle at a plate that has become a wall, against one of the same size that is a building's the runtime never touched. By how
    deep its own box is in the plate however it has turned: round the end of one 6 m wide the box about it reaches metres past the face."""
    if passed:
        return name, NO, f'it went through ({r.text})'
    if ours is None or stock is None or there is None or there.kv.get('plate') != '1' or not all(abs(x.num(k)) < 900 for x in (ours, stock) for k in ('hull', 'rest')):
        return name, NODATA, f'no measure of how deep it was ({"; ".join(x.text for x in (ours, stock, there) if x) or "none"})'
    said = f'its hull {ours.num("hull"):+.2f} m in it, {stock.num("hull"):+.2f} in the stock\'s; the rest {ours.num("rest"):+.2f} and {stock.num("rest"):+.2f}; turned to {ours.kv.get("yaw")} and {stock.kv.get("yaw")}'
    if not all(x.num('tries') >= 3 and abs(x.num('yaw')) <= SQUARE_DEG for x in (ours, stock)):
        return name, NODATA, f'not three times each, square to it: nothing to compare ({said})'
    if min(ours.num('hull'), stock.num('hull')) < -TOUCH_M:
        return name, NODATA, f'it never touched one ({said})'
    return name, _says(ours.num('hull') <= max(stock.num('hull'), 0) + HULL_MORE_M and ours.num('rest') <= max(stock.num('rest'), 0) + MORE_M), said


PUT_TICKS = 90                                        # a second and a half looked at: long enough to have come to lie on it


def _trodden(r: Row, on: str, what: str) -> tuple[str, str]:
    """What was let go over something that lies there: on it, through it, held off it, slid off it before it could be said, or not seen."""
    if r.num('through') > 0:
        return NO, f'{what} fell through it'
    if r.num(on) > 0:
        return YES, f'{what} lies on it'
    if not r.num('tried') > 0:
        return NODATA, f'there was no place to put {what}'
    if r.num('off') > 0:
        return NODATA, f'{what} slid off it after {r.kv["seen"]} ticks, {r.kv["lies"]} of them on it'
    if r.num('seen') >= PUT_TICKS:
        return NO, f'{what} never came to lie on it, {r.kv["gap"]} m off it after {r.kv["seen"]} ticks'
    return NODATA, f'{what} was looked at for {r.kv["seen"]} ticks only'


GONE_CELLS, GONE_PART, BIG_CELLS = 4, 0.1, 16         # voxel_motion.h leastLying, kMostGone; two cubic metres: nobody overlooks that


def _fates(plugin: list[str]) -> Part:
    """Every block by its number, from where it came off to what became of it (`VOXEL block`, `VOXEL rest`): what a landing takes off it is
    said; as rubble all of it is there but a few cells; and no big one is there no more with nothing said of it. One that came off and of which
    the log never says that it came to rest: no answer."""
    alive: dict[tuple[str, str], tuple[int, int]] = {}    # (key, body): cells when it came off, cells now
    rests: set[tuple[str, str]] = set()                   # of those: it lies, or came back with its building as it was kept
    bad, fell, heaps, lies, ended, taken, kept, of = [], 0, 0, 0, 0, 0, 0, 0
    for r in Rows(plugin, 'VOXEL').all:
        if r.words[:1] not in (['block'], ['rest']) or not {'key', 'body', 'cells'} <= set(r.kv):
            continue
        who, cells = (r.kv['key'], r.kv['body']), int(r.kv['cells'])
        if 'fell' in r.words or 'back' in r.words:
            fell += 'fell' in r.words
            if 'back' in r.words:
                rests.add(who)
            else:
                rests.discard(who)
            alive[who] = (cells, cells)
        elif 'broke' in r.words:
            taken += max(alive.get(who, (cells, cells))[1] - cells, 0)
            alive[who] = (alive.get(who, (cells, cells))[0], cells)
        elif 'ended' in r.words:
            last = alive.pop(who, (cells, cells))[1]
            ended += 1
            if last >= BIG_CELLS:
                bad.append(f'body {who[1]} of {last} cells ended and nothing says how')
        elif r.kv.get('as') == 'lie':
            lies += 1
            rests.add(who)
        else:
            stays = r.num('stays') if r.kv.get('as') == 'heap' else 0
            alive.pop(who, None)
            heaps += 1
            of, kept = of + cells, kept + (int(stays) if stays == stays else 0)
            if not stays >= 0:
                return 'fate', NODATA, f'nothing says how much of it stays ({r.text})'
            if cells - stays >= GONE_CELLS and cells - stays > GONE_PART * cells:
                bad.append(f'of body {who[1]}, {cells} cells, {cells - stays:.0f} are gone')
    if not fell:
        return 'fate', NODATA, 'the plugin told of no block that came off'
    lost = [f'nothing says what became of body {k[1]} of {alive[k][1]} cells' for k in alive if k not in rests]
    return 'fate', NO if bad else NODATA if lost else YES, '; '.join([*bad, *lost, f'{fell} came off, {lies} times one lay down, {heaps} became rubble with {kept} of {of} cells, {ended} were shot or fell to pieces, {taken} cells broken off on the way'])


HEAPED = 8                                            # columns half a metre wide: less rubble is none to speak of


def _heap(r: Row | None, treads: list[Row], plugin: list[str]) -> list[Verdict]:
    """What came down is there to be trodden (plan §7): as rubble of the grid, or as the block it is, a wall by then. Each holds up the next
    that falls, what is on the vehicles' layer, and a man; each is an answer of its own."""
    there = _there(r)
    if there.answer != YES:
        return [there, Verdict('heap.block', NODATA if there.answer == NODATA else NO, there.why)]
    def on(what: str) -> list[Part]:
        out: list[Part] = []
        for by, name in (('box', 'a block'), ('car', 'a box on the vehicle\'s layer'), ('man', 'the man')):
            got = [(*_trodden(t, 'lies_on', name), t) for t in treads if t.kv.get('by') == by and t.kv.get('on') == what]
            best = next((a for a in (NO, YES) if any(g[0] == a for g in got)), NODATA)
            out.append((f'{by} on {what}', best, next((f'{why} ({t.text})' for a, why, t in reversed(got) if a == best), 'none')))
        return out
    rubble = on('rubble') if r.num('raised') > 0 else []        # none at all: then all of it lies there as blocks
    if r.num('raised') < HEAPED:                                # too little for a man to stand on: only what goes wrong there says anything
        rubble = [p for p in rubble if p[1] != NODATA]
    return [_sum('heap', [('there', YES, r.text), _fates(plugin), *rubble]), _sum('heap.block', on('block'))]


def _there(r: Row | None) -> Verdict:
    if r is None or not r.num('fell') > 0:
        return Verdict('heap', NODATA, f'nothing fell ({r.text})' if r else 'none')
    if not r.num('columns') >= 500:               # of 2912: the floor as it was before anything fell
        return Verdict('heap', NODATA, f'what the floor was like before is not known ({r.text})')
    if not r.num('raised') >= HEAPED and not r.num('blocks') > 0:
        return Verdict('heap', NO, f'what fell is not there ({r.text})')
    if (r.num('raised') > 0 or r.num('grid') > 0) and (r.num('agree') < 0.95 * r.num('raised') or r.num('grid') != r.num('raised')):
        return Verdict('heap', NO, f'the rubble is not met where it is ({r.text})')
    return Verdict('heap', YES, r.text)


def _layers(rows: Rows) -> Verdict:
    parts: list[Part] = []
    for state in STATES:
        stop = state == 'hard'
        for by in SENT:
            r = rows.one('layer', state=state, by=by)
            name = f'{by} at a {state} one'
            if r is None or r.kv.get('plate') != '1':
                parts.append((name, NODATA, r.text if r else 'none'))
            elif by in ('bullet', 'rocket'):
                fired, on, past = r.num('fired'), r.num('stopped'), r.num('through')
                right, wrong = (on, past) if stop else (past, on)
                enough = fired >= (50 if by == 'bullet' else 8) and r.num('inline') == 0
                parts.append((name, NODATA if not enough else NO if wrong > 0 else YES if right >= 0.95 * fired else NODATA, f'{fired:.0f} fired, {on:.0f} on it, {past:.0f} behind it'))
            else:
                passed, into = r.kv.get('passed') == '1', r.num('into')
                if by == 'vehicle' and stop:
                    parts.append(_deep(name, passed, r, *(rows.one('deep', state=s) for s in ('hard', 'stock')), rows.one('layer', state='stock', by=by)))
                    continue
                at = -TOUCH_M <= into <= TOUCH_M
                answer = NODATA if not r.num('parts') > 0 else NO if stop and (passed or into > INTO_M) else YES if (at if stop else passed) else NO if at else NODATA
                over = r.num('up')
                if stop and passed and over > 1:
                    answer = NODATA              # over it, not through it
                parts.append((name, answer, f'passed {passed:d}, their front {into:.2f} m past its face, their feet {over:.1f} m up at most'))
    return _sum('layers', parts)


def _table(probed: Rows) -> Verdict:
    """A2M in the runtime's own launch: rays meet a body of each layer just as the game's layer table has it."""
    seen = [r for r in probed.of('A2M') if {'layer', 'asked', 'hit', 'table'} <= r.kv.keys()]
    if len(seen) < 18:
        return Verdict('table', NODATA, f'{len(seen)} of 18 bodies asked')
    bad = [r for r in seen if int(r.kv['hit'], 16) != int(r.kv['table'], 16) & int(r.kv['asked'], 16)]
    return Verdict('table', _says(not bad), f'{len(seen) - len(bad)} of {len(seen)} bodies as the layer table has them', _matrix(probed))


def _touching(r: Row | None) -> Verdict:
    if r is None or r.num('bodies') != 8 or not r.num('fell') > 0.3:
        return Verdict('touching', NODATA, f'they did not all fall ({r.text})' if r else 'none')
    return Verdict('touching', _says(r.num('rise') <= FALL_M and r.num('aside') <= FALL_M), f'eight let go face to face: {r.kv["rise"]} m up and {r.kv["aside"]} m aside at most in the air')


def _held(tries: list[Row]) -> Verdict:
    said = '; '.join(r.text for r in tries)
    if any(r.num('inside') > 0 for r in tries):
        return Verdict('held', NO, f'a block became a wall with somebody in it ({said})')
    return Verdict('held', YES if any(r.num('held') > 0 for r in tries) else NODATA, said if any(r.num('held') > 0 for r in tries) else f'no block came down on him ({said or "none"})')


def _vista(seen: list[Row], plugin: list[str]) -> Verdict:
    if len(seen) != 2 or not all(r.num('frames') >= 100 for r in seen) or not seen[1].num('taken') > seen[0].num('taken'):
        return Verdict('vista', NODATA, 'not both seen from far off, before and after' if seen else 'none')
    hidden = _uncapped(plugin, seen[0].num('p50'))
    more = seen[1].num('p50') - seen[0].num('p50')
    return Verdict('vista', NODATA, hidden) if hidden else Verdict('vista', _says(more <= VISTA_MS), f'p50 {more:+.2f} ms from 500 m with {seen[1].num("taken") - seen[0].num("taken"):.0f} more damaged')


def _beyond(rows: Rows, photos: dict) -> Verdict:
    """The house behind a tunnel through a damaged building: drawn with the occlusion culling on, and no other picture than with it off."""
    on, off = rows.one('beyond', culling='1'), rows.one('beyond', culling='0')
    box = _box(rows, 'ACC', 'beyond')
    if on is None or off is None or not on.num('clear') >= 9 or not off.num('units') > 0 or box is None or not {'acc-beyond', 'acc-beyond-uncut'} <= photos.keys():
        return Verdict('beyond', NODATA, f'it was not to be seen through the tunnel ({on.text})' if on else 'none')
    off_, on_ = photos['acc-beyond-uncut'], photos['acc-beyond']
    share = changed(off_, relit(on_, off_, box), box)
    if share != share:
        return Verdict('beyond', NODATA, 'the photos cannot be compared')
    again = photos.get('acc-beyond-again')
    raw = f'; before the light is evened out {changed(off_, on_, box):.0%}' + (f', and {changed(again, on_, box):.0%} between the two with it on' if again is not None else '')
    return Verdict('beyond', _says(on.num('units') > 0 and share <= 0.05), f'{on.kv["clear"]} of 45 lines reach it, {on.kv["units"]} draws, {share:.0%} of its picture is other than without the culling{raw}')


TICK_MS, TAKE_MS = 1., 4.                             # docs §9 the game's thread a frame; §4 the first bodies' 3 ms, and one exchange or one more body


def _tick(r: Row) -> list[Part]:
    """What the runtime took of the game's thread. Past the limit by the clock and by the processor's time: ours. By the clock alone: it stood
    without a processor, or for a lock, and which of them cannot be told: no answer."""
    out: list[Part] = []
    for name, kind, most in (('a tick', 'plain', TICK_MS), ('a tick that takes a building over', 'take', TAKE_MS)):
        wall, cpu = r.num(kind), r.num(f'{kind}_cpu')
        said = f'{wall:.2f} ms at worst by the clock, {cpu:.2f} at work, limit {most:.0f}'
        out.append((name, NODATA if not (wall >= 0 and cpu >= 0) else YES if wall <= most else NO if cpu > most else NODATA, said))
    return out


def _sync(r: Row | None, plugin: list[str]) -> Verdict:
    """The collision and the picture are exchanged in one call (`VOXEL shown ... frame=`, the runtime's); the renderer says with which
    frame its draws had the new picture (`VOXEL DRAW ... flip=`). Apart: those two."""
    if r is None or not r.num('taken') > 0:
        return Verdict('sync', NODATA, f'nothing was taken over ({r.text})' if r else 'none')
    if r.num('failed') != 0:
        return Verdict('sync', NO, f'{r.kv["failed"]} surfaces failed ({r.text})')
    log = Rows(plugin, 'VOXEL')
    shown = [x.num('frame') for x in log.of('shown')]
    drawn = [(x.num('frame'), x.num('flip')) for x in log.of('DRAW') if 'flip' in x.kv]
    end = max((f for f, _ in drawn), default=-1)
    apart = [min((flip - f for _, flip in drawn if flip >= f), default=math.inf) for f in shown if f + LATE_FRAMES <= end]
    if not apart:
        return Verdict('sync', NODATA, 'no change of a building with the renderer\'s row after it')
    return _sum('sync', [('together', _says(max(apart) <= LATE_FRAMES), f'{max(apart):.0f} frames apart at most, {len(apart)} changes; {r.text}'), *_tick(r)])


def _stray(rows: Rows) -> Verdict:
    """Nothing is drawn away from the cells it is of: said by the shaders that make the vertices, of every surface built (src/voxel_surface.h kStrayMost)."""
    far, builds = rows.of('stray'), [r for r in rows.of('BUILD') if r.num('done') > 0]
    return Verdict('stray', _says(not far) if builds or far else NODATA, far[0].text if far else f'nothing in {len(builds)} rows of builds')


BROKEN_CELLS = 1000                                   # of a building's cells broken off for good: enough that nobody would believe the bare ground there


def _met(r: Row) -> int:
    """Of the columns under a building, those that have a ground: `ground=known/all`."""
    m = re.match(r'(\d+)/\d+$', r.kv.get('ground', ''))
    return int(m[1]) if m else 0


def _litter(rows: Rows) -> Verdict:
    """What was broken off a building lies on the ground about it, and the ground there is known: by the last account of each building that
    came to rest with much of it gone (src/voxel_yard.cpp `volume`)."""
    last = {r.kv.get('key'): r for r in rows.of('volume') if {'lost', 'litter', 'ground'} <= set(r.kv)}
    broken = [r for r in last.values() if r.num('lost') >= BROKEN_CELLS]
    bad = [r for r in broken if not r.num('litter') > 0 or not _met(r) > 0]
    return Verdict('litter', NODATA if not broken else _says(not bad), (bad or broken)[0].text if broken else f'no building came to rest with {BROKEN_CELLS} cells gone')


def _picture(plugin: list[str]) -> list[Verdict]:
    """The renderer's own rows (src/voxel_render.cpp): every stock draw hidden is drawn again by us, nothing failed, nobody refused."""
    rows = Rows(plugin, 'VOXEL')
    out = []
    draws = [r for r in rows.of('DRAW') if 'hidden' in r.kv]
    bad = [r for r in draws if r.kv['hidden'] != r.kv.get('redrawn') or r.kv.get('ok') != '1' or r.kv.get('faults') != '0' or int(r.kv.get('unserved', '1'), 16)]
    broke = [r for r in rows.of('DRAW') if 'hidden' not in r.kv]
    # What the self-check drew counts against, never for: play has to have shown its own.
    own = Rows(plugin[max((i for i, ln in enumerate(plugin) if 'VXSELF done' in ln), default=-1) + 1:], 'VOXEL')
    served = [r for r in own.of('DRAW') if r.num('hidden') > 0]
    out.append(Verdict('draws', NO, (broke + bad)[0].text) if broke or bad else Verdict('draws', YES if served else NODATA, f'{len(draws)} rows, {len(served)} with damaged buildings in view'))
    blocks = max((r.num('bodies') - r.num('buildings') for r in served), default=0)
    out.append(Verdict('blocks', YES if blocks > 0 else NODATA, f'{blocks:.0f} fallen blocks drawn at once at most' if blocks > 0 else 'no fallen block was ever among the draws'))
    builds = [r for r in rows.of('BUILD') if 'failed' in r.kv]
    failed = [r for r in builds if r.kv['failed'] != '0' or r.kv.get('refused') != '0']
    out.append(Verdict('builds', NODATA, 'none') if not builds else Verdict('builds', _says(not failed), failed[0].text if failed else f'{len(builds)} rows, none failed'))
    out.append(_stray(rows))
    off = _off(plugin)
    refused = [ln[ln.index('VOXEL '):] for ln in plugin if re.search(r'VOXEL (MODEL|BUILDING|FRACTURE|off|given back|refused|worker|lost)\b(?! read| put off)', ln)
               and ('VOXEL off:' not in ln or ln == off)]
    out.append(Verdict('refused', _says(not refused) if builds or refused else NODATA, '; '.join(dict.fromkeys(refused)) or 'nobody'))
    return out


def _acc(rows: Rows, photos: dict, plugin: list[str], peers: list[list[str]], probed: Rows) -> list[Verdict]:
    def find(item: str, *words: str, **kv: str) -> Row | None:
        return rows.one(item, *words, **kv)
    out = []
    out += _ways(rows)
    out.append(_takeover(rows))
    out.append(_numbers(probed, plugin))
    r = next((x for x in rows.of('idle') if 'tick_p95' in x.kv), None)
    out.append(Verdict('idle', NODATA, 'none') if r is None else
               Verdict('idle', NO, f'the runtime was off, its cost says nothing: {_off(plugin)}') if _off(plugin) else
               Verdict('idle', _says(r.num('tick_p95') <= IDLE_MS and r.num('taken') == 0) if r.num('ticks') >= 100 else NODATA,
                       f'{r.kv["tick_p95"]} ms for 95 of 100 ticks with nothing damaged, limit {IDLE_MS}; {r.kv.get("tick_worst")} at worst (the clock runs on while another program has the core)'))
    out.append(_grid_rays('rays', find('rays', when='fresh')))
    out.append(_seams(rows))
    out.append(_moved(rows))
    out.append(_gap(find('gap')))
    out.append(_depth(rows, 'picture', ('whole', 'holed')))
    out.append(_depth(rows, 'fallen', ('fallen', 'heap')))
    out += _heap(find('heap'), rows.of('tread'), plugin)
    for who in ('person', 'vehicle'):
        whole, holed = find(who, wall='whole'), find(who, wall='holed')
        if whole is None or not whole.num('taken') >= 2:             # either's building, before they set off
            out.append(Verdict(who, NODATA, f'the wall was still the stock\'s ({whole.text})' if whole else 'none'))
            continue
        at = _as_the_stock(whole, find('stock')) if who == 'vehicle' else [_pressed('at the wall', whole, whole.num('into'))]
        out.append(_sum(who, [*at, _all_through(holed, at[0][1] != NODATA)]))
        out[-1].facts += [r.text for kind in ('ram', 'part') for r in rows.of(kind)] if who == 'vehicle' else []
    out.append(_sum('bullets', [_bullets(find('bullets', at='wall'), 'at the wall', 'on_block', True), _bullets(find('bullets', at='hole'), 'at the hole', 'on_block', False)]))
    out.append(_slots(find('bullets', at='wall'), probed))
    out.append(_layers(rows))
    out.append(_table(probed))
    out.append(_touching(find('touching')))
    out.append(_held(rows.of('under')))
    r = next((x for x in rows.of('fall') if 'rise' in x.kv), None)
    if r is None or not r.num('taken') > 0 or not r.num('seen') > 0 or r.num('rise') < -900:
        out.append(Verdict('fall', NODATA, f'nothing fell ({r.text})' if r else 'none'))
    else:
        out.append(Verdict('fall', _says(r.num('rise') <= FALL_M and r.num('moving') == 0), f'{r.kv["rise"]} m over the top before, {r.kv["moving"]} of its own still moving'))
    out.append(_settled([x for x in rows.of('settled') if 'lying' in x.kv]))
    out.append(_sync(next((x for x in rows.of('sync') if 'failed' in x.kv), None), plugin))
    r = next((x for x in rows.of('ten') if 'base_p95' in x.kv), None)
    hidden = _uncapped(plugin, r.num('base_p50')) if r else 'none'
    if r is None or hidden or not r.num('base_frames') >= 100:
        out.append(Verdict('ten', NODATA, hidden or 'too few frames'))
    else:
        out.append(_ten(rows, r))
    out.append(_vista(rows.of('vista'), plugin))
    out.append(_beyond(rows, photos))
    out.append(_marks(rows, photos, plugin))
    out += _picture(plugin)
    mine, bad, again = ledger(plugin)
    lost = [why for why in ('reload',) if not again.get(why)]
    said = f'{len(mine)} states, said again the same after {again.get("reload", 0)} reloads and {again.get("origin", 0)} moves of the origin'
    out.append(Verdict('kept', NO, '; '.join(bad)) if bad else Verdict('kept', NODATA if lost else YES, (f'never put to the test by: {", ".join(lost)}; ' if lost else '') + said))
    others = [ledger(p) for p in peers]
    if not others or not mine or not all(o for o, _, _ in others):
        out.append(Verdict('room', NODATA, 'no other machine\'s log with ledger rows (--peer)'))
    else:
        apart = [f'{k[0]} seq {k[1]}: {h} and {o[k]}' for o, _, _ in others for k, h in mine.items() if o.get(k, h) != h] + [b for _, p, _ in others for b in p]
        shared = min(len(mine.keys() & o.keys()) for o, _, _ in others)
        lost = [k for o, _, _ in others for k in _last(mine).items() if o.get(k) is None]
        out.append(Verdict('room', NODATA, 'the logs share no state') if not shared else
                   Verdict('room', _says(not apart and not lost), '; '.join(apart) or (f'{len(lost)} buildings end at another state' if lost else f'{shared} states alike')))
    off, on, box = photos.get('acc-before'), photos.get('acc-after'), _box(rows, 'ACC', 'fronts')
    share = right_angles(off, on, box) if off is not None and on is not None and box else float('nan')
    out.append(Verdict('look', NODATA, 'no broken edges on the photos') if share != share else
               Verdict('look', _says(share <= EDGES_MOST), f'{share:.2f} of the new edges are upright or level, limit {EDGES_MOST} (a staircase of cells: 0.7 and more)'))
    return out + [Verdict(k, NODATA, v) for k, v in NOT_HERE.items()]


HULL_MORE_M = 0.1                                     # and its hull, at the worst of the tries at each: what INTO_M leaves a wall nobody measured first
MORE_M = 0.2                                          # what a vehicle's gun may get further into our wall than into the stock's: two runs at one wall are not one


def _as_the_stock(ours: Row, stock: Row | None) -> list[Part]:
    """The vehicle at our wall against the same one at the same wall while it was the stock's: how far it gets in while it is held at its
    speed, and what of it is still in a second after nothing drives it. No absolute limit: set to 7 m/s every tick it is 0.7 m in the
    stock's wall too (2026-12-23), which says how the probe drives and nothing of the wall. The hull, and what is not (a gun on its hinge)."""
    names = 'the hull, as at the stock\'s wall', 'the rest of it, as at the stock\'s wall'
    if stock is None or not stock.num('parts') > 0 or stock.kv.get('ours') != '0' or not stock.num('into') >= -TOUCH_M or not stock.num('tries') >= 3:
        return [(n, NODATA, f'no measure of the stock\'s ({stock.text})' if stock else 'none') for n in names]
    out: list[Part] = []
    for name, keys, more in zip(names, (('into', 'stay'), ('rest', 'stay_rest')), (HULL_MORE_M, MORE_M)):
        both = [(ours.num(k), stock.num(k)) for k in keys]
        said = f'{both[0][0]:+.2f} m in, the stock\'s lets it {both[0][1]:+.2f}; let go {both[1][0]:+.2f}, the stock\'s {both[1][1]:+.2f}'
        if not all(abs(v) < 900 for b in both for v in b) or not ours.num('parts') > 0 or not ours.num('tries') >= 3:
            out.append((name, NODATA, ours.text))
        elif name == names[0] and both[0][0] < -TOUCH_M:
            out.append((name, NODATA, f'never touched it ({said})'))
        else:
            out.append((name, _says(all(o <= max(s, 0) + more for o, s in both)), said))
    return out


def _all_through(r: Row | None, touched: bool) -> Part:
    """Through is their trailing edge past the wall's inner side (`trail` and `deep`, m from its face); not through is a NO only
    when the way was free as far as that needs: open by the grids, no fallen block in it (`clear`)."""
    name = 'through the hole'
    if r is None:
        return name, NODATA, 'none'
    if r.kv.get('passed') == '1' and r.num('trail') > r.num('deep'):
        return name, YES, f'the whole of them, {r.kv["trail"]} m past the face'
    if r.kv.get('clear') != '1':
        return name, NODATA, f'something else stood in the way ({r.text})'
    return (name, NO, f'stopped ({r.text})') if touched else (name, NODATA, 'it never got to the whole wall either')


HANGS_M = 0.25                                        # half a cell: what a pose is told in and a broken underside may leave


def _settled(rows: list[Row]) -> Verdict:
    """voxel_collision.h: a block that has come to rest is met by the next one of its building. A row a place it was let go over: another only
    after it slid off the one before."""
    if not rows or not rows[-1].num('lying') > 0:
        return Verdict('settled', NODATA, 'none came to rest as a body' if rows else 'none')
    for r in rows:
        if r.num('hangs') > HANGS_M:
            return Verdict('settled', NO, f'the one that lies there has nothing under it for {r.kv["hangs"]} m ({r.text})')
    got = [(*_trodden(r, 'on', 'the next block'), r) for r in rows]
    answer = next((a for a in (NO, YES) if any(g[0] == a for g in got)), NODATA)
    if answer == YES and not rows[-1].num('hangs') >= 0:
        return Verdict('settled', NODATA, f'whether what lies there has anything under it was not measured ({rows[-1].text})')
    return Verdict('settled', answer, next(f'{why} ({r.text})' for a, why, r in reversed(got) if a == answer))


def _last(states: dict[tuple[str, str], str]) -> dict[str, str]:
    out: dict[str, str] = {}
    for key, seq in states:
        if key not in out or int(seq) > int(out[key]):
            out[key] = seq
    return out


def acceptance(lines: list[str], photos: dict[str, np.ndarray], plugin: list[str], peers: list[list[str]] = ()) -> list[Verdict]:
    """`lines`: the autopilot's; `plugin`: this machine's EDF6VehicleCrew.log rows; `peers`: the other machines' of the same room."""
    got = _acc(Rows([ln.replace('VXPROBE ACC box', 'VXACC ACC box') for ln in lines], 'VXACC'), photos, plugin, list(peers), Rows(lines, 'VXPROBE'))
    valid = world_filter(plugin)
    if valid.answer != YES:
        got = [Verdict(v.item, NODATA, f'void without the world\'s collision filter: {v.why}', v.facts, v.parts) for v in got]
    return [valid, *self_check(plugin), *got]


CITY_ITEMS = ('script', 'stocks', 'whole', 'hole', 'fall', 'rail')   # voxel_probe.cpp kCityItems
CITY_IN = 0.95                                        # of the map's buildings with voxels: found by their numbers as the mission begins


def _ground(plugin: list[str]) -> Verdict:
    """What the ground is of there (Mods/MAP/<map>.DESTRUCT): with none that the plugin reads nothing lies on it, and all that is said of
    litter and of what is sunk in it says nothing (city11: an older one was there, of the game's own installation). That it can be read is not
    enough: it has to have ground that is dug, and what broke has to have met some (city12: read, 0 pieces and 0 model blocks)."""
    said = [ln for ln in plugin if 'TERRAINDIG map ' in ln]
    if not said:
        return Verdict('ground', NODATA, 'the plugin never spoke of it')
    text = said[-1][said[-1].index('TERRAINDIG'):]
    m = re.search(r': (\d+) FMB pieces \(.*?\), (\d+) model blocks \(.*?\), (\d+) placements, hash', text)
    if m is None or int(m[1]) + int(m[2]) == 0 or int(m[3]) == 0:
        return Verdict('ground', NO, text)
    under = [r for r in Rows(plugin, 'VOXEL').of('volume') if 'ground' in r.kv]
    met = max(under, key=_met, default=None)
    return Verdict('ground', NODATA if met is None else _says(_met(met) > 0), f'{text}; ' + (met.text if met else 'no building came to rest on it'))


def _city_loaded(plugin: list[str]) -> Verdict:
    """The map's buildings found by their numbers, and each what was baked (src/voxel_city.cpp)."""
    said = [m for ln in plugin if (m := re.search(r'VOXEL CITY map=(\S+) rows=(\d+) in=(\d+) absent=(\d+) other=(\d+) none=(\d+) odd=(\d+)', ln))]
    if not said:
        return Verdict('loaded', NODATA, next((ln for ln in plugin if 'VOXEL CITY' in ln), 'the plugin never spoke of the map'))
    rows, in_, _, other, none, odd = (int(v) for v in said[0].groups()[1:])
    return Verdict('loaded', _says(rows > none and in_ >= CITY_IN * (rows - none) and not other and not odd), said[0][0])


def _city_frames(rows: Rows, plugin: list[str], what: str) -> Verdict:
    """As `ten`, by the same measure: a city's run has two of them, each with its own rows after its head."""
    name = f'frames.{what}'
    k = next((i for i, r in enumerate(rows.all) if r.words[:1] == ['ten'] and r.kv.get('what') == what and 'base_p95' in r.kv), None)
    if k is None:
        return Verdict(name, NODATA, 'none')
    own, locks = Rows([], ''), []
    for r in rows.all[k + 1:]:
        if r.words[:1] in (['long'], ['late'], ['others']) or r.words[:1] == ['ten'] and 'kind' in r.kv:
            own.all.append(r)
        elif r.words[:1] == ['stuck']:                # whose lock the two threads stood at (voxel_probe.cpp SeeStuck)
            locks.append(r.text)
        else:
            break
    r = rows.all[k]
    hidden = _uncapped(plugin, r.num('base_p50'))
    if hidden or not r.num('base_frames') >= 100:
        return Verdict(name, NODATA, hidden or 'too few frames', [r.text])
    v = _ten(own, r)
    return replace(v, item=name, facts=[*(v.facts or [x.text for x in own.all]), *locks])


TONE_POINTS, TONE_MOST = 40, 1.0
# What a shadow leaves of a break, against a break the sun reaches that looks the same way. Of all else in the photo of Prague of 2026-12-24 it
# leaves 0.19 (tiles), 0.30 (the pavement), 0.38 (earth), 0.45 at most (a wall); 1 would be one that no shadow falls on.
TONE_SHADE = 0.6


def _tone(rows: Rows, photo: np.ndarray | None) -> Verdict:
    """The breaks against the building's own faces that look the same way and have the same light, the sun's or a shadow, by the photo from
    where the probe says which is where: never the lighter of the two, by the upper quartiles, linear. And a break in a shadow against one
    the sun reaches: a shadow falls on it as on anything (TONE_SHADE)."""
    if photo is None:
        return Verdict('tone', NODATA, 'no photo city-hole')
    h, w = photo.shape[:2]
    light: dict[tuple[str, str, str], list[float]] = {}
    for r in rows.of('tone'):
        for at in filter(None, r.kv.get('at', '').split(',')):
            x, y = (float(v) for v in at.split(':'))
            i, j = min(int(y * h), h - 1), min(int(x * w), w - 1)
            near = photo[max(i - 1, 0):i + 2, max(j - 1, 0):j + 2].reshape(-1, 3).astype(np.float64) / 255
            light.setdefault((r.kv.get('of', ''), r.kv.get('way', ''), r.kv.get('lit', '')), []).append(float((near ** 2.2).mean(axis=0) @ (0.2126, 0.7152, 0.0722)))
    enough = {k: v for k, v in light.items() if len(v) >= TONE_POINTS and k[2] in ('0', '1')}
    both = [(np.percentile(v, 75), np.percentile(enough['own', way, lit], 75), way, lit) for (of, way, lit), v in enough.items() if of == 'break' and ('own', way, lit) in enough]
    shade = [(float(np.median(v)), float(np.median(enough['break', way, '1'])), way) for (of, way, lit), v in enough.items() if of == 'break' and lit == '0' and ('break', way, '1') in enough]
    facts = [r.text for r in rows.of('light')] + [f'{" ".join(k)}: {len(v)} places, {np.median(v):.3f}, {np.percentile(v, 75):.3f}' for k, v in sorted(light.items())]
    said = ''
    if shade:
        dark, bright, at = max(shade, key=lambda t: t[0] / max(t[1], 1e-6))
        said = f'; a shadow leaves {dark / max(bright, 1e-6):.2f} of a break ({dark:.3f}, {bright:.3f}, way={at}), limit {TONE_SHADE}'
        if dark > TONE_SHADE * bright:
            return Verdict('tone', NO, f'no shadow falls on a break{said}', facts)
    if not shade:
        said = f'; no way that {TONE_POINTS} places on a break in the sun and {TONE_POINTS} in a shadow both look: whether a shadow falls on one is not known'
    if not both:
        return Verdict('tone', NODATA, f'no way and light that {TONE_POINTS} places on a break and {TONE_POINTS} of its own have{said}', facts)
    a, b, way, lit = max(both, key=lambda t: t[0] / max(t[1], 1e-6))
    return Verdict('tone', NO if a > TONE_MOST * b else YES if shade else NODATA, f'a break is {a / max(b, 1e-6):.2f} as light as its own faces that way in the same light ({a:.3f}, {b:.3f}, way={way}, lit={lit}, {len(both)} pairs), limit {TONE_MOST}{said}', facts)


def _fact(rows: Rows, probed: Rows, item: str, row: str, *need: str) -> tuple[Row | None, str]:
    """The row, when all of it is there; and why it says nothing."""
    r = next((x for x in rows.of(row) if set(need) <= set(x.kv)), None)
    fate = probed.fate(item)
    return (None, fate) if fate else (r, 'none' if r is None else r.text)


def _void(out: list[Verdict]) -> list[Verdict]:
    """Nothing counts without the world's collision filter, which the first of them is."""
    if out[0].answer == YES:
        return out
    return [out[0], *(Verdict(v.item, NODATA, f'void without the world\'s collision filter: {v.why}', v.facts, v.parts) for v in out[1:])]


def _kept_on(plugin: list[str], ends: bool = True, tail: list[str] | None = None) -> Verdict:
    """`tail`: what the runtime said after a stage's own rows, till its world had gone."""
    off = _off(plugin, ends) or _off(tail or [])
    refused = [ln for ln in [*plugin, *(tail or [])] if 'VOXEL BUILDING refused' in ln or 'VOXEL MODEL refused' in ln]
    return Verdict('kept', _says(not off and not refused), off or (refused[0] if refused else 'the runtime stayed on and refused no building'), refused[:12])


def _pixels(name: str, acc: Rows, stage: str, ats: tuple[str, ...], fate: str | None) -> Verdict:
    """A broken building's picture against the rays, both ways, from each of the places."""
    seen: list[Part] = []
    for at in ats:
        d = next((x for x in acc.of('depth') if x.kv.get('stage') == stage and x.kv.get('at') == at), None)
        if d is None or not {'flat', 'rough', 'bare', 'ghost'} <= set(d.kv):
            seen.append((at, NODATA, d.text if d else 'none'))
            continue
        for kind, limit, most, least in (('flat', FLAT_M, FLAT_MOST_M, 100), ('rough', BREAK_M, BREAK_MOST_M, 20)):
            n, p99, worst = (d.num(k) for k in (kind, f'{kind}_p99', f'{kind}_worst'))
            says = NO if n and worst > most else NODATA if not n >= least else _says(p99 <= limit)
            seen.append((f'{at}, {kind}', says, f'{d.kv[kind]} pixels, p99 {p99:.3f} m of {limit}, worst {worst:.3f} of {most}'))
        seen.append((f'{at}, both ways', _says(d.num('bare') == 0 and d.num('ghost') == 0), f'{d.kv["bare"]} seen and not met, {d.kv["ghost"]} met and not seen'))
    v = _sum(name, seen)
    v.facts += [x.text for x in acc.of('pixel') if x.kv.get('stage') == stage]
    return v if any(a == NO for _, a, _ in seen) or not fate else Verdict(name, NODATA, fate or '', v.facts, v.parts)


def _broken(rows: Rows, acc: Rows, probed: Rows, plugin: list[str], photos: dict[str, np.ndarray]) -> list[Verdict]:
    """What voxel_probe.cpp CityHole and CityFall saw of a building with a hole and of one brought down, a map's own or a place's."""
    out = []
    r, why = _fact(rows, probed, 'hole', 'take', 'stood', 'rays', 'missed')
    out.append(Verdict('taken', NODATA if r is None else _says(r.kv['stood'] == '1'), why))
    out.append(Verdict('gap', NODATA if r is None or r.kv['stood'] != '1' or r.num('rays') < 20 else _says(r.num('missed') == 0), why))
    # the whole one is the stock's own, picture and collision: asked only for what stands before it
    out.append(_pixels('picture', acc, 'holed', SEEN_FROM, probed.fate('hole')))
    out.append(_stray(Rows(plugin, 'VOXEL')))
    out.append(_tone(rows, photos.get('city-hole')))
    out.append(_litter(Rows(plugin, 'VOXEL')))
    r, why = _fact(rows, probed, 'fall', 'fall', 'down', 'moving', 'still', 'sunk')
    out.append(Verdict('fall', NODATA if r is None else _says(r.num('down') > 0 and r.num('moving') > 0 and r.kv['still'] == '1' and r.kv['sunk'] == '0'), why, [x.text for x in rows.of('block')]))
    return out


RAIL_SUNK_M, RAIL_NEAR_M, RAIL_SEEN = .15, .35, 100   # how deep in its top his feet may be, how near it he must have come; ticks he was looked at


def _rail(rows: Rows, probed: Rows) -> Verdict:
    """Bars a hand wide beside a hole (voxel_probe.cpp CityRail): each stops a round, none does between them, nobody gets through them or sinks
    into them. They are chosen from what is drawn (voxel_city_run.py rail_of). Of the untouched building it is the stock's own collision, which is
    said and not judged: of no. 336 of NW_KITAGUNICITY its mesh (sk_bd1020_d01) has the hand rail and the floor's edge and none of the bars, sheets
    without thickness that whoever is set to 3 m/s on every tick is pushed through in a second or two."""
    fate = probed.fate('rail')
    met = {r.kv['when']: r for r in rows.of('rail') if 'when' in r.kv}
    facts = [r.text for r in rows.of('rail')]
    r = met.get('holed')
    if fate or r is None or not {'ours', 'bars', 'hit', 'top', 'gaps', 'shut', 'told', 'seen', 'foot', 'reach', 'low', 'over', 'sunk'} <= set(r.kv):
        return Verdict('rail', NODATA, fate or (facts[-1] if facts else 'none'), facts)
    wrong = [why for bad, why in ((r.num('hit') < r.num('bars'), 'a bar is not met'), (r.num('top') < r.num('bars'), 'what is over a bar is not met'), (r.num('shut') > 0, 'something is met between two'), (r.num('seen') > 0 and (r.num('reach') > 0 or r.num('low') < -.5), 'he got through'),
                                  (r.num('over') > 0 and r.num('sunk') > RAIL_SUNK_M, 'he sank into its top')) if bad]
    if r.kv['ours'] != '1' or not r.num('bars') or 'whole' not in met:
        return Verdict('rail', NODATA, f'not asked of ours ({r.text})', facts)
    if wrong:
        return Verdict('rail', NO, f'{", ".join(wrong)} ({r.text})', facts)
    if not r.num('told') or r.num('seen') < RAIL_SEEN or r.num('reach') < -r.num('foot') - RAIL_NEAR_M or r.num('over') < 3:
        return Verdict('rail', NODATA, f'he was not at them, or not on them ({r.text})', facts)
    return Verdict('rail', YES, r.text, facts)


def city(lines: list[str], plugin: list[str], photos: dict[str, np.ndarray] | None = None) -> list[Verdict]:
    """tests/autopilot/voxel_city_run.py. `lines`: the autopilot's; `plugin`: EDF6VehicleCrew.log's rows."""
    rows, acc, probed = Rows(lines, 'VXCITY'), Rows(lines, 'VXACC'), Rows(lines, 'VXPROBE')

    def fact(item: str, row: str, *need: str) -> tuple[Row | None, str]:
        return _fact(rows, probed, item, row, *need)

    out = [world_filter(plugin), _city_loaded(plugin), _ground(plugin), _kept_on(plugin), *_broken(rows, acc, probed, plugin, photos or {})]
    r, why = fact('fall', 'sum', 'taken', 'failed', 'plain', 'plain_cpu', 'take', 'take_cpu')
    out.append(_sync(r, plugin) if r else Verdict('sync', NODATA, why))
    out += [_city_frames(acc, plugin, 'take'), _city_frames(acc, plugin, 'fall')]
    r, why = fact('script', 'razed', 'stood', 'held', 'down', 'gone', 'pile', 'whole_voxels')
    # It must have stood as ours before the script came, which says so by the untouched one: what fell at another time is not its doing.
    ours = r is not None and r.num('stood') > 0 and r.num('held') >= 0.6 and r.num('stood') + 180 <= r.num('gone')
    own = ours and r is not None and abs(r.num('down') - r.num('gone')) <= 300
    # Its blocks count too: cut loose and left standing on each other they are as high as the building was.
    stands = ours and r is not None and (r.kv['down'] == '0' or r.num('pile') > PILE)
    out.append(Verdict('razed.ours', NO if stands else YES if own else NODATA, why, [x.text for x in rows.of('left')]))
    out.append(Verdict('razed.whole', NODATA if r is None else _says(r.num('gone') > 0 and r.kv['whole_voxels'] == '0'), why))
    r, why = fact('stocks', 'stock', 'told', 'gone', 'voxels')
    out.append(Verdict('stock', NODATA if r is None or not r.num('told') else _says(r.kv['gone'] == '1' and r.kv['voxels'] == '0'), why))
    out += [_rail(rows, probed), _numbers(probed, plugin)]
    out = _void(out)
    said = rows.of('sum') + acc.of('heard') + Rows(plugin, 'VOXEL').of('volume')
    return [*out, Verdict('break', NODATA, 'the edges of a break: judged where one is looked at square on (voxel_run.py look); photos city-whole, city-hole, city-fall-before, city-fall', [x.text for x in said])]


# ---- the big world (tests/autopilot/bigworld_voxel.py) ----
FAR_PIXELS, FAR_SHARE = 20, 0.1                       # of the untouched building's upper half far off; what may be drawn anew of the felled one's, of that
KEPT_RAYS, KEPT_TORN, KEPT_SAME = 300, 20, 0.99       # rays at the broken one; that met a break; whose Havok answer is the grids'
GPU_MB, CPU_MB_EACH = 384., 8.                        # docs/plan-2026-12-22-voxel-buildings.md §9


def _memory(r: Row | None) -> Verdict:
    if r is None or not r.num('taken') > 0:
        return Verdict('memory', NODATA, r.text if r else 'none')
    most = CPU_MB_EACH * r.num('taken')
    return Verdict('memory', _says(r.num('gpu_mb') <= GPU_MB and r.num('cpu_mb') <= most), f'{r.kv["gpu_mb"]} MB of the card, limit {GPU_MB:.0f}; {r.kv["cpu_mb"]} MB, limit {most:.0f} for {r.kv["taken"]} taken over')


def _stayed(gone: Row | None, why: str, plugin: list[str]) -> Verdict:
    """The blocks round a place's middle are never let go (streamworld_logic.h AppendCore), and the three stand on those: 3.6 km off they are all
    there, the ledger has one word for each state, and that one let go comes back as it was is not shown here at all: `reload`, which the stage
    voxelshift of the same run answers (its field is left and come back to). One that did go must have been taken up again."""
    _, bad, again = ledger(plugin)
    if bad:
        return Verdict('ledger', NO, bad[0], bad[:12])
    if gone is None:
        return Verdict('ledger', NODATA, why)
    stayed = gone.kv['holed'] == gone.kv['felled'] == '1'
    if stayed and not again.get('reload'):
        return Verdict('reload', NODATA, f'both stayed as he was gone, nothing was taken up again: asked of by voxelshift ({gone.text})')
    return Verdict('ledger', _says(True) if again.get('reload') else NODATA, f'{"both stayed" if stayed else "not both stayed"} as he was gone, {again.get("reload", 0)} times a state was taken up again; none is said to be two ({gone.text})')


def _again(plugin: list[str]) -> Verdict:
    """What was broken comes back as the state it was let go in: the runtime's own ledger."""
    _, bad, again = ledger(plugin)
    said = ', '.join(f'{n} times by {why}' for why, n in sorted(again.items())) or 'no state was taken up again'
    return Verdict('ledger', NO if bad else _says(True) if again.get('reload') else NODATA, bad[0] if bad else said, bad[:12])


def world(lines: list[str], plugin: list[str], photos: dict[str, np.ndarray] | None = None, tail: list[str] | None = None) -> list[Verdict]:
    """A real place's generated buildings (voxel_probe.cpp kWorldItems): one holed and one felled as in a city, then seen from where they are
    drawn merged, and once more when they have been put up again."""
    rows, far, acc, probed = Rows(lines, 'VXCITY'), Rows(lines, 'VXWORLD'), Rows(lines, 'VXACC'), Rows(lines, 'VXPROBE')
    out = [world_filter(plugin), _kept_on(plugin, ends=False, tail=tail), *_broken(rows, acc, probed, plugin, photos or {})]
    total, why = _fact(far, probed, 'far', 'sum', 'taken', 'failed', 'plain', 'plain_cpu', 'take', 'take_cpu', 'cpu_mb', 'gpu_mb')
    out.append(_sync(total, plugin) if total else Verdict('sync', NODATA, why))
    out += [_memory(total), _city_frames(acc, plugin, 'take'), _city_frames(acc, plugin, 'fall')]

    away, why = _fact(far, probed, 'far', 'away', 'apart')
    felled, apart = (next((r for r in far.of('far') if r.kv.get('building') == k and 'upper' in r.kv), None) for k in ('1', '2'))
    if away is None or away.kv['apart'] != '0' or felled is None or 'new' not in felled.kv or apart is None or apart.num('upper') < FAR_PIXELS:
        said = why if away is None or away.kv['apart'] != '0' else '; '.join(r.text for r in far.of('far')) or 'no picture'
        out.append(Verdict('far', NODATA, said))
    else:
        out.append(Verdict('far', _says(felled.num('new') <= FAR_SHARE * apart.num('upper')), f'where the felled one\'s upper half was, {felled.kv["new"]} pixels are drawn that were not as it had just fallen ({felled.kv["upper"]} in all), of the untouched one\'s {apart.kv["upper"]}'))
    r, why = _fact(far, probed, 'far', 'kept', 'rays', 'kept', 'same', 'torn', 'up', 'was', 'apart', 'apart_was', 'apart_ours')
    if r is None or r.num('rays') < KEPT_RAYS or r.num('torn') < KEPT_TORN:
        out.append(Verdict('back', NODATA, why))
    else:
        out.append(Verdict('back', _says(r.num('kept') == r.num('rays') and r.num('same') >= KEPT_SAME * r.num('rays') and r.num('up') <= r.num('was') + 0.05
                                         and r.num('apart') >= 0.95 * r.num('apart_was') and r.kv['apart_ours'] == '0'), why))
    out.append(_pixels('picture.back', acc, 'back', SEEN_FROM[:2], probed.fate('far')))
    gone, why = _fact(far, probed, 'far', 'gone', 'holed', 'felled')
    out += [_stayed(gone, why, plugin), _numbers(probed, plugin)]
    said = rows.of('sum') + far.of('sum') + acc.of('heard') + Rows(plugin, 'VOXEL').of('volume')
    return [*_void(out), Verdict('break', NODATA, 'the edges of a break: judged where one is looked at square on (voxel_run.py look); photos city-whole, city-hole, city-fall, world-near-felled, world-far-felled, world-far-apart, world-back', [x.text for x in said])]


SHIFT_APART_M = 0.6                                   # a block falls for a tick between the two askings: 25 m/s and a little


def world_shift(lines: list[str], plugin: list[str], photos: dict[str, np.ndarray] | None = None, tail: list[str] | None = None) -> list[Verdict]:
    """The room's origin moved with blocks in the air, and the field left and come back to (voxel_probe.cpp AccShift)."""
    rows, acc, probed = Rows(lines, 'VXSHIFT'), Rows(lines, 'VXACC'), Rows(lines, 'VXPROBE')
    out = [world_filter(plugin), _kept_on(plugin, ends=False, tail=tail)]
    # It is flown again when nothing was in the air: each time counts against it, one with something in the air for it.
    _, why = _fact(rows, probed, 'shift', 'moved', 'epoch', 'was', 'moving', 'kept', 'apart')
    tries = [x for x in rows.of('moved') if {'epoch', 'was', 'moving', 'kept', 'apart'} <= set(x.kv) and x.num('epoch') > x.num('was')]
    lost = [x for x in tries if x.num('kept') != x.num('moving') or not x.num('apart') <= SHIFT_APART_M]
    air = [x for x in tries if x.num('moving') > 0]
    if lost or air and not probed.fate('shift'):
        r = (lost or air)[-1]
        out.append(Verdict('falling', _says(not lost), f'{r.kv["kept"]} of {r.kv["moving"]} blocks in the air went with it, {r.kv["apart"]} m at most from where they were due, limit {SHIFT_APART_M}; the origin moved {len(tries)} times', [x.text for x in tries]))
    else:
        none = next((x.text for x in rows.of('none')), why)
        out.append(Verdict('falling', NODATA, f'no block was in the air as the origin moved: {tries[-1].text if tries else none}'))
    for when in ('shifted', 'back'):
        got = [_grid_rays(f'rays.{when}', x) for x in acc.of('rays') if x.kv.get('when') == when] or [_grid_rays(f'rays.{when}', None)]
        out.append(next((v for v in got if v.answer == NO), got[-1]))
    r, why = _fact(rows, probed, 'shift', 'lies', 'bodies', 'sunk', 'moving', 'ours')
    out.append(Verdict('lies', NODATA if r is None or r.num('bodies') == 0 else _says(r.kv['sunk'] == '0' and r.kv['moving'] == '0' and r.kv['ours'] == '1'), why))
    out.append(_pixels('picture', acc, 'holed', SEEN_FROM, probed.fate('shift')))
    r, why = _fact(rows, probed, 'shift', 'sum', 'taken', 'failed', 'plain', 'plain_cpu', 'take', 'take_cpu', 'cpu_mb', 'gpu_mb')
    out += [_sync(r, plugin) if r else Verdict('sync', NODATA, why), _memory(r), _again(plugin), _numbers(probed, plugin)]
    return [*_void(out), Verdict('break', NODATA, 'the edges of a break: judged where one is looked at square on (voxel_run.py look); photo shift-back', [x.text for x in rows.all if x.words[:1] == ['sum']])]


def accepted(verdicts: list[Verdict]) -> bool:
    return bool(verdicts) and all(v.answer == YES for v in verdicts)


def conclude(verdicts: list[Verdict], peers: bool, broke: list[str] | tuple = (), left: list[str] | tuple = ()) -> tuple[int, str]:
    """The acceptance's exit code and last line. What nothing here measures (NOT_HERE; the room, when no other machine's log was
    given) and what another run has to show (ELSEWHERE) count neither way; all the rest must be YES. `broke`: why the launch
    did not run to its end; `left`: what was not put back."""
    counted = [v for v in verdicts if v.item not in NOT_HERE and v.item not in ELSEWHERE and (v.item != 'room' or peers)]
    passed = not broke and not left and accepted(counted)
    how = ([f'启动中断（{"; ".join(broke)}）'] if broke else []) + ([f'未全部还原（{"; ".join(left)}）'] if left else [])
    red = how + [f'{v.item} {v.answer}' for v in counted if v.answer != YES] or ['没有任何判定']
    said = 'PASS（仅限这里量得到的）' if passed else f'FAIL：{", ".join(red)}'
    return 0 if passed else 1, said
