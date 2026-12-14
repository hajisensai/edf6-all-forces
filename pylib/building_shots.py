"""The orientation shots of generated buildings, judged (src/streamworld_objects.cpp Request::shot; docs/streamworld-buildings.md):
the probe lays a row of a pack's models, each turned its own yaw, surveys each slot with down rays (a character a ray:
streamworld_objects_logic.h SurveyChar) and photographs it from a fixed view (ShotView: from the south and above, the
screen's right world +x) once empty, once built and (building 0) once hit. This module reads that back and asks, per
slot, which way the game put the model: every turn / mirror of the model's local frame (the dihedral group of the square
times the yaw's sign) is laid out the way it would land, and scored against

  * the survey (collision): the cells a ray found over 1.5 m against the cells the hypothesis covers (IoU);
  * the photos (render): the pixels the built photo changed from the empty one against the hypothesis's silhouette
    projected through the logged view-projection (IoU).

The expected frame (pylib/building_gen.py): local (x, z) turned by R_y(yaw) as rows (cos, 0, -sin), (sin, 0, cos), i.e.
world = (c x + s z, -s x + c z) (0x1169B0's record rotation). Verdict `ok`: that hypothesis scores best on every slot by
MARGIN; else the winning hypothesis is named. No game here: the run script (tests/autopilot/streamworld_objects_run.py
--shots) passes the log rows, the photos and the pack.
"""
from __future__ import annotations

import math
import os
import re
from dataclasses import dataclass, field

import numpy as np

OCCUPIED_M = 1.5       # a survey cell over this is a building (the ground and its 1 m skirt below it)
DIFF_LEVEL = 40        # a pixel changed: its largest channel difference over this (0..255)
MARGIN = 0.05          # the expected hypothesis must beat the next best by this much IoU
TIE = 0.01             # hypotheses this close to the best tie with it (a symmetric model's own turns)
DIGITS = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz'

# The dihedral group of the square on local (x, z): name -> 2x2 acting on column vectors (x, z).
D4 = {
    'id': ((1, 0), (0, 1)), 'rot90': ((0, -1), (1, 0)), 'rot180': ((-1, 0), (0, -1)), 'rot270': ((0, 1), (-1, 0)),
    'flip_x': ((-1, 0), (0, 1)), 'flip_z': ((1, 0), (0, -1)), 'flip_xz_diag': ((0, 1), (1, 0)),
    'flip_anti_diag': ((0, -1), (-1, 0)),
}
EXPECTED = 'id/+yaw'


def yaw_matrix(yaw_deg: float) -> np.ndarray:
    """Local (x, z) -> world (x, z) offset for a turn (columns act on column vectors)."""
    a = math.radians(yaw_deg)
    c, s = math.cos(a), math.sin(a)
    return np.array([[c, s], [-s, c]])


def hypotheses(yaw_deg: float) -> dict[str, np.ndarray]:
    """Every 2x2 local -> world map the game could have made of a model turned `yaw_deg`: a D4 element then the yaw
    with either sign. Equal maps keep the first name (yaw 0: the sign does not tell)."""
    out: dict[str, np.ndarray] = {}
    for sign, tag in ((1, '+yaw'), (-1, '-yaw')):
        r = yaw_matrix(sign * yaw_deg)
        for name, g in D4.items():
            m = r @ np.array(g, np.float64)
            if not any(np.allclose(m, k, atol=1e-6) for k in out.values()):
                out[f'{name}/{tag}'] = m
    return out


