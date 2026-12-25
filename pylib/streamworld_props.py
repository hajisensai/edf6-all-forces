"""The streamed world's site props table (docs/notes/streamworld-props.md §1): Mods/MAP/<MAP>.PROPS beside the map's .STREAM,
written at install time, read by the plugin (src/streamworld_props_logic.h ParseTable holds the same rules in C++).

A prop is one stock map record placed in the world. The record's shape -- its def (type, SGO with the destruction
actions, durability), its map.mapo entry (the `_gr` ground model and collision) and every part (models, collision,
LODs, offsets) -- is a *template*, copied out of a stock map once (template_of) and stored in the table itself, so the
plugin builds each prop's map fragment from the table alone; the resources the template names (.mdb / .hkt and the
textures the models bind) come from extra map packs, which their indexes open by name (src/map_packs.h). Props are
bucketed by the 1024 m terrain block they stand in (src/streamworld.cpp's blocks): the plugin brings a bucket in when
its block is published and takes it out when the block goes.

Fixed little-endian; offsets are from the file's start:

  header     32 bytes  magic b'SWPR', u32 version (7), u32 templates, u32 buckets, u32 props, u32 template bytes
                       (the template section's size), u32 far groups, u32 reserved (0)
  templates  back to back from byte 32, each 16-aligned in size:
             u32 size, u32 parts (1..kMostParts), u32 SGO bytes, i32 def type (the stock def +0), f32 durability (def
             +0x18), f32 entry +0xC, u32 hull points (0 or 3..16), u32 structure bytes (0: none); 48 bytes name (the template's key in this table, ASCII
             [A-Za-z0-9_.-] 1..47, NUL-padded, unique); 64 UTF-16 units def name (<stem>.mosb: stock structures
             only, the factory 0x111C50 / Preload_Structure path); 0x48 bytes the stock
             record (def / position / linked list / GUID zero: the plugin writes those); 3 x 64 UTF-16 units the
             map.mapo entry's names (+0x10 the `_gr` model, +0x14 its collision, +0x18; all empty is valid: no ruin
             ground, the prop leaves nothing when destroyed); 16 x f32 x, y, z the hull (the template's own frame:
             before the prop's yaw, from its base; |v| <= 1000; the AI's obstacle, the unused slots 0); u32 trunks (0..16); then each
             part, 836 bytes (the _hk names may be empty: no debris pieces):
             i32 kind, f32 +0x1C, +0x24, +0x2C, u32 vectors (bit 0: +0xC vec3 present, bit 1: +0x10 vec4 present, bit 2:
             +8 rotation present), f32 vec3[3], f32 vec4[4], f32 rotation[4] (a unit quaternion x, y, z, w), i32 +0x38, 6 x 64 UTF-16 units names (+4 collision, +0x14 _hk model, +0x18 _hk collision,
             +0x20 model, +0x28 / +0x30 LODs; empty = none); then the SGO bytes (a whole SGO file); then the structure
             (docs/notes/streamworld-props.md §9: one DSTR model of the parts as storeys, part k carrying k + 1, part 0 alone
             on the ground, each a type-0 shell of its part's kind; none in a far template); then the trunks, 3 x f32 each: x, z, radius in the
             template's own frame (a tree's or a clump's: what of it stands in one's way; none in a far template); zero padding
  buckets    16 bytes each: i32 bx, i32 bz (block = floor(world / 1024)), u32 first prop, u32 count; sorted by (bx, bz),
             no two alike, none empty, their props back to back in bucket order covering the whole prop array
  props      48 bytes each: u64 id (stable, unique, never 0, top bit clear: the destruction state and the room's events
             are keyed by it; the room's building ids are 2^63 | id), f64 x, f64 dy, f64 z (world m; dy over the base ground Ground(x, z) of src/streamworld_logic.h, so the
             table holds when the elevation data changes), f32 yaw (radians in [-pi, pi], about +y), f32 scale (1.0:
             stock sizes only), u16 template, u16 flags (0), u32 far group + 1 (0: none); in a bucket by id
  far groups 40 bytes each (docs/notes/streamworld-props.md §8): f64 x, f64 dy, f64 z (the low model's origin; its block is
             its members' block), f32 yaw, u16 template (a far template: no hull, no entry names, no collision or _hk
             names in any part; never a prop's), u16 flags (0), u32 members (the props naming it, >= 1), u32 reserved
             (0); by block

  template_of(mac, record, name) -> Template      resources(template) -> {'mb': [...], 'hkt': [...]}
  storey_structure(storeys, contacts, kinds) -> bytes     structure_problems(blob, parts) -> [str]
  write(templates, props, fars=()) -> bytes      read(data) -> Table      problems(data) -> [str] (empty: valid)
  (Prop.far and Table's props' far: an index into the fars given / Table.fars, -1 none; write orders the groups by
  block and renumbers)
"""
from __future__ import annotations

