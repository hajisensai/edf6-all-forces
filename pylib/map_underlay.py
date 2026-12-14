"""A height field under every terrain piece of a map (map redesign task A3, docs/plan-2026-11-29-map-redesign.md).

EDF6's ground collision is the terrain mesh itself (docs/map-redesign-re-colerr.md: render = collision), and its
triangles are two-sided and have no thickness: whatever gets pushed through them keeps falling. The underlay is one
hknpHeightFieldShape body per terrain piece (pylib/hkheightfield.py), added to the map's own MAD (collision.hkt) at
install time so that the stock loader builds it like every other map body (docs/map-redesign-re-addbody.md). Its
dispatch type is COMPOSITE, the stock composites' (compressed mesh, compound): the field collides as the surface of its
quads, CLEAR under the ground. It must not be DISTANCE_FIELD: the game merges a placed model's bodies into one
hknpCompoundShape at load (0x142C40 -> 0x181420), the compound walks only into COMPOSITE children (0xDC59FB) and hands
any other child on as a convex leaf, whose face clipping calls the height field's unimplemented
convertVertexIdsToVertices (0xE30450) and asserts: the crash of 01ee82bb (docs/map-redesign-re-underlay-crash.md).
`verify` rejects such a shape anywhere in the MAD (`dispatch_problems`).

  underlay(mad, lookup) -> mad      the pure entry point (MAD bytes in, MAD bytes out); `build` also returns a Report
  MapLookup.from_mac(mac)           the map's terrain pieces and every record's placement
  verify(mad) -> (problems, stats)  the read-back check

The field of a terrain piece (mapb def type 3, .fmep, record +0x44 far-only flag 0), in the piece's model space:
  * A grid of samples over the XZ bounds of the piece's own mesh bodies (its ground). One spacing for the whole map
    (the smallest on a 1/8 m step whose fields' run-time bytes, every piece's fixed cost and tree with its samples, fit
    MEMORY_LIMIT, no closer than SPACING_MIN, no wider than SPACING_MAX); a piece with few ground triangles for its area (far scenery) is sampled
    at its own triangle size instead. For enclosed multilevel blocks, fit half-metre samples into that same budget
    on a 1/16 m step: one quad at a cave wall otherwise lowers a wide strip of walkable floor with it.
  * Every collision triangle there limits the samples: the piece's own bodies, and every other placed body of the map
    (each placement of its model) brought into the piece's model space for each placement of the piece. A sample
    starts CLEAR under the lowest surface over it (the ground, and under it a tunnel's floor, a basement, a lower
    level: nothing gets filled in). The field over a quad is linear on either of its two triangles (either fold), and
    the collision is linear on each triangle, so their difference peaks at the triangles' vertices and at the
    crossings of their edges with the grid's lines and both diagonal families: at each such point, for each quad
    holding it, the four corners of the quad are lowered by the worst excess of either fold. The field ends at least
    CLEAR under every triangle whichever way the run time folds the quad.
  * A quad without any collision (beyond the edge of an irregular piece, a hole down to nothing) has its corners at
    the field's floor (DIG under its lowest sample): nothing is put over open air.
  * The floor and the ceiling (RAISE over the highest sample) bound the samples at run time too (the u16 storage and
    the bounding volume's tree cover that range): terrain deformation may move a sample anywhere within them.
A city map's ground is mdx terrain defs (type 3, not far-only; `MapLookup.blocks`) with mesh collision in the MAD, with
no FMB ground or beside it (IG_2000MCITY: FMB parks, 50 x 50 m street blocks). Those of XZ area >= AREA_MIN (the one big
field block of a city, the 50 x 50 m tiles of IG_HAIKYO603) get a field the same way, sampled from the MAD's collision
meshes, but CITY_CLEAR under the lowest collision: the buildings' bodies are placed by something other than the mapb, so
their basements are not seen here. A map with neither (an underground map) gets nothing. Maps of an older Havok format (EDF5's 2015, EDF4.1's 2014 hkp) are not read here at all
(tools/make_map_underlay.py says so).

Writing: one body per terrain model named `<model>.<node of the model's ground body>_edf6underlay0` (the map loader
splits body names at '.', the model part picks the placed object: docs/map-format.md), with the model's ground body
cinfo as the template: static (motionType / qualityId as the stock ground), materialId of the ground,
collisionFilterInfo FILTER_INFO (layer 17 in bits 0-4, the 0xD929F0 layout; docs/map-redesign-re-havok.md),
orientation identity and position 0. Its shape is an hknpCompoundShape of one instance, the field, translated to
(x0, 0, z0), the grid's first sample in the model space (a height field's own space starts at its first sample): the
loader merges a model's bodies into one compound and drops every body's own position on the way (0x142C40 calls the
merge 0x1812D0 with no transform, 0x181420 gives each instance the identity: a field placed by its body position lay at
the model's origin, live round 4 2026-12-01), so the field's place is carried by an instance, the one transform the
merged compound keeps (`wrap` / `field_of`).

The model's placements are mapb records: position (+0x04), rotation in degrees (+0x10 x, +0x14 y, +0x18 z), turned
into the object matrix the way the map loader does (0x1169B0: _rotation).
"""
from __future__ import annotations

import concurrent.futures
import contextlib
import hashlib
import math
import os
import re
import struct
import threading
from dataclasses import dataclass, field
from typing import Callable, Iterator

import numpy as np

import bigmap
import hkcms
import hkcms_build
import hkfile
import hkheightfield
import hkshape
import hktag
import map_retile

# A map's decorative rock model (mapb def type 1, .mdx; e.g. sk_randomrock604a, sk_rock505a_set): a crater under it
# takes it (tools/make_destruct_data.py lists it in DESTRUCT props, the run time removes it), so it never holds a dug
# piece's field down (Scene.around).
ROCK_PROP = re.compile(r'(?:^|_)(?:random)?(?:rocks?|stones?)(?=\d|_|$)')
CLEAR = 0.05             # m the field lies under the lowest collision of its quad
DIG = 20.0               # m under the lowest sample the field's floor lies (room for craters at run time)
RAISE = 2.0              # m over the highest sample its ceiling lies
CITY_CLEAR = 3.0        # m the field lies under the lowest collision of a city block: its buildings'
                         # bodies are placed by something other than the mapb, so a basement under the ground block is unseen
BASEMENT_DEPTH = 2.5    # m a building's model reaches under its placement origin to have a basement (its footprint keeps CITY_CLEAR)
PROP_TYPES = frozenset({2, 4, 5, 6, 8})   # mapb def categories of destructible props (trees, signs; make_destruct_data.PROPS):
                                          # never a basement, however deep they reach (a 180 m tree group 4.9 m under its origin)
AREA_MIN = 2000.0       # m^2 of XZ extent a city ground block needs to get a field of its own (a 50 x 50 m tile does)
SPACING_MIN = 1.0        # m between samples on ordinary terrain, at least
CAVE_SPACING = 0.5       # m target on a multilevel block, whose narrow floor runs between steep walls
SPACING_MAX = 2.5        # m between samples the plan allows (a map needing more is reported)
MEMORY_LIMIT = 5 << 20   # run-time bytes the underlay of one map may take (hkheightfield.memory of all its fields: the
                         # spacing is chosen on it, every field's fixed cost included: IG_2000MCITY's 1893 cloned 50 m
                         # blocks cost 2.5 MB of it before a sample, which a sample count alone missed: 6.2 MB)
FILTER_INFO = 0x11       # layer 17 (bits 0-4), group / subsystem / don't-collide 0 (0xD929F0)
STREAM_PREFIX = 'edf6sw_blk_'    # the streamed terrain pool's models (pylib/streamworld.py): their bodies are fields of the
                                 # pool's own, kept by `strip` (no ground mesh stands over them for `build` to solve)
TAG = '_edf6underlay'    # in the node part of every underlay body's name
DECK_TAG = TAG + 'Deck'  # field follows continuous street collision; DESTRUCT pins its basement footprints
DISPATCH_DISTANCE_FIELD = 4  # hknpCollisionDispatchType DISTANCE_FIELD: never written to a map (dispatch_problems)
FAR_ONLY = 0x44          # mapb record: the far-only flag
CHUNK = 1_000_000        # points / (triangle, sample) pairs per step (memory)
THREADS_MAX = min(8, os.cpu_count() or 1)
THREADS = THREADS_MAX    # pieces a build solves at once (`_each`), parts a big piece's kernels run in (`_kernel`);
                         # tools/make_map_underlay.py shares the cores out among its processes
FOOTPRINT_TESTS = 1 << 20   # (footprint, quad) pairs `footprint_mask` tests at once, at most (else footprint by footprint)
SPLIT_FROM = 100_000     # triangles from which `_kernel` runs a native kernel on THREADS parts of them at once
CELLS_FROM = 4096        # triangles of a body from which `_placed_around` culls by `Cells` first (a big ground mesh: an
                         # FMB crater of millions, placed once, overlaps every city block's grid)
CELL_TRIS = 512          # triangles per `Cells` cell on average
CELL_PAD = 1e-3          # m a cell's box is grown by: rounding of its transformed corners never culls a triangle the exact
                         # test keeps
NEAR_PAD = 0.01          # m `_build`'s `near` grows a grid's rectangle by: more than the rounding of a placed box corner
GAP_MOST = 2.0           # m a dug block's ground mesh instance may lie over its field for the run time to close it over a
                         # crater, its triangles pressed flat onto the field in the render (src/terrain_destruct_logic.h
                         # kGapMost; make_destruct_data writes each instance's gap and XZ box): a hump or a rock on the
                         # ground goes with the crater; more (a big rock, a cliff, a bridge deck, a basement roof
                         # CITY_CLEAR over its field) stays
STREET_RELIEF = 0.3      # m a street mesh may rise and fall over its extent and still get a street grid (street_grid)
SPLIT_MARGIN = 0.02      # m: a ground cell is cut at GAP_MOST minus this, and only when it holds ground within GAP_MOST minus
                         # twice this; the field solved again on the cut ground moves by the mesh codec's step (micrometres)
                         # and the u16 storage's (millimetres), far less: the cut ground is never cut again (`_cuts`)
SPLIT_AT = GAP_MOST - SPLIT_MARGIN
CUT_PASSES = 8           # `_build` cuts the ground against its field and solves the field on the cut ground again until
                         # nothing is cut; still cutting after this many passes is a bug

Vec3 = tuple[float, float, float]
Placement = tuple[Vec3, Vec3]          # record position, rotation in degrees (x, y, z)


# ------------------------------------------------------------------------------------------------ map lookup


@dataclass
class MapLookup:
    """What the underlay needs besides the MAD: the terrain pieces (models), every placed model's records (model ->
    placements; model = the def name without its extension, lower case, as the MAD's body names begin)."""
    terrain: list[str]
    placements: dict[str, list[Placement]]
    blocks: list[str] = field(default_factory=list)    # a map without FMB ground: its other terrain defs (type 3)
    block_places: dict[str, int] = field(default_factory=dict)   # FMB or model block -> its terrain records that are not far-only
    basements: list[tuple[float, float, float, float, float, float]] = field(default_factory=list)
    # world XZ footprints (cx, cz, hx, hz, cos, sin; test: u = dx cos - dz sin, v = dx sin + dz cos, |u| <= hx, |v| <= hz)
    # of the buildings with a basement (tools/make_map_underlay.py computes them: pylib reads no models)
    notes: list[str] = field(default_factory=list)     # what the one that filled `basements` could not resolve
    refused: dict[str, str] = field(default_factory=dict)   # block -> why it is not dug (set by build; by the caller
    # before it for a block that is not ground: tools/make_map_underlay.py's DRAWS_NOTHING, pylib/block_visibility.py)

    def diggable(self, model: str) -> bool:
        """A ground block is dug only when it is placed once: a model placed twice is one shared ModelResource, so a pit in
        one placement would be in all of them (docs/map-redesign-re-mdxground.md); and only when its ground bodies are
        compounds of cells (`build` retiles them; one it cannot, it puts in `refused`): a field lying on the ground
        needs the run time to close the pit's cells in the collision."""
        return self.block_places.get(model, 1) == 1 and model not in self.refused

    @classmethod
    def from_mac(cls, mac: bytes) -> 'MapLookup':
        """From the map's MAC (map.mapb)."""
        mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
        terrain: list[str] = []
        blocks: list[str] = []
        placements: dict[str, list[Placement]] = {}
        places: dict[str, int] = {}
        for i in range(mb.rec_n):
            k = mb.def_index(i)
            stem, _, ext = mb.def_name(k).lower().rpartition('.')
            at = mb.rec_off + i * bigmap.REC
            placements.setdefault(stem, []).append((struct.unpack_from('<3f', mb.raw, at + 4),
                                                    struct.unpack_from('<3f', mb.raw, at + 0x10)))
            # FMB ground: a terrain def (type 3; its .mdx entries are far meshes) loaded as .fmep
            if mb.def_type(k) == 3 and not struct.unpack_from('<i', mb.raw, at + FAR_ONLY)[0]:
                group = terrain if ext == 'fmep' else blocks
                places[stem] = places.get(stem, 0) + 1
                if stem not in group:
                    group.append(stem)
        blocks = [b for b in blocks if b not in terrain]
        return cls(terrain, placements, blocks, places)


