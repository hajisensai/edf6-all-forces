"""What native/voxel_hold.cpp does to a building until the game's Solve holds it, rule by rule in numpy: its reference
(tests/test_voxel_bake.py has both do the same buildings). hold(bake): a voxel_bake._Bake at the end of its run()."""
from __future__ import annotations

import ctypes
from types import SimpleNamespace

import numpy as np

import edf6native
import voxel_bake as vb
import voxel_recipe as vr
from voxel_bake import BUILDING, SPAN, _around, _beside

MASONRY_SPAN = 7                    # cells: a wall that holds is no further than this from the frame (voxel_structure.cpp)
PROPS, GOES = 5, 120                # the turns of putting columns under what would fall; the goes at all of it


def begin(self) -> None:  # noqa: ANN001
    self.steel, self.narrowed = np.zeros(self.size, bool), np.zeros(self.size, bool)


def settle(self) -> tuple[bool, str, bool, np.ndarray]:
    """The marks of `cells` for what is in them now, and judge() of them.
    A door just as wide as somebody is narrower yet in whole cells: what is behind it is closed, and says so. Nothing is
    put there all the same (`free`)."""
    cells, size = self.cells, self.cells.shape
    count, held, why = ctypes.c_size_t(), ctypes.c_int(), ctypes.create_string_buffer(64)
    weak, dims, cell = np.empty(cells.size, np.uint32), np.array((size[2], size[0], size[1]), np.int32), np.array(self.cell, np.int32)
    ok = edf6native.lib().edf6_voxel_settle(cells.ctypes.data, dims.ctypes.data, cell.ctypes.data, self.row, weak.ctypes.data, len(weak), ctypes.byref(count), ctypes.byref(held), why)
    if ok < 0:
        raise MemoryError
    return ok == 1, why.value.decode(), bool(held.value), weak[:count.value]


def hold(self) -> tuple[vb.Baked, np.ndarray | None]:
    """Until the game's Solve holds all of it: what hangs is joined to what stands beside it, posts go under it in the
    rooms, walls are stiffened. The model's own cells stay, all of them; of the furnishing what nothing holds goes."""
    begin(self)
    cells, side = self.cells, max(self.cell[0], self.cell[2])
    steps = [lambda weak: _join(self, 1), lambda weak: _join(self, 2), lambda weak: _bear(self, weak)]
    steps += [lambda weak, k=k: _prop(cells, self.inside, self.free, weak, side, self.row, k) for k in range(1, PROPS)]
    steps += [lambda weak: _stiffen(self, weak), lambda weak: _beam(self, weak, vr.COLUMN if self.kind == BUILDING else vr.GIRDER)]
    steps += [lambda weak, k=k, way=way: _fill(self, weak, k, way) for way in (False, True) for k in (0, 2, 6, SPAN)]
    steps += [lambda weak: self.tips and _beam(self, weak, vr.GIRDER)]
    for _ in range(GOES):
        ok, why, held, weak = settle(self)
        if ok:
            return vb.Baked(self._grid(), steel=still(self, self.steel), narrowed=still(self, self.narrowed)), None
        if not len(weak):
            break
        if held:
            if not _thicken(cells, self.inside, weak) and not _relieve(cells, self.inside, self.free, weak, side, self.row):
                break
            continue
        if any(step(weak) for step in steps):               # each only ever adds or stiffens: this ends
            continue
        own = self.solid.ravel()[weak]
        if own.any():
            loose = np.zeros(cells.shape, bool)
            loose.ravel()[weak[own]] = True
            return vb.Baked(None, why=why), loose
        cells.ravel()[weak] = np.where(self.inside.ravel()[weak], vr.INSIDE, vr.OUTSIDE)
    return vb.Baked(None, why=why), None


def still(self, at: np.ndarray) -> int:
    return int(np.count_nonzero(at & (self.cells & vr.MATERIAL != 0)))


def _grounded(cells: np.ndarray) -> np.ndarray:
    """The solid cells a way from face to face leads to from the ground (native/voxel_bake.cpp edf6_voxel_grounded)."""
    cells, out = np.ascontiguousarray(cells), np.zeros(cells.shape, np.uint8)
    size = np.array((cells.shape[2], cells.shape[0], cells.shape[1]), np.int32)
    if edf6native.lib().edf6_voxel_grounded(cells.ctypes.data, size.ctypes.data, out.ctypes.data):
        raise MemoryError
    return out != 0