import collections
import math
import struct
from dataclasses import dataclass, field

MAGIC = b'SWPR'
VERSION = 7                     # 7: the trunks; 6: the parts' rotation and +0x38 (5 stood a stock building's turned parts unturned); 5: the parts' v3 / v4 are the stock's (4's were read 12 / 16 bytes on: every object 16 m off its place)
BLOCK = 1024.0
NAME_BYTES = 48
WIDE = 64                       # UTF-16 units a name field, the terminator included
MOST_TEMPLATES = 65535             # a prop's template is a u16
MOST_HULL = 16
MOST_HULL_COORD = 1000.0
MOST_PARTS = 64
MOST_STEMS = 16
MOST_STEM_RADIUS = 10.0
MOST_SGO = 1 << 20
MOST_STRUCTURE = 1 << 16
ID_TOP = 1 << 63                 # never in a prop's id (building_structure_runtime.h BuildingId)
MOST_BUCKETS = 1 << 16
MOST_PROPS = 1 << 20
MOST_FARS = 1 << 20
MOST_DY = 1000.0
MOST_COORD = 1.0e8
RECORD = 0x48
REC_ZERO = ((0x00, 4), (0x04, 12), (0x2C, 4), (0x34, 16))   # def, position, linked list, GUID: the plugin's to write

HEAD = struct.Struct('<4sIIIIIII')
THEAD = struct.Struct(f'<IIIiffII{NAME_BYTES}s{2 * WIDE}s{RECORD}s{2 * WIDE}s{2 * WIDE}s{2 * WIDE}s{3 * MOST_HULL}fI')
PART = struct.Struct(f'<ifffI3f4f4fi{2 * WIDE}s{2 * WIDE}s{2 * WIDE}s{2 * WIDE}s{2 * WIDE}s{2 * WIDE}s')
STEM = struct.Struct('<fff')
BUCKET = struct.Struct('<iiII')
PROP = struct.Struct('<QdddffHHI')
FAR = struct.Struct('<dddfHHII')
assert (HEAD.size, THEAD.size, PART.size, BUCKET.size, PROP.size, FAR.size) == (32, 860, 836, 16, 48, 40)

# the part's name fields (index into Part.names), as map.mapo has them
P_HKT, P_HK_MDB, P_HK_HKT, P_MDB, P_LOD1, P_LOD2 = range(6)
MOST_ROT_OFF = 1e-3                      # |q|^2 from 1
PART_FIELDS = (0x04, 0x14, 0x18, 0x20, 0x28, 0x30)


@dataclass(frozen=True)
class Part:
    kind: int
    names: tuple[str, ...]                   # 6, see PART_FIELDS ('' = none)
    f1c: float = 0.0
    f24: float = -1.0
    f2c: float = 0.0
    v3: tuple[float, float, float] | None = None
    v4: tuple[float, float, float, float] | None = None
    rot: tuple[float, float, float, float] | None = None    # x, y, z, w about the part's own place, before v3 (None: none)
    mode: int = 0                                           # +0x38: 2 or 4..9 a small object's collision layer (20)


@dataclass(frozen=True)
class Template:
    name: str
    def_name: str
    def_type: int
    durability: float
    record: bytes                            # 0x48, REC_ZERO fields zero
    entry_names: tuple[str, str, str]        # map.mapo entry +0x10, +0x14, +0x18 ('' = none)
    entry_c: float
    parts: tuple[Part, ...]
    sgo: bytes
    hull: tuple[tuple[float, float, float], ...] = ()   # the AI's obstacle: 0 or 3..16 points, own frame, from the base
    structure: bytes = b''                   # the storeys' DSTR model (storey_structure; b'': none)
    stems: tuple[tuple[float, float, float], ...] = ()  # the trunks: x, z, radius, own frame


@dataclass(frozen=True)
class Prop:
    id: int
    x: float
    dy: float
    z: float
    yaw: float
    template: int
    scale: float = 1.0
    far: int = -1                            # its far group (an index), -1 none


