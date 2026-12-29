"""Streamed terrain, the install side (docs/re/streamworld-re.md conclusion 1 option (a), 1.4, section 2, section 9.3, and
its "安装数据格式" section): a pool of POOL generic terrain blocks pre-placed in the test range's map (ig_Heigen601), so
the plugin never has to add a model at run time, only to change the blocks' heights and move them.

One block (its model `edf6sw_blk_NN`, NN = 00..POOL-1) is
  * a flat FMB render piece `EDF6SW_BLK_NN.FMB` (def type 3 `edf6sw_blk_NN.fmep`): a SAMPLES x SAMPLES vertex lattice
    of CELL metres, model space [0, BLOCK] on both axes (the placement's position is the block's origin), cut in
    LEAF_CELLS-cell leaves (33 x 33 vertices, 64 per block), every quad cut along B-C as the height field's fold 0
    cuts it (fmb_build fold_bc), the layers and layer lists of pylib/streamworld_layers.py, whose tile sizes divide the
    block's side (the texture lies in model space: the ground keeps still when its block moves). Its own splat grid is
    three cells, the roads' (streamworld_layers.road_splat): what the ground itself shows is the plugin's, a block's own
    grid (src/streamworld_surface.h);
  * a height-field collision body `edf6sw_blk_NN.edf6sw_blk_NN_edf6underlay0` (filter info 0x11, a hknpCompoundShape of
    one instance holding the hknpHeightFieldShape, as map_underlay.wrap writes it): the same lattice, flat, its u16
    storage quantised as src/streamworld_logic.h (offset HEIGHT_OFFSET, scale HEIGHT_SCALE = 4000 / 65535), the
    initial bounds [HEIGHT_MIN, HEIGHT_MAX] in y so the loader's compound BVHs never need to grow;
  * a placement record of the MAC, parked (parking()) where the block draws nothing anybody sees and its whole box
    [HEIGHT_MIN, HEIGHT_MAX] stays inside the +-3000 m physics world (the plugin sets the ring at mission start).
IG_HEIGEN601.STREAM lists them for the plugin (pack_stream / parse_stream).

The pool is built in memory from stock files. install_range writes the private map via the ledger.
"""
from __future__ import annotations

import math
import os
import struct
from dataclasses import dataclass

import numpy as np

import bigmap
import fmb as fmbmod
import fmb_build
import hkcms_build  # noqa: F401  (hkfile's builder types come with it)
import hkfile
import hkheightfield
import map_clone
import map_resources
import map_underlay
import sgo
import streamworld_layers

OWNER = 'streamworld'
MAP_FILE = 'IG_HEIGEN601.MAC'
COLLISION_FILE = 'IG_HEIGEN601.MAD'
STREAM_FILE = 'IG_HEIGEN601.STREAM'
# The stock ground the pool replaces (docs/re/streamworld-re.md 11): its records are sunk, its bodies dropped.
TERRAIN_DEFS = ('ig_heigen507_2.fmep', 'ig_heigen601_enkeiup.fmep', 'ig_heigen601_enkeibottom.fmep',
                'ig_heigen601_enkeileft.fmep', 'ig_heigen601_enkeiright.fmep',
                'ig_far_heigen507_2.mdx', 'ig_farmt_heigen507_2_out.mdx')
TERRAIN_BODY_PREFIXES = ('ig_heigen507_2.', 'ig_heigen601_enkei')
SINK_FAR = -40000.0     # m: the terrain records and the far pieces, out of the far camera's 20 km (make_bigmap.SINK)
SINK_NEAR = -2800.0     # m: every other stock record (rocks, stumps: they hug the stock ground, their bodies are
                        # instanced per record and must stay inside the physics world, +-3000, so not SINK_FAR)
GROUND_MODEL = 'ig_heigen507_2'          # the test range's ground: the MAD body whose cinfo the new bodies copy
DONOR_FMB = 'IG_HAIKYOPLANE01.FMB'       # fmb_build's donor (the constant trailing tables)

# the block's grid: src/streamworld_logic.h (tests/streamworld_guard.py keeps them equal)
BLOCK = 1024.0
CELL = 4.0
CELLS = 256
SAMPLES = CELLS + 1
POOL = 100  # one slot per complete 1024 m block in the 6000 m half-window
# Steel Tide scatters projectiles far beyond its initial footprint. Five
# slots still draw the far terrain, leaving 139 for its moving ground.
STEEL_MAP = 'AF_STEELTIDE'
STEEL_POOL = 144
RING = 25                                 # the first RING slots are the 5 x 5 ring, the rest spares
HEIGHT_OFFSET = -500.0
HEIGHT_SCALE = float(np.float32(4000.0) / np.float32(65535.0))
HEIGHT_MIN = -500.0
HEIGHT_MAX = 3500.0
LEAF_CELLS = 32                           # 128 m leaves: 8 x 8 per block

# parking: inside the +-3000 m cube with the block's whole [HEIGHT_MIN, HEIGHT_MAX] box (y in [-2500, -500]);
# the ring slots on a 5 x 5 grid of the block side at PARK_Y, three additional layers SPARE_STEP apart from SPARE_Y. All of them
# below SPAWN_RAY_END: the script's CreatePlayer / CreateFriend / CreateEnemy stand what they make on the first thing under its point down
# to y -1000 (0x1DC870), and that happens before the pool is laid. A layer parked at -600 took every player 600 m under the
# world (docs/re/streamworld-re.md 11.2). The runtime refuses a file with a higher slot (src/streamworld_logic.h ParseStream).
PARK_ORIGIN = -2560.0
PARK_Y = -2400.0
SPARE_Y = -2000.0
SPARE_STEP = 400.0
SPAWN_RAY_END = -1000.0
WORLD_HALF = 3000.0

