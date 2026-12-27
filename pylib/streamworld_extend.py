"""Append the standard streamed terrain pool to a mission's existing map.

An original record keeps its index, GUID, children, MAPO parts, plants and
transform. The only opt-in exception is a complete replacement of selected
terrain pieces, after their surface has been transferred to the streaming
profile. Parked plains may share byte-identical FMB clones.
The first 100 FMB names and slot order are those of AF_STREAM_RANGE.
The 44 additional independent slots are reserved for AF_STEELTIDE.

All operations are on bytes. The installer owns discovery, resource checks,
the terrain profile, the STREAM descriptor and reversible file placement.
"""
from __future__ import annotations

from dataclasses import dataclass
import math
import struct
from typing import Iterable

import bigmap
import hkfile
import map_clone
import map_resources
import map_underlay
import sgo
import streamworld as sw

_OUTER = 'st36_outer.mdx'   # steel_airfield's optional wide terrain annulus
_PLAIN = frozenset(name for name in sw.TERRAIN_DEFS if name.endswith('.fmep'))


@dataclass(frozen=True)
class Template:
    """A small, picklable template made once from stock IG_HEIGEN601."""
    definition: bytes
    parameters: bytes
    body: bytes


@dataclass(frozen=True)
class Extension:
    mac: bytes
    mad: bytes
    original_records: int
    original_bodies: int
    removed_bodies: int
    replaced_records: tuple[int, ...]
    pool_count: int = sw.POOL

    @property
    def first_slot(self) -> int:
        return self.original_records


def _collision(archive: bigmap.Marc) -> hkfile.Tagfile:
    hkt = archive.get('collision.hkt')
    if hkt[4:8] != b'TAG0' or hkt[12:24] != b'SDKV20200100':
        raise ValueError('stream pool requires an EDF6 Havok 2020 map')
    return hkfile.read(hkt)


def template(mac: bytes, mad: bytes) -> Template:
    """Extract the ground definition and static-body defaults, not any plants."""
    mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
    k = next((j for j in range(mb.def_n) if mb.def_type(j) == 3 and
              mb.def_name(j).lower() == sw.GROUND_MODEL + '.fmep'), None)
    if k is None:
        raise ValueError(f'no {sw.GROUND_MODEL}.fmep terrain definition')
    at = mb.def_off + k * bigmap.DEF
    definition = mb.raw[at:at + bigmap.DEF]
    if any(bigmap._i32(definition, f) for f in map_clone.DEF_STRINGS if f != 0x0C):
        raise ValueError('terrain template has secondary resources')
    param = at + 4 + bigmap._i32(definition, 4)
    parameters = sgo.write(*sgo.read(mb.raw[param:]))
    tf = _collision(bigmap.Marc.parse(mad))
    _, bodies = map_underlay._cinfos(tf)
    index = next((j for j, c in enumerate(bodies)
                  if c['name'].string().lower().startswith(sw.GROUND_MODEL + '.')), None)
    if index is None:
        raise ValueError(f'no {sw.GROUND_MODEL} ground collision template')
    # Store only the cinfo, the destination types and one flat field.
    # Each slot below gets an independent copy of the field and its tree.
    body = tf.new(bodies.type)
    bodies.copy_element(index, body, 0)
    c = body.value
    c['name'].set_target(None)
    c['shape'].set_target(None)
    if c['motionType'].int() or c['materialId'].int() or any(body.refs):
        raise ValueError('terrain template is not an independent static body')
    c['collisionFilterInfo'].set_int(map_underlay.FILTER_INFO)
    c['position'].set_vec((0., 0., 0., 0.))
    c['orientation'].set_vec((0., 0., 0., 1.))
    c['shape'].set_target(sw.field_of_flat(tf))
    tf.root = body
    return Template(definition, parameters, tf.write())