@dataclass(frozen=True)
class Far:
    x: float
    dy: float
    z: float
    yaw: float
    template: int


@dataclass(frozen=True)
class Table:
    templates: tuple[Template, ...]
    buckets: dict = field(default_factory=dict)      # (bx, bz) -> tuple[Prop, ...] (by id)
    fars: tuple[Far, ...] = ()

    def props(self):
        for key in sorted(self.buckets):
            yield from self.buckets[key]


def block_of(x: float, z: float) -> tuple[int, int]:
    return math.floor(x / BLOCK), math.floor(z / BLOCK)


def _align(n: int, a: int = 16) -> int:
    return (n + a - 1) & ~(a - 1)


def _wide(s: str) -> bytes:
    raw = s.encode('utf-16le')
    if len(raw) >= 2 * WIDE:
        raise ValueError(f'name {s!r} over {WIDE - 1} UTF-16 units')
    return raw + bytes(2 * WIDE - len(raw))


def _unwide(b: bytes) -> tuple[str, bool]:
    """The name and whether the field is well formed (a terminator, nothing after it)."""
    for i in range(0, len(b), 2):
        if b[i] == 0 and b[i + 1] == 0:
            return b[:i].decode('utf-16le', 'replace'), not any(b[i:])
    return b.decode('utf-16le', 'replace'), False


def _name_ok(s: str) -> bool:
    return 0 < len(s) < NAME_BYTES and all(c.isascii() and (c.isalnum() or c in '_.-') for c in s)


def resources(t: Template) -> dict[str, list[str]]:
    """The names the template's Preload asks the resource cache for (src/streamworld_props_logic.h TemplateNeeds):
    'mb' the models (each part's model, LODs and _hk model, the entry's +0x10), 'hkt' the collision keys."""
    mb, hkt = [], []
    for p in t.parts:
        for i in (P_MDB, P_LOD1, P_LOD2, P_HK_MDB):
            if p.names[i]:
                mb.append(p.names[i])
        for i in (P_HKT, P_HK_HKT):
            if p.names[i]:
                hkt.append(p.names[i])
    if t.entry_names[0]:
        mb.append(t.entry_names[0])
    if t.entry_names[1]:
        hkt.append(t.entry_names[1])
    return {'mb': list(dict.fromkeys(mb)), 'hkt': list(dict.fromkeys(hkt))}


# ------------------------------------------------------------------------------------------------ from a stock map
def template_of(mac, record: int, name: str) -> Template:
    """The template of stock map record `record` (a bigmap.Marc or MAC bytes): its def, SGO, entry and parts. A record
    with linked records (+0x2C) is refused: its links are other records."""
    import bigmap
    import sgo
    marc = mac if isinstance(mac, bigmap.Marc) else bigmap.Marc.parse(mac)
    mb = bigmap.MapB(marc.get('map.mapb'))
    mo = bigmap.MapO(marc.get('map.mapo'))
    if not 0 <= record < mb.rec_n or record >= mo.ent_n:
        raise ValueError(f'record {record} of {mb.rec_n}')
    if bigmap.children(mb, record):
        raise ValueError(f'record {record} links other records')
    k = mb.def_index(record)
    d = mb.def_off + k * bigmap.DEF
    raw = mb.raw
    rel = struct.unpack_from('<i', raw, d + 4)[0]
    blob = b''
    if rel:
        version, members = sgo.read(raw[d + 4 + rel:])
        blob = sgo.write(version, members)
    rec = bytearray(mb.record(record))
    for at, n in REC_ZERO:
        rec[at:at + n] = bytes(n)
    o = mo.ent_off + record * bigmap.ENT
    ent = mo.raw

    def wstr_at(base: int, fld: int) -> str:
        v = struct.unpack_from('<i', ent, base + fld)[0]
        return bigmap._wstr(ent, base + v) if v else ''

    rel_parts, count = struct.unpack_from('<ii', ent, o + 4)
    parts = []
    for i in range(count if rel_parts else 0):
        ref = o + rel_parts + 4 * i
        p = ref + struct.unpack_from('<i', ent, ref)[0]
        rotr, v3r, v4r = struct.unpack_from('<iii', ent, p + 8)
        parts.append(Part(
            kind=struct.unpack_from('<i', ent, p)[0],
            names=tuple(wstr_at(p, f) for f in PART_FIELDS),
            f1c=struct.unpack_from('<f', ent, p + 0x1C)[0],
            f24=struct.unpack_from('<f', ent, p + 0x24)[0],
            f2c=struct.unpack_from('<f', ent, p + 0x2C)[0],
            v3=struct.unpack_from('<3f', ent, p + v3r) if v3r else None,       # from the part's start, as its names
            v4=struct.unpack_from('<4f', ent, p + v4r) if v4r else None,       # (0x157E19), not from the field
            rot=struct.unpack_from('<4f', ent, p + rotr) if rotr else None,    # 0x157DB8
            mode=struct.unpack_from('<i', ent, p + 0x38)[0]))                  # 0x157ED5
    return Template(name=name, def_name=mb.def_name(k), def_type=mb.def_type(k),
                    durability=struct.unpack_from('<f', raw, d + 0x18)[0], record=bytes(rec),
                    entry_names=(wstr_at(o, 0x10), wstr_at(o, 0x14), wstr_at(o, 0x18)),
                    entry_c=struct.unpack_from('<f', ent, o + 0xC)[0], parts=tuple(parts), sgo=blob)