MODEL_FMT = 'edf6sw_blk_{:02d}'
FILE_FMT = 'EDF6SW_BLK_{:02d}.FMB'
BODY_FMT = '{m}.{m}' + map_underlay.TAG + '0'

# IG_HEIGEN601.STREAM (docs/re/streamworld-re.md "安装数据格式"), little-endian
MAGIC = b'EDSW'
VERSION = 3                                 # a pool's, src/streamworld_logic.h kPoolVersion (2: parked at y -600, over the spawn ray's end)
PLACE_VERSION = 2                           # a place's, kPlaceVersion: published in the packs, unchanged
HEAD = struct.Struct('<4sIIIffIffHH')     # magic, version, count, ring, block, cell, samples, offset, scale, flat q, kind
ENTRY = struct.Struct('<32s64s3fI')       # model, body, park x y z, 0
KIND_POOL, KIND_PLACE = 0, 1
# a place's file: base map, site id, place id, e0, n0, origin y, the site's data hash, column / row polynomials
PLACE = struct.Struct('<32s32s32s2idQ15d15d')
NAME_MODEL = 32
NAME_BODY = 64


def model_name(k: int) -> str:
    return MODEL_FMT.format(k)


def body_name(k: int) -> str:
    return BODY_FMT.format(m=model_name(k))


def file_name(k: int) -> str:
    return FILE_FMT.format(k)


def pool_count(name: str) -> int:
    """The sole larger pool belongs to the Steel Tide map, including its wide variant."""
    return STEEL_POOL if name.upper() == STEEL_MAP else POOL


def parking(k: int, count: int = POOL) -> tuple[float, float, float]:
    """Slot k's parked origin (x, y, z)."""
    if count not in (POOL, STEEL_POOL) or not 0 <= k < count:
        raise IndexError(k)
    if k < RING:
        a, b = divmod(k, 5)
        return PARK_ORIGIN + a * BLOCK, PARK_Y, PARK_ORIGIN + b * BLOCK
    # Keep the original 100 entries byte-identical. Interleave the new
    # spares in two unoccupied levels (-2200 and -1800), below the spawn
    # ray and at least 200 m from any other surface in the same column.
    extra = k >= POOL
    layer, cell = divmod(k - (POOL if extra else RING), RING)
    row, col = divmod(cell, 5)
    y = SPARE_Y + layer * SPARE_STEP - (SPARE_STEP * .5 if extra else 0.)
    return PARK_ORIGIN + col * BLOCK, y, PARK_ORIGIN + row * BLOCK


def quantize(h: float) -> int:
    """terraindig::Quantize (src/terrain_destruct_logic.h) in float32: floor((h - offset) / scale) in [0, 65535], then
    down while q * scale + offset > h."""
    f32 = np.float32
    scale, offset = f32(HEIGHT_SCALE), f32(HEIGHT_OFFSET)
    hh = f32(h)
    q = np.floor((hh - offset) / scale)
    s = int(min(max(float(q), 0.0), 65535.0))
    while s > 0 and f32(s) * scale + offset > hh:
        s -= 1
    return s


def dequantize(q: int) -> float:
    f32 = np.float32
    return float(f32(q) * f32(HEIGHT_SCALE) + f32(HEIGHT_OFFSET))


FLAT_Q = quantize(0.0)
FLAT_H = dequantize(FLAT_Q)               # what a flat block's samples are (a little under 0: the quantisation floors)


# ------------------------------------------------------------------------------------------------ render and collision


def flat_fmb(donor: bytes) -> bytes:
    """The one FMB every block has (they differ by nothing but their file name)."""
    heights = np.full((SAMPLES, SAMPLES), FLAT_H, dtype=np.float64)
    weights = np.ones((SAMPLES, SAMPLES, 1), dtype=np.float64)
    size = streamworld_layers.ROAD_CELL
    mass = fmb_build.Mass(streamworld_layers.road_splat(), (len(streamworld_layers.ROAD_LOOK), 1), size, (-2.5 * size, -0.5 * size),
                          streamworld_layers.lists(), streamworld_layers.SHADER_COUNTS[0], tuple(streamworld_layers.SHADER_COUNTS))
    return fmb_build.build(donor, heights, weights, 0.0, 0.0, CELL, streamworld_layers.layers(), LEAF_CELLS, fold_bc=True, mass=mass)


def field_of_flat(tf: hkfile.Tagfile) -> hkfile.Block:
    """A new flat height-field shape in `tf` with the pool's quantisation and initial bounds."""
    ceiling = HEIGHT_OFFSET + (hkheightfield.Q - 1) * HEIGHT_SCALE   # quantise() divides by Q - 1: scale = 4000 / 65535
    shape = hkheightfield.write(tf, hkheightfield.Field(np.zeros((SAMPLES, SAMPLES)), CELL, CELL, HEIGHT_OFFSET, ceiling))
    box = shape.value['aabb']
    lo, hi = box['min'].vec(3), box['max'].vec(3)
    box['min'].set_vec((lo[0], HEIGHT_MIN, lo[2], 0.0))
    box['max'].set_vec((hi[0], HEIGHT_MAX, hi[2], 0.0))
    return shape