def _replacement(mb: bigmap.MapB, remove_ground: Iterable[int]) -> tuple[set[int], set[str], dict[int, int]]:
    """A collision group belongs to a model, not to an individual placement."""
    selected = set(remove_ground)
    if not selected:
        return set(), set(), {}
    names: set[str] = set()
    plain_def = None
    annulus = []
    for i in selected:
        if not isinstance(i, int) or not 0 <= i < mb.rec_n:
            raise ValueError(f'invalid terrain record {i}')
        k = mb.def_index(i)
        name = mb.def_name(k)
        if mb.def_type(k) != 3 or not (name.lower().endswith('.fmep') or name.lower() == _OUTER):
            raise ValueError(f'{i}: {name} is not terrain')
        names.add(name)
        if name.lower() == _OUTER:
            annulus.append(i)
        if name.lower() == sw.GROUND_MODEL + '.fmep':
            plain_def = k
    if annulus and plain_def is None:
        raise ValueError('the wide outer terrain is only replaced with the full plain')
    # The tiled plains have a second, purely visual copy of the old
    # surface. Retaining it would show old ground over distant new tiles.
    for i in range(mb.rec_n):
        name = mb.def_name(mb.def_index(i))
        if name in names and i not in selected:
            raise ValueError(f'{name}: terrain group still used by record {i}')
        far = name.lower() in ('ig_far_heigen507_2.mdx', 'ig_farmt_heigen507_2_out.mdx')
        if plain_def is not None and far and mb.pos(i)[1] > sw.SINK_FAR:
            selected.add(i)
    # The optional outer annulus is a model with a required MAPO .hkt
    # part. Reuse the deactivated field definition and an empty plant
    # entry in that one record so the loader never asks for a removed
    # collision group. Keep all other model parts and indices intact.
    redirect = {i: plain_def for i in annulus} if plain_def is not None else {}
    return selected, {sw.fmex_key(name) for name in names}, redirect


