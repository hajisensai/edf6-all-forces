"""The orientation shots of generated buildings, judged (src/streamworld_objects.cpp Request::shot; docs/notes/streamworld-buildings.md):
the probe lays a row of a pack's models, each turned its own yaw, surveys each slot with down rays (a character a ray:
streamworld_objects_logic.h SurveyChar) and photographs it from a fixed view (ShotView: from the south and above, the
screen's right world +x) once empty, once built and (building 0) once hit. This module reads that back and asks, per
slot, which way the game put the model: every turn / mirror of the model's local frame (the dihedral group of the square
times the yaw's sign) is laid out the way it would land, and scored against

  * the survey (collision): the cells a ray found over 1.5 m above the empty survey's (the ground: a slot on a slope
    is not a building) against the cells the hypothesis covers (IoU); a cell on a wall's plane (the hypothesis covers
    it, or not, EDGE_M aside) is left out: a ray there hits or misses by the convex radius;
  * the photos (render): the pixels the built photo changed from the empty one against the hypothesis's silhouette
    projected through the logged view-projection (IoU), once that view is the shot's (its eye and look: VIEW_EYE_M,
    VIEW_DIR_DEG; 2026-12-14 the logged view was the game's own camera, stale under the camcorder, and every slot
    judged nothing).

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
BUILT_LEVEL = 8        # the built photo against the empty one: a pixel this far over the picture's own change (exposure_shift) is the
                       # building's. The same ground twice is 4..6 apart, 9 at the most in 99.9 %; a grey wall or roof on sand 16 at
                       # the least in 95 % of its pixels, 39 in the middle: DIFF_LEVEL lost half of every building (2026-12-22)
LEAST_IOU = 0.6        # ... and the expected silhouette is this much of it (that run: 0.84 at the least)
MARGIN = 0.05          # the expected hypothesis must beat the next best by this much IoU
SHADE = 0.9            # a pixel darker than this share of the empty photo's in every channel, the channels' shares within SHADE_TINT
SHADE_TINT = 0.12      # of one another: the same ground in the shade (2026-12-24: 0.59..0.85, 0.05 apart; a wall or a roof is not)
TIE = 0.01             # hypotheses this close to the best tie with it (a symmetric model's own turns)
EDGE_M = 0.05          # a survey cell this close to the hypothesis's wall (either way) is not counted
VIEW_EYE_M = 0.5       # the logged view-projection's eye this close to the shot's eye ...
VIEW_DIR_DEG = 1.0     # ... and its look this close to the shot's: the view is the shot's
RUBBLE_FRAC = 0.10     # after the hit: this share of the footprint's pixels differs from the empty slot's (debris, rubble)
BURN_R, BURN_G = 200, 80   # a scorch decal's red (R over, G under): not rubble
CLIP_LEVEL = 250       # a roof pixel this bright (largest channel) is clipped
CLIP_FRAC = 0.02       # more than this share of the roof's pixels clipped: overexposed (2026-12-15: 20.9 %)
BURST = ('hit05', 'hit10', 'hit20')   # src/streamworld_objects_logic.h kBurstLabels: photos 0.5 / 1 / 2 s after the hit
COLLAPSE_S = 4.0       # the storey collapse's lines counted this long after the hit (its cracks are due within 1 s)
UNDRAWN_MS = 1000      # BUILDING DEBRIS request drawn_ms: past it the stock drops the request (0x151580)
FALL_FRAC = 0.10       # 2 s after the hit: this share of the footprint's pixels differs from the built photo (it fell)
SPAWN_LOAD, SINK_LOAD, SINK_FRAMES = 300.0, 170.0, 20   # the stock's debris budget: over_budget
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
    top: float = 0.0    # the highest hit over the slot as measured (a character stops at 61 m)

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
    eye: tuple[float, float, float] | None = None
    look: tuple[float, float, float] | None = None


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
            sv.top = max(sv.top, float(f.get('top', 0.0)))
        elif 'SWOBJ tag=shot ' in row:
            f = _fields(row[row.index('SWOBJ'):])
            vp = None if f['vp'] == 'none' else np.array([float(x) for x in f['vp'].split(',')], np.float64).reshape(4, 4)
            s = Shot(f['label'], int(f['slot']), f['stem'], float(f['yaw']), _vec(f['pos']), vp,
                     eye=_vec(f['eye']) if 'eye' in f else None, look=_vec(f['look']) if 'look' in f else None)
            shots.append(s)
            waiting.append(s)
        else:
            m = photo.search(row)
            if m and waiting:
                s = waiting.pop(0)
                s.photo, s.size = m.group(1), (int(m.group(2)), int(m.group(3)))
    return surveys, shots


# ------------------------------------------------------------------------------------------------ the models
SLAB_PART = re.compile(r'^(.*)_s\d+(_hk)?$')     # building_hk.part_stem: the template part of one storey slab
def triangles_from_pack(folder: str) -> dict[str, np.ndarray]:
    """stem -> its collision triangles (model space, (N, 3, 3)) from the one pack's MAD in `folder`: every body whose
    name's group (before the first '.') is the stem (a slab part `<stem>_sK` / `<stem>_sK_hk` joins its building's), read by its shape's type (hkcms.body_triangles: a compressed mesh,
    a compound of them over 127 primitives, the convex hulls of a `<stem>_hk` group's debris pieces at their cinfo
    positions). A shape this cannot read raises: a judge on half a model would be wrong."""
    import bigmap
    import hkcms
    import hktag
    mads = [f for f in os.listdir(folder) if f.upper().endswith('.MAD')]
    if len(mads) != 1:
        raise ValueError(f'{folder}: {len(mads)} .MAD files, one wanted')
    with open(os.path.join(folder, mads[0]), 'rb') as f:
        hkt = bigmap.Marc.parse(f.read()).get('collision.hkt')
    tag, buf = hktag.Tag(hkt), bytearray(hkt)
    poses = hkcms.body_poses(tag)
    unknown: dict[str, int] = {}
    parts: dict[str, list[np.ndarray]] = {}
    for name, item in hkcms.bodies(tag).items():
        tri = hkcms.body_triangles(tag, buf, name, item, poses, unknown)
        parts.setdefault(SLAB_PART.sub(r'\1\2', name.split('.')[0]), []).append(np.asarray(tri, np.float64).reshape(-1, 3, 3))
    if unknown:
        raise ValueError(f'{folder}: collision shapes without triangles here: {unknown}')
    return {stem: np.concatenate(p) for stem, p in parts.items()}


# ------------------------------------------------------------------------------------------------ collision: the survey
def _grid(sv: Survey, pos: tuple[float, float, float]) -> np.ndarray:
    """The survey's ray points as world (x, z) offsets from `pos` ((rows * cols, 2), row-major)."""
    h = sv.rows
    rows, cols = max(h) + 1, max(len(r) for r in h.values())
    xs = sv.x0 + np.arange(cols) * sv.step - pos[0]
    zs = sv.z0 + np.arange(rows) * sv.step - pos[2]
    gx, gz = np.meshgrid(xs, zs)
    return np.stack([gx.ravel(), gz.ravel()], 1)