def add_bodies(mad: bytes) -> bytes:
    """`mad` (a map's collision file) without the stock ground's bodies (the ground and its four edge pieces) and with
    the pool's POOL bodies after the rest, each a copy of the ground's cinfo (its
    motion type, material and the rest) with its own flat field, name, filter info 0x11 and no placement."""
    marc = bigmap.Marc.parse(mad)
    tf = hkfile.read(marc.get('collision.hkt'))
    system, cinfos = map_underlay._cinfos(tf)
    names = [cinfos[j]['name'].string() for j in range(cinfos.count)]
    tmpl = next((j for j, n in enumerate(names) if n.lower().startswith(GROUND_MODEL + '.') and map_underlay.TAG not in n), None)
    if tmpl is None:
        raise ValueError(f'{COLLISION_FILE}: no body of {GROUND_MODEL}')
    bodies = []
    for k in range(POOL):
        name = body_name(k)
        bodies.append((name, map_underlay.wrap(tf, field_of_flat(tf), 0.0, 0.0, name)))
    keep = [j for j, n in enumerate(names) if not n.lower().startswith(TERRAIN_BODY_PREFIXES)]
    new = tf.new(cinfos.type, len(keep) + POOL)
    for k, j in enumerate(keep):
        cinfos.copy_element(j, new, k)
    for k, (name, shape) in enumerate(bodies, len(keep)):
        cinfos.copy_element(tmpl, new, k)
        e = new[k]
        e['shape'].set_target(shape)
        e['name'].set_target(tf.string(name))
        e['collisionFilterInfo'].set_int(map_underlay.FILTER_INFO)
        e['position'].set_vec((0.0, 0.0, 0.0))
        e['orientation'].set_vec((0.0, 0.0, 0.0, 1.0))
    system.value['bodyCinfos'].set_target(new)
    marc.put('collision.hkt', tf.write())
    return marc.build()


def is_pool_body(name: str) -> bool:
    return name.lower().startswith('edf6sw_blk_')


def pool_bodies(mad: bytes) -> list[str]:
    return [n for n, *_ in map_underlay.Shapes(bigmap.Marc.parse(mad).get('collision.hkt')).bodies if is_pool_body(n)]


def add_records(mac: bytes) -> bytes:
    """`mac` with the pool's POOL placements after its own: copies of the ground's record (its def's other fields and
    the param block shared), at their parking spots, each by a def of its own `edf6sw_blk_NN.fmep`."""
    marc = bigmap.Marc.parse(mac)
    mb = bigmap.MapB(marc.get('map.mapb'))
    src = next((i for i in range(mb.rec_n)
                if mb.def_type(mb.def_index(i)) == 3 and mb.def_name(mb.def_index(i)).lower() == GROUND_MODEL + '.fmep'), None)
    if src is None:
        raise ValueError(f'{MAP_FILE}: no record of {GROUND_MODEL}.fmep')
    x0, y0, z0 = struct.unpack_from('<3f', mb.raw, mb.rec_off + src * bigmap.REC + 4)
    n = mb.rec_n
    out = bigmap.make_tiled(mac, [(src, px - x0, py - y0, pz - z0) for px, py, pz in map(parking, range(POOL))],
                            include_children=False)
    problems = bigmap.verify(out, mac)     # every original record as it was, every copy resolving
    if problems:
        raise ValueError(f'{MAP_FILE}: ' + '; '.join(problems[:5]))
    marc = bigmap.Marc.parse(out)
    marc.put('map.mapb', map_clone.clone_mapb(marc.get('map.mapb'), {n + k: model_name(k) + '.fmep' for k in range(POOL)}))
    out = marc.build()
    out = sink_stock(out, n)
    problems = bigmap.verify(out)
    if problems:
        raise ValueError(f'{MAP_FILE}: ' + '; '.join(problems[:5]))
    return out


# The pool's FMBs reach externals.sgo the way every MAC's do: bigmap.Marc.build completes it from the records
# (map_resources.completed; an FMB named by neither it nor a member crashes the load at 0x1170B7, docs/re/streamworld-re.md
# 11.3 / 11.6).
collision_key = map_resources.collision_key
collision_groups = map_resources.collision_groups


def fmex_key(def_name: str) -> str:
    """The key a `.fmep` record's Preload_Fmex asks for its collision (0x1527D0: the def's name, cut at its last '.' by
    0x444D0, and '.hkt' at 0x152A14; looked up by 0x18DD30 at 0x152E91, a CRC of the UTF-16 text: case counts). No
    group under it: no body, which the game takes (0x152E9E)."""
    stem, dot, _ = def_name.rpartition('.')
    return (stem if dot else def_name) + '.hkt'


def sink_stock(mac: bytes, n: int) -> bytes:
    """`mac` with its first `n` records (the stock ones) moved down: the ground, its edge pieces and the far pieces by
    SINK_FAR (make_bigmap's way with the far mountain ring; they have no body or none now), every other by SINK_NEAR."""
    marc = bigmap.Marc.parse(mac)
    raw = bytearray(marc.get('map.mapb'))
    mb = bigmap.MapB(bytes(raw))
    for i in range(n):
        at = mb.rec_off + i * bigmap.REC + 4
        x, y, z = struct.unpack_from('<3f', raw, at)
        far = mb.def_name(mb.def_index(i)).lower() in TERRAIN_DEFS
        struct.pack_into('<3f', raw, at, x, y + (SINK_FAR if far else SINK_NEAR), z)
    marc.put('map.mapb', bytes(raw))
    return marc.build()


# ------------------------------------------------------------------------------------------------ STREAM


@dataclass(frozen=True)
class Slot:
    model: str
    body: str
    x: float
    y: float
    z: float