def top_heights(tris: np.ndarray, pts: np.ndarray) -> np.ndarray:
    """The highest point of the triangles (local, (N, 3, 3)) over each local (x, z) point ((M, 2)); NaN where none."""
    a, b, c = tris[:, 0], tris[:, 1], tris[:, 2]
    ax, az, bx, bz, cx, cz = a[:, 0], a[:, 2], b[:, 0], b[:, 2], c[:, 0], c[:, 2]
    den = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz)
    keep = np.abs(den) > 1e-9                               # walls are edge-on from above
    a, b, c, den = a[keep], b[keep], c[keep], den[keep]
    ax, az, bx, bz, cx, cz = ax[keep], az[keep], bx[keep], bz[keep], cx[keep], cz[keep]
    px, pz = pts[:, 0:1], pts[:, 1:2]
    w1 = ((bz - cz) * (px - cx) + (cx - bx) * (pz - cz)) / den
    w2 = ((cz - az) * (px - cx) + (ax - cx) * (pz - cz)) / den
    w3 = 1.0 - w1 - w2
    eps = -1e-6
    inside = (w1 >= eps) & (w2 >= eps) & (w3 >= eps)
    y = w1 * a[:, 1] + w2 * b[:, 1] + w3 * c[:, 1]
    y = np.where(inside, y, -np.inf)
    top = y.max(axis=1) if y.shape[1] else np.full(len(pts), -np.inf)
    return np.where(np.isfinite(top), top, np.nan)


def iou(a: np.ndarray, b: np.ndarray) -> float:
    u = np.logical_or(a, b).sum()
    return float(np.logical_and(a, b).sum() / u) if u else 0.0


# ------------------------------------------------------------------------------------------------ the log
@dataclass
class Survey:
    x0: float
    z0: float
    step: float
    rows: dict[int, str] = field(default_factory=dict)

    def heights(self) -> np.ndarray:
        """(rows, cols) metres over the slot's ground; NaN no hit."""
        side = max(len(r) for r in self.rows.values())
        h = np.full((max(self.rows) + 1, side), np.nan)
        for j, r in self.rows.items():
            for i, ch in enumerate(r):
                if ch != '.':
                    h[j, i] = DIGITS.index(ch)
        return h


@dataclass
class Shot:
    label: str
    slot: int
    stem: str
    yaw: float
    pos: tuple[float, float, float]
    vp: np.ndarray | None
    photo: str | None = None
    size: tuple[int, int] | None = None


_KV = re.compile(r'(\w+)=(\([^)]*\)|\S+)')


def _fields(row: str) -> dict[str, str]:
    return {k: v for k, v in _KV.findall(row)}


def _vec(v: str) -> tuple[float, ...]:
    return tuple(float(x) for x in v.strip('()').split(','))


def parse(rows: list[str]) -> tuple[dict[tuple[str, int], Survey], list[Shot]]:
    """The surveys by (label, slot) and the shots in order, each with the photo the capture writer logged after it
    (`CAMERA photo <path> (WxH)`)."""
    surveys: dict[tuple[str, int], Survey] = {}
    shots: list[Shot] = []
    waiting: list[Shot] = []
    photo = re.compile(r'CAMERA photo (.+) \((\d+)x(\d+)\)\s*$')
    for row in rows:
        if 'SWOBJ tag=survey ' in row:
            f = _fields(row[row.index('SWOBJ'):])
            key = (f['label'], int(f['slot']))
            sv = surveys.setdefault(key, Survey(float(f['x0']), float(f['z']), float(f['step'])))
            j = int(f['row'])
            if j == 0:
                sv.z0 = float(f['z'])
            sv.rows[j] = f['h']
        elif 'SWOBJ tag=shot ' in row:
            f = _fields(row[row.index('SWOBJ'):])
            vp = None if f['vp'] == 'none' else np.array([float(x) for x in f['vp'].split(',')], np.float64).reshape(4, 4)
            s = Shot(f['label'], int(f['slot']), f['stem'], float(f['yaw']), _vec(f['pos']), vp)
            shots.append(s)
            waiting.append(s)
        else:
            m = photo.search(row)
            if m and waiting:
                s = waiting.pop(0)
                s.photo, s.size = m.group(1), (int(m.group(2)), int(m.group(3)))
    return surveys, shots