def covered(tris: np.ndarray, world: np.ndarray, m2: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """The model laid out by `m2` over world offsets ((N, 2)): its top there (0 none), whether that is over OCCUPIED_M,
    and whether that is decided (the same at EDGE_M each way along x and z: not on a wall's plane)."""
    inv = np.linalg.inv(m2).T
    def occ(d: tuple[float, float]) -> tuple[np.ndarray, np.ndarray]:
        top = np.nan_to_num(top_heights(tris, (world + np.array(d)) @ inv), nan=0.0)
        return top, top > OCCUPIED_M
    top, here = occ((0.0, 0.0))
    decided = np.ones(len(world), bool)
    for d in ((EDGE_M, 0.0), (-EDGE_M, 0.0), (0.0, EDGE_M), (0.0, -EDGE_M)):
        decided &= occ(d)[1] == here
    return top, here, decided


def raised(sv: Survey, ground: Survey | None) -> np.ndarray:
    """The survey's heights over the ground survey's (the same slot empty; flat ground without), no hit 0 (row-major)."""
    h = np.nan_to_num(sv.heights(), nan=0.0)
    if ground is not None:
        g = np.nan_to_num(ground.heights(), nan=0.0)
        if g.shape != h.shape:
            raise ValueError(f'the ground survey is {g.shape}, the survey {h.shape}')
        h = h - g
    return h.ravel()


def thrown(built: np.ndarray, after: np.ndarray) -> bool:
    """Whether the hit left anything over what stood (both `raised`): a building comes down, no part of it goes up
    (2026-12-22: 18 m built, storeys found at 50 m)."""
    return float(after.max()) > float(built.max()) + OCCUPIED_M


def survey_scores(tris: np.ndarray, sv: Survey, pos: tuple[float, float, float], yaw: float,
                  ground: Survey | None = None) -> dict[str, float]:
    """Hypothesis -> IoU of the cells it covers (over OCCUPIED_M) with the cells the rays found over OCCUPIED_M above
    `ground`, over the cells it decides (covered)."""
    world = _grid(sv, pos)
    found = raised(sv, ground) > OCCUPIED_M
    out = {}
    for name, m in hypotheses(yaw).items():
        _, here, decided = covered(tris, world, m)
        out[name] = iou(here & decided, found & decided)
    return out


def survey_summary(tris: np.ndarray, sv: Survey, pos: tuple[float, float, float], yaw: float,
                   ground: Survey | None = None) -> dict:
    """The expected hypothesis's height error over the cells both cover, the covered cell counts (decided cells) and
    the cells on its walls' planes left out."""
    top, here, decided = covered(tris, _grid(sv, pos), yaw_matrix(yaw))
    meas = raised(sv, ground)
    found = meas > OCCUPIED_M
    both = here & found
    return {'cells_found': int((found & decided).sum()), 'cells_expected': int((here & decided).sum()),
            'cells_on_walls': int((~decided).sum()),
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


def view_error(shot: Shot) -> str | None:
    """None when the logged view-projection is the shot's view (its eye within VIEW_EYE_M of the shot's eye, its centre
    ray within VIEW_DIR_DEG of the eye -> look); else what is off. The eye: clip (0, 0, 1, 0) through VP^-1 (w 0 and
    x, y 0: hud.cpp RayOf); the centre ray toward clip (0, 0, 0.5, 1)."""
    if shot.vp is None:
        return 'no view-projection logged'
    if shot.eye is None or shot.look is None:
        return 'no eye / look logged'
    try:
        inv = np.linalg.inv(shot.vp)
    except np.linalg.LinAlgError:
        return 'the view-projection is singular'
    e, a = np.array([0.0, 0.0, 1.0, 0.0]) @ inv, np.array([0.0, 0.0, 0.5, 1.0]) @ inv
    if abs(e[3]) < 1e-12 or abs(a[3]) < 1e-12:
        return 'the view-projection has no eye'
    eye = e[:3] / e[3]
    d = a[:3] / a[3] - eye
    want = np.array(shot.look) - np.array(shot.eye)
    off = float(np.linalg.norm(eye - np.array(shot.eye)))
    cosang = float(d @ want / (np.linalg.norm(d) * np.linalg.norm(want)))
    ang = math.degrees(math.acos(max(-1.0, min(1.0, cosang))))
    if off > VIEW_EYE_M or ang > VIEW_DIR_DEG:
        return (f'the logged view is not the shot\'s: its eye ({eye[0]:.2f}, {eye[1]:.2f}, {eye[2]:.2f}) is {off:.2f} m '
                f'off and it looks {ang:.1f} deg away')
    return None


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


def difference(before: np.ndarray, after: np.ndarray) -> np.ndarray:
    """A pixel's largest channel difference."""
    return np.abs(after[..., :3].astype(np.int16) - before[..., :3].astype(np.int16)).max(-1)


def changed(before: np.ndarray, after: np.ndarray) -> np.ndarray:
    """The pixels that changed (largest channel difference over DIFF_LEVEL)."""
    return difference(before, after) > DIFF_LEVEL


def shaded(before: np.ndarray, after: np.ndarray) -> np.ndarray:
    """The pixels only darkened: every channel by about the same share (a shadow falling there, the ground's own colours kept)."""
    share = (after[..., :3].astype(np.float32) + 4) / (before[..., :3].astype(np.float32) + 4)
    top = share.max(-1)
    return (top < SHADE) & (top - share.min(-1) < SHADE_TINT)


def photo_scores(tris: np.ndarray, empty: np.ndarray, built: np.ndarray, shot: Shot) -> dict[str, float]:
    """Hypothesis -> IoU of its silhouette with the changed pixels, both inside the hypotheses' union (the rest of the
    screen, the sky and the HUD, is not the building's)."""
    size = (built.shape[1], built.shape[0])
    sils = {name: silhouette(tris, m, shot.pos, shot.vp, size) for name, m in hypotheses(shot.yaw).items()}
    roi = np.zeros(built.shape[:2], bool)
    for s in sils.values():
        roi |= s
    d = difference(empty, built)
    # a large building in view turns the camera's exposure and so the whole picture: what the rest of it changed by is not the building
    exposure_shift = float(np.median(d[~roi])) if not roi.all() else 0.0
    # What is only darker says nothing either way: the building's shadow on the ground falls inside the other turns' silhouettes, and
    # dark walls look the same. Left out for every hypothesis alike (2026-12-24, the first run in the sun: IoU 0.946 and a lead of 0.034).
    diff = (d > exposure_shift + BUILT_LEVEL) & roi
    seen = ~shaded(empty, built)
    return {name: iou(s & seen, diff & seen) for name, s in sils.items()}


def footprint_mask(tris: np.ndarray, shot: Shot, size: tuple[int, int]) -> np.ndarray:
    """The pixels the model covers laid out the expected way (the shot's yaw, EXPECTED)."""
    return silhouette(tris, hypotheses(shot.yaw)[EXPECTED], shot.pos, shot.vp, size)


def roof_triangles(tris: np.ndarray) -> np.ndarray:
    """The roof's triangles of a model's collision: those facing up or down at a slope over 0.3 (walls are vertical)
    less the flat ones lower than the top by over 1 m (the slabs' ceilings and floors inside)."""
    n = np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0])
    n = n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    ys = tris[..., 1]
    flat = (ys.max(1) - ys.min(1)) < 1e-4
    keep = (np.abs(n[:, 1]) > 0.3) & ~(flat & (ys[:, 0] < ys.max() - 1.0))
    return tris[keep]