@dataclass(frozen=True)
class Stream:
    count: int
    ring: int
    block: float
    cell: float
    samples: int
    offset: float
    scale: float
    flat_q: int
    slots: tuple[Slot, ...]


def default_stream(count: int = POOL) -> Stream:
    if count not in (POOL, STEEL_POOL):
        raise ValueError(f'unsupported stream pool size: {count}')
    slots = tuple(Slot(model_name(k), body_name(k), *parking(k, count)) for k in range(count))
    return Stream(count, RING, BLOCK, CELL, SAMPLES, HEIGHT_OFFSET, HEIGHT_SCALE, FLAT_Q, slots)


def _name(s: str, size: int) -> bytes:
    raw = s.encode('ascii')
    if len(raw) >= size:
        raise ValueError(f'name {s!r} over {size - 1} bytes')
    return raw + bytes(size - len(raw))


def pack_stream(s: Stream | None = None) -> bytes:
    s = s or default_stream()
    if s.count != len(s.slots):
        raise ValueError('count does not match the slots')
    out = bytearray(HEAD.pack(MAGIC, VERSION, s.count, s.ring, s.block, s.cell, s.samples, s.offset, s.scale, s.flat_q, KIND_POOL))
    for sl in s.slots:
        out += ENTRY.pack(_name(sl.model, NAME_MODEL), _name(sl.body, NAME_BODY), sl.x, sl.y, sl.z, 0)
    return bytes(out)


def parse_stream(data: bytes) -> Stream:
    if len(data) < HEAD.size:
        raise ValueError('STREAM: shorter than its header')
    magic, version, count, ring, block, cell, samples, offset, scale, flat_q, kind = HEAD.unpack_from(data, 0)
    if magic != MAGIC or version != VERSION or kind != KIND_POOL:
        raise ValueError(f'STREAM: magic {magic!r} version {version} kind {kind}')
    if len(data) != HEAD.size + count * ENTRY.size:
        raise ValueError(f'STREAM: {len(data)} bytes for {count} slots')
    slots = []
    for k in range(count):
        model, body, x, y, z, pad = ENTRY.unpack_from(data, HEAD.size + k * ENTRY.size)
        if pad:
            raise ValueError(f'STREAM: slot {k} reserved word {pad}')
        slots.append(Slot(model.rstrip(b'\0').decode('ascii'), body.rstrip(b'\0').decode('ascii'), x, y, z))
    return Stream(count, ring, block, cell, samples, offset, scale, flat_q, tuple(slots))


# ------------------------------------------------------------------------------------------------ a place's file
# Every real place runs on ONE base map and its one pool (RANGE_MAP): a copy a place would be 289 MB of the same bytes each
# (measured 2026-12-22: the 100 pool FMBs 160 MB, the map's own files 129 MB). What differs is only the ground, and that is
# this file (400 bytes) plus the hi-res pack. A mission script names the place's map (place_path); the plugin hands the game
# the base map's path instead and streams the place's ground (src/streamworld.cpp StreamWorldRedirect).
PLACE_PREFIX = 'AF_PLACE_'
STORED_HALF = 2000.0        # m: a block stores origin y -2000 .. +2000 (src/streamworld_logic.h kBodyY)
STORED_ROOM = 100.0         # m of it kept for digs
WINDOW_HALF = 6000.0        # m: the physics window of a streamed map (src/bigworld_logic.h kStreamHalf)


@dataclass(frozen=True)
class Place:
    base: str
    site: str
    place: str
    e0: int
    n0: int
    origin_y: float
    data_hash: int
    col: tuple[float, ...]
    row: tuple[float, ...]


def place_map(place: str) -> str:
    return PLACE_PREFIX + place.upper()


def place_path(place: str) -> str:
    """The map a mission script preloads and places for `place` (testrange/gen.py Site.map, PreloadMap / Map)."""
    return f'app:/Map/{place_map(place)}.mac'


def pack_place(p: Place) -> bytes:
    return HEAD.pack(MAGIC, PLACE_VERSION, 0, 0, BLOCK, CELL, SAMPLES, HEIGHT_OFFSET, HEIGHT_SCALE, FLAT_Q, KIND_PLACE) + PLACE.pack(
        _name(p.base, 32), _name(p.site, 32), _name(p.place, 32), p.e0, p.n0, p.origin_y, p.data_hash, *p.col, *p.row)


def parse_place(data: bytes) -> Place:
    if len(data) != HEAD.size + PLACE.size or HEAD.unpack_from(data, 0) != HEAD.unpack(
            HEAD.pack(MAGIC, PLACE_VERSION, 0, 0, BLOCK, CELL, SAMPLES, HEIGHT_OFFSET, HEIGHT_SCALE, FLAT_Q, KIND_PLACE)):
        raise ValueError('not a place STREAM of this version')
    base, site, place, e0, n0, y, h, *poly = PLACE.unpack_from(data, HEAD.size)
    names = [b.rstrip(b'\0').decode('ascii') for b in (base, site, place)]
    return Place(*names, e0, n0, y, h, tuple(poly[:15]), tuple(poly[15:]))