# ------------------------------------------------------------------------------------------------ the models
def triangles_from_pack(folder: str) -> dict[str, np.ndarray]:
    """stem -> its collision triangles (local, (N, 3, 3)) from the one pack's MAD in `folder`."""
    import bigmap
    import hkcms
    import hktag
    mads = [f for f in os.listdir(folder) if f.upper().endswith('.MAD')]
    if len(mads) != 1:
        raise ValueError(f'{folder}: {len(mads)} .MAD files, one wanted')
    with open(os.path.join(folder, mads[0]), 'rb') as f:
        hkt = bigmap.Marc.parse(f.read()).get('collision.hkt')
    tag, buf = hktag.Tag(hkt), bytearray(hkt)
    out = {}
    for name, item in hkcms.bodies(tag).items():
        try:
            shape = hkcms.Cms(tag, buf, item)
        except Exception:  # noqa: BLE001 - a body over 127 primitives is a compound of compressed meshes
            shape = hkcms.Compound(tag, buf, item)
        out[name.split('.')[0]] = np.asarray(shape.triangles(), np.float64)
    return out


# ------------------------------------------------------------------------------------------------ collision: the survey
def survey_scores(tris: np.ndarray, sv: Survey, pos: tuple[float, float, float], yaw: float) -> dict[str, float]:
    """Hypothesis -> IoU of the cells it covers (over OCCUPIED_M) with the cells the rays found over OCCUPIED_M."""
    h = sv.heights()
    rows, cols = h.shape
    xs = sv.x0 + np.arange(cols) * sv.step - pos[0]
    zs = sv.z0 + np.arange(rows) * sv.step - pos[2]
    gx, gz = np.meshgrid(xs, zs)
    world = np.stack([gx.ravel(), gz.ravel()], 1)
    found = np.nan_to_num(h.ravel(), nan=0.0) > OCCUPIED_M
    out = {}
    for name, m in hypotheses(yaw).items():
        local = world @ np.linalg.inv(m).T
        top = top_heights(tris, local)
        out[name] = iou(np.nan_to_num(top, nan=0.0) > OCCUPIED_M, found)
    return out


def survey_summary(tris: np.ndarray, sv: Survey, pos: tuple[float, float, float], yaw: float) -> dict:
    """The expected hypothesis's height error over the cells both cover, and the covered cell counts."""
    h = sv.heights()
    rows, cols = h.shape
    xs = sv.x0 + np.arange(cols) * sv.step - pos[0]
    zs = sv.z0 + np.arange(rows) * sv.step - pos[2]
    gx, gz = np.meshgrid(xs, zs)
    local = np.stack([gx.ravel(), gz.ravel()], 1) @ np.linalg.inv(yaw_matrix(yaw)).T
    top = np.nan_to_num(top_heights(tris, local), nan=0.0)
    meas = np.nan_to_num(h.ravel(), nan=0.0)
    both = (top > OCCUPIED_M) & (meas > OCCUPIED_M)
    return {'cells_found': int((meas > OCCUPIED_M).sum()), 'cells_expected': int((top > OCCUPIED_M).sum()),
            'top_found_m': float(meas.max()) if meas.size else 0.0, 'top_expected_m': float(top.max()) if top.size else 0.0,
            'height_err_median_m': float(np.median(np.abs(meas[both] - top[both]))) if both.any() else None}


# ------------------------------------------------------------------------------------------------ render: the photos
def project(vp: np.ndarray, pts: np.ndarray, w: int, h: int) -> tuple[np.ndarray, np.ndarray]:
    """World points ((N, 3)) -> pixels ((N, 2), y down) through row-vector `vp` (src/screen_view.h Clip / Pixel), and
    which are in front of the eye."""
    p = np.hstack([pts, np.ones((len(pts), 1))]) @ vp
    front = p[:, 3] > 1e-6
    wv = np.where(front, p[:, 3], 1.0)
    nx, ny = p[:, 0] / wv, p[:, 1] / wv
    return np.stack([0.5 * w * (1 + nx), 0.5 * h * (1 - ny)], 1), front