def roof_clipped(tris: np.ndarray, built: np.ndarray, shot: Shot) -> float:
    """The share of the roof's pixels in the built photo with a channel at CLIP_LEVEL or over (0 when the roof is out of
    the picture)."""
    roof = roof_triangles(tris)
    if not len(roof):
        return 0.0
    m = silhouette(roof, hypotheses(shot.yaw)[EXPECTED], shot.pos, shot.vp, (built.shape[1], built.shape[0]))
    return float((built[..., :3].max(-1)[m] >= CLIP_LEVEL).mean()) if m.any() else 0.0


def rubble_share(tris: np.ndarray, empty: np.ndarray, hit: np.ndarray, shot: Shot) -> float:
    """After the hit: the share of the footprint's pixels (the building's silhouette) that differ from the empty slot's,
    the scorch decal's red (R over BURN_R, G under BURN_G) left out: what is left of the building as debris."""
    m = footprint_mask(tris, shot, (hit.shape[1], hit.shape[0]))
    if not m.any():
        return 0.0
    burn = (hit[..., 0] > BURN_R) & (hit[..., 1] < BURN_G)
    return float((changed(empty, hit) & ~burn & m).sum() / m.sum())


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


def photo_verdict(scores: dict[str, float]) -> tuple[str, str, float]:
    """verdict of the photo's scores; the expected silhouette must hold most of what changed too."""
    v = verdict(scores)
    return ('unclear', *v[1:]) if v[0] == 'ok' and scores[EXPECTED] < LEAST_IOU else v