# ------------------------------------------------------------------------------------------------ checks
# ------------------------------------------------------------------------------------------------ structure
# DSTR v10 model arrays (docs/notes/destruct-format.md; src/building_structure_data.h ParseModel)
S_PART = struct.Struct('<10fI')        # lo[3] hi[3] centre[3] mass, anchored (bit 0 ground, bits 8..23 the MAPO mode)
S_LINK = struct.Struct('<II3fIIIf')    # a b spot[3] first count kind area
S_POINT = struct.Struct('<ff')
A_CARRIES_B = 1


def storey_structure(storeys, contacts, kinds) -> bytes:  # noqa: ANN001
    """The structure of a stack of storeys: storeys[k] = (lo xyz, hi xyz, centre xyz, mass > 0) in the template's frame,
    contacts[k] = (spot xyz, [(x, z), ...] >= 3 points, area >= 0) where storey k carries k + 1, kinds[k] the template
    part k's kind (its MAPO mode, a type-0 shell)."""
    n = len(storeys)
    assert n >= 2 and len(contacts) == n - 1 and len(kinds) == n
    parts = b''.join(S_PART.pack(*lo, *hi, *c, m, (1 if k == 0 else 0) | ((kinds[k] & 0xFFFF) << 8))
                     for k, (lo, hi, c, m) in enumerate(storeys))
    links, points = b'', []
    for k, (spot, poly, area) in enumerate(contacts):
        links += S_LINK.pack(k, k + 1, *spot, len(points), len(poly), A_CARRIES_B, area)
        points += poly
    return struct.pack('<4I', n, n - 1, len(points), 0) + parts + links + b''.join(S_POINT.pack(*q) for q in points)


def structure_problems(blob: bytes, parts) -> list[str]:  # noqa: ANN001
    """The rules src/streamworld_props_logic.h StoreyStructure holds (empty: valid)."""
    if len(blob) > MOST_STRUCTURE:
        return [f'structure {len(blob)} bytes (at most {MOST_STRUCTURE})']
    if len(blob) < 16:
        return ['structure shorter than its counts']
    n, nc, ns, na = struct.unpack_from('<4I', blob)
    if n != len(parts) or n < 2 or nc != n - 1:
        return [f'structure: {n} parts / {nc} contacts for {len(parts)} parts (a contact each storey)']
    if len(blob) != 16 + n * S_PART.size + nc * S_LINK.size + ns * S_POINT.size + na * 16:
        return ['structure: its size does not match its counts']
    out = []
    for k in range(n):
        *v, mass, anchored = S_PART.unpack_from(blob, 16 + k * S_PART.size)
        lo, hi, c = v[0:3], v[3:6], v[6:9]
        if not all(math.isfinite(x) for x in (*v, mass)) or mass <= 0 or any(not lo[d] <= c[d] <= hi[d] for d in range(3)):
            out.append(f'structure: part {k}: not finite, no mass, or its centre outside its box')
        if anchored & 0xFF0000FE or (anchored & 1) != (k == 0):
            out.append(f'structure: part {k}: not part 0 alone on the ground')
        mode = (anchored >> 8) & 0xFFFF
        if mode != parts[k].kind & 0xFFFF or mode & 0xFF:
            out.append(f'structure: part {k}: mode {mode:#x} is not a type-0 shell of the part kind {parts[k].kind:#x}')
    at = 16 + n * S_PART.size
    for k in range(nc):
        a, b, *spot, first, count, kind, area = S_LINK.unpack_from(blob, at + k * S_LINK.size)
        if (a, b, kind) != (k, k + 1, A_CARRIES_B):
            out.append(f'structure: contact {k} is not part {k} carrying {k + 1}')
        if count < 3 or first + count > ns or not all(math.isfinite(x) for x in (*spot, area)) or not area >= 0:
            out.append(f'structure: contact {k}: its points / spot / area')
    pts = struct.unpack_from(f'<{2 * ns}f', blob, at + nc * S_LINK.size)
    if not all(math.isfinite(x) for x in pts):
        out.append('structure: a support point is not finite')
    if na:
        out.append('structure: anchors (the ground part rests on its whole footprint)')
    return out