def silhouette(tris: np.ndarray, m2: np.ndarray, pos: tuple[float, float, float], vp: np.ndarray, size: tuple[int, int]) -> np.ndarray:
    """The pixels the model's triangles cover once laid out by the 2x2 map `m2` at `pos` (bool, (h, w))."""
    from PIL import Image, ImageDraw
    w, h = size
    flat = tris.reshape(-1, 3)
    xz = flat[:, [0, 2]] @ m2.T
    world = np.stack([xz[:, 0] + pos[0], flat[:, 1] + pos[1], xz[:, 1] + pos[2]], 1)
    px, front = project(vp, world, w, h)
    img = Image.new('1', (w, h), 0)
    d = ImageDraw.Draw(img)
    for k in range(len(tris)):
        if front[3 * k:3 * k + 3].all():
            d.polygon([tuple(px[3 * k + i]) for i in range(3)], fill=1)
    return np.asarray(img, bool)


def changed(before: np.ndarray, after: np.ndarray) -> np.ndarray:
    """The pixels that changed (largest channel difference over DIFF_LEVEL)."""
    d = np.abs(after[..., :3].astype(np.int16) - before[..., :3].astype(np.int16)).max(-1)
    return d > DIFF_LEVEL


def photo_scores(tris: np.ndarray, empty: np.ndarray, built: np.ndarray, shot: Shot) -> dict[str, float]:
    """Hypothesis -> IoU of its silhouette with the changed pixels, both inside the hypotheses' union (the rest of the
    screen, the sky and the HUD, is not the building's)."""
    size = (built.shape[1], built.shape[0])
    sils = {name: silhouette(tris, m, shot.pos, shot.vp, size) for name, m in hypotheses(shot.yaw).items()}
    roi = np.zeros(built.shape[:2], bool)
    for s in sils.values():
        roi |= s
    diff = changed(empty, built) & roi
    return {name: iou(s, diff) for name, s in sils.items()}


def verdict(scores: dict[str, float]) -> tuple[str, str, float]:
    """('ok' | 'unclear' | 'wrong', the best hypotheses ('|'-joined: a symmetric model ties its own turns, within TIE),
    the lead of those over the rest (ok) or of the best over the expected one (wrong))."""
    top = max(scores.values())
    tied = [n for n, v in scores.items() if v >= top - TIE]
    rest = [v for n, v in scores.items() if v < top - TIE]
    if EXPECTED in tied:
        lead = top - (max(rest) if rest else 0.0)
        return ('ok' if lead >= MARGIN else 'unclear'), '|'.join(tied), lead
    gap = top - scores.get(EXPECTED, 0.0)
    return ('wrong' if gap >= MARGIN else 'unclear'), '|'.join(tied), gap


def load_rgb(path: str) -> np.ndarray:
    from PIL import Image
    with Image.open(path) as im:
        return np.asarray(im.convert('RGB'))


def overlay(built: np.ndarray, tris: np.ndarray, shot: Shot, best: str, out: str) -> None:
    """The built photo with the expected silhouette's outline (green) and the best hypothesis's (red, when another)."""
    from PIL import Image
    img = built.copy()
    size = (built.shape[1], built.shape[0])
    hyp = hypotheses(shot.yaw)
    for name, colour in ((best, (255, 40, 40)), (EXPECTED, (40, 255, 40))):
        if name not in hyp:
            continue
        s = silhouette(tris, hyp[name], shot.pos, shot.vp, size)
        edge = s & ~(np.roll(s, 1, 0) & np.roll(s, -1, 0) & np.roll(s, 1, 1) & np.roll(s, -1, 1))
        img[edge] = colour
    Image.fromarray(img).save(out)


STAGES = ('empty', 'built')   # every slot, before the placement and once placed
HIT_STAGE = 'damaged'         # slot 0 alone, once hit


def missing(surveys: dict[tuple[str, int], Survey], shots: list[Shot],
            row: list[tuple[str, float]]) -> list[str]:
    """What the run owed and did not log: per slot of `row` (stem, yaw) and stage (STAGES; HIT_STAGE for slot 0) its
    survey, its shot line (the slot's stem and yaw) and its photo file."""
    by = {(s.label, s.slot): s for s in shots}
    out = []
    for slot, (stem, yaw) in enumerate(row):
        for label in STAGES + ((HIT_STAGE,) if slot == 0 else ()):
            where = f'{label} slot {slot} ({stem}@{yaw:g})'
            if (label, slot) not in surveys:
                out.append(f'{where}: no survey')
            s = by.get((label, slot))
            if s is None:
                out.append(f'{where}: no shot line')
                continue
            if s.stem != stem or abs(s.yaw - yaw) > 1e-3:
                out.append(f'{where}: the shot line is {s.stem}@{s.yaw:g}')
            if not s.photo:
                out.append(f'{where}: no photo logged')
            elif not os.path.isfile(s.photo):
                out.append(f'{where}: the photo {s.photo} is not there')
    return out