_CLOCK = re.compile(r'^\[(\d+):(\d+):(\d+)\.(\d+)\]')


def _clock(row: str) -> float | None:
    """The log row's time of day in seconds (`[hh:mm:ss.mmm]`), None without one."""
    m = _CLOCK.match(row)
    return None if not m else int(m.group(1)) * 3600 + int(m.group(2)) * 60 + int(m.group(3)) + int(m.group(4)) / 1000


def collapse(rows: list[str]) -> dict | None:
    """Building 0's storey collapse after the probe's hit (src/streamworld_objects.cpp BurstStep; the storey collapse's
    Debug lines, src/building_structure_runtime.cpp). None when building 0 is not a generated building of two or more
    storeys (`SWOBJ tag=row slot=0 ... parts=N`, N < 2) or nothing was hit while shooting (no `SWOBJ tag=burst_hit`).
    Else `ok` and what failed in `why`: building 0 registered with the storey collapse (`SWOBJ tag=storeys slot=0
    record=R`); within COLLAPSE_S of the hit, for record R: a storey lost its support (`BUILDING CRACK`); three storeys or
    more fell in more than one batch; each group's bands lowest first (`band=b/B` due and `y` rising together); a group
    came loose (`BUILDING RELEASE`) after its crack; dust (`BUILDING FX`); and native debris made
    (`BUILDING DEBRIS spawn ... pieces=N`, N > 0)."""
    parts = 0
    for r in rows:
        if 'SWOBJ tag=row slot=0 ' in r:
            parts = int(_fields(r[r.index('SWOBJ'):]).get('parts', 0))
    hit = next((i for i, r in enumerate(rows) if 'SWOBJ tag=burst_hit' in r), None)
    if parts < 2 or hit is None:
        return None
    why: list[str] = []
    record = None
    for r in rows[:hit]:
        if 'SWOBJ tag=storeys slot=0 record=' in r:
            record = _fields(r[r.index('SWOBJ'):])['record']
    out: dict = {'storeys': parts, 'record': record}
    if record is None:
        why.append('building 0 is not registered with the storey collapse (no `SWOBJ tag=storeys slot=0 record=`: '
                   'the pack\'s STOREYS file, or its structure refused)')
        out.update(ok=False, why=why)
        return out
    out.update(fall(rows, hit, record, parts))
    return out