# ------------------------------------------------------------------------------------------------ geometry


def _rotation(rot: Vec3) -> np.ndarray:
    """A mapb record's rotation (degrees x, y, z) as a column-vector matrix: world = R @ local + position. The map
    loader's own matrix (0x1169B0, sinf / cosf of each angle, row vectors): row x = (cz cy, sz cy, -sy),
    row y = (cz sy sx - sz cx, sz sy sx + cz cx, cy sx), row z = (cz sy cx + sz sx, sz sy cx - cz sx, cy cx)."""
    sx, cx = math.sin(math.radians(rot[0])), math.cos(math.radians(rot[0]))
    sy, cy = math.sin(math.radians(rot[1])), math.cos(math.radians(rot[1]))
    sz, cz = math.sin(math.radians(rot[2])), math.cos(math.radians(rot[2]))
    rows = np.array([[cz * cy, sz * cy, -sy],
                     [cz * sy * sx - sz * cx, sz * sy * sx + cz * cx, cy * sx],
                     [cz * sy * cx + sz * sx, sz * sy * cx - cz * sx, cy * cx]])
    return rows.T


def _transforms(placed: list) -> tuple[np.ndarray, np.ndarray]:
    """(rotations (n, 3, 3), positions (n, 3)) of a model's placements (`_rotation`, mapb position)."""
    return (np.array([_rotation(rot) for _, rot in placed]).reshape(-1, 3, 3),
            np.array([pos for pos, _ in placed], dtype=np.float64).reshape(-1, 3))


@dataclass
class Cells:
    """A body's triangles grouped by an XZ grid of its model space (CELL_TRIS each on average), each group's box (its
    8 corners, grown by CELL_PAD): `_placed_around` transforms the boxes of a placement first and only the triangles of
    the groups that reach the grid. `order` holds the triangle indices group by group (ascending within a group),
    group g is order[start[g]:start[g + 1]]."""
    order: np.ndarray
    start: np.ndarray
    corners: np.ndarray          # (groups, 8, 3)

    @staticmethod
    def of(tri: np.ndarray) -> 'Cells':
        c = tri.mean(1)
        lo, hi = c.min(0), c.max(0)
        side = max(1, int(math.sqrt(len(tri) / CELL_TRIS)))
        span = np.where(hi - lo > 0, hi - lo, 1.0)
        ix = np.minimum(((c[:, 0] - lo[0]) / span[0] * side).astype(np.int64), side - 1)
        iz = np.minimum(((c[:, 2] - lo[2]) / span[2] * side).astype(np.int64), side - 1)
        key = ix * side + iz
        order = np.argsort(key, kind='stable')
        k = key[order]
        start = np.concatenate([[0], np.flatnonzero(k[1:] != k[:-1]) + 1, [len(k)]])
        pts = tri[order]
        tlo = np.minimum.reduceat(pts.min(1), start[:-1]) - CELL_PAD
        thi = np.maximum.reduceat(pts.max(1), start[:-1]) + CELL_PAD
        corners = np.stack([np.stack([(thi if bx else tlo)[:, 0], (thi if by else tlo)[:, 1], (thi if bz else tlo)[:, 2]], 1)
                            for bx in (0, 1) for by in (0, 1) for bz in (0, 1)], 1)
        return Cells(order, start, corners)

    def reaching(self, m: np.ndarray, shift: np.ndarray, glo: np.ndarray, ghi: np.ndarray) -> np.ndarray:
        """The triangle indices (ascending) of the groups whose box, by local = x @ m + shift, reaches the XZ rectangle."""
        c = np.einsum('gec,cd->ged', self.corners, m) + shift
        lo_, hi_ = c.min(1), c.max(1)
        ok = np.flatnonzero((hi_[:, 0] >= glo[0]) & (lo_[:, 0] <= ghi[0]) & (hi_[:, 2] >= glo[1]) & (lo_[:, 2] <= ghi[1]))
        if not len(ok):
            return np.zeros(0, dtype=np.int64)
        first, count = self.start[ok], self.start[ok + 1] - self.start[ok]
        at = np.repeat(first - (np.cumsum(count) - count), count) + np.arange(int(count.sum()))
        return np.sort(self.order[at])


def _into_frame(rows: np.ndarray, basis: np.ndarray) -> np.ndarray:
    """Row vectors times a 3x3 basis. Keep the reduction out of CPU-specific BLAS kernels.

    A rotation relative to itself cancels nearly to zero off the diagonal. Fused products
    leave different residuals there even after conversion to float32.
    """
    return np.einsum('...i,ij->...j', rows, basis, optimize=False)