def _join(b: SimpleNamespace, gap: int) -> bool:
    """What stands apart from the building (no way from face to face leads there from the ground) is joined to it where they
    are `gap` cells apart, a corner that only touches a corner too: matter, in the cells the model draws something in or
    nobody gets to. Whether there were any."""
    solid = b.cells & vr.MATERIAL != 0
    ground = _grounded(b.cells)
    alone = solid & ~ground
    may = ~solid & (b.drawn | ~b.free)
    may[:, (0, 1, -2, -1)] = may[:, :, (0, 1, -2, -1)] = may[-1] = False         # the margin stays empty
    one, other = may & _beside(ground), may & _beside(alone)
    seam = one & other if gap == 1 else one & _beside(other) | other & _beside(one)
    b.cells[seam] = vr.CONCRETE
    return bool(seam.any())


def _bear(b: SimpleNamespace, weak: np.ndarray) -> bool:
    """What carries floors is no infill: the walls the model has under what hangs, from the ground up to it, bear."""
    kind = b.cells & vr.MATERIAL
    loose = np.zeros(kind.shape, bool)
    loose.ravel()[weak] = True
    own = b.solid & (kind == vr.MASONRY) & ~loose
    met = np.flatnonzero((own & _around(loose)).any((1, 2)))
    if not len(met):
        return False
    own[met[-1] + 1:] = False
    b.cells[own] = vr.CONCRETE
    return bool(own.any())


def _beam(b: SimpleNamespace, weak: np.ndarray, steel: int) -> bool:
    """What is still loose at the end of a floor's span is steel: a building's beams reach a metre further, a bridge's go from
    pier to pier; a ruin's slabs hang on by their bars."""
    at = np.zeros(b.cells.shape, bool)
    at.ravel()[weak] = True
    at &= b.solid & (b.cells & vr.MATERIAL != steel) & (b.cells & vr.MATERIAL != vr.GIRDER)
    b.cells[at] = steel
    b.steel |= at
    return bool(at.any())


def _fill(b: SimpleNamespace, weak: np.ndarray, reach: int, way: bool) -> bool:
    """What is loose yet leans on the rest of what the model draws there, round it and round what it hangs on `reach` cells
    on: a surface in less than half a cell is matter as well; `way`: also where somebody passes by it, which makes the place
    narrower. Whether there was any."""
    at = np.zeros(b.cells.shape, bool)
    at.ravel()[weak] = True
    at &= b.solid
    for _ in range(reach):
        at |= _beside(at) & b.solid
    at = _around(at) & b.drawn & (b.cells & vr.MATERIAL == 0) & (way | ~b.free)
    at[-1] = False
    b.cells[at] = vr.CONCRETE
    b.solid |= at
    b.narrowed |= at & b.free
    b.inside &= ~at
    return bool(at.any())


def _stiffen(b: SimpleNamespace, weak: np.ndarray) -> bool:
    """A wall no floor reaches in masonry's span is a slab's edge, and so is what of the wall lies between it and the frame."""
    kind = b.cells & vr.MATERIAL
    at = np.zeros(kind.shape, bool)
    at.ravel()[weak] = True
    fill = kind == vr.MASONRY
    for _ in range(MASONRY_SPAN):
        at |= _beside(at) & fill
    at &= fill
    b.cells[at] = vr.CONCRETE
    return bool(at.any())


def _thicken(cells, inside, weak) -> bool:  # noqa: ANN001
    """The columns that carry too much one cell wider on every side, from the ground up to there; whether any was."""
    at = np.zeros(cells.shape, bool)
    at.ravel()[weak] = True
    at = np.flip(np.logical_or.accumulate(np.flip(at, 0), 0), 0)
    wide = at.copy()
    wide[:, 1:] |= at[:, :-1]
    wide[:, :-1] |= at[:, 1:]
    wide[:, :, 1:] |= wide[:, :, :-1].copy()
    wide[:, :, :-1] |= wide[:, :, 1:].copy()
    wide &= inside | (cells & vr.MATERIAL != 0)
    changed = bool((cells[wide] & vr.MATERIAL != vr.COLUMN).any())
    cells[wide] = vr.COLUMN
    return changed


def _slits(cells: np.ndarray, open_: np.ndarray) -> np.ndarray:
    """The empty cells nobody gets to with matter close over and under them: between two roofs, a parapet's foot and the deck."""
    solid = cells & vr.MATERIAL != 0
    empty = ~solid & ~open_
    over, under = solid.copy(), solid.copy()
    for _ in range(2):
        over[:-1] |= over[1:] & empty[:-1]
        under[1:] |= under[:-1] & empty[1:]
    return empty & over & under