def fall(rows: list[str], hit: int, record: str, parts: int) -> dict:
    """How the building of `parts` storeys registered as `record` came down after the hit in rows[hit] (collapse's rules): what was
    counted, `ok` and `why`."""
    out: dict = {}
    why: list[str] = []
    t0 = _clock(rows[hit])
    after = []
    for r in rows[hit + 1:]:
        t = _clock(r)
        if t0 is not None and t is not None and (t - t0) % 86400 > COLLAPSE_S:
            break
        after.append((t, r))
    mine = f' record={record} '
    cracks, releases, fx, pieces, drawn = [], [], [], [], []
    for t, r in after:
        if 'BUILDING CRACK' in r and mine in r:
            f = _fields(r[r.index('BUILDING'):])
            b, n = (int(x) for x in f['band'].split('/'))
            cracks.append({'t': t, 'band': b, 'bands': n, 'due': int(f['due'].strip('+ms')), 'y': float(f.get('y', 'nan'))})
        elif 'BUILDING RELEASE' in r and mine in r:
            releases.append(t)
        elif 'BUILDING FX' in r and mine in r:
            fx.append(int(_fields(r[r.index('BUILDING'):])['kind']))
        elif 'BUILDING DEBRIS request' in r and mine in r:
            drawn.append(int(_fields(r[r.index('BUILDING'):]).get('drawn_ms', -1)))
        elif 'BUILDING DEBRIS spawn' in r:
            pieces.append(int(_fields(r[r.index('BUILDING'):])['pieces']))
    groups: list[list[dict]] = []
    for c in cracks:
        if c['band'] == 1 or not groups:
            groups.append([])
        groups[-1].append(c)
    out.update(cracks=len(cracks), groups=len(groups), releases=len(releases), fx_kinds=sorted(set(fx)),
               debris=len(pieces), debris_pieces=sum(p for p in pieces if p > 0))
    if not cracks:
        why.append('no storey lost its support (no BUILDING CRACK of it)')
    elif parts >= 3 and len(cracks) < 2:
        why.append(f'{parts} storeys and the ones above fell in one batch (one BUILDING CRACK)')
    for g in groups:
        dues, ys = [c['due'] for c in g], [c['y'] for c in g]
        if any(b <= a for a, b in zip(dues, dues[1:])) or any(not b > a for a, b in zip(ys, ys[1:])):
            why.append(f'a group\'s bands do not go lowest first (due {dues}, y {ys})')
    if cracks and not releases:
        why.append('nothing came loose (no BUILDING RELEASE of it)')
    elif cracks and releases[0] is not None and cracks[0]['t'] is not None and releases[0] < cracks[0]['t']:
        why.append('a group came loose before any cracked')
    if not fx:
        why.append('no dust (no BUILDING FX of it)')
    if not any(p > 0 for p in pieces):
        # The stock's map step makes no pieces of a building the main view has not drawn for a second (0x12359F).
        unseen = [d for d in drawn if d > UNDRAWN_MS]
        why.append(f'no native debris (BUILDING DEBRIS spawn with pieces: {pieces or "none"})' +
                   (f': the building was not in view (last drawn {max(unseen)} ms before), the stock drops the request' if unseen else ''))
    out.update(ok=not why, why=why)
    return out