def _append_mapb(mb: bigmap.MapB, donor: Template, replaced: set[int], redirect: dict[int, int],
                 pool_count: int = sw.POOL) -> bytes:
    """Append the new tables, retaining relative links to all source data."""
    b = bytearray(mb.raw)
    old_strings, length = struct.unpack_from('<ii', b, 8)
    old_end = old_strings + length * 2
    if not 0 <= old_strings <= old_end <= len(b):
        raise ValueError('MAPB string table outside the file')
    if any(sw.is_pool_body(mb.def_name(k)) for k in range(mb.def_n)):
        raise ValueError('map already declares streamed blocks')
    param = bigmap._align(len(b))
    b += bytes(param - len(b)) + donor.parameters
    defs = bigmap._align(len(b))
    ndefs = mb.def_n + pool_count
    records = bigmap._align(defs + ndefs * bigmap.DEF)
    nrecords = mb.rec_n + pool_count
    strings = records + nrecords * bigmap.REC
    b += bytes(strings - len(b))
    b += mb.raw[old_strings:old_end]
    struct.pack_into('<4i', b, 0x18, defs, ndefs, records, nrecords)
    for k in range(mb.def_n):
        src = mb.def_off + k * bigmap.DEF
        pos = defs + k * bigmap.DEF
        d = bigmap._rebase(mb.raw[src:src + bigmap.DEF], (map_clone.DEF_PARAM,), src, pos)
        for field in map_clone.DEF_STRINGS:
            rel = bigmap._i32(d, field)
            if rel:
                target = src + field + rel
                if old_strings <= target < old_end:
                    target += strings - old_strings
                bigmap._put(d, field, target - pos - field)
        b[pos:pos + bigmap.DEF] = d
    taken = set()
    for i in range(mb.rec_n):
        pos = records + i * bigmap.REC
        r = bigmap._rebase_record(mb.record(i), mb.rec_off + i * bigmap.REC, pos)
        bigmap._put(r, 0, defs + redirect.get(i, mb.def_index(i)) * bigmap.DEF - pos)
        if i in replaced:
            # Some existing far-only pieces are already below the far plane.
            struct.pack_into('<f', r, 8, min(sw.SINK_FAR, mb.pos(i)[1] + sw.SINK_FAR))
        b[pos:pos + bigmap.REC] = r
        taken.add(mb.guid(i))
    for k in range(pool_count):
        d = defs + (mb.def_n + k) * bigmap.DEF
        b[d:d + bigmap.DEF] = donor.definition
        bigmap._put(b, d + 4, param - d - 4)
        bigmap._put(b, d + 12, len(b) - d - 12)
        b += (sw.model_name(k) + '.fmep\0').encode('utf-16le')
        slot = mb.rec_n + k
        pos = records + slot * bigmap.REC
        xyz = sw.parking(k, pool_count)
        struct.pack_into('<i3f', b, pos, d - pos, *xyz)
        b[pos + 0x34:pos + 0x44] = bigmap._new_guid(b'streamworld', slot, xyz, taken)
    struct.pack_into('<ii', b, 8, strings, (len(b) - strings) // 2)
    return bytes(b)


def _append_mapo(mo: bigmap.MapO, count: int, redirect: dict[int, int], pool_count: int = sw.POOL) -> bytes:
    if (mo.ent_n, mo.obj_n) != (count, count):
        raise ValueError('MAPO entry count differs from MAPB')
    b = bytearray(mo.raw)
    names = []
    b += bytes(-len(b) % 2)
    for i in range(count, count + pool_count):
        names.append(len(b))
        b += (str(i) + '\0').encode('utf-16le')
    # As in make_tiled, only extend a terminal pool. Non-terminal pools
    # have independent, already relocated arrays and absolute users.
    if mo.pool_off + mo.pool_n * 2 == names[0]:
        bigmap._put(b, 0x4C, (len(b) - mo.pool_off) // 2)
    ent = bigmap._align(len(b))
    obj = bigmap._align(ent + (count + pool_count) * bigmap.ENT)
    pair = obj + (count + pool_count) * bigmap.OBJ
    b += bytes(pair - len(b)) + struct.pack('<ii', 0, 8)
    struct.pack_into('<ii', b, 8, ent, count + pool_count)
    struct.pack_into('<ii', b, 0x50, obj, count + pool_count)
    for i in range(count):
        e = ent + i * bigmap.ENT
        o = obj + i * bigmap.OBJ
        if i in redirect:
            bigmap._put(b, e, pair - e)
        else:
            b[e:e + bigmap.ENT] = bigmap._rebase(mo.ent(i), bigmap.ENT_OFFSET_FIELDS, mo.ent_off + i * bigmap.ENT, e)
        b[o:o + bigmap.OBJ] = bigmap._rebase(mo.obj(i), bigmap.OBJ_OFFSET_FIELDS, mo.obj_off + i * bigmap.OBJ, o)
    for k, name in enumerate(names):
        e = ent + (count + k) * bigmap.ENT
        o = obj + (count + k) * bigmap.OBJ
        # A stock FMEX with no plants. Never copy the donor's thousands
        # of plant heights or a city record's building and motion parts.
        bigmap._put(b, e, pair - e)
        struct.pack_into('<ii', b, o, name - o, name - o)
    return bytes(b)


def plain_copies(archive: bigmap.Marc) -> dict[str, str]:
    """Known plain models with multiple names, mapping each FMB to its family.

    Do not resolve untrusted model paths or guess the contents of embedded
    members. The installer fingerprints only external files with a sibling.
    """
    members = {n.lower() for n, _ in archive.files}
    families: dict[str, set[str]] = {}
    for name in map_resources._externals(archive):
        fmb = name.lower()
        stem, _, ext = fmb.rpartition('.')
        base = map_clone.CLONE_STEM.sub('', stem)
        if ext == 'fmb' and base + '.fmep' in _PLAIN and fmb not in members:
            families.setdefault(base, set()).add(fmb)
    return {n: base for base, names in families.items() if len(names) > 1 for n in sorted(names)}


def share_retired_plain(archive: bigmap.Marc, replaced: set[int], groups: set[str],
                        fingerprints: dict[str, str] | None) -> tuple[str, ...]:
    """Merge byte-identical FMEX clones of a fully transferred plain in place.

    Preload_Fmex still uploads geometry below the far plane. Grass and trees
    are different: 0x140570 consumes the FMB's own trailing plant tables and
    world heights in MAPO even on these records. The airport clears specific
    plants from one clone. Compare whole files, never just their render meshes.
    "groups" are collision keys removed from the MAD, never inferred from Y.
    """
    if not replaced or not fingerprints:
        return ()
    families = plain_copies(archive)
    mb = bigmap.MapB(archive.get('map.mapb'))
    definitions: dict[str, set[int]] = {}
    for i in range(mb.rec_n):
        k = mb.def_index(i)
        name = mb.def_name(k)
        fmb = name[:-5].lower() + '.fmb'
        if not name.lower().endswith('.fmep') or fmb not in families:
            continue
        y = mb.pos(i)[1]
        start = mb.def_off + k * bigmap.DEF
        if (i not in replaced or mb.def_type(k) != 3 or not math.isfinite(y) or y > sw.SINK_FAR or
                sw.fmex_key(name) not in groups or
                any(bigmap._i32(mb.raw, start + f) for f in map_clone.DEF_STRINGS if f != 0x0c)):
            return ()  # A live placement, different collision owner or alternate LOD keeps its own model.
        definitions.setdefault(fmb, set()).add(k)

    # Keep the earliest identical external. Change only the definition's
    # model link (+0x0c), leaving record indices, GUIDs, SGOs and MAPO intact.
    version, ext_sgo = sgo.read(archive.get(map_resources.EXTERNALS))
    resources = ext_sgo['resource']
    raw = bytearray(mb.raw)
    kept: dict[tuple[str, str], int] = {}
    retired = set()
    for name in resources:
        fmb = name.lower()
        digest = fingerprints.get(fmb)
        if fmb not in definitions or not digest or len(digest) != 64:
            continue
        key = (families[fmb], digest)
        at = mb.def_off + min(definitions[fmb]) * bigmap.DEF + 0x0c
        dest = at + bigmap._i32(mb.raw, at)
        if kept.setdefault(key, dest) == dest:
            continue
        for k in definitions[fmb]:
            field = mb.def_off + k * bigmap.DEF + 0x0c
            bigmap._put(raw, field, kept[key] - field)
        retired.add(fmb)
    removed = tuple(r for r in resources if r.lower() in retired)
    if removed:
        ext_sgo['resource'] = [r for r in resources if r.lower() not in retired]
        archive.put(map_resources.EXTERNALS, sgo.write_depth_first(version, ext_sgo))
        archive.put('map.mapb', bytes(raw))
    return removed


def _copy_field(tf: hkfile.Tagfile, source: hkfile.Block) -> hkfile.Block:
    """Copy the mutable height-field graph into this map's type table."""
    made: dict[hkfile.Block, hkfile.Block] = {}

    def clone(b: hkfile.Block) -> hkfile.Block:
        if b not in made:
            dst = made[b] = tf.new(b.type, b.count, b.data)
            if dst.slots != b.slots:
                raise ValueError(f'incompatible field layout {b.type.full_name}')
            dst.refs[:] = [clone(ref) if ref is not None else None for ref in b.refs]
        return made[b]

    return clone(source)


def _append_mad(mad: bytes, donor: Template, groups: set[str], pool_count: int) -> tuple[bytes, int, int]:
    archive = bigmap.Marc.parse(mad)
    tf = _collision(archive)
    system, old = map_underlay._cinfos(tf)
    src = hkfile.read(donor.body)
    if (old.type.full_name, old.size, old.slots) != (src.root.type.full_name, src.root.size, src.root.slots):
        raise ValueError('incompatible map body layout')
    keep = []
    for i, body in enumerate(old):
        name = body['name'].string()
        if sw.is_pool_body(name):
            raise ValueError('collision already declares streamed blocks')
        if map_resources.collision_key(name) not in groups:
            keep.append(i)
    removed = old.count - len(keep)
    if removed and (system.value['constraintCinfos'].count or any(c['attachedBody'].int() >= 0 for c in old)):
        raise ValueError('cannot renumber a constrained physics system')
    # The pool's shape types need not occur in the destination, e.g.
    # a map with nothing but model meshes. Import only the needed types.
    for type_name in ('hkFreeListArrayElement<hknpShapeInstance>', 'hkStringObject',
                      'hknpShapeProperties::Property', 'hknpCompoundShape', 'hkcdSimdTree::Node'):
        if tf.types.find(type_name) is None:
            tf.types.import_type(src.types.get(type_name))
    new = tf.new(old.type, len(keep) + pool_count)
    for i, j in enumerate(keep):
        old.copy_element(j, new, i)
    base = tf.new(old.type, 1, src.root.data)
    flat = src.root.value['shape'].target
    for k in range(pool_count):
        i = len(keep) + k
        name = sw.body_name(k)
        base.copy_element(0, new, i)
        field = _copy_field(tf, flat)
        new[i]['shape'].set_target(map_underlay.wrap(tf, field, 0., 0., name))
        new[i]['name'].set_target(tf.string(name))
    system.value['bodyCinfos'].set_target(new)
    archive.put('collision.hkt', tf.write())
    return archive.build(), old.count, removed


def extend(mac: bytes, mad: bytes, *, donor: Template, remove_ground: Iterable[int] = (),
           pool_count: int = sw.POOL, fingerprints: dict[str, str] | None = None) -> Extension:
    """Append standard pool entries to any compatible loaded map, without I/O.

    remove_ground identifies only complete groups of FMEX records and the
    optional wide steel terrain annulus supplied by a full-core terrain
    profile. Leave it empty for all ordinary maps.
    """
    if pool_count not in (sw.POOL, sw.STEEL_POOL):
        raise ValueError(f'unsupported stream pool size: {pool_count}')
    archive = bigmap.Marc.parse(mac)
    mb = bigmap.MapB(archive.get('map.mapb'))
    mo = bigmap.MapO(archive.get('map.mapo'))
    replaced, groups, redirect = _replacement(mb, remove_ground)
    archive.put('map.mapb', _append_mapb(mb, donor, replaced, redirect, pool_count))
    archive.put('map.mapo', _append_mapo(mo, mb.rec_n, redirect, pool_count))
    after, count, removed = _append_mad(mad, donor, groups, pool_count)
    share_retired_plain(archive, replaced, groups, fingerprints)
    result = archive.build()  # map_resources.completed supplies each FMB external
    return Extension(result, after, mb.rec_n, count, removed, tuple(sorted(replaced)), pool_count)