def _template_problems(i: int, t: Template) -> list[str]:
    out = []
    where = f'template {i} ({t.name!r})'
    if not _name_ok(t.name):
        out.append(f'{where}: name not [A-Za-z0-9_.-], 1..{NAME_BYTES - 1}')
    if not t.def_name.lower().endswith('.mosb'):
        out.append(f'{where}: def {t.def_name!r} is not a .mosb (stock structures only: Preload_Structure)')
    if len(t.hull) > MOST_HULL or len(t.hull) in (1, 2):
        out.append(f'{where}: {len(t.hull)} hull points (0 or 3..{MOST_HULL})')
    elif not all(len(v) == 3 and all(math.isfinite(c) and abs(c) <= MOST_HULL_COORD for c in v) for v in t.hull):
        out.append(f'{where}: a hull point is not finite or past {MOST_HULL_COORD} m')
    if not 0 < len(t.def_name) < WIDE:
        out.append(f'{where}: def name {t.def_name!r}')
    if not 1 <= len(t.parts) <= MOST_PARTS:
        out.append(f'{where}: {len(t.parts)} parts (1..{MOST_PARTS})')
    if len(t.sgo) > MOST_SGO or (t.sgo and t.sgo[:4] != b'SGO\0'):
        out.append(f'{where}: SGO {len(t.sgo)} bytes, magic {t.sgo[:4]!r}')
    if len(t.stems) > MOST_STEMS or not all(len(s) == 3 and all(math.isfinite(c) and abs(c) <= MOST_HULL_COORD for c in s)
                                            and 0 < s[2] <= MOST_STEM_RADIUS for s in t.stems):
        out.append(f'{where}: trunks {t.stems}')
    if t.structure:
        out += [f'{where}: {w}' for w in structure_problems(t.structure, t.parts)]
    if not (math.isfinite(t.durability) and t.durability > 0.0) or not math.isfinite(t.entry_c):
        out.append(f'{where}: durability {t.durability} / entry +0xC {t.entry_c}')
    if len(t.record) != RECORD or any(any(t.record[a:a + n]) for a, n in REC_ZERO):
        out.append(f'{where}: the record is not 0x48 bytes with def / position / links / GUID zero')
    for s in (*t.entry_names, *(n for p in t.parts for n in p.names)):
        if len(s) >= WIDE:
            out.append(f'{where}: name {s!r} over {WIDE - 1} units')
    for k, p in enumerate(t.parts):
        if len(p.names) != 6:
            out.append(f'{where}: part {k} has {len(p.names)} names')
        elif not p.names[P_MDB]:
            out.append(f'{where}: part {k} has no model (+0x20)')
        nums = [p.f1c, p.f24, p.f2c, *(p.v3 or ()), *(p.v4 or ()), *(p.rot or ())]
        if not all(math.isfinite(v) for v in nums):
            out.append(f'{where}: part {k}: a value is not finite')
        elif p.rot is not None and abs(sum(v * v for v in p.rot) - 1.0) > MOST_ROT_OFF:
            out.append(f'{where}: part {k}: the rotation {p.rot} is not a unit quaternion')
    return out


def _far_template_problems(i: int, t: Template) -> list[str]:
    where = f'far template {i} ({t.name!r})'
    out = []
    if t.hull or t.stems:
        out.append(f'{where}: a hull or trunks (a far model is no obstacle)')
    if t.structure:
        out.append(f'{where}: a structure (a far model does not collapse)')
    if any(t.entry_names):
        out.append(f'{where}: map.mapo entry names (a far model has no _gr ground)')
    if any(p.names[k] for p in t.parts for k in (P_HKT, P_HK_MDB, P_HK_HKT)):
        out.append(f'{where}: a part with collision or _hk pieces (a far model has none)')
    return out