def over_budget(rows: list[str]) -> str | None:
    """What after the probe's hit says the stock's own budget for debris was exceeded, None when nothing does: over it the stock makes no
    pieces of a part (pieces=-1) or sinks those that lie (docs/re/building-collapse-re.md 2.2), whatever fell. The load is the last frame's
    update in percent of a 60th of a second; the levels are the highest of the stock's three, so past them it holds at any distance."""
    hit = next((i for i, r in enumerate(rows) if 'SWOBJ tag=burst_hit' in r), None)
    if hit is None:
        return None
    refused, sinking, worst = 0, set(), 0.0
    for r in rows[hit + 1:]:
        for tag in ('BUILDING DEBRIS spawn', 'BUILDING PIECE'):
            if tag not in r:
                continue
            f = _fields(r[r.index('BUILDING'):])
            load = float(f.get('load', 'nan'))
            if tag.endswith('spawn') and int(f.get('pieces', 0)) <= 0 and load > SPAWN_LOAD:
                refused += 1
            elif tag.endswith('PIECE') and load > SINK_LOAD:
                sinking.add(f.get('t'))
            else:
                continue
            worst = max(worst, load)
    if not refused and len(sinking) < SINK_FRAMES:
        return None
    return (f'原版碎块负载预算超额（{refused} 次造碎块被原版拒绝 > {SPAWN_LOAD:.0f}，{len(sinking)} 帧超过下沉线 {SINK_LOAD:.0f}，最高 {worst:.0f}）')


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


def no_data(rows: list[str]) -> str | None:
    """Why the run left nothing to judge (no survey and no shot line in its rows: the game never entered the mission,
    or the probe never ran), None when there is something. A run without data is a FAIL with this reason, not a judge
    (which would read the pack and judge nothing)."""
    surveys, shots = parse(rows)
    if surveys or shots:
        return None
    swobj = sum(1 for r in rows if 'SWOBJ' in r)
    return (f'no survey and no shot line in the log ({len(rows)} rows, {swobj} SWOBJ): the game did not enter the '
            'mission or the probe did not run, nothing to judge')