def place_of(pack, place: str) -> Place:
    """The STREAM of `place` over an open hires_format.Pack. The origin's y is the place's own altitude, whole metres, moved as
    little as the window's highest and lowest ground needs to be storable (a mountain top: the valley under it)."""
    import hires_format as hf
    site, e0, n0 = hf.place_origin(pack, place)
    g = hf.SiteGround(pack, site, e0, n0)
    half = int(WINDOW_HALF / CELL)
    h = g.grid16(-half, -half, 2 * half + 1, 2 * half + 1)
    lo, hi = float(h.min()) / 65536.0, float(h.max()) / 65536.0
    room = STORED_HALF - STORED_ROOM
    if hi - lo > 2 * room:
        raise ValueError(f'{place}: the ground spans {hi - lo:.0f} m in the window, a block stores {2 * STORED_HALF:.0f} m')
    y = min(max(float(math.floor(g.height(0.0, 0.0) + 0.5)), math.ceil(hi - room)), math.floor(lo + room))
    return Place(RANGE_MAP, pack.sites[site]['id'], place, e0, n0, float(y), g.hash, tuple(g.col), tuple(g.row))


# ------------------------------------------------------------------------------------------------ the whole


def build(mac: bytes, mad: bytes, donor: bytes) -> dict[str, bytes]:
    """Every file of the pool, by name in Mods/MAP: the map's MAC and MAD with the pool added, POOL FMBs, the STREAM.
    Raises on a map that already has pool models."""
    if pool_bodies(mad) or any(f'edf6sw_blk_' in n.lower() for n in _def_names(mac)):
        raise ValueError(f'{MAP_FILE} / {COLLISION_FILE} already hold the stream pool')
    files = {MAP_FILE: add_records(mac), COLLISION_FILE: add_bodies(mad), STREAM_FILE: pack_stream()}
    flat = flat_fmb(donor)
    for k in range(POOL):
        files[file_name(k)] = flat
    return files


def _def_names(mac: bytes) -> list[str]:
    mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
    return [mb.def_name(k) for k in range(mb.def_n)]


def problems(files: dict[str, bytes]) -> list[str]:
    """Everything wrong with a built pool (empty = fine), judged from the bytes alone: the STREAM against the grid
    constants, the MAC's placements against it, the MAD's bodies (fields flat, quantised as the header, bounds, tree)."""
    out: list[str] = []
    try:
        s = parse_stream(files[STREAM_FILE])
    except (KeyError, ValueError) as e:
        return [str(e)]
    want = default_stream()
    if s != want:
        out.append('STREAM differs from the pool as defined here')
    # MAC: every .fmep def's FMB loaded with the map; one record per slot at its parking spot, by its own def
    mac = files[MAP_FILE]
    out += [f'{n.def_name}: {n.name} ({n.rule}) not in the {n.where}'
            for n in map_resources.unresolved_resources(mac, mad=files.get(COLLISION_FILE))]
    mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
    placed: dict[str, tuple[float, float, float]] = {}
    for i in range(mb.rec_n):
        name = mb.def_name(mb.def_index(i)).lower()
        if name.startswith('edf6sw_blk_'):
            if mb.def_type(mb.def_index(i)) != 3:
                out.append(f'{name}: def type {mb.def_type(mb.def_index(i))}')
            placed[name] = struct.unpack_from('<3f', mb.raw, mb.rec_off + i * bigmap.REC + 4)
        elif mb.pos(i)[1] > SINK_NEAR + 200.0:
            out.append(f'record {i} ({name}) is not sunk: y {mb.pos(i)[1]:.1f}')
        elif name in TERRAIN_DEFS and mb.pos(i)[1] > SINK_FAR + 200.0:
            out.append(f'record {i} ({name}) is not sunk far: y {mb.pos(i)[1]:.1f}')
    for sl in s.slots:
        got = placed.get(sl.model + '.fmep')
        if got is None:
            out.append(f'{sl.model}: no placement')
        elif any(abs(a - b) > 1e-3 for a, b in zip(got, (sl.x, sl.y, sl.z))):
            out.append(f'{sl.model}: placed at {got}, parked at {(sl.x, sl.y, sl.z)}')
        if file_name(s.slots.index(sl)) not in files:
            out.append(f'{sl.model}: no FMB')
    # the parking spots: whole box inside the physics world
    for sl in s.slots:
        for v, lo, hi in ((sl.x, 0.0, s.block), (sl.z, 0.0, s.block), (sl.y, HEIGHT_MIN, HEIGHT_MAX)):
            if v + lo < -WORLD_HALF or v + hi > WORLD_HALF:
                out.append(f'{sl.model}: parked outside the +-{WORLD_HALF:.0f} m physics world')
                break
    # MAD
    mad = files[COLLISION_FILE]
    tf = hkfile.read(bigmap.Marc.parse(mad).get('collision.hkt'))
    out += map_underlay.dispatch_problems(tf)
    seen = set()
    for b in hkfile.Physics(tf).bodies():
        if b.name.lower().startswith(TERRAIN_BODY_PREFIXES):
            out.append(f'{b.name}: the stock ground\'s body is still in the MAD')
        if not is_pool_body(b.name):
            continue
        seen.add(b.name)
        if b.filter_info != map_underlay.FILTER_INFO or b.motion_type != 0:
            out.append(f'{b.name}: filter {b.filter_info:#x} motion {b.motion_type}')
        got = map_underlay.field_of(b.shape)
        if got is None:
            out.append(f'{b.name}: not a compound of one height field')
            continue
        sh, x0, z0 = got
        if (x0, z0) != (0.0, 0.0):
            out.append(f'{b.name}: instance at ({x0}, {z0})')
        out += [f'{b.name}: {m}' for m in hkheightfield.problems(sh)]
        gv = sh.value['geometry'].target.value
        res = (gv['resX'].int(), gv['resZ'].int())
        scale, offset = gv['heightScale'].f32(), gv['heightOffset'].f32()
        if res != (SAMPLES, SAMPLES) or scale != float(np.float32(HEIGHT_SCALE)) or offset != HEIGHT_OFFSET:
            out.append(f'{b.name}: grid {res} scale {scale} offset {offset}')
        elif not (np.frombuffer(bytes(gv['storage'].target.data), dtype='<u2') == FLAT_Q).all():
            out.append(f'{b.name}: not flat at the quantised {FLAT_Q}')
        lo, hi = sh.value['aabb']['min'].vec(3), sh.value['aabb']['max'].vec(3)
        if lo[1] > HEIGHT_MIN + 1e-3 or hi[1] < HEIGHT_MAX - 1e-3:
            out.append(f'{b.name}: bounds y [{lo[1]}, {hi[1]}]')
    out += [f'{sl.body}: not in the MAD' for sl in s.slots if sl.body not in seen]
    # each pool def as the game resolves it: its Preload_Fmex's key finds exactly one body, a compound of one 257 x 257
    # height field on 4 m (intToFloat 4 / 1 / 4) with no offset of its own, the body at the record's place (the parking)
    groups = collision_groups(mad)
    for sl in s.slots:
        key = fmex_key(sl.model + '.fmep')
        got_bodies = groups.get(key, [])
        if len(got_bodies) != 1:
            out.append(f'{sl.model}.fmep: its collision key {key} finds {len(got_bodies)} bodies '
                       f'({", ".join(b.name for b in got_bodies) or "none"}), not one')
            continue
        b = got_bodies[0]
        field = map_underlay.field_of(b.shape)
        if field is None:
            out.append(f'{sl.model}.fmep: its body {b.name} is not a compound of one height field')
            continue
        sh, x0, z0 = field
        i2f = sh.value['intToFloatScale'].vec(3)
        if tuple(i2f) != (CELL, 1.0, CELL):
            out.append(f'{sl.model}.fmep: its height field intToFloat {tuple(i2f)}, not ({CELL}, 1.0, {CELL})')
        at = tuple(p + q for p, q in zip(placed.get(sl.model + '.fmep', (math.nan,) * 3), b.position))
        if (x0, z0) != (0.0, 0.0) or any(not abs(a - w) <= 1e-3 for a, w in zip(at, (sl.x, sl.y, sl.z))):
            out.append(f'{sl.model}.fmep: its body {b.name} sits at {at} (instance {x0}, {z0}), parked at {(sl.x, sl.y, sl.z)}')
    # FMBs: all equal, one lattice, the donor's layout read back
    first = files[file_name(0)]
    for k in range(POOL):
        if files[file_name(k)] != first:
            out.append(f'{file_name(k)} differs from {file_name(0)}')
    return out + fmb_problems(first)