def _far_problems(fars, props, templates) -> list[str]:  # noqa: ANN001
    """The far groups' own rules and their members' (props by far index)."""
    out = []
    members: dict[int, list] = {}
    for p in props:
        if p.far != -1:
            if not 0 <= p.far < len(fars):
                out.append(f'prop {p.id}: far group {p.far} of {len(fars)}')
                continue
            members.setdefault(p.far, []).append(p)
    used = {p.template for p in props}
    for i, f in enumerate(fars):
        where = f'far group {i}'
        if not all(math.isfinite(v) for v in (f.x, f.dy, f.z, f.yaw)):
            out.append(f'{where}: a value is not finite')
            continue
        if abs(f.x) >= MOST_COORD or abs(f.z) >= MOST_COORD or abs(f.dy) > MOST_DY:
            out.append(f'{where}: ({f.x}, {f.dy}, {f.z}) out of range')
        if abs(f.yaw) > math.pi + 1e-6:
            out.append(f'{where}: yaw {f.yaw} outside [-pi, pi]')
        if not 0 <= f.template < len(templates):
            out.append(f'{where}: template {f.template} of {len(templates)}')
        else:
            out += _far_template_problems(f.template, templates[f.template])
            if f.template in used:
                out.append(f'{where}: template {f.template} is also a prop\'s')
        ms = members.get(i, [])
        if not ms:
            out.append(f'{where}: no members')
        elif any(block_of(p.x, p.z) != block_of(f.x, f.z) for p in ms if math.isfinite(p.x) and math.isfinite(p.z)):
            out.append(f'{where}: a member not in its block {block_of(f.x, f.z)}')
    return out


def _prop_problems(p: Prop, templates: int) -> list[str]:
    out = []
    if not 0 < p.id < ID_TOP:
        out.append(f'prop {p.id}: id not in 1..2^63-1 (the top bit marks a prop among the room\'s building ids)')
    if not all(math.isfinite(v) for v in (p.x, p.dy, p.z, p.yaw, p.scale)):
        out.append(f'prop {p.id}: a value is not finite')
        return out
    if abs(p.x) >= MOST_COORD or abs(p.z) >= MOST_COORD or abs(p.dy) > MOST_DY:
        out.append(f'prop {p.id}: ({p.x}, {p.dy}, {p.z}) out of range')
    if abs(p.yaw) > math.pi + 1e-6:
        out.append(f'prop {p.id}: yaw {p.yaw} outside [-pi, pi]')
    if p.scale != 1.0:
        out.append(f'prop {p.id}: scale {p.scale} (stock sizes only: 1.0)')
    if not 0 <= p.template < templates:
        out.append(f'prop {p.id}: template {p.template} of {templates}')
    return out


# ------------------------------------------------------------------------------------------------ write / read
def _template_bytes(t: Template) -> bytes:
    body = bytearray()
    for p in t.parts:
        flags = (1 if p.v3 is not None else 0) | (2 if p.v4 is not None else 0) | (4 if p.rot is not None else 0)
        body += PART.pack(p.kind, p.f1c, p.f24, p.f2c, flags, *(p.v3 or (0.0, 0.0, 0.0)), *(p.v4 or (0.0, 0.0, 0.0, 0.0)),
                          *(p.rot or (0.0, 0.0, 0.0, 0.0)), p.mode,
                          *(_wide(n) for n in p.names))
    body += t.sgo
    body += t.structure
    body += b''.join(STEM.pack(*s) for s in t.stems)
    size = _align(THEAD.size + len(body))
    hull = [c for v in t.hull for c in v] + [0.0] * (3 * (MOST_HULL - len(t.hull)))
    head = THEAD.pack(size, len(t.parts), len(t.sgo), t.def_type, t.durability, t.entry_c, len(t.hull), len(t.structure),
                      t.name.encode('ascii'), _wide(t.def_name), t.record, *(_wide(n) for n in t.entry_names), *hull, len(t.stems))
    return head + bytes(body) + bytes(size - THEAD.size - len(body))