def judge(rows: list[str], models: dict[str, np.ndarray], out_dir: str | None = None,
          row: list[tuple[str, float]] | None = None) -> dict:
    """Everything the run logged, judged: per slot the survey's and the photo's verdicts, and building 0's state after
    the hit (survey cells and changed pixels left of the built ones). With `row` (the slots asked for: stem, yaw) every
    survey / shot / photo owed (missing) must be there; nothing judged is never ok."""
    surveys, shots = parse(rows)
    report: dict = {'slots': {}, 'ok': True}
    if row is not None:
        report['missing'] = missing(surveys, shots, row)
        if report['missing']:
            report['ok'] = False
    by = {(s.label, s.slot): s for s in shots}
    for (label, slot), sv in sorted(surveys.items()):
        if label != 'built':
            continue
        shot = by.get(('built', slot))
        if shot is None or shot.stem not in models:
            report['slots'][slot] = {'error': 'no shot line or the stem is not in the pack'}
            report['ok'] = False
            continue
        tris = models[shot.stem]
        sc = survey_scores(tris, sv, shot.pos, shot.yaw)
        v = verdict(sc)
        entry = {'stem': shot.stem, 'yaw': shot.yaw, 'survey': {'verdict': v[0], 'best': v[1], 'lead': round(v[2], 3),
                                                                'expected_iou': round(sc.get(EXPECTED, 0.0), 3)},
                 'survey_detail': survey_summary(tris, sv, shot.pos, shot.yaw)}
        report['ok'] &= v[0] == 'ok'
        empty = by.get(('empty', slot))
        if shot.photo and empty and empty.photo and shot.vp is not None and os.path.isfile(shot.photo) and os.path.isfile(empty.photo):
            e, b = load_rgb(empty.photo), load_rgb(shot.photo)
            ps = photo_scores(tris, e, b, shot)
            pv = verdict(ps)
            entry['photo'] = {'verdict': pv[0], 'best': pv[1], 'lead': round(pv[2], 3), 'expected_iou': round(ps.get(EXPECTED, 0.0), 3),
                              'changed_px': int(changed(e, b).sum())}
            report['ok'] &= pv[0] == 'ok'
            if out_dir:
                overlay(b, tris, shot, pv[1].split('|')[0], os.path.join(out_dir, f'judged-{slot}-{shot.stem}.png'))
        else:
            entry['photo'] = {'verdict': 'missing'}
            report['ok'] = False
        report['slots'][slot] = entry
    hit = surveys.get(('damaged', 0))
    built0 = surveys.get(('built', 0))
    if hit is not None and built0 is not None:
        hb, hd = np.nan_to_num(built0.heights(), nan=0.0), np.nan_to_num(hit.heights(), nan=0.0)
        d = {'cells_built': int((hb > OCCUPIED_M).sum()), 'cells_after_hit': int((hd > OCCUPIED_M).sum()),
             'top_built_m': float(hb.max()), 'top_after_hit_m': float(hd.max())}
        shot_d, shot_e, shot_b = by.get(('damaged', 0)), by.get(('empty', 0)), by.get(('built', 0))
        if all(s and s.photo and os.path.isfile(s.photo) for s in (shot_d, shot_e, shot_b)):
            e = load_rgb(shot_e.photo)
            d['changed_px_built'] = int(changed(e, load_rgb(shot_b.photo)).sum())
            d['changed_px_after_hit'] = int(changed(e, load_rgb(shot_d.photo)).sum())
        report['after_hit'] = d
    if not report['slots']:
        report['ok'] = False
        report.setdefault('missing', []).append('no slot judged (no built survey in the log)')
    return report