def fmb_problems(data: bytes) -> list[str]:
    """The block FMB read back: the leaves cover the lattice exactly (SAMPLES x SAMPLES vertices, CELL apart, model space
    from 0), every vertex at FLAT_H, every quad cut along B-C."""
    out: list[str] = []
    f = fmbmod.parse(data)
    leaves = [lf for lf in f.leaves.values()]
    per = LEAF_CELLS + 1
    if len(leaves) != (CELLS // LEAF_CELLS) ** 2:
        out.append(f'FMB: {len(leaves)} leaves')
    xs: set[float] = set()
    for lf in leaves:
        v = np.array(lf.verts, dtype=np.float64)
        if len(v) != per * per:
            out.append(f'FMB: leaf {lf.index} has {len(v)} vertices')
            continue
        xs.update(v[:, 0].tolist())
        if np.abs(v[:, 1] - FLAT_H).max() > 1e-6:
            out.append(f'FMB: leaf {lf.index} is not flat at {FLAT_H}')
        ix = lf.meshes[0].indices
        tri = np.array(ix, dtype=np.int64).reshape(-1, 6)
        a = np.arange(LEAF_CELLS * LEAF_CELLS)
        a = (a // LEAF_CELLS) * per + a % LEAF_CELLS
        if not (tri[:, 0] == a).all() or not (tri[:, 1] == a + 1).all() or not (tri[:, 2] == a + per).all() \
                or not (tri[:, 3] == a + per + 1).all() or not (tri[:, 4] == a + per).all() or not (tri[:, 5] == a + 1).all():
            out.append(f'FMB: leaf {lf.index} is not cut along B-C')
        m = lf.meshes[0]
        if (m.grid[2:4], m.weight_count, m.layermap_count, m.grid[6]) != ((3, 1), 3, streamworld_layers.LISTS, 0x404):
            out.append(f'FMB: leaf {lf.index} has not the roads\' three splat cells and every layer list')
    if sorted(xs) != [CELL * i for i in range(SAMPLES)]:
        out.append('FMB: the vertex columns are not the 4 m grid from 0')
    return out


# A private copy keeps the range's pool out of every other Heigen mission.
RANGE_MAP = 'AF_STREAM_RANGE'
RANGE_PATH = 'app:/Map/' + RANGE_MAP + '.mac'


# src/streamworld_logic.h kRangeOriginY / kBodyY; tests/test_stream_range_grass.py and tools/streamworld_check.cpp hold
# the same digest of the samples these give.
RANGE_ORIGIN_Y, BODY_Y = 45875/65536 - .8, -1500.


def _range_samples(x, z):
    """The u16 samples the plugin lays at (x, z), 4 m apart (QuantizeNear of Ground less the range's origin)."""
    def mix(h):
        h = (h ^ (h >> 16)) * np.uint32(0x85EBCA6B)
        h = (h ^ (h >> 13)) * np.uint32(0xC2B2AE35)
        return h ^ (h >> 16)

    def lattice(i, j, octave):
        h = np.uint32((0x5EED0EDF + octave * 0x9E3779B1) & 0xffffffff)
        h = mix(h ^ i.astype('u4') * np.uint32(0x27D4EB2F))
        h = mix(h ^ j.astype('u4') * np.uint32(0x165667B1))
        h = mix(h ^ (i >> 32).astype('u4') * np.uint32(0x85EBCA77)
                ^ (j >> 32).astype('u4') * np.uint32(0xC2B2AE3D))
        return (h >> 8).astype('i8') - (1 << 23)

    def shr(value, bits):
        # detail::Shr truncates negative terms towards zero.
        return np.sign(value) * (np.abs(value) >> bits)

    def fade(t):
        cube = (((t*t) >> 16)*t) >> 16
        return (cube * (shr(t*(6*t-15*65536), 16) + 10*65536)) >> 16

    def lerp(a, b, t):
        return a + shr((b-a)*t, 16)

    h = np.zeros(x.shape, dtype='i8')
    for octave, (cell, amp) in enumerate(((4096, 100), (1024, 38), (256, 12), (64, 2), (16, 1))):
        i, j = x // cell, z // cell
        u, v = fade(x % cell * 65536 // cell), fade(z % cell * 65536 // cell)
        a = lerp(lattice(i, j, octave), lattice(i+1, j, octave), u)
        b = lerp(lattice(i, j+1, octave), lattice(i+1, j+1, octave), u)
        h += shr(lerp(a, b, v) * (amp*65536), 23)
    for x0, z0, x1, z1, feather, level in ((-440, -1400, 440, -1160, 200, 12*65536),
                                           (-1060, -720, 405, 615, 190, 45875)):
        d = np.maximum(np.maximum(x0-x, x-x1), np.maximum(z0-z, z-z1))
        t = np.clip(1.0-d/feather, 0., 1.)
        h = lerp(h, level, (t*t*(3.-2.*t)*65536).astype('i8'))
    return np.floor((h/65536-RANGE_ORIGIN_Y-BODY_Y-HEIGHT_OFFSET)/HEIGHT_SCALE + .5)


def _range_ground(x, z):
    """The height those samples store (StoredLocal), in the lab's local coordinates."""
    q = _range_samples(x, z)
    return (q.astype('f4') * np.float32(HEIGHT_SCALE) + np.float32(HEIGHT_OFFSET)).astype('f8') + BODY_Y


BURIED_M = 60.


def ground_range_plants(mac: bytes, field: bytes, bare=None) -> bytes:
    """MAPO has absolute root heights independent of the sunk donor's placement. `bare(x, z)`: where none is to be seen; those stand
    BURIED_M under the ground (a test's field: the count is the field's, none can be left out)."""
    import fmex

    def surface(x, z):
        # The stream uses the B-C diagonal. Evaluate only occupied cells.
        i, j = np.floor(x/CELL).astype('i8'), np.floor(z/CELL).astype('i8')
        u, v = x/CELL-i, z/CELL-j
        def at(dx, dz):
            return _range_ground((i+dx)*int(CELL), (j+dz)*int(CELL))
        a, b, c, d = at(0, 0), at(1, 0), at(0, 1), at(1, 1)
        y = np.where(u+v <= 1, a+u*(b-a)+v*(c-a), d+(1-u)*(c-d)+(1-v)*(b-d)) - .055
        return y if bare is None else np.where(bare(x, z), y - BURIED_M, y)

    marc = bigmap.Marc.parse(mac)
    mb = bigmap.MapB(marc.get('map.mapb'))
    mo = bigmap.MapO(marc.get('map.mapo'))
    index, = (i for i in range(mb.rec_n) if mb.def_name(mb.def_index(i)).lower() == 'ig_heigen507_2.fmep')
    ent = mo.ent_off + index * bigmap.ENT
    table = ent + struct.unpack_from('<i', mo.raw, ent)[0]
    count, offset = struct.unpack_from('<II', mo.raw, table)
    start, n = struct.unpack_from('<II', field, 0x18)
    jitter = field[start:start+n*16]
    heights = np.concatenate([fmex.plant_heights(g, jitter, surface) for g in fmex.read_table2(field)])
    if len(heights) != count or offset != 8 or table+8+count*4 > len(mo.raw):
        raise ValueError('range MAPO plant table does not match the field')
    data = bytearray(mo.raw)
    data[table+8:table+8+count*4] = heights.astype('<f4').tobytes()
    marc.put('map.mapo', bytes(data))
    return marc.build()


def range_assets(root: str, bare=None) -> dict[str, bytes]:
    import mdb
    import rootcpk

    maps = rootcpk.MapOverlay(root)

    def stock(leaf):
        data = maps.read_stock(leaf)
        if not data:
            raise FileNotFoundError(leaf)
        return data

    pool = build(stock(MAP_FILE), stock(COLLISION_FILE), stock(DONOR_FMB))
    errors = problems(pool)
    if errors:
        raise ValueError('; '.join(errors[:5]))
    pool[MAP_FILE] = ground_range_plants(pool[MAP_FILE], stock('IG_HEIGEN507_2.FMB'), bare)
    source = MAP_FILE.removesuffix('.MAC')
    files = {'MAP/' + name.replace(source, RANGE_MAP): data for name, data in pool.items()}
    # Terrain shaders resolve colour and normals by *map* stem, including LODs.
    rab = mdb.rab_read(stock(source + '.RAB'))
    ours = streamworld_layers.textures()
    layers = {source.lower()+suffix for suffix in ours}
    for entry in rab.files:
        if entry.name.lower() in layers:
            layers.remove(entry.name.lower())
            suffix = entry.name[len(source):].lower()
            entry.name = RANGE_MAP.lower() + suffix
            entry.stored = mdb.cmpl_compress(ours[suffix])
    if layers:
        raise ValueError(f'Missing terrain layers: {sorted(layers)}')
    files['MAP/'+RANGE_MAP+'.RAB'] = mdb.rab_write(rab)
    for suffix in ('_CLOUDY.MAE', '_CLOUDY.RAB', '.NAVMESH.HKT', '.NAVMESH.NVMD', '.NAVMESH_H.HKT', '.NAVMESH_H.NVMD'):
        files['MAP/'+RANGE_MAP+suffix] = stock(source+suffix)
    return files


_REAL_RANGE_ASSETS = range_assets
_RANGE_STOCK_SUFFIXES = ('.MAC', '.MAD', '.RAB', '_CLOUDY.MAE', '_CLOUDY.RAB',
                         '.NAVMESH.HKT', '.NAVMESH.NVMD', '.NAVMESH_H.HKT', '.NAVMESH_H.NVMD')


def _range_memo_ctx(root: str) -> tuple[dict, dict[str, str]] | None:
    """Build cache context + stock file digest map for range_assets (returns None if CPK lacks inputs)."""
    import coderecipe
    import mapcache
    import rootcpk
    try:
        maps = rootcpk.MapOverlay(root)
    except OSError:
        return None
    source = MAP_FILE.removesuffix('.MAC')
    leaves = [source + s for s in _RANGE_STOCK_SUFFIXES] + [DONOR_FMB, 'IG_HEIGEN507_2.FMB']
    shas: dict[str, str] = {}
    for leaf in leaves:
        got = maps._entry(leaf)
        if got is None:
            return None
        c, e = got
        sha = mapcache.stock_sha(c.path, f'MAP/{leaf}',
                                 [c.base + int(e['FileOffset']), int(e['FileSize']), int(e['ExtractSize'])],
                                 lambda l=leaf: maps.read_stock(l))
        if sha is None:
            return None
        shas[leaf.upper()] = sha
    ctx = {'version': 1, 'pool': POOL, 'recipe': coderecipe.recipe('streamworld', 'streamworld'),
           'env': coderecipe.environment(), 'stock': shas}
    return ctx, shas


def range_assets_current(root: str, book=None, owner: str | None = None) -> set[str] | None:
    """When Mods already holds every range_assets file matching the memoized output SHAs (and range_assets is not
    patched by a test), optionally record ownership for `owner` without regenerating the 12-second noise textures &
    heightfields. Returns the set of ledger keys kept, or None on a miss."""
    if range_assets is not _REAL_RANGE_ASSETS:
        return None
    import ledger
    import mapcache
    info = _range_memo_ctx(root)
    if info is None:
        return None
    ctx, _ = info
    memo = mapcache.Memo('streamworld_range')
    expected = memo.lookup('range_shas', ctx, mapcache.Recorder(lambda _: None))
    if not isinstance(expected, dict) or not expected:
        return None
    book = book if book is not None else ledger.Ledger(root)
    rels = list(expected.keys())
    book.hash_ahead(rels, min(8, os.cpu_count() or 4))
    for rel, sha in expected.items():
        if ledger.disk_sha(book.mods, book.disk(rel)) != sha:
            return None
    if owner is not None:
        for rel, sha in expected.items():
            entry = book.files.get(ledger.key(rel))
            if not (entry and owner in entry.get('owners', ()) and ledger.LEGACY not in entry.get('owners', ())
                    and entry.get('sha') == sha and entry.get('writers', {}).get(owner) == sha):
                book.record(owner, rel, sha)
    return {ledger.key(rel) for rel in expected}


def remember_range_assets(root: str, files: dict[str, bytes]) -> None:
    """Store the output SHA map of a freshly built range_assets so subsequent installs can fast-path it."""
    if range_assets is not _REAL_RANGE_ASSETS:
        return
    import mapcache
    from modfiles import sha256
    info = _range_memo_ctx(root)
    if info is None:
        return
    ctx, _ = info
    memo = mapcache.Memo('streamworld_range')
    memo.store('range_shas', ctx, {}, {rel: sha256(data) for rel, data in files.items()}, trimmed=False)


def install_range(root: str) -> list[str]:
    import ledger
    book = ledger.Ledger(root)
    previous = set(book.owned_by(OWNER))
    kept = range_assets_current(root, book, OWNER)
    if kept is not None:
        book.release(OWNER, sorted(previous - kept), writer=True)
        return []
    files = range_assets(root)
    written = book.put_files(OWNER, files)
    remember_range_assets(root, files)
    book.release(OWNER, sorted(previous - {ledger.key(p) for p in files}), writer=True)
    return written


def range_problem(root: str) -> str | None:
    """Why the installed test range cannot run a streamed-world check (None: it can): its map's files are not this build's."""
    path = os.path.join(root, 'Mods', 'MAP', RANGE_MAP + '.STREAM')
    try:
        with open(path, 'rb') as f:
            count = parse_stream(f.read()).count
    except (OSError, ValueError) as e:
        return f'{path}: {e}; install the test range from this checkout first (testrange/gen.py)'
    return None if count == POOL else f'{path}: {count} blocks, this build has {POOL}; install the test range again (testrange/gen.py)'