def write(templates: list[Template], props: list[Prop], fars: list[Far] | tuple = ()) -> bytes:
    """The table's bytes; ValueError naming every problem when the input breaks a rule."""
    bad = [s for i, t in enumerate(templates) for s in _template_problems(i, t)]
    names = [t.name for t in templates]
    if len(set(names)) != len(names):
        bad.append('two templates share a name')
    bad += [s for p in props for s in _prop_problems(p, len(templates))]
    seen = set()
    for p in props:
        if p.id in seen:
            bad.append(f'prop {p.id}: id twice')
        seen.add(p.id)
    if len(templates) > MOST_TEMPLATES or len(props) > MOST_PROPS or len(fars) > MOST_FARS:
        bad.append(f'{len(templates)} templates / {len(props)} props / {len(fars)} far groups: over the limits')
    bad += _far_problems(fars, props, templates)
    buckets: dict = {}
    for p in props:
        buckets.setdefault(block_of(p.x, p.z), []).append(p)
    if len(buckets) > MOST_BUCKETS:
        bad.append(f'{len(buckets)} buckets: over {MOST_BUCKETS}')
    if bad:
        raise ValueError('PROPS: ' + '; '.join(bad))
    section = b''.join(_template_bytes(t) for t in templates)
    keys = sorted(buckets)
    order = sorted(range(len(fars)), key=lambda i: (block_of(fars[i].x, fars[i].z), i))
    renum = {old: new for new, old in enumerate(order)}
    out = bytearray(HEAD.pack(MAGIC, VERSION, len(templates), len(keys), len(props), len(section), len(fars), 0))
    out += section
    first = 0
    ordered = []
    for k in keys:
        group = sorted(buckets[k], key=lambda p: p.id)
        out += BUCKET.pack(k[0], k[1], first, len(group))
        first += len(group)
        ordered += group
    for p in ordered:
        out += PROP.pack(p.id, p.x, p.dy, p.z, p.yaw, p.scale, p.template, 0, 0 if p.far == -1 else renum[p.far] + 1)
    count = collections.Counter(p.far for p in props)
    for i in order:
        f = fars[i]
        out += FAR.pack(f.x, f.dy, f.z, f.yaw, f.template, 0, count[i], 0)
    return bytes(out)


def _read_template(data: bytes, at: int, end: int, i: int) -> tuple[Template | None, int, list[str]]:
    if at + THEAD.size > end:
        return None, end, [f'template {i}: past the section']
    (size, nparts, nsgo, dtype, dur, entc, nhull, nst, raw_name, dname, rec, e0, e1, e2, *hull, nstem) = THEAD.unpack_from(data, at)
    need = THEAD.size + nparts * PART.size + nsgo + nst + nstem * STEM.size
    if size % 16 or size < need or at + size > end or nparts > MOST_PARTS or nsgo > MOST_SGO or nst > MOST_STRUCTURE or nstem > MOST_STEMS:
        return None, end, [f'template {i}: size {size} for {nparts} parts, {nsgo} SGO and {nst} structure bytes']
    bad = []
    if nhull > MOST_HULL:
        return None, end, [f'template {i}: {nhull} hull points']
    if any(v != 0.0 or math.copysign(1.0, v) < 0 for v in hull[3 * nhull:]):
        bad.append(f'template {i}: an unused hull slot is not 0')
    nm = raw_name.split(b'\0', 1)[0]
    if raw_name[len(nm):].strip(b'\0'):
        bad.append(f'template {i}: bytes after the name')
    wides = []
    for w in (dname, e0, e1, e2):
        s, ok = _unwide(w)
        if not ok:
            bad.append(f'template {i}: a name field is not terminated cleanly')
        wides.append(s)
    parts = []
    p = at + THEAD.size
    for k in range(nparts):
        v = PART.unpack_from(data, p)
        p += PART.size
        kind, f1c, f24, f2c, flags = v[:5]
        if flags & ~7:
            bad.append(f'template {i}: part {k} vector flags {flags}')
        pn = []
        for w in v[17:23]:
            s, ok = _unwide(w)
            if not ok:
                bad.append(f'template {i}: part {k}: a name field is not terminated cleanly')
            pn.append(s)
        parts.append(Part(kind, tuple(pn), f1c, f24, f2c, tuple(v[5:8]) if flags & 1 else None,
                          tuple(v[8:12]) if flags & 2 else None, tuple(v[12:16]) if flags & 4 else None, v[16]))
    blob = data[p:p + nsgo]
    structure = data[p + nsgo:p + nsgo + nst]
    if any(data[at + need:at + size]):
        bad.append(f'template {i}: padding not 0')
    try:
        name = nm.decode('ascii')
    except UnicodeDecodeError:
        name = repr(nm)
    t = Template(name, wides[0], dtype, dur, rec, (wides[1], wides[2], wides[3]), entc, tuple(parts), blob,
                 tuple(tuple(hull[3 * k:3 * k + 3]) for k in range(nhull)), structure,
                 tuple(STEM.unpack_from(data, p + nsgo + nst + k * STEM.size) for k in range(nstem)))
    return t, at + size, bad + _template_problems(i, t)