def _prop(cells, inside, free, loose, side: int, row: int, turn: int) -> bool:  # noqa: ANN001
    """Something under the cells nothing holds, or near them, down to the ground (`row` or lower): columns, in the rooms and
    in what is solid, through a slit too. Whether anything was changed."""
    falling = np.zeros(cells.shape, bool)
    falling.ravel()[loose] = True
    plan = falling.any(0)
    pitch, reach = max(2, vr.UNIT * 4 // side), vr.UNIT * 6 // side       # (Solve lets a slab span 7 m)
    at = np.zeros_like(plan)
    at[vr.MARGIN + turn % pitch::pitch, vr.MARGIN + turn % pitch::pitch] = True
    at &= plan
    held = at.ravel().tolist()
    vr._hold(plan.ravel().tolist(), plan.shape[1], held, pitch, lambda a, b: True)
    solid = cells & vr.MATERIAL != 0
    clear = _clear(cells, inside, free, row)
    changed = False
    for i in np.flatnonzero(held).tolist():
        z, x = divmod(i, plan.shape[1])
        ys = np.flatnonzero(falling[:, z, x])
        first, last = int(ys[0]) - row, int(ys[-1]) - row
        if last < 0:
            continue
        if not clear[last, z, x]:                               # not here: the nearest place whose column meets a floor there
            z0, x0 = max(0, z - reach), max(0, x - reach)
            tops = clear[:last + 1, z0:z + reach + 1, x0:x + reach + 1] & solid[row:row + last + 1, z0:z + reach + 1, x0:x + reach + 1]
            tops[:max(0, first - 1)] = False
            some = np.argwhere(tops.any(0))
            if not len(some):
                continue
            z, x = (int(v) for v in some[np.argmin(((some + (z0, x0) - (z, x)) ** 2).sum(1))])
            last = int(np.flatnonzero(tops[:, z, x])[-1])
            z, x = z + z0, x + x0
        changed |= _column(cells, inside, row, last, z, x)
    return changed


def _clear(cells, inside, free, row: int) -> np.ndarray:  # noqa: ANN001
    """From `row` on, the cells a column may stand up to from the ground: rooms and matter without a break (one that stops on
    a floor loads its middle)."""
    matter = inside | (cells & vr.MATERIAL != 0)
    clear = (matter | _slits(cells, free | inside))[row:].copy()
    clear[0] = matter[row]
    return np.logical_and.accumulate(clear, 0)


def _column(cells, inside, row: int, last: int, z: int, x: int) -> bool:  # noqa: ANN001
    """A column up to `last` over `row`, down as far as it goes; whether there was none."""
    low = row
    while low > 0 and (inside[low - 1, z, x] or cells[low - 1, z, x] & vr.MATERIAL):
        low -= 1
    run = cells[low:row + last + 1, z, x]
    new = bool((run & vr.MATERIAL != vr.COLUMN).any())
    if new:
        run[:] = vr.COLUMN
    return new


def _relieve(cells, inside, free, weak, side: int, row: int) -> bool:  # noqa: ANN001
    """Where a column is as wide as it can be and still carries too much (a pier of a shop's front): four more round it, in the
    rooms, 4 m away or about that, as high as they go. Whether there was room for one."""
    clear = _clear(cells, inside, free, row)
    solid = (cells & vr.MATERIAL != 0)[row:]
    high = np.where(clear & solid, np.arange(len(clear))[:, None, None], 0).max(0)
    taken = np.zeros(high.shape, bool)
    taken[1:-1, 1:-1] = np.lib.stride_tricks.sliding_window_view((cells[row] & vr.MATERIAL) == vr.COLUMN, (3, 3)).any((2, 3))
    may = (high > 1) & ~taken
    want, reach, changed = vr.UNIT * 4 // side, vr.UNIT * 6 // side, False
    for at in np.unique(weak % high.size).tolist():
        z, x = divmod(at, high.shape[1])
        for sz, sx in ((-1, -1), (-1, 1), (1, -1), (1, 1)):
            some = [(abs(dz + dx - want), dz, dx) for dz in range(reach + 1) for dx in range(reach + 1 - dz) if dz + dx > 1
                    and 0 <= z + sz * dz < may.shape[0] and 0 <= x + sx * dx < may.shape[1] and may[z + sz * dz, x + sx * dx]]
            if some:
                _, dz, dx = min(some)
                changed |= _column(cells, inside, row, int(high[z + sz * dz, x + sx * dx]), z + sz * dz, x + sx * dx)
                may[max(0, z + sz * dz - 1):z + sz * dz + 2, max(0, x + sx * dx - 1):x + sx * dx + 2] = False
    return changed