def _placed_around(tri: np.ndarray, box: np.ndarray, rots: np.ndarray, poss: np.ndarray, r_p: np.ndarray,
                   pos_p: np.ndarray, glo: np.ndarray, ghi: np.ndarray, skip: int,
                   cells: 'Cells | None' = None) -> list[np.ndarray]:
    """The triangles `tri` of a body (corners `box` of its box), placed by every one of its placements (`rots`, `poss`)
    except the `skip`-th, in the model space of a block placed at `pos_p` / `r_p`, those that reach into the XZ rectangle
    glo..ghi. local = R_p^T (R_q t + pos_q - pos_p): row vectors t @ (R_q^T R_p) + (pos_q - pos_p) @ R_p. All placements
    at once (a chunk of them at a time), the ones whose box is outside first dropped. With `cells` (a big body), one
    placement at a time, only the triangles of its groups that reach the rectangle: the same triangles kept, the same
    bytes, in the same order."""
    m = _into_frame(rots.transpose(0, 2, 1), r_p)
    shift = _into_frame(poss - pos_p, r_p)
    c = np.einsum('ec,mcd->med', box, m) + shift[:, None, :]
    lo_, hi_ = c.min(1), c.max(1)
    ok = (hi_[:, 0] >= glo[0]) & (lo_[:, 0] <= ghi[0]) & (hi_[:, 2] >= glo[1]) & (lo_[:, 2] <= ghi[1])
    if 0 <= skip < len(ok):
        ok[skip] = False
    idx = np.flatnonzero(ok)
    out: list[np.ndarray] = []
    if cells is not None:
        for q in idx:                   # the triangles of the groups reaching the grid only: the same arithmetic as below
            cand = cells.reaching(m[q], shift[q], glo, ghi)
            if not len(cand):
                continue
            t = np.einsum('ntc,mcd->mntd', tri[cand], m[q:q + 1]) + shift[q:q + 1][:, None, None, :]
            tlo, thi = t.min(2), t.max(2)
            keep = (thi[..., 0] >= glo[0]) & (tlo[..., 0] <= ghi[0]) & (thi[..., 2] >= glo[1]) & (tlo[..., 2] <= ghi[1])
            if keep.any():
                out.append(t[keep])
        return out
    step = max(1, CHUNK // 2 // len(tri))
    for i0 in range(0, len(idx), step):
        sel = idx[i0:i0 + step]
        t = np.einsum('ntc,mcd->mntd', tri, m[sel]) + shift[sel][:, None, None, :]
        tlo, thi = t.min(2), t.max(2)
        keep = (thi[..., 0] >= glo[0]) & (tlo[..., 0] <= ghi[0]) & (thi[..., 2] >= glo[1]) & (tlo[..., 2] <= ghi[1])
        if keep.any():
            out.append(t[keep])
    return out


class Scene:
    """The bodies of a collision (`bodies[k]` = (its triangles, is a mesh)) placed by their models' placements
    (`xforms`: model -> (rotations, positions), `_transforms`): `around` gives what of them reaches a grid in the model
    space of a placed piece. Every body's triangles are grouped (a big body's by `Cells`, any other's as one group), each
    group with a box no triangle of it leaves, grown by CELL_PAD (rounding of its placed corners never drops a triangle
    the exact test keeps); a placed group whose box misses the grid is skipped whole. Built once per collision: a map's
    pieces all gather from it, natively (native/underlay.cpp edf6_underlay_gather; `_gather_py` the definition)."""

    def __init__(self, bodies: list[tuple[np.ndarray, bool]], model_of: list[str],
                 xforms: dict[str, tuple[np.ndarray, np.ndarray]]) -> None:
        grouped = [_grouped(t) for t, _ in bodies]
        self.tris = [t for t, _ in grouped]
        self.mesh = np.array([bool(m) for _, m in bodies] + [False])
        self.orders: list[np.ndarray | None] = []
        goff, first, count, boxes = [0], [], [], []
        for t, c in grouped:
            groups = 0
            if c is not None:
                self.orders.append(np.ascontiguousarray(c.order, dtype=np.int64))
                first.append(c.start[:-1])
                count.append(np.diff(c.start))
                boxes.append(c.corners)
                groups = len(c.start) - 1
            else:
                self.orders.append(None)
                if len(t):
                    pts = t.reshape(-1, 3)
                    lo, hi = pts.min(0) - CELL_PAD, pts.max(0) + CELL_PAD
                    first.append(np.zeros(1, dtype=np.int64))
                    count.append(np.array([len(t)], dtype=np.int64))
                    boxes.append(np.array([[[x, y, z] for x in (lo[0], hi[0]) for y in (lo[1], hi[1])
                                            for z in (lo[2], hi[2])]]))
                    groups = 1
            goff.append(goff[-1] + groups)
        self.goff = np.array(goff, dtype=np.int64)
        self.gfirst = np.ascontiguousarray(np.concatenate(first) if first else np.zeros(0), dtype=np.int64)
        self.gcount = np.ascontiguousarray(np.concatenate(count) if count else np.zeros(0), dtype=np.int64)
        self.gbox = np.ascontiguousarray(np.concatenate(boxes) if boxes else np.zeros((0, 8, 3)), dtype=np.float64)
        # every placement of every body with triangles: its body, model, number, rotation, position, the world centre
        # of its box and the box's half diagonal (its corners all lie that far from the centre, however it is turned)
        ks, qs, rs, ps, cs, rad = [], [], [], [], [], []
        for k, t in enumerate(self.tris):
            if not len(t) or model_of[k] not in xforms:
                continue
            rots, poss = xforms[model_of[k]]
            box = self.gbox[self.goff[k]:self.goff[k + 1]].reshape(-1, 3)
            lo, hi = box.min(0), box.max(0)
            ks.append(np.full(len(poss), k, dtype=np.int64))
            qs.append(np.arange(len(poss), dtype=np.int64))
            rs.append(rots)
            ps.append(poss)
            cs.append(np.einsum('c,mdc->md', (lo + hi) * 0.5, rots) + poss)
            rad.append(np.full(len(poss), float(np.linalg.norm(hi - lo)) * 0.5))
        self.model_of = model_of
        self.pk = np.concatenate(ks) if ks else np.zeros(0, dtype=np.int64)
        self.pq = np.concatenate(qs) if qs else np.zeros(0, dtype=np.int64)
        self.prot = np.concatenate(rs) if rs else np.zeros((0, 3, 3))
        self.ppos = np.concatenate(ps) if ps else np.zeros((0, 3))
        self.pc = np.concatenate(cs) if cs else np.zeros((0, 3))
        self.pr = np.concatenate(rad) if rad else np.zeros(0)
        self.pmodel = np.array([model_of[k] for k in self.pk.tolist()], dtype=object)
        # the decorative rocks (ROCK_PROP): a crater takes them (DESTRUCT props), so a dug piece's field is not held under
        # their buried bases (2026-12-10 IG_HEIGEN507: 2.4..4.35 m under the ground around six rock sets, which then
        # stood over the craters undug, the ground under them with them)
        self.removable = np.array([bool(ROCK_PROP.search(str(m))) for m in self.pmodel], dtype=bool)
        self.ptrs = np.array([t.ctypes.data for t in self.tris] + [0], dtype=np.int64)
        self.optrs = np.array([o.ctypes.data if o is not None else 0 for o in self.orders] + [0], dtype=np.int64)
        self._local = threading.local()     # each thread's gather buffer (`_each`: pieces gather on threads)

    def around(self, places: list[tuple[np.ndarray, np.ndarray, int]], glo: np.ndarray, ghi: np.ndarray,
               own: list[int] = (), model: str | None = None, meshes_only: bool = False,
               no_rocks: bool = False) -> np.ndarray:
        """The triangles (n, 3, 3) reaching the XZ rectangle glo..ghi of a piece's model space: those of the bodies `own`
        as they are (in that model space already), and for every placement (rotation r_p, position pos_p, number q) of
        the piece those of every placed body (local = R_p^T (R_q t + pos_q - pos_p)) whose placement's sphere comes
        within NEAR_PAD of the rectangle, but placement q of `model` (the piece's own there: its bodies are `own`) and,
        `meshes_only`, the bodies that are no mesh (convex volumes: water) and, `no_rocks` (a piece placed once: dug),
        the decorative rocks (ROCK_PROP: a crater takes them)."""
        own = list(own)
        pk = [np.array(own, dtype=np.int64)]
        pm = [np.repeat(np.eye(3)[None], len(own), 0)]
        ps = [np.zeros((len(own), 3))]
        mine = self.pmodel == model if model is not None else np.zeros(len(self.pk), dtype=bool)
        drop = ~self.mesh[self.pk] if meshes_only else np.zeros(len(self.pk), dtype=bool)
        if no_rocks:
            drop = drop | self.removable
        for r_p, pos_p, q in places:
            lc = _into_frame(self.pc - pos_p, r_p)
            rs = self.pr
            ok = ((lc[:, 0] + rs >= glo[0] - NEAR_PAD) & (lc[:, 0] - rs <= ghi[0] + NEAR_PAD)
                  & (lc[:, 2] + rs >= glo[1] - NEAR_PAD) & (lc[:, 2] - rs <= ghi[1] + NEAR_PAD) & ~drop
                  & ~(mine & (self.pq == q)))
            sel = np.flatnonzero(ok)
            pk.append(self.pk[sel])
            pm.append(_into_frame(self.prot[sel].transpose(0, 2, 1), r_p))
            ps.append(_into_frame(self.ppos[sel] - pos_p, r_p))
        k = np.ascontiguousarray(np.concatenate(pk), dtype=np.int64)
        if not len(k):
            return np.zeros((0, 3, 3))
        m = np.ascontiguousarray(np.concatenate(pm), dtype=np.float64)
        s = np.ascontiguousarray(np.concatenate(ps), dtype=np.float64)
        lib = _native()
        if lib is None:
            return _gather_py(self, k, m, s, glo, ghi)
        rect = (float(glo[0]), float(glo[1]), float(ghi[0]), float(ghi[1]))
        out = getattr(self._local, 'out', None)
        if out is None:
            out = self._local.out = np.zeros((1 << 16, 3, 3))
        while True:
            n = lib.edf6_underlay_gather(self.ptrs.ctypes.data, self.optrs.ctypes.data, self.goff.ctypes.data,
                                         self.gfirst.ctypes.data, self.gcount.ctypes.data, self.gbox.ctypes.data,
                                         k.ctypes.data, m.ctypes.data, s.ctypes.data, len(k), *rect,
                                         out.ctypes.data, len(out))
            if n <= len(out):
                return out[:n].copy()
            out = self._local.out = np.zeros((max(n, 2 * len(out)), 3, 3))


def _gather_py(scene: Scene, pk: np.ndarray, pm: np.ndarray, ps: np.ndarray, glo: np.ndarray,
               ghi: np.ndarray) -> np.ndarray:
    """native/underlay.cpp's edf6_underlay_gather: body pk[i]'s triangles placed by x @ pm[i] + ps[i], of the groups
    whose placed box reaches the rectangle those whose placed XZ box reaches it; pair by pair, group by group."""
    out = []
    for k, m, s in zip(pk.tolist(), pm, ps):
        g0, g1 = int(scene.goff[k]), int(scene.goff[k + 1])
        if g1 == g0:
            continue
        c = np.einsum('gec,cd->ged', scene.gbox[g0:g1], m) + s
        lo, hi = c.min(1), c.max(1)
        ok = np.flatnonzero((hi[:, 0] >= glo[0]) & (lo[:, 0] <= ghi[0]) & (hi[:, 2] >= glo[1]) & (lo[:, 2] <= ghi[1]))
        if not len(ok):
            continue
        first, count = scene.gfirst[g0 + ok], scene.gcount[g0 + ok]
        at = np.repeat(first - (np.cumsum(count) - count), count) + np.arange(int(count.sum()))
        order = scene.orders[k]
        t = np.einsum('ntc,cd->ntd', scene.tris[k][order[at] if order is not None else at], m) + s
        tlo, thi = t.min(1), t.max(1)
        keep = (thi[:, 0] >= glo[0]) & (tlo[:, 0] <= ghi[0]) & (thi[:, 2] >= glo[1]) & (tlo[:, 2] <= ghi[1])
        out.append(t[keep])
    return np.concatenate(out) if out else np.zeros((0, 3, 3))


_DECODED: dict[bytes, np.ndarray] | None = None     # `decoded`: compressed mesh content -> its triangles
_GROUPED: dict[int, tuple] | None = None            # `decoded`: id(a body's triangles) -> (them, `_grouped` of them)
_READ: dict[bytes, tuple] | None = None              # `decoded`: a collision.hkt -> (its Shapes, their bodies)


def _grouped(t: np.ndarray) -> tuple[np.ndarray, 'Cells | None']:
    """(a body's triangles as (n, 3, 3) contiguous float64, their `Cells` when CELLS_FROM or more): `Scene`'s per body,
    within `decoded` made once per triangle array (a body the retile / split left as it was keeps its array, `_read`)."""
    got = _GROUPED.get(id(t)) if _GROUPED is not None else None
    if got is not None and got[0] is t:
        return got[1]
    tt = np.ascontiguousarray(t, dtype=np.float64).reshape(-1, 3, 3)
    out = tt, (Cells.of(tt) if len(tt) >= CELLS_FROM else None)
    if _GROUPED is not None:
        _GROUPED[id(t)] = (t, out)          # holding `t`: its id is not another array's while it is here
    return out


def _read(hkt: bytes, was: tuple | None = None, changed: set[str] = frozenset()) -> tuple['Shapes', list]:
    """(Shapes(hkt), every body's (triangles, is a mesh)). `was`: (Shapes, bodies) of the file `hkt` was written from
    with only the bodies named `changed` given other shapes (map_retile.retile / split: the same bodies in the same
    order, same names): the others' are taken from it as they are (the same arrays). Within `decoded`, a file read
    before is not read again (`screen` and `build` read the same MAD)."""
    if was is None and _READ is not None and hkt in _READ:
        return _READ[hkt]
    shapes = Shapes(hkt)
    if was is None:
        bodies = [shapes.body(k) for k in range(len(shapes.bodies))]
        if _READ is not None:
            _READ[hkt] = shapes, bodies
        return shapes, bodies
    old, old_bodies = was
    if [b[0] for b in shapes.bodies] != [b[0] for b in old.bodies]:
        raise ValueError('the collision was rewritten with other bodies than it had')
    shapes.unknown = dict(old.unknown)      # the bodies changed are ground meshes, shapes all known
    return shapes, [shapes.body(k) if b[0] in changed else old_bodies[k] for k, b in enumerate(shapes.bodies)]


@contextlib.contextmanager
def decoded() -> Iterator[None]:
    """Within it, every `Shapes` decodes a compressed mesh of the same content (`hkcms.Cms.content`) once: a map's build
    reads its collision again after each retile / split / clone, where most meshes are the same bytes. The triangles
    are the same arrays (read-only), freed on leaving. And the meshes the retile makes of a soup (map_retile.made), a
    collision file's bodies read once (`_read`), a body's grouping for `Scene` made once (`_grouped`)."""
    global _DECODED, _GROUPED, _READ
    outer = _DECODED, _GROUPED, _READ
    if outer[0] is None:
        _DECODED, _GROUPED, _READ = {}, {}, {}
    try:
        with map_retile.made():
            yield
    finally:
        _DECODED, _GROUPED, _READ = outer


def _quat_mat(q) -> np.ndarray:  # noqa: ANN001
    return np.array(hkshape.quat_matrix(tuple(q)), dtype=np.float64)


class Shapes:
    """Triangles of every body of a collision.hkt in its model space: meshes (compressed meshes, compounds of them)
    as their triangles, convex shapes (convex hulls, boxes) as their hull faces."""

    def __init__(self, hkt: bytes) -> None:
        self.tag = t = hktag.Tag(hkt)
        self.buf = bytearray(hkt)
        self.inst = t.size('hknpShapeInstance')
        self.io = {m: t.offset('hknpShapeInstance', m) for m in ('rotation', 'translation', 'scale', 'shape')}
        self.unknown: dict[str, int] = {}
        self.cache: dict[int, tuple[np.ndarray, bool]] = {}
        B = 'hknpPhysicsSystemData::bodyCinfoWithAttachment'
        o = {m: t.offset(B, m) for m in ('shape', 'name', 'position', 'orientation')}
        scene = t.root_variant('hknpPhysicsSceneData')
        _, sat, ns = t.item(t.u32(scene + t.offset('hknpPhysicsSceneData', 'systemDatas')))
        self.bodies: list[tuple[str, int, Vec3, tuple]] = []      # name, shape item, position, orientation
        for k in range(ns):
            _, sys_at, _ = t.item(t.u32(sat + 4 * k))
            bi = t.u32(sys_at + t.offset('hknpPhysicsSystemData', 'bodyCinfos'))
            if not bi:
                continue
            _, bat, nb = t.item(bi)
            for j in range(nb):
                at = bat + j * t.size(B)
                self.bodies.append((t.cstr(t.u32(at + o['name'])), t.u32(at + o['shape']),
                                    struct.unpack_from('<3f', hkt, at + o['position']),
                                    struct.unpack_from('<4f', hkt, at + o['orientation'])))

    def _arr(self, item: int) -> tuple[str, int, int, int]:
        ty, at, n = self.tag.item(item)
        return ty, at, n, (self.tag.size(ty) if n else 0)

    def _convex(self, item: int) -> np.ndarray | None:
        t = self.tag
        ty, at, _ = t.item(item)
        if 'hull' not in t.members(t.type_index(ty)):
            return None
        hull = at + t.offset(ty, 'hull')
        H = 'hknpConvexHull'
        vi, fi, ii = (t.u32(hull + t.offset(H, m)) for m in ('vertices', 'faces', 'indices'))
        if not vi:
            return np.zeros((0, 3, 3))
        vty, vat, nv, vsz = self._arr(vi)
        verts = np.array([struct.unpack_from('<3f', self.buf, vat + k * vsz) for k in range(nv)])
        if not fi or not ii:
            return np.zeros((0, 3, 3))
        fty, fat, nf, fsz = self._arr(fi)
        _, iat, ni, _ = self._arr(ii)
        idx = bytes(self.buf[iat:iat + ni])
        of, on = t.offset(fty, 'firstIndex'), t.offset(fty, 'numIndices')
        out = []
        for k in range(nf):
            first = struct.unpack_from('<H', self.buf, fat + k * fsz + of)[0]
            num = self.buf[fat + k * fsz + on]
            loop = idx[first:first + num]
            out += [(verts[loop[0]], verts[loop[j]], verts[loop[j + 1]]) for j in range(1, num - 1)]
        return np.array(out).reshape(-1, 3, 3)

    def shape(self, item: int) -> tuple[np.ndarray, bool]:
        """(triangles, is a mesh) of one shape."""
        got = self.cache.get(item)
        if got is None:
            got = self.cache[item] = self._shape(item)
        return got

    def _shape(self, item: int) -> tuple[np.ndarray, bool]:
        t = self.tag
        ty = t.item(item)[0]
        if ty == 'hknpCompressedMeshShape':
            if _DECODED is None:
                return hkcms.Cms(t, self.buf, item).triangles(), True
            key = hkcms.Cms.content(t, self.buf, item)
            tri = _DECODED.get(key)
            if tri is None:
                tri = _DECODED[key] = hkcms.Cms(t, self.buf, item).triangles()
                tri.flags.writeable = False
            return tri, True
        if ty == 'hknpCompoundShape':
            _, at, _ = t.item(item)
            _, iat, n = t.item(t.u32(at + t.offset('hknpCompoundShape', 'instances')))
            out, mesh = [], False
            for k in range(n):
                ia = iat + k * self.inst
                sh = t.u32(ia + self.io['shape'])
                if not sh:
                    continue
                tri, m = self.shape(sh)
                mesh |= m
                if not len(tri):
                    continue
                q = struct.unpack_from('<4f', self.buf, ia + self.io['rotation'])
                tr = np.array(struct.unpack_from('<3f', self.buf, ia + self.io['translation']))
                sc = np.array(struct.unpack_from('<3f', self.buf, ia + self.io['scale']))
                out.append((tri * sc) @ _quat_mat(q).T + tr)
            return (np.concatenate(out) if out else np.zeros((0, 3, 3))), mesh
        tri = self._convex(item)
        if tri is None:
            self.unknown[ty] = self.unknown.get(ty, 0) + 1
            return np.zeros((0, 3, 3)), False
        return tri, False

    def body(self, k: int) -> tuple[np.ndarray, bool]:
        name, item, pos, rot = self.bodies[k]
        if not item:
            return np.zeros((0, 3, 3)), False
        tri, mesh = self.shape(item)
        if any(abs(v) > 1e-6 for v in pos) or abs(abs(rot[3]) - 1) > 1e-6:
            tri = tri @ _quat_mat(rot).T + np.array(pos)
        return tri, mesh


# ------------------------------------------------------------------------------------------------ the field


@dataclass
class Grid:
    x0: float
    z0: float
    d: float
    nx: int                  # quads along x (samples nx + 1)
    nz: int

    @staticmethod
    def over(lo: np.ndarray, hi: np.ndarray, d: float) -> 'Grid':
        """Samples d apart from (lo x, lo z) covering hi."""
        nx = max(1, math.ceil((hi[0] - lo[0]) / d - 1e-9))
        nz = max(1, math.ceil((hi[2] - lo[2]) / d - 1e-9))
        return Grid(float(lo[0]), float(lo[2]), d, nx, nz)

    @property
    def samples(self) -> int:
        return (self.nx + 1) * (self.nz + 1)


def _chunks(cnt: np.ndarray):  # noqa: ANN202
    """(item index, ordinal within its item) of `cnt[i]` entries per item i, CHUNK entries at a time (an item whole)."""
    ends = np.cumsum(cnt)
    start = 0
    while start < len(cnt):
        base = ends[start - 1] if start else 0
        stop = max(start + 1, int(np.searchsorted(ends, base + CHUNK, side='right')))
        c = cnt[start:stop]
        k = np.repeat(np.arange(start, stop), c)
        yield k, np.arange(len(k)) - np.repeat(np.cumsum(c) - c, c)
        start = stop


def _each(f: Callable, items: list) -> list:
    """[f(*item) for item in items], THREADS at once: a piece's field is numpy and native/underlay.cpp, both letting
    go of the GIL, and pieces share nothing they change (a Scene's gather buffer is its thread's). In the items' order:
    the same build at any THREADS."""
    if THREADS <= 1 or len(items) <= 1:
        return [f(*it) for it in items]
    with concurrent.futures.ThreadPoolExecutor(min(THREADS, len(items))) as pool:
        return list(pool.map(lambda it: f(*it), items))


def _native():  # noqa: ANN202
    import edf6native
    return edf6native.lib()


def _grid_args(tri: np.ndarray, g: Grid) -> tuple:
    return tri.ctypes.data, len(tri), float(g.x0), float(g.z0), float(g.d), int(g.nx), int(g.nz)


def _kernel(tri: np.ndarray, shape: tuple[int, int], fill: float, ufunc: np.ufunc,
            run: Callable[[np.ndarray, np.ndarray], int]) -> np.ndarray | None:
    """A native kernel's array (`shape`, from `fill`) over the triangles `tri` (contiguous float64): run(triangles, out)
    lowers / raises `out` by each triangle (0: a NaN among them, nothing done). Every kernel of native/underlay.cpp only
    reduces (`ufunc`: np.minimum / np.maximum, the NaN kept as the kernel keeps it), so the triangles may come in any
    order and in parts: from SPLIT_FROM of them, THREADS parts at once (the DLL lets go of the GIL), each into an array of
    its own, these reduced. None: a NaN (the caller's numpy path)."""
    parts = THREADS if len(tri) >= SPLIT_FROM else 1
    outs = [np.full(shape, fill) for _ in range(parts)]
    if parts == 1:
        return outs[0] if run(tri, outs[0]) else None
    with concurrent.futures.ThreadPoolExecutor(parts) as pool:
        if not all(pool.map(run, np.array_split(tri, parts), outs)):
            return None
    for o in outs[1:]:
        ufunc(outs[0], o, out=outs[0])
    return outs[0]


def _surface(tri: np.ndarray, g: Grid, out: np.ndarray) -> None:
    """_surface_py, natively when native/underlay.cpp's DLL is there (pylib/edf6native.py)."""
    lib = _native()
    if lib is not None and len(tri):
        t = np.ascontiguousarray(tri, dtype=np.float64)
        got = _kernel(t, out.shape, np.inf, np.minimum,
                      lambda part, o: lib.edf6_underlay_surface(*_grid_args(part, g), o.ctypes.data))
        if got is not None:
            np.minimum(out, got, out=out)   # the kernel's step (_NPY_MIN): a NaN in `out` stays
            return
    _surface_py(tri, g, out)


def _surface_py(tri: np.ndarray, g: Grid, out: np.ndarray) -> None:
    """The lowest triangle over every sample point (`out` lowered in place, +inf where none)."""
    if not len(tri):
        return
    d = g.d
    xs, zs = tri[:, :, 0], tri[:, :, 2]
    i0 = np.maximum(np.ceil((xs.min(1) - g.x0) / d - 1e-9).astype(np.int64), 0)
    i1 = np.minimum(np.floor((xs.max(1) - g.x0) / d + 1e-9).astype(np.int64), g.nx)
    j0 = np.maximum(np.ceil((zs.min(1) - g.z0) / d - 1e-9).astype(np.int64), 0)
    j1 = np.minimum(np.floor((zs.max(1) - g.z0) / d + 1e-9).astype(np.int64), g.nz)
    keep = (i1 >= i0) & (j1 >= j0)
    tri, i0, i1, j0, j1 = tri[keep], i0[keep], i1[keep], j0[keep], j1[keep]
    if not len(tri):
        return
    w = j1 - j0 + 1
    for k, off in _chunks((i1 - i0 + 1) * w):
        si = i0[k] + off // w[k]
        sj = j0[k] + off % w[k]
        px, pz = g.x0 + si * d, g.z0 + sj * d
        t = tri[k]
        ax, az = t[:, 0, 0], t[:, 0, 2]
        e1x, e1z = t[:, 1, 0] - ax, t[:, 1, 2] - az
        e2x, e2z = t[:, 2, 0] - ax, t[:, 2, 2] - az
        det = e1x * e2z - e2x * e1z
        ok = np.abs(det) > 1e-12
        det = np.where(ok, det, 1.0)
        u = ((px - ax) * e2z - e2x * (pz - az)) / det
        v = (e1x * (pz - az) - (px - ax) * e1z) / det
        eps = 1e-9
        inside = ok & (u >= -eps) & (v >= -eps) & (u + v <= 1 + eps)
        y = t[:, 0, 1] + u * (t[:, 1, 1] - t[:, 0, 1]) + v * (t[:, 2, 1] - t[:, 0, 1])
        np.minimum.at(out, (si[inside], sj[inside]), y[inside])


def _points(tri: np.ndarray, g: Grid):  # noqa: ANN202
    """The points where the difference between a triangle and the field can be least, in batches of (x, z, y): the
    triangles' vertices and their edges' crossings with the grid's lines and both diagonals of every quad (whichever
    fold the field uses, over one fold triangle the difference is linear over each piece of a triangle, so its least
    value lies on these points or on the quad's corners)."""
    d = g.d
    for t0 in range(0, len(tri), CHUNK // 8):
        t = tri[t0:t0 + CHUNK // 8]
        pts = t.reshape(-1, 3)
        yield pts[:, 0], pts[:, 2], pts[:, 1]
        a = np.concatenate([t[:, 0], t[:, 1], t[:, 2]])
        b = np.concatenate([t[:, 1], t[:, 2], t[:, 0]])
        ua, ub = (a[:, 0] - g.x0) / d, (b[:, 0] - g.x0) / d
        va, vb = (a[:, 2] - g.z0) / d, (b[:, 2] - g.z0) / d
        for fa, fb in ((ua, ub), (va, vb), (ua - va, ub - vb), (ua + va, ub + vb)):
            lo, hi = np.minimum(fa, fb), np.maximum(fa, fb)
            k0 = np.ceil(lo).astype(np.int64)
            k1 = np.floor(hi).astype(np.int64)
            cnt = np.where(hi - lo > 1e-12, np.maximum(k1 - k0 + 1, 0), 0)
            for e, off in _chunks(cnt):
                s = (k0[e] + off - fa[e]) / (fb[e] - fa[e])
                q = a[e] + s[:, None] * (b[e] - a[e])
                yield q[:, 0], q[:, 2], q[:, 1]


def _quads(x: np.ndarray, z: np.ndarray, g: Grid):  # noqa: ANN202
    """(point index, quad i, quad j, u, v within the quad) of every quad each point lies in (on a line: both sides)."""
    fx, fz = (x - g.x0) / g.d, (z - g.z0) / g.d
    i, j = np.floor(fx).astype(np.int64), np.floor(fz).astype(np.int64)
    ri, rj = fx - i, fz - j
    on_i = (ri < 1e-7) | (ri > 1 - 1e-7)
    on_j = (rj < 1e-7) | (rj > 1 - 1e-7)
    i = np.where(ri > 1 - 1e-7, i + 1, i)
    j = np.where(rj > 1 - 1e-7, j + 1, j)
    idx = np.arange(len(x))
    for di, dj, m in ((0, 0, None), (-1, 0, on_i), (0, -1, on_j), (-1, -1, on_i & on_j)):
        sel = idx if m is None else idx[m]
        qi, qj = i[sel] + di, j[sel] + dj
        ok = (qi >= 0) & (qi < g.nx) & (qj >= 0) & (qj < g.nz)
        sel, qi, qj = sel[ok], qi[ok], qj[ok]
        yield sel, qi, qj, np.clip(fx[sel] - qi, 0, 1), np.clip(fz[sel] - qj, 0, 1)


def _field_max(h: np.ndarray, qi: np.ndarray, qj: np.ndarray, u: np.ndarray, v: np.ndarray) -> np.ndarray:
    """The field at (u, v) of quads (qi, qj), the higher of its two folds."""
    h00, h10, h01, h11 = h[qi, qj], h[qi + 1, qj], h[qi, qj + 1], h[qi + 1, qj + 1]
    fa = np.where(u >= v, h00 + u * (h10 - h00) + v * (h11 - h10), h00 + v * (h01 - h00) + u * (h11 - h01))
    fb = np.where(u + v <= 1, h00 + u * (h10 - h00) + v * (h01 - h00),
                  h11 + (1 - u) * (h01 - h11) + (1 - v) * (h10 - h11))
    return np.maximum(fa, fb)


def _surface_quads(tri: np.ndarray, g: Grid) -> tuple[np.ndarray, np.ndarray]:
    """(the lowest triangle over every sample, the lowest point of the triangles in every quad: +inf where none)."""
    surf = np.full((g.nx + 1, g.nz + 1), np.inf)
    _surface(tri, g, surf)
    return surf, _quad_min(tri, g)


def _quad_min(tri: np.ndarray, g: Grid) -> np.ndarray:
    """_quad_min_py, natively when native/underlay.cpp's DLL is there (pylib/edf6native.py)."""
    lib = _native()
    if lib is not None and len(tri):
        qmin = _kernel(np.ascontiguousarray(tri, dtype=np.float64), (g.nx, g.nz), np.inf, np.minimum,
                       lambda part, o: lib.edf6_underlay_quad_min(*_grid_args(part, g), o.ctypes.data))
        if qmin is not None:
            return qmin
    return _quad_min_py(tri, g)


def _quad_min_py(tri: np.ndarray, g: Grid) -> np.ndarray:
    """The lowest point of the triangles in every quad (nx, nz): +inf where none."""
    qmin = np.full((g.nx, g.nz), np.inf)
    for x, z, y in _points(tri, g):
        for sel, qi, qj, _u, _v in _quads(x, z, g):
            np.minimum.at(qmin, (qi, qj), y[sel])
    return qmin


def _lower(tri: np.ndarray, g: Grid, h: np.ndarray, qclear: np.ndarray) -> np.ndarray:
    """_lower_py, natively when native/underlay.cpp's DLL is there (pylib/edf6native.py)."""
    lib = _native()
    if lib is not None and len(tri):
        hh = np.ascontiguousarray(h, dtype=np.float64)
        qc = np.ascontiguousarray(qclear, dtype=np.float64)
        lower = _kernel(np.ascontiguousarray(tri, dtype=np.float64), (g.nx, g.nz), 0.0, np.maximum,
                        lambda part, o: lib.edf6_underlay_lower(*_grid_args(part, g), hh.ctypes.data, qc.ctypes.data,
                                                                o.ctypes.data))
        if lower is not None:
            return lower
    return _lower_py(tri, g, h, qclear)


def _lower_py(tri: np.ndarray, g: Grid, h: np.ndarray, qclear: np.ndarray) -> np.ndarray:
    """How far each quad's corners must drop (nx, nz): the most the field `h` (either fold) exceeds a triangle minus its
    quad's clearance `qclear` at a point of `_points` in it."""
    lower = np.zeros((g.nx, g.nz))
    for x, z, y in _points(tri, g):
        for sel, qi, qj, u, v in _quads(x, z, g):
            over = _field_max(h, qi, qj, u, v) - (y[sel] - qclear[qi, qj])
            pos = over > 0
            np.maximum.at(lower, (qi[pos], qj[pos]), over[pos])
    return lower


def _quad_low(surf: np.ndarray, qmin: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """(quads with collision, the lowest point of the collision in each: +inf elsewhere). A quad where a sample lies inside
    a triangle has collision too (a triangle covering the whole quad)."""
    s = np.isfinite(surf)
    touched = np.isfinite(qmin) | (s[:-1, :-1] & s[1:, :-1] & s[:-1, 1:] & s[1:, 1:])
    low = np.where(touched, np.minimum(qmin, np.minimum.reduce([surf[:-1, :-1], surf[1:, :-1], surf[:-1, 1:],
                                                                 surf[1:, 1:]])), np.inf)
    return touched, low


def _fine(g: Grid, touched: np.ndarray, low: np.ndarray, ground: np.ndarray,
          forced: np.ndarray | None) -> tuple[np.ndarray, np.ndarray]:
    """(the quads that lie CLEAR under a dug block's ground, the quads whose four corners the ground covers): `solve`'s
    test, with `touched` / `low` its `_quad_low` of all the collision."""
    gsurf, gqmin = _surface_quads(ground, g)
    gs = np.isfinite(gsurf)
    covered = gs[:-1, :-1] & gs[1:, :-1] & gs[:-1, 1:] & gs[1:, 1:]
    _, glow = _quad_low(gsurf, gqmin)
    fine = touched & covered & (glow <= low + 1e-4)            # nothing under the ground in this quad
    if forced is not None:
        fine &= ~forced
    return fine, covered


def clear_quads(tri: np.ndarray, g: Grid, ground: np.ndarray, forced: np.ndarray | None = None) -> int:
    """How many quads `solve` would lay CLEAR under the ground (its info['clear_quads']), without solving the field."""
    touched, low = _quad_low(*_surface_quads(tri, g))
    return int(_fine(g, touched, low, ground, forced)[0].sum())


def solve(tri: np.ndarray, g: Grid, clear: float = CLEAR, ground: np.ndarray | None = None,
          forced: np.ndarray | None = None, info: dict | None = None) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """(samples h (nx + 1, nz + 1), quads with collision (nx, nz), the lowest triangle over every sample) of the
    field under `tri` (in the grid's space): every sample at the lowest triangle over it, its clearance lower (where none
    is: under the lowest point of its quads); then the four corners of every quad lowered by the most the field
    (either fold) exceeds a triangle minus its quad's clearance at a point of `_points` in it: the field ends up under
    every triangle by at least that clearance. Samples of quads without collision are left at +inf.

    The clearance is `clear`, except with `ground` (triangles of the piece's own ground, the dug surface; `tri` holds
    them too): a quad whose four corners the ground covers and under which the ground is the lowest collision (nothing
    under it in the quad) lies CLEAR under it; every other quad (a hole, an entrance, outside the block) `clear` under,
    and so do the quads `forced` (bool per quad: a basement's footprint). A sample takes the larger clearance of the
    quads around it. `info` gets the counts (clear_quads, city_quads, basement_quads)."""
    surf, qmin = _surface_quads(tri, g)
    touched, low = _quad_low(surf, qmin)
    qclear = np.full((g.nx, g.nz), clear)
    if ground is not None:
        fine, covered = _fine(g, touched, low, ground, forced)
        qclear[fine] = CLEAR
        if info is not None:
            info['clear_quads'] = int(fine.sum())
            info['city_quads'] = int((touched & ~fine).sum())
            info['basement_quads'] = int((touched & forced).sum()) if forced is not None else 0
            rest = touched & ~fine                                                      # why else a quad stays CITY
            if forced is not None:
                rest &= ~forced
            info['uncovered_quads'] = int((rest & ~covered).sum())                    # the ground does not cover its corners
            info['buried_quads'] = int((rest & covered).sum())                        # collision lies under the ground
    near = np.full((g.nx + 1, g.nz + 1), np.inf)
    sample_clear = np.zeros((g.nx + 1, g.nz + 1))
    for di in (0, 1):
        for dj in (0, 1):
            sl = (slice(di, di + g.nx), slice(dj, dj + g.nz))
            near[sl] = np.minimum(near[sl], low)
            sample_clear[sl] = np.maximum(sample_clear[sl], np.where(touched, qclear, 0.0))
    sample_clear = np.where(sample_clear > 0, sample_clear, clear)
    h = np.where(np.isfinite(surf), surf, near) - sample_clear
    lower = _lower(tri, g, h, qclear)
    drop = np.zeros_like(h)
    for di in (0, 1):
        for dj in (0, 1):
            sl = (slice(di, di + g.nx), slice(dj, dj + g.nz))
            drop[sl] = np.maximum(drop[sl], lower)
    return h - drop, touched, surf


def footprint_mask(g: Grid, basements: list | np.ndarray, pos: Vec3, rot: Vec3) -> np.ndarray:
    """The quads (nx, nz) of the grid (the model space of a block placed at `pos` / `rot`) that a basement footprint
    (world XZ rectangles, see MapLookup.basements) touches: a quad whose centre lies in the rectangle grown by 3/4 of the
    spacing (its half diagonal and a little). The model's Y is taken as 0 (a block is turned about the vertical)."""
    mask = np.zeros((g.nx, g.nz), dtype=bool)
    r, p = _rotation(rot), np.array(pos)
    grow = 0.75 * g.d
    if not len(basements):
        return mask
    # the footprints whose window below can hold a quad: a corner lies no farther from the centre than
    # (hx + hz) (|c| + |s|), and the window takes a quad past the corners' extent on each side (two spacings here)
    b = np.asarray(basements, dtype=np.float64).reshape(-1, 6)     # a build passes them as one array (`_build`)
    reach = (b[:, 2] + b[:, 3] + 2 * grow) * (np.abs(b[:, 4]) + np.abs(b[:, 5])) + 2 * g.d
    lc = (np.stack([b[:, 0], np.full(len(b), float(pos[1])), b[:, 1]], 1) - p) @ r
    maybe = ((lc[:, 0] + reach >= g.x0) & (lc[:, 0] - reach <= g.x0 + g.nx * g.d)
             & (lc[:, 2] + reach >= g.z0) & (lc[:, 2] - reach <= g.z0 + g.nz * g.d))
    near = b[maybe]
    if len(near) * g.nx * g.nz <= FOOTPRINT_TESTS:
        # every quad against every footprint at once (a block's grid): the windows below hold every quad whose centre
        # lies in a footprint, so testing all of them marks the same quads
        gx, gz = np.meshgrid(g.x0 + (np.arange(g.nx) + 0.5) * g.d, g.z0 + (np.arange(g.nz) + 0.5) * g.d, indexing='ij')
        w = np.stack([gx, np.zeros_like(gx), gz], axis=-1) @ r.T + p
        cx, cz, hx, hz, c, s = (near[:, k, None, None] for k in range(6))
        dx, dz = w[None, ..., 0] - cx, w[None, ..., 2] - cz
        return ((np.abs(dx * c - dz * s) <= hx + grow) & (np.abs(dx * s + dz * c) <= hz + grow)).any(0)
    for cx, cz, hx, hz, c, s in near.tolist():
        hx, hz = hx + grow, hz + grow
        corners = np.array([[cx + su * hx * c + sv * hz * s, pos[1], cz - su * hx * s + sv * hz * c]
                            for su in (-1, 1) for sv in (-1, 1)])
        local = (corners - p) @ r                                   # R^T (world - pos)
        i0 = max(int(math.floor((local[:, 0].min() - g.x0) / g.d)) - 1, 0)
        i1 = min(int(math.ceil((local[:, 0].max() - g.x0) / g.d)) + 1, g.nx)
        j0 = max(int(math.floor((local[:, 2].min() - g.z0) / g.d)) - 1, 0)
        j1 = min(int(math.ceil((local[:, 2].max() - g.z0) / g.d)) + 1, g.nz)
        if i1 <= i0 or j1 <= j0:
            continue
        lx = g.x0 + (np.arange(i0, i1) + 0.5) * g.d
        lz = g.z0 + (np.arange(j0, j1) + 0.5) * g.d
        gx, gz = np.meshgrid(lx, lz, indexing='ij')
        w = np.stack([gx, np.zeros_like(gx), gz], axis=-1) @ r.T + p
        dx, dz = w[..., 0] - cx, w[..., 2] - cz
        u, v = dx * c - dz * s, dx * s + dz * c
        mask[i0:i1, j0:j1] |= (np.abs(u) <= hx) & (np.abs(v) <= hz)
    return mask


def settle(h: np.ndarray, touched: np.ndarray, d: float) -> hkheightfield.Field:
    """The field of `solve`'s samples: those of no quad with collision at the floor (DIG under the lowest other one:
    nothing over open air), the ceiling RAISE over the highest."""
    keep = np.zeros(h.shape, dtype=bool)
    nx, nz = touched.shape
    for di in (0, 1):
        for dj in (0, 1):
            keep[di:di + nx, dj:dj + nz] |= touched
    # A graded pit cannot extend past a pinned edge. Reserve vertical
    # range from this field's shorter span, without allocating more samples.
    floor = float(h[keep].min()) - max(DIG, 0.70 * d * min(h.shape) / 2)
    h = np.where(keep, h, floor)
    return hkheightfield.Field(h, d, d, floor, float(h.max()) + RAISE)


def field_under(xz: np.ndarray, x0: float, z0: float, sx: float, sz: float, h: np.ndarray) -> np.ndarray:
    """The field (samples h, the first at (x0, z0), sx / sz apart) under model-space points (n, 2): the lower of the
    quad's two folds (the run time cuts a quad along either diagonal: the field there is no lower than this); -inf off
    the field."""
    rx, rz = h.shape
    u = (xz[:, 0] - x0) / sx
    v = (xz[:, 1] - z0) / sz
    off = ~np.isfinite(u + v) | (u < -1e-6) | (v < -1e-6) | (u > rx - 1 + 1e-6) | (v > rz - 1 + 1e-6)
    i = np.clip(np.floor(np.nan_to_num(u)), 0, max(rx - 2, 0)).astype(np.int64)
    j = np.clip(np.floor(np.nan_to_num(v)), 0, max(rz - 2, 0)).astype(np.int64)
    i1, j1 = np.minimum(i + 1, rx - 1), np.minimum(j + 1, rz - 1)
    a = np.clip(np.nan_to_num(u) - i, 0.0, 1.0)
    b = np.clip(np.nan_to_num(v) - j, 0.0, 1.0)
    h00, h10, h01, h11 = h[i, j], h[i1, j], h[i, j1], h[i1, j1]
    # fold along (0,0)-(1,1)
    f1 = np.where(a >= b, h00 + a * (h10 - h00) + b * (h11 - h10), h00 + b * (h01 - h00) + a * (h11 - h01))
    # fold along (1,0)-(0,1)
    f2 = np.where(a + b <= 1.0, h00 + a * (h10 - h00) + b * (h01 - h00),
                  h11 + (1.0 - a) * (h01 - h11) + (1.0 - b) * (h10 - h11))
    return np.where(off, -np.inf, np.minimum(f1, f2))


def triangle_gaps(tri: np.ndarray, x0: float, z0: float, sx: float, sz: float, h: np.ndarray) -> np.ndarray:
    """The most each triangle (n, 3, 3, model space) lies over the field: its vertices and its centre against
    field_under (+inf for one partly off the field)."""
    if not len(tri):
        return np.zeros(0)
    pts = np.concatenate([tri, tri.mean(1, keepdims=True)], axis=1).reshape(-1, 3)
    return (pts[:, 1] - field_under(pts[:, [0, 2]], x0, z0, sx, sz, h)).reshape(-1, 4).max(1)


def instance_gap(tri: np.ndarray, x0: float, z0: float, sx: float, sz: float, h: np.ndarray) -> float:
    """The most a mesh instance's triangles (n, 3, 3, model space) lie over the field (triangle_gaps); 0 for an empty
    instance, +inf when part of it is off the field."""
    return float(triangle_gaps(tri, x0, z0, sx, sz, h).max()) if len(tri) else 0.0


def _cuts(shapes: Shapes, grounds: list[int], fld: tuple) -> dict[str, list[np.ndarray | None]]:
    """Body name -> per instance (None: left whole; else per triangle: it goes with the part on the field) of the ground
    compounds among bodies `grounds` with an instance to cut against the field `fld` (x0, z0, sx, sz, stored samples):
    one holding a triangle at most SPLIT_AT - SPLIT_MARGIN over the field and one more than GAP_MOST over it. The part
    on the field takes the triangles at most SPLIT_AT over it."""
    out: dict[str, list[np.ndarray | None]] = {}
    t = shapes.tag
    for k in grounds:
        name, item, pos, rot = shapes.bodies[k]
        if (not item or t.item(item)[0] != 'hknpCompoundShape'
                or hkcms.compound_unsupported(t, shapes.buf, item) is not None):
            continue
        moved = any(abs(v) > 1e-6 for v in pos) or abs(abs(rot[3]) - 1) > 1e-6
        marks: list[np.ndarray | None] = []
        for c in hkcms.Compound(t, shapes.buf, item).instances:
            tri = c.triangles()
            if moved and len(tri):
                tri = tri @ _quat_mat(rot).T + np.array(pos)
            gap = triangle_gaps(tri, *fld)
            cut = bool(len(gap)) and bool((gap <= SPLIT_AT - SPLIT_MARGIN).any()) and bool((gap > GAP_MOST).any())
            marks.append(gap <= SPLIT_AT if cut else None)
        if any(m is not None for m in marks):
            out[name] = marks
    return out


def _has_closeable(shapes: Shapes, grounds: list[int], fld: tuple) -> bool:
    """True when at least one ground mesh triangle lies within GAP_MOST of the field `fld` (so at least one instance
    can be closed over a crater at run time). An elevated bridge whose deck sits metres above its field has none."""
    t = shapes.tag
    for k in grounds:
        _name, item, pos, rot = shapes.bodies[k]
        if not item:
            continue
        moved = any(abs(v) > 1e-6 for v in pos) or abs(abs(rot[3]) - 1) > 1e-6
        kind = t.item(item)[0]
        if kind == 'hknpCompoundShape':
            if hkcms.compound_unsupported(t, shapes.buf, item) is not None:
                continue
            meshes = hkcms.Compound(t, shapes.buf, item).instances
        elif kind == 'hknpCompressedMeshShape':
            meshes = [hkcms.Cms(t, shapes.buf, item)]
        else:
            continue
        for c in meshes:
            tri = c.triangles()
            if not len(tri):
                continue
            if moved:
                tri = tri @ _quat_mat(rot).T + np.array(pos)
            if (triangle_gaps(tri, *fld) <= GAP_MOST).any():
                return True
    return False


def above(tri: np.ndarray, g: Grid, h: np.ndarray) -> int:
    """Points of `_points` (in quads with collision) where the field `h` (either fold) is over a triangle: the check
    of `solve`, independent of how it got there (must be 0)."""
    n = 0
    for x, z, y in _points(tri, g):
        for sel, qi, qj, u, v in _quads(x, z, g):
            n += int((_field_max(h, qi, qj, u, v) > y[sel] + 1e-4).sum())
    return n


@dataclass
class PieceReport:
    model: str
    triangles: int = 0           # collision triangles that limit the field
    samples: int = 0
    spacing: float = 0.0
    open_quads: int = 0          # quads without collision (corners at the floor)
    gaps: np.ndarray | None = None   # per sample with a surface over it: that surface minus the field (statistics)
    above: int = 0               # samples over the lowest surface (must be 0)
    memory: int = 0
    note: str = ''
    clear_quads: int = 0         # city block: quads CLEAR under the ground
    city_quads: int = 0          # city block: other quads with collision, CITY_CLEAR under
    basement_quads: int = 0      # of those, the quads of a basement's footprint
    uncovered_quads: int = 0     # of the rest, those whose corners the ground does not all cover (a hole, the block's edge)
    buried_quads: int = 0        # of the rest, those with collision under the ground
    dug: bool = False            # city block: the field lies CLEAR on its ground (it is dug at run time)
    retiled: int = 0             # city block: ground bodies cut into cells
    split: int = 0               # city block: ground cells cut in two (on the field / off it)
    cells: int = 0
    instances: int = 0


@dataclass
class Report:
    pieces: list[PieceReport] = field(default_factory=list)
    bodies_before: int = 0
    bodies_after: int = 0
    bytes_before: int = 0
    bytes_after: int = 0
    unknown_shapes: dict[str, int] = field(default_factory=dict)
    already: bool = False        # the MAD already had these very underlay bodies (the same bytes out)
    rebuilds: int = 0            # builds begun again from the MAD (a retiled block found NO_CLEAR: `screen` missed it)
    spacing: float = 0.0
    notes: list[str] = field(default_factory=list)
    retiled: list[map_retile.Retiled] = field(default_factory=list)
    split: list[map_retile.Split] = field(default_factory=list)
    # tools/make_map_underlay.py's clone pass (pylib/map_clone.py): the map's other files it changed ('MAC', 'RAB' ->
    # bytes), block -> clones made, the RAB bytes they added
    files: dict[str, bytes] = field(default_factory=dict)
    clones: dict[str, int] = field(default_factory=dict)
    clone_bytes: int = 0

    @property
    def memory(self) -> int:
        return sum(p.memory for p in self.pieces)

    @property
    def samples(self) -> int:
        return sum(p.samples for p in self.pieces)

    def gap_stats(self) -> dict[str, float]:
        g = [p.gaps for p in self.pieces if p.gaps is not None and len(p.gaps)]
        if not g:
            return {}
        a = np.concatenate(g)
        return dict(p50=float(np.percentile(a, 50)), p95=float(np.percentile(a, 95)), max=float(a.max()),
                    within10cm=float((a <= 0.1 + 1e-6).mean()))

    def lines(self) -> list[str]:
        out = [f'bodies {self.bodies_before} -> {self.bodies_after}, hkt {self.bytes_before} -> {self.bytes_after} bytes, '
               f'samples {self.samples} from {self.spacing:.3g} m, est. run-time memory {self.memory / 1024:.0f} KiB'
               + (', already underlaid' if self.already else '')]
        if self.clones:
            out.append(f'  clones: {sum(self.clones.values())} of {len(self.clones)} blocks placed several times '
                       f'(+{self.clone_bytes / 1024**2:.1f} MiB RAB): '
                       + ', '.join(f'{m} {n}' for m, n in sorted(self.clones.items())))
        for p in self.pieces:
            s = ''
            if p.gaps is not None and len(p.gaps):
                s = (f', gap p50 {np.percentile(p.gaps, 50):.3f} p95 {np.percentile(p.gaps, 95):.3f} '
                     f'max {p.gaps.max():.2f} m, above {p.above}')
            if p.retiled or p.clear_quads or p.city_quads:
                s += (f', CLEAR quads {p.clear_quads}, {CITY_CLEAR:g} m quads {p.city_quads} (basements '
                      f'{p.basement_quads}), retiled bodies {p.retiled} in {p.cells} cells / {p.instances} meshes, '
                      f'cells cut on / off the field {p.split}')
            out.append(f'  {p.model}: triangles {p.triangles}, samples {p.samples} at {p.spacing:.3g} m, '
                       f'open quads {p.open_quads}{s}'
                       + (f' ({p.note})' if p.note else ''))
        if self.unknown_shapes:
            out.append(f'  shapes without geometry: {self.unknown_shapes}')
        out += [f'  {n}' for n in self.notes]
        return out


def wrap(tf: hkfile.Tagfile, field: hkfile.Block, x0: float, z0: float, name: str) -> hkfile.Block:
    """The underlay body's shape: an hknpCompoundShape of one instance, `field` translated to (x0, 0, z0) (the module
    doc's Writing: the merged compound keeps an instance's transform, never a body's position)."""
    aabb = field.value['aabb']
    lo, hi = np.array(aabb['min'].vec(3)), np.array(aabb['max'].vec(3))
    at = np.array((x0, 0.0, z0))
    b = hkcms_build.Builder(tf)
    return b.compound([field], [np.array([lo + at, hi + at])], [field.value['numShapeKeyBits'].int()],
                      b.string_object('{"name": "%s",id=0 }' % name), [(float(x0), 0.0, float(z0))])


def field_of(shape: hkfile.Block | None) -> tuple[hkfile.Block, float, float] | None:
    """(the height field, x0, z0) of an underlay body's shape (`wrap`'s: a compound of one unrotated, unscaled instance
    of a height field, x0 / z0 its translation; y 0), None for any other shape."""
    if shape is None or shape.type.full_name != 'hknpCompoundShape':
        return None
    inst = shape.value['instances']['elements'].target
    if inst is None or inst.count != 1:
        return None
    e = inst[0]
    child = e['shape'].target
    if child is None or child.type.full_name != hkheightfield.SHAPE:
        return None
    rot, scale, t = e['rotation'].vec(4), e['scale'].vec(3), e['translation'].vec(3)
    expected_flags = 0x42 if any(t) else 0x40
    if (e['flags'].int() != expected_flags or abs(t[1]) > 1e-6 or
            any(abs(a - w) > 1e-6 for a, w in zip(rot, (0.0, 0.0, 0.0, 1.0))) or
            any(abs(a - 1.0) > 1e-6 for a in scale)):
        return None
    return child, t[0], t[2]


def _cinfos(tf: hkfile.Tagfile) -> tuple[hkfile.Block, hkfile.Block]:
    """(the system data, its body cinfo array) of the scene's first system."""
    scene = tf.root_variant('hknpPhysicsSceneData')
    system = scene.value['systemDatas'].target[0].target
    return system, system.value['bodyCinfos'].target


def _multilevel(grounds: list[np.ndarray], lo: np.ndarray, hi: np.ndarray) -> bool:
    """Whether a majority of the ground's occupied XZ samples have a second surface at least 2 m overhead.
    A sparse cave mesh fills little of its bounding rectangle: area / triangle count overestimates its floor spacing."""
    if hi[1] - lo[1] < 2.0:
        return False
    probe = Grid.over(lo, hi, max(1.0, max(hi[0] - lo[0], hi[2] - lo[2]) / 32))
    bottom = np.full((probe.nx + 1, probe.nz + 1), np.inf)
    negative_top = bottom.copy()
    for tri in grounds:
        _surface(tri, probe, bottom)
        inverted = tri.copy()
        inverted[:, :, 1] *= -1
        _surface(inverted, probe, negative_top)
    occupied = np.isfinite(bottom)
    separated = (-negative_top[occupied] - bottom[occupied]) >= 2.0
    return bool(separated.size and 2 * np.count_nonzero(separated) > separated.size)


def _spacing(pieces: list[tuple[float, float, int]], multilevel: frozenset[int] = frozenset()) -> list[float]:
    """Each piece's sample spacing (pieces: XZ size, triangles of its ground): one map-wide minimum step at which
    the fields' run-time bytes (hkheightfield.memory_of: 2 per sample, the tree, the fixed cost of a
    field and its body) fit MEMORY_LIMIT, at least SPACING_MIN; a piece whose ground has fewer triangles than samples at
    D (far scenery: a few big triangles) as coarse as its triangles (area / triangles per sample), but never coarser
    than SPACING_MAX for that (only the budget makes D itself coarser): a grid much coarser than the relief cannot
    follow it, however few triangles describe it. Multilevel blocks target CAVE_SPACING with 1/16 m budget increments."""
    preferred = [CAVE_SPACING if i in multilevel else
                 max(SPACING_MIN, min(SPACING_MAX, math.ceil(math.sqrt(sx * sz / max(n, 1)) * 8) / 8))
                 for i, (sx, sz, n) in enumerate(pieces)]

    def each(base: float) -> list[float]:
        return [max(base, step) for step in preferred]

    def cost(ds: list[float]) -> int:
        return sum(hkheightfield.memory_of(math.ceil(sx / dd - 1e-9) + 1, math.ceil(sz / dd - 1e-9) + 1)
                   for (sx, sz, _), dd in zip(pieces, ds))
    steps = 16 if multilevel else 8
    lo, hi = int((CAVE_SPACING if multilevel else SPACING_MIN) * steps), steps * 64
    while lo < hi:
        mid = (lo + hi) // 2
        if cost(each(mid / steps)) <= MEMORY_LIMIT:
            hi = mid
        else:
            lo = mid + 1
    return each(lo / steps)


def _bodies_of(model_of: list[str]) -> dict[str, list[int]]:
    """model -> its bodies (ascending)."""
    out: dict[str, list[int]] = {}
    for k, mo in enumerate(model_of):
        out.setdefault(mo, []).append(k)
    return out


def _ground_of(model: str, model_of: list[str], body,  # noqa: ANN001 - k -> Shapes.body(k)
               index: dict[str, list[int]] | None = None) -> tuple | None:
    """(its bodies with triangles, the ground ones (meshes), lo, hi of the ground, its triangles) of a piece, or None: the
    model has no ground mesh in the MAD. `index`: `_bodies_of(model_of)`."""
    ks = index.get(model, []) if index is not None else [k for k, mo in enumerate(model_of) if mo == model]
    own = [k for k in ks if len(body(k)[0])]
    ground = [k for k in own if body(k)[1]]
    if not ground:
        return None
    pts = np.concatenate([body(k)[0].reshape(-1, 3) for k in ground])
    return own, ground, pts.min(0), pts.max(0), sum(len(body(k)[0]) for k in ground)


def _big_block(lo: np.ndarray, hi: np.ndarray) -> bool:
    """A city block's ground of this extent gets a field of its own (AREA_MIN)."""
    return (hi[0] - lo[0]) * (hi[2] - lo[2]) >= AREA_MIN


def street_grid(tri: np.ndarray, lo: np.ndarray, hi: np.ndarray, d: float) -> Grid | None:
    """An entire rectangular grid inside a continuous, shallow street mesh. A COMPOSITE field collides only on
    its triangles, so this second surface may follow that street even where another piece supplies a lower floor.
    It must never span an opening or stick out past the deck (the ordinary grid rounds its bounds outwards)."""
    if hi[1] - lo[1] > STREET_RELIEF:
        return None
    import shapely
    span = hi[[0, 2]] - lo[[0, 2]]
    # Stay inside the mesh by at least 1 cm even when the bounds are a multiple of the spacing.
    nx, nz = np.floor((span - 0.02) / d).astype(int)
    if nx < 1 or nz < 1:
        return None
    x, z = lo[[0, 2]] + (span - np.array([nx, nz]) * d) / 2
    deck = shapely.polygons(tri[:, :, [0, 2]])
    polygons = deck[shapely.area(deck) > 1e-12]
    # Independently compressed collision meshes can leave millimetre seams along shared edges.
    projected = shapely.union_all(polygons, grid_size=0.001)
    if not projected.buffer(0.002).covers(shapely.box(x, z, x + nx*d, z + nz*d)):
        return None
    return Grid(float(x), float(z), d, int(nx), int(nz))


def ground_blocks(mad: bytes, lookup: MapLookup) -> list[str]:
    """The city blocks `build` gives a field (`lookup.blocks` with a ground mesh in the MAD of AREA_MIN extent, on a map
    with FMB ground too), in `lookup.blocks` order."""
    if not lookup.blocks:
        return []
    shapes = Shapes(bigmap.Marc.parse(mad).get('collision.hkt'))
    model_of = [name.split('.', 1)[0].lower() for name, *_ in shapes.bodies]
    cache: dict[int, tuple[np.ndarray, bool]] = {}

    def body(k: int) -> tuple[np.ndarray, bool]:
        if k not in cache:
            cache[k] = shapes.body(k)
        return cache[k]
    out = []
    index = _bodies_of(model_of)
    for model in lookup.blocks:
        got = _ground_of(model, model_of, body, index)
        if got is not None and _big_block(got[2], got[3]):
            out.append(model)
    return out


NO_CLEAR = 'no quad of its ground can lie CLEAR under it'     # MapLookup.refused: a block that is not ground to dig


def build(mad: bytes, lookup: MapLookup, stats: bool = False,
          stop: Callable[[MapLookup], bool] | None = None) -> tuple[bytes | None, Report]:
    """The MAD with an underlay body under every terrain piece, and what was done (`stats`: the gap between the
    surfaces and the field per sample, for --check). A MAD that has underlay bodies already is built again from its
    stripped self, so an older writer's underlay (the DISTANCE_FIELD one that crashed, docs/map-redesign-re-underlay-
    crash.md) is replaced; `already` says the result is the same bytes. `stop` is asked once `lookup.refused` holds
    every block this build refuses (the dug blocks' fields solved, before the others'): True ends the build there,
    (None, the report so far) returned, `lookup` as a whole build leaves it."""
    if underlaid(mad):
        out, rep = _build(strip(mad), lookup, stats, stop)
        rep.already = out == mad
        return out, rep
    return _build(mad, lookup, stats, stop)


def screen(mad: bytes, lookup: MapLookup) -> set[str]:
    """The blocks `build` would dig (as it finds them before retiling: `lookup.diggable`, big, with ground) none of
    whose quads can lie CLEAR under their ground (NO_CLEAR: a bridge, a crane rail), from the MAD as given, at the
    spacing its plan gets: the ground and the collision around it, their surfaces only (`clear_quads`; no field
    solved, nothing retiled or cut; the retile and the cut move no vertex by more than the mesh codec's step). Put in
    `lookup.refused` before `build`, they are not retiled nor dug, and a block all of whose clones they are is not
    cloned (tools/make_map_underlay.py): one build, not one begun again per block found so."""
    out: set[str] = set()
    _build(strip(mad) if underlaid(mad) else mad, lookup, False, screened=out)
    return out


def _build(mad: bytes, lookup: MapLookup, stats: bool,
           stop: Callable[[MapLookup], bool] | None = None,
           screened: set[str] | None = None) -> tuple[bytes | None, Report]:
    marc = bigmap.Marc.parse(mad)
    hkt = marc.get('collision.hkt')
    rep = Report(bytes_before=len(hkt), notes=list(lookup.notes))
    if not lookup.terrain and not lookup.blocks:
        shapes = Shapes(hkt)
        rep.bodies_before = rep.bodies_after = len(shapes.bodies)
        rep.bytes_after = len(hkt)
        return mad, rep
    shapes, bodies = _read(hkt)
    rep.bodies_before = rep.bodies_after = len(shapes.bodies)
    rep.bytes_after = len(hkt)
    model_of = [name.split('.', 1)[0].lower() for name, *_ in shapes.bodies]
    rep.unknown_shapes = dict(shapes.unknown)
    terrain = set(lookup.terrain)

    def make_plan(report: bool) -> list:
        """The pieces: own meshes (the ground) and own bodies; the FMB pieces, then the big city blocks (a map may have
        both: IG_2000MCITY's parks are FMB, its streets 50 x 50 m blocks)."""
        plan = []
        index = _bodies_of(model_of)
        for model in [*lookup.terrain, *lookup.blocks]:
            got = _ground_of(model, model_of, lambda k: bodies[k], index)
            if got is None:
                if model in terrain and report:
                    rep.pieces.append(PieceReport(model, note='no ground mesh in the MAD (the piece does not collide)'))
                continue
            own, ground, lo, hi, n = got
            if model not in terrain and not _big_block(lo, hi):
                continue                            # a small block: the big ground pieces around it hold it
            plan.append((model, own, ground, lo, hi, n))
        return plan
    plan = make_plan(True)
    if not plan:
        return mad, rep

    # a city block placed once is dug at run time: its ground bodies are cut into cells (pylib/map_retile.py), and its
    # field lies CLEAR under the ground except where there may be a basement
    done: list[map_retile.Retiled] = []
    digs = {m for m, *_ in plan if m not in terrain and lookup.diggable(m)}
    xforms = {mo: _transforms(pl) for mo, pl in lookup.placements.items() if pl}
    scenes: list[Scene] = []

    def scene() -> Scene:
        """The collision's bodies placed (`Scene`): made again after a retile / split changes them."""
        if not scenes:
            scenes.append(Scene(bodies, model_of, xforms))
        return scenes[0]

    # Retiling partitions the same triangles; the floor/ceiling test is needed just once per original model.
    multilevel = {model for model, _, grounds, lo, hi, _ in plan if model in digs
                  and _multilevel([bodies[k][0] for k in grounds], lo, hi)}

    def spacings() -> list[float]:
        return _spacing([(hi[0] - lo[0], hi[2] - lo[2], n) for _, _, _, lo, hi, n in plan],
                        frozenset(i for i, p in enumerate(plan) if p[0] in multilevel))

    def gather(model: str, own: list[int], g: Grid) -> np.ndarray:
        """The triangles limiting a piece's field (grid g): its own bodies in their model space, every placed body
        around each of its placements but its own there; a dug block's not the convex volumes (water): its field lies
        under its ground and the meshes around it."""
        places = lookup.placements.get(model, [])
        return scene().around([(_rotation(rot), np.array(pos), q) for q, (pos, rot) in enumerate(places)],
                              np.array([g.x0, g.z0]), np.array([g.x0 + g.nx * g.d, g.z0 + g.nz * g.d]), own, model,
                              model in digs, len(places) == 1)

    footprints = np.array(lookup.basements, dtype=np.float64).reshape(-1, 6)

    masks: dict[tuple, np.ndarray] = {}
    street_grids: dict[tuple, Grid | None] = {}

    def deck_of(model: str, ground: np.ndarray, lo: np.ndarray, hi: np.ndarray, d: float) -> Grid | None:
        if not terrain or model not in digs:
            return None
        # Clones often share identical ground, while a retile may move vertices without changing the bounds.
        key = hashlib.blake2b(np.ascontiguousarray(ground), digest_size=16).digest(), d
        if key not in street_grids:
            street_grids[key] = street_grid(ground, lo, hi, d)
        return street_grids[key]

    def forced_of(model: str, g: Grid) -> np.ndarray | None:
        places = lookup.placements.get(model, [])
        if not (lookup.basements and places):
            return None
        key = model, g.x0, g.z0, g.d, g.nx, g.nz        # before the split and after it: mostly the same grid
        if key not in masks:
            masks[key] = footprint_mask(g, footprints, *places[0])
        return masks[key]

    def items(want: Callable[[str], bool], spacing: list[float]) -> list[tuple]:
        """(model, own, grounds, lo, hi, spacing) of the plan's pieces `want` takes, in the plan's order."""
        return [(model, own, grounds, lo, hi, d) for (model, own, grounds, lo, hi, _n), d in zip(plan, spacing)
                if want(model)]

    if screened is not None:
        def clear(model: str, own: list[int], grounds: list[int], lo: np.ndarray, hi: np.ndarray, d: float) -> int:
            g = Grid.over(lo, hi, d)
            ground = np.concatenate([bodies[k][0] for k in grounds])
            deck = deck_of(model, ground, lo, hi, d)
            if deck is not None:
                protected = forced_of(model, deck)
                return deck.nx * deck.nz - (int(protected.sum()) if protected is not None else 0)
            return clear_quads(gather(model, own, g), g, ground, forced_of(model, g))
        dug = items(digs.__contains__, spacings())
        if dug:
            scene()                  # made once, before the threads
        screened.update(it[0] for it, n in zip(dug, _each(clear, dug)) if not n)
        return None, rep
    for m, *_ in plan:
        if m not in terrain and m not in digs and m not in lookup.refused:
            rep.notes.append(f'{m}: placed {lookup.block_places.get(m, 0)} times (one shared model): not dug, field '
                             f'{CITY_CLEAR:g} m under')
    if digs:
        retiled_tf, done = map_retile.retile(hkt, digs)
        if retiled_tf is not None:
            hkt = retiled_tf.write()
            shapes, bodies = _read(hkt, (shapes, bodies), {r.name for r in done})
            rep.unknown_shapes = dict(shapes.unknown)
            scenes.clear()
            plan = make_plan(False)
        for m, why in map_retile.untiled(hkt, digs).items():     # a ground the retile could not cut into cells
            lookup.refused[m] = why[0]
            digs.discard(m)
    for m in sorted(lookup.refused):
        if any(m == p[0] for p in plan):
            rep.notes.append(f'{m}: not dug ({lookup.refused[m]}), field '
                             f'{CITY_CLEAR:g} m under')
    rep.retiled = done

    def piece_field(model: str, own: list[int], grounds: list[int], lo: np.ndarray, hi: np.ndarray, d: float):  # noqa: ANN202
        """(grid, the triangles limiting the field, samples, quads with collision, surface, solve's info) of one piece."""
        g = Grid.over(lo, hi, d)
        info: dict = {}
        if model in digs:
            ground = np.concatenate([bodies[k][0] for k in grounds])
            deck = deck_of(model, ground, lo, hi, d)
            if deck is not None:
                h, touched, surf = solve(ground, deck, CLEAR)
                protected = forced_of(model, deck)
                count = int(protected.sum()) if protected is not None else 0
                info.update(deck=True, clear_quads=int(touched.sum()) - count, basement_quads=count)
                return deck, ground, h, touched, surf, info
        tri = gather(model, own, g)
        if model in digs:
            h, touched, surf = solve(tri, g, CITY_CLEAR, ground, forced_of(model, g), info)
        else:
            h, touched, surf = solve(tri, g, CLEAR if model in terrain else CITY_CLEAR)
        return g, tri, h, touched, surf, info

    def slim(got: tuple) -> tuple:
        """piece_field's result as the loops below keep it: (grid, the triangles' count, samples, quads with collision,
        `stats`' (the surface's gaps over the stored field, `above`) or None, info): no piece's triangles are held."""
        g, tri, h, touched, surf, info = got
        got_stats = None
        if stats and touched.any():
            stored = hkheightfield.stored(settle(h, touched, g.d))     # as hkheightfield.read gives the written field
            got_stats = (surf - stored)[np.isfinite(surf)], above(tri, g, stored)
        return g, len(tri), h, touched, got_stats, info

    def fields(todo: list[tuple]) -> list[tuple]:
        """slim(piece_field(*item)) of every item (`items`), `_each`: THREADS at once, at most THREADS pieces'
        triangles held then."""
        if todo:
            scene()                  # made once, before the threads
        return _each(lambda *it: slim(piece_field(*it)), todo)

    spacing = spacings()
    # A dug block's ground cells hold ground lying CLEAR on the field and ground standing off it (a kerb, a basement's
    # roof, a hole's edge: the quads that keep CITY_CLEAR): the run time closes a cell's instance only when all of it
    # lies within GAP_MOST of the field, so such a cell is cut in two (map_retile.split) against the field the ground would
    # get, and the field is solved again on the cut ground (the same surface: the cut moves no vertex by more than the
    # mesh codec's step). The cut ground's plan (bounds, spacing) and so its field are not quite the uncut ground's: an
    # instance standing about GAP_MOST over a slope may lie on the one field and off the other, so the cut is made again
    # against the cut ground's field until nothing is cut (CUT_PASSES). A ground cut already (an earlier install) then
    # finds nothing to cut: the same bytes.
    solved: dict[str, tuple] = {}
    # FMB tiles can also mix walkable ground and a raised rim in one native mesh. A single
    # distant triangle used to keep the whole tile's collision above the crater.
    cuttable = digs | {m for m in terrain if lookup.block_places.get(m, len(lookup.placements.get(m, ()))) == 1}
    for _pass in range(CUT_PASSES):
        cuts: dict[str, list[np.ndarray | None]] = {}
        candidates = items(cuttable.__contains__, spacing)
        for (model, _own, grounds, _lo, _hi, d), got in zip(candidates, fields(candidates)):
            g, _n, h, touched, _stats, _info = got
            mine = _cuts(shapes, grounds, (g.x0, g.z0, d, d, hkheightfield.stored(settle(h, touched, d)))) \
                if touched.any() else {}
            if mine:
                cuts.update(mine)
            else:
                solved[model] = got
        if not cuts:
            break
        split_tf, made = map_retile.split(hkt, cuts)
        rep.split += made
        hkt = split_tf.write()
        shapes, bodies = _read(hkt, (shapes, bodies), set(cuts))
        rep.unknown_shapes = dict(shapes.unknown)
        scenes.clear()
        plan = make_plan(False)
        spacing = spacings()
        solved.clear()               # the plan's bounds and the spacing come from the cut ground now
    else:
        raise RuntimeError(f'the ground still cuts against its field after {CUT_PASSES} passes: {sorted(cuts)}')
    rep.spacing = min(spacing)

    # the dug pieces' fields first: a retiled block found to have no CLEAR quad means building again from the MAD as
    # given (below), and nothing else of this build is kept then, so the other pieces are not solved for it
    dug = items(lambda m: m in digs and m not in solved, spacing)
    solved.update(zip([it[0] for it in dug], fields(dug)))
    cut = {r.name.split('.', 1)[0].lower() for r in done}
    uncloseable: set[str] = set()
    for (m, _own, grounds, _lo, _hi, _n), d in zip(plan, spacing):
        if m not in digs:
            continue
        g, _nt, h, touched, _stats, info = solved[m]
        if not info.get('clear_quads', 0) > 0:
            continue
        if not touched.any() or not _has_closeable(
                shapes, grounds, (g.x0, g.z0, d, d, hkheightfield.stored(settle(h, touched, d)))):
            uncloseable.add(m)
    no_clear = [m for m, *_ in plan if m in digs and (not solved[m][5].get('clear_quads', 0) > 0 or m in uncloseable)]
    if any(m in cut for m in no_clear):
        lookup.refused.update(dict.fromkeys(no_clear, NO_CLEAR))
        out, again = _build(mad, lookup, stats, stop)
        again.rebuilds += 1
        return out, again
    if stop is not None:
        lookup.refused.update(dict.fromkeys(no_clear, NO_CLEAR))      # as the loop below sets them, in its order
        if stop(lookup):
            return None, rep

    rest = items(lambda m: m not in solved, spacing)
    solved.update(zip([it[0] for it in rest], fields(rest)))
    tf = hkfile.read(hkt)
    system, cinfos = _cinfos(tf)
    names = [cinfos[j]['name'].string() for j in range(cinfos.count)]
    added: list[tuple[int, str, hkfile.Block]] = []
    for (model, own, grounds, lo, hi, _n), d in zip(plan, spacing):
        tmpl = grounds[0]
        pr = PieceReport(model, spacing=d)
        rep.pieces.append(pr)
        mine = [r for r in done if r.name.split('.', 1)[0].lower() == model]
        pr.retiled, pr.cells, pr.instances = len(mine), sum(r.cells for r in mine), sum(r.instances for r in mine)
        pr.split = sum(s.split for s in rep.split if s.name.split('.', 1)[0].lower() == model)
        dug = model in digs
        g, pr.triangles, h, touched, got_stats, info = solved.pop(model)
        if dug:
            pr.clear_quads, pr.city_quads = info.get('clear_quads', 0), info.get('city_quads', 0)
            pr.basement_quads = info.get('basement_quads', 0)
            pr.uncovered_quads, pr.buried_quads = info.get('uncovered_quads', 0), info.get('buried_quads', 0)
            pr.dug = pr.clear_quads > 0
            if not pr.dug:      # nothing of its ground can lie CLEAR: it is not a diggable block
                lookup.refused[model] = NO_CLEAR
                digs.discard(model)
                pr.note = (pr.note + '; ' if pr.note else '') + 'not diggable: no CLEAR quad'
        else:
            pr.city_quads = 0 if model in terrain else int(touched.sum())
        if not touched.any():
            pr.note = 'no collision over its grid'
            continue
        pr.open_quads = int((~touched).sum())
        shape = hkheightfield.write(tf, settle(h, touched, d))
        pr.samples = g.samples
        pr.memory = hkheightfield.memory(shape)
        if got_stats is not None:
            pr.gaps, pr.above = got_stats
        node = names[tmpl].split('.', 1)[1] if '.' in names[tmpl] else model
        prefix = names[tmpl].split('.', 1)[0]
        name = f'{prefix}.{node}{DECK_TAG if info.get("deck") else TAG}0'
        added.append((tmpl, name, wrap(tf, shape, g.x0, g.z0, name)))
    if not added and not done:
        return mad, rep
    count = cinfos.count
    if added:
        new = tf.new(cinfos.type, cinfos.count + len(added))
        for j in range(cinfos.count):
            cinfos.copy_element(j, new, j)
        for k, (tmpl, name, shape) in enumerate(added, cinfos.count):
            cinfos.copy_element(tmpl, new, k)
            e = new[k]
            e['shape'].set_target(shape)
            e['name'].set_target(tf.string(name))
            e['collisionFilterInfo'].set_int(FILTER_INFO)
            e['position'].set_vec((0.0, 0.0, 0.0))
            e['orientation'].set_vec((0.0, 0.0, 0.0, 1.0))
        system.value['bodyCinfos'].set_target(new)
        count = new.count
    out = tf.write()
    marc.put('collision.hkt', out)
    rep.bodies_after = count
    rep.bytes_after = len(out)
    return marc.build(), rep


def underlay(mad: bytes, lookup: MapLookup) -> bytes:
    """The MAD with underlay bodies under its terrain (the same bytes when it has no terrain or has them already)."""
    return build(mad, lookup)[0]


def underlaid(mad: bytes) -> bool:
    """The MAD has underlay bodies."""
    return any(TAG in name for name, *_ in Shapes(bigmap.Marc.parse(mad).get('collision.hkt')).bodies)


def strip(mad: bytes) -> bytes:
    """The MAD without its underlay bodies (the writer leaves nothing unreachable, so their shapes go with them). The
    inverse of `underlay` on a map with nothing retiled; a city block `build` retiled stays cut into cells, and
    `build` of the result is the same MAD again."""
    marc = bigmap.Marc.parse(mad)
    tf = hkfile.read(marc.get('collision.hkt'))
    system, cinfos = _cinfos(tf)
    keep = [j for j in range(cinfos.count)
            if TAG not in (name := cinfos[j]['name'].string()) or name.lower().startswith(STREAM_PREFIX)]
    if len(keep) == cinfos.count:
        return mad
    new = tf.new(cinfos.type, len(keep))
    for k, j in enumerate(keep):
        cinfos.copy_element(j, new, k)
    system.value['bodyCinfos'].set_target(new)
    if not any(cinfos[j]['name'].string().lower().startswith(STREAM_PREFIX) for j in keep):
        hkheightfield.remove_types(tf)      # the underlay bodies held the file's only height fields
    marc.put('collision.hkt', tf.write())
    return marc.build()


# ------------------------------------------------------------------------------------------------ read back


def dispatch_problems(tf: hkfile.Tagfile) -> list[str]:
    """Every shape of the file that the game cannot collide once it is merged into a compound: one of
    hkheightfield.COMPOSITE_ONLY_TYPES (whose convertVertexIdsToVertices is the assert 0xE30450) whose dispatch type
    is not COMPOSITE, or any shape of dispatch DISTANCE_FIELD (4; the signed-distance detector is only reached for a
    body's own top-level shape, and the map loader may merge any body into its model's compound)."""
    out: list[str] = []
    for b in tf.blocks():
        if not b.type.derives_from('hknpShape'):
            continue
        for k, v in enumerate(b):
            t, d = v['type'].int(), v['dispatchType'].int()
            leaf_only = t in hkheightfield.COMPOSITE_ONLY_TYPES and d != hkheightfield.DISPATCH_COMPOSITE
            if leaf_only or d == DISPATCH_DISTANCE_FIELD:
                out.append(f'{b.type.full_name}[{k}]: shape type {t} with dispatch type {d}')
    return out


def verify(mad: bytes) -> tuple[list[str], dict]:
    """(problems, stats) of a MAD's underlay bodies: every one static, filter info FILTER_INFO, orientation identity,
    position 0, a compound of one instance (`field_of`) of a height field whose fields, sizes and tree are consistent (hkheightfield.problems), the run-time memory of them
    all under MEMORY_LIMIT; and no shape of the file that would assert once merged into a compound
    (dispatch_problems)."""
    tf = hkfile.read(bigmap.Marc.parse(mad).get('collision.hkt'))
    problems: list[str] = dispatch_problems(tf)
    stats = dict(bodies=0, underlay_bodies=0, samples=0, memory=0)
    for b in hkfile.Physics(tf).bodies():
        stats['bodies'] += 1
        if TAG not in b.name:
            continue
        stats['underlay_bodies'] += 1
        if b.filter_info != FILTER_INFO:
            problems.append(f'{b.name}: filter info {b.filter_info:#x}')
        if b.motion_type != 0:
            problems.append(f'{b.name}: motion type {b.motion_type}')
        if any(abs(a - w) > 1e-6 for a, w in zip(b.orientation, (0.0, 0.0, 0.0, 1.0))):
            problems.append(f'{b.name}: orientation {b.orientation}')
        if any(abs(a) > 1e-6 for a in b.position):
            problems.append(f'{b.name}: position {b.position} (the merged compound drops it: wrap)')
        got = field_of(b.shape)
        if got is None:
            problems.append(f'{b.name}: not a height field in a compound of one translated instance (wrap)')
            continue
        sh = got[0]
        floor = sh.value['geometry'].target.value['heightOffset'].f32()
        if (b.shape.value['aabb']['min'].vec(3)[1] > floor + 1e-4 or
                sh.value['aabb']['min'].vec(3)[1] > floor + 1e-4):
            problems.append(f'{b.name}: initial bounds exclude the editable floor {floor}')
        for msg in hkheightfield.problems(sh):
            problems.append(f'{b.name}: {msg}')
        r = hkheightfield.read(sh)
        stats['samples'] += r.res_x * r.res_z
        stats['memory'] += hkheightfield.memory(sh)
    if stats['memory'] > MEMORY_LIMIT:
        problems.append(f"run-time memory {stats['memory']} bytes over {MEMORY_LIMIT}")
    return problems, stats