def _parse(data: bytes) -> tuple[Table | None, list[str]]:
    if len(data) < HEAD.size:
        return None, ['shorter than its header']
    magic, version, nt, nb, np_, tbytes, nf, reserved = HEAD.unpack_from(data, 0)
    if magic != MAGIC or version != VERSION:
        return None, [f'magic {magic!r} version {version}']
    if reserved:
        return None, [f'header reserved {reserved}']
    if nt > MOST_TEMPLATES or nb > MOST_BUCKETS or np_ > MOST_PROPS or nf > MOST_FARS or tbytes % 16:
        return None, [f'{nt} templates / {nb} buckets / {np_} props / {nf} far groups / {tbytes} template bytes over the limits']
    want = HEAD.size + tbytes + nb * BUCKET.size + np_ * PROP.size + nf * FAR.size
    if len(data) != want:
        return None, [f'{len(data)} bytes, the counts make {want}']
    bad = []
    templates = []
    at, end = HEAD.size, HEAD.size + tbytes
    for i in range(nt):
        t, at, why = _read_template(data, at, end, i)
        bad += why
        if t is None:
            return None, bad
        templates.append(t)
    if at != end:
        bad.append(f'the templates end at {at}, the section at {end}')
    names = [t.name for t in templates]
    if len(set(names)) != len(names):
        bad.append('two templates share a name')
    spans = [BUCKET.unpack_from(data, end + i * BUCKET.size) for i in range(nb)]
    at = end + nb * BUCKET.size
    props = []
    for i in range(np_):
        pid, x, dy, z, yaw, scale, tpl, flags, far = PROP.unpack_from(data, at + i * PROP.size)
        p = Prop(pid, x, dy, z, yaw, tpl, scale, far - 1)
        bad += _prop_problems(p, nt)
        if flags:
            bad.append(f'prop {pid}: flags {flags}')
        props.append(p)
    at += np_ * PROP.size
    fars = []
    last = None
    count = collections.Counter(p.far for p in props)
    for i in range(nf):
        x, dy, z, yaw, tpl, flags, members, res = FAR.unpack_from(data, at + i * FAR.size)
        if flags or res:
            bad.append(f'far group {i}: flags {flags} / reserved {res}')
        if all(math.isfinite(v) for v in (x, z)):
            k = block_of(x, z)
            if last is not None and k < last:
                bad.append(f'far group {i}: not by block')
            last = k
        if members != count[i]:
            bad.append(f'far group {i}: {members} members, {count[i]} props name it')
        fars.append(Far(x, dy, z, yaw, tpl))
    bad += _far_problems(fars, props, templates)
    buckets = {}
    expect = 0
    last = None
    ids = set()
    for bx, bz, first, count in spans:
        if last is not None and (bx, bz) <= last:
            bad.append(f'bucket ({bx}, {bz}) out of order or twice')
        last = (bx, bz)
        if count == 0 or first != expect:
            bad.append(f'bucket ({bx}, {bz}): first {first} count {count}, expected first {expect} and some props')
        group = props[first:first + count]
        expect = first + count
        prev = 0
        for p in group:
            if all(math.isfinite(v) for v in (p.x, p.z)) and block_of(p.x, p.z) != (bx, bz):
                bad.append(f'prop {p.id}: at ({p.x}, {p.z}) is not in bucket ({bx}, {bz})')
            if p.id <= prev:
                bad.append(f'bucket ({bx}, {bz}): ids not ascending at {p.id}')
            prev = p.id
            if p.id in ids:
                bad.append(f'prop {p.id}: id twice')
            ids.add(p.id)
        buckets[(bx, bz)] = tuple(group)
    if expect != np_:
        bad.append(f'the buckets cover {expect} of {np_} props')
    return Table(tuple(templates), buckets, tuple(fars)), bad


def problems(data: bytes) -> list[str]:
    return _parse(data)[1]


def read(data: bytes) -> Table:
    table, bad = _parse(data)
    if bad:
        raise ValueError('PROPS: ' + '; '.join(bad[:8]))
    return table