def judge_pack(rows: list[str], pack_dir: str, out_dir: str | None = None,
               row: list[tuple[str, float]] | None = None) -> dict:
    """judge against the models of the pack in `pack_dir`; a run without data (no_data) is not ok, with the reason in
    `missing`, and the pack is not read."""
    why = no_data(rows)
    if why is not None:
        return {'slots': {}, 'ok': False, 'missing': [why]}
    return judge(rows, triangles_from_pack(pack_dir), out_dir, row)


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
        ground = surveys.get(('empty', slot))
        sc = survey_scores(tris, sv, shot.pos, shot.yaw, ground)
        v = verdict(sc)
        entry = {'stem': shot.stem, 'yaw': shot.yaw, 'survey': {'verdict': v[0], 'best': v[1], 'lead': round(v[2], 3),
                                                                'expected_iou': round(sc.get(EXPECTED, 0.0), 3)},
                 'survey_detail': survey_summary(tris, sv, shot.pos, shot.yaw, ground)}
        report['ok'] &= v[0] == 'ok'
        empty = by.get(('empty', slot))
        bad_view = view_error(shot)
        if bad_view:
            entry['photo'] = {'verdict': 'bad_view', 'error': bad_view}
            report['ok'] = False
        elif shot.photo and empty and empty.photo and os.path.isfile(shot.photo) and os.path.isfile(empty.photo):
            e, b = load_rgb(empty.photo), load_rgb(shot.photo)
            ps = photo_scores(tris, e, b, shot)
            pv = photo_verdict(ps)
            entry['photo'] = {'verdict': pv[0], 'best': pv[1], 'lead': round(pv[2], 3), 'expected_iou': round(ps.get(EXPECTED, 0.0), 3),
                              'changed_px': int(changed(e, b).sum())}
            if pv[0] == 'unclear' and v[0] == 'ok' and EXPECTED in pv[1].split('|') and ps[EXPECTED] >= LEAST_IOU:
                # the collision stands right and the picture fits it best, by less than MARGIN: the picture settles nothing
                report.setdefault('invalid', []).append(
                    f'slot {slot} {shot.stem}: the photo does not tell the turns apart (lead {pv[2]:.3f} < {MARGIN})')
            else:
                report['ok'] &= pv[0] == 'ok'
            clip = roof_clipped(tris, b, shot)
            entry['photo']['roof_clipped'] = round(clip, 4)
            if clip > CLIP_FRAC:
                report['ok'] = False
                report.setdefault('missing', []).append(
                    f'slot {slot} {shot.stem}: roof overexposed ({clip:.1%} of its pixels at {CLIP_LEVEL}+)')
            if out_dir:
                overlay(b, tris, shot, pv[1].split('|')[0], os.path.join(out_dir, f'judged-{slot}-{shot.stem}.png'))
        else:
            entry['photo'] = {'verdict': 'missing'}
            report['ok'] = False
        report['slots'][slot] = entry
    hit = surveys.get(('damaged', 0))
    built0 = surveys.get(('built', 0))
    if hit is not None and built0 is not None:
        ground = surveys.get(('empty', 0))   # over the empty slot's ground: a slope is not what the hit left
        hb, hd = raised(built0, ground), raised(hit, ground)
        d = {'cells_built': int((hb > OCCUPIED_M).sum()), 'cells_after_hit': int((hd > OCCUPIED_M).sum()),
             'top_built_m': float(hb.max()), 'top_after_hit_m': float(hd.max()), 'top_ray_after_hit_m': hit.top}
        shot_d, shot_e, shot_b = by.get(('damaged', 0)), by.get(('empty', 0)), by.get(('built', 0))
        if all(s and s.photo and os.path.isfile(s.photo) for s in (shot_d, shot_e, shot_b)):
            e = load_rgb(shot_e.photo)
            d['changed_px_built'] = int(changed(e, load_rgb(shot_b.photo)).sum())
            d['changed_px_after_hit'] = int(changed(e, load_rgb(shot_d.photo)).sum())
            if shot_b.stem in models and view_error(shot_b) is None:
                d['rubble_share'] = round(rubble_share(models[shot_b.stem], e, load_rgb(shot_d.photo), shot_b), 4)
        # a building hit must leave something in the photo (a scorch mark alone is not that). The survey's static cells are
        # not asked: the storeys that fall are the native debris, dynamic bodies the survey's rays do not count (shots9:
        # cells 359 -> 0 with the slabs lying in the footprint, rubble share 0.35).
        if d.get('rubble_share', 0.0) <= RUBBLE_FRAC:
            said = f'楼毁后无碎块/瓦砾 (cells_after_hit {d["cells_after_hit"]}, rubble share {d.get("rubble_share")})'
            over = over_budget(rows)
            if over and 'rubble_share' in d:   # nothing to be seen of this plugin's: neither right nor wrong
                report.setdefault('invalid', []).append(f'{said}: {over}')
            else:
                report['ok'] = False
                report.setdefault('missing', []).append(said)
        if thrown(hb, hd):
            report['ok'] = False
            report.setdefault('missing', []).append(
                f'楼体被抛起 (最高点 {d["top_after_hit_m"]:.0f} m，炸前 {d["top_built_m"]:.0f} m)')
        report['after_hit'] = d
    fall = collapse(rows)
    if fall is not None:
        # the photos as it fell: each there, and 2 s on the footprint no longer what was built
        shot_b = by.get(('built', 0))
        for label in BURST:
            s = by.get((label, 0))
            if s is None or not s.photo or not os.path.isfile(s.photo):
                fall['ok'] = False
                fall['why'].append(f'no {label} photo')
            elif shot_b and shot_b.photo and os.path.isfile(shot_b.photo) and shot_b.stem in models and view_error(shot_b) is None:
                built, now = load_rgb(shot_b.photo), load_rgb(s.photo)
                m = footprint_mask(models[shot_b.stem], shot_b, (now.shape[1], now.shape[0]))
                fall[f'{label}_changed'] = round(float((changed(built, now) & m).sum() / m.sum()), 4) if m.any() else 0.0
        if fall.get('hit20_changed') is not None and fall['hit20_changed'] <= FALL_FRAC:
            fall['ok'] = False
            fall['why'].append(f'2 s after the hit the building looks as built ({fall["hit20_changed"]:.1%} of its footprint changed)')
        report['collapse'] = fall
        if not fall['ok']:
            report['ok'] = False
            report.setdefault('missing', []).extend(f'逐层坍塌: {w}' for w in fall['why'])
    if report.get('invalid'):
        report['void'] = report['ok']      # all else right: the run says nothing, and never passes
        report['ok'] = False
    if not report['slots']:
        report['ok'] = report['void'] = False
        report.setdefault('missing', []).append('no slot judged (no built survey in the log)')
    return report
