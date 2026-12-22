"""Append glTF scenery to a stock EDF6 city. Stock placement indices are also child and wire IDs."""
from __future__ import annotations

import hashlib
import struct
import uuid

import bigmap
import hkcms_build
import map_build
import map_clone
import map_legacy
import mdb


def _table(raw, field):
    return struct.unpack_from('<ii', raw, field)


def _align(out):
    out.extend(bytes(-len(out) % 16))
    return len(out)


def _strings(out, table, names):
    """Extend the donor's final UTF-16 pool in place so even opaque wire/prop references remain valid."""
    offset, count = _table(out, table)
    if offset + 2 * count != len(out):
        raise ValueError('expected a stock map with a terminal string pool')
    added = {}
    for name in dict.fromkeys(names):
        added[name] = len(out)
        out.extend(name.encode('utf-16le') + b'\0\0')
    struct.pack_into('<i', out, table + 4, (len(out) - offset) // 2)
    return added


def mapb(raw, scene, template):
    mb = bigmap.MapB(raw)
    out = bytearray(raw)
    models = list(scene.models)
    filenames = [name + '.mdx' for name in models]
    names = _strings(out, 0x08, filenames)
    params = {}
    for model, fn in zip(models, filenames):
        map_build._align4(out)
        params[fn] = len(out)
        out.extend(map_build.def_sgo(template, fn, getattr(scene.models[model], 'ground', False),
                                     draw_distance=getattr(scene, 'draw_distance', None)))

    defs = _align(out)
    for k in range(mb.def_n):
        old = mb.def_off + k * bigmap.DEF
        d = bytearray(raw[old:old + bigmap.DEF])
        for f in (map_clone.DEF_PARAM, *map_clone.DEF_STRINGS):
            value = bigmap._i32(d, f)
            if value:
                bigmap._put(d, f, old + value - len(out))
        out.extend(d)
    indices = {name: mb.def_n + k for k, name in enumerate(models)}
    for model, fn in zip(models, filenames):
        at = len(out)
        ground = getattr(scene.models[model], 'ground', False)
        kind = map_build.GROUND_TYPE if ground else map_build.OBJECT_TYPE
        far = getattr(scene, 'draw_distance', map_build.GROUND_FAR if ground else map_build.OBJECT_FAR)
        out.extend(struct.pack('<6i7f2i', kind, params[fn] - (at + 4), 0,
                               names[fn] - (at + 12), -1, 0, 100., far, 0., 0., -1., 0., -1., 0, 0))

    records = _align(out)
    for i in range(mb.rec_n):
        old = mb.rec_off + i * bigmap.REC
        rec = bigmap._rebase_record(mb.record(i), old, len(out))
        bigmap._put(rec, 0, defs + mb.def_index(i) * bigmap.DEF - len(out))
        out.extend(rec)
    for i, pl in enumerate(scene.placements):
        at = len(out)
        out.extend(bytes(bigmap.REC))
        struct.pack_into('<i3f3f', out, at, defs + indices[pl.model] * bigmap.DEF - at, *pl.pos, 0., pl.yaw, 0.)
        out[at + 0x34:at + 0x44] = uuid.uuid5(uuid.NAMESPACE_OID, f'{scene.edf_name}:{i}:{pl.node}').bytes
    struct.pack_into('<4i', out, 0x18, defs, mb.def_n + len(models), records, mb.rec_n + len(scene.placements))
    return bytes(out)


def mapo(raw, scene):
    """Extend object structs, their pointer array and the two per-placement tables in lockstep.

    All stock vec3/vec4, object names, material/prop lists, grass tables and nested tables stay at
    their original offsets. Each new model uses the same mdx object layout as map_build.mapo().
    """
    mo = bigmap.MapO(raw)
    out = bytearray(raw)
    if mo.ent_n != mo.obj_n:
        raise ValueError('stock map has inconsistent named and placement tables')
    count = mo.ent_n
    extra = scene.placements
    model_names = [name + suffix for name in scene.models for suffix in ('.hkt', '_hk.mdb', '.mdb')]
    names = _strings(out, 0x48, model_names + [str(count + i) for i in range(len(extra))])

    vec, nvec = _table(raw, 0x30)
    zero = next(vec + 12 * i for i in range(nvec) if raw[vec + 12 * i:vec + 12 * (i + 1)] == bytes(12))
    old_st, nst = _table(raw, 0x20)
    old_ptr, nptr = _table(raw, 0x28)
    st = _align(out)
    size = map_build.OBJ_STRUCT
    for i in range(nst):
        at = old_st + i * size
        out.extend(bigmap._rebase(raw[at:at + size], map_legacy.OBJ_STR_FIELDS + map_legacy.OBJ_VEC_FIELDS, at, len(out)))
    for pl in extra:
        at = len(out)
        out.extend(bytes(size))
        struct.pack_into('<9i', out, at, 4, names[pl.model + '.hkt'] - at, 0, zero - at, 0,
                         names[pl.model + '_hk.mdb'] - at, 0, 0, names[pl.model + '.mdb'] - at)
    ptr = len(out)
    for i in range(nptr):
        at = old_ptr + 4 * i
        rel = bigmap._i32(raw, at)
        out.extend(struct.pack('<i', st + at + rel - old_st - len(out) if rel else 0))
    for i in range(len(extra)):
        out.extend(struct.pack('<i', st + size * (nst + i) - len(out)))

    ents = _align(out)
    for i in range(count):
        old = mo.ent_off + i * bigmap.ENT
        e = bigmap._rebase(mo.ent(i), bigmap.ENT_OFFSET_FIELDS, old, len(out))
        if bigmap._i32(e, 4):
            bigmap._put(e, 4, bigmap._i32(e, 4) + ptr - old_ptr)
        out.extend(e)
    for i in range(len(extra)):
        out.extend(struct.pack('<3if3i', 0, ptr + (nptr + i) * 4 - len(out), 1, 0., 0, 0, 0))
    objs = _align(out)
    for i in range(count):
        out.extend(bigmap._rebase(mo.obj(i), bigmap.OBJ_OFFSET_FIELDS, mo.obj_off + i * bigmap.OBJ, len(out)))
    for i in range(len(extra)):
        rel = names[str(count + i)] - len(out)
        out.extend(struct.pack('<3i', rel, rel, 0))
    for field, offset, n in ((0x08, ents, count), (0x20, st, nst), (0x28, ptr, nptr), (0x50, objs, count)):
        struct.pack_into('<2i', out, field, offset, n + len(extra))
    return bytes(out)


def mac(stock, scene, template):
    marc = bigmap.Marc.parse(stock)
    marc.put('map.mapb', mapb(marc.get('map.mapb'), scene, template))
    marc.put('map.mapo', mapo(marc.get('map.mapo'), scene))
    output = marc.build()
    problems = bigmap.verify(output)
    if problems:
        raise ValueError(problems[:5])
    return output


def mad(stock, scene):
    marc = bigmap.Marc.parse(stock)
    bodies = [hkcms_build.Body(f'{model.name}.{model.name}', model.collision, ground=getattr(model, 'ground', False))
              for model in scene.models.values()]
    hkt = hkcms_build.build_collision(marc.get('collision.hkt'), '', None, 0., 0., 1., bodies, keep_bodies=True)
    marc.put('collision.hkt', hkt)
    return marc.build()


def rab(stock, overlay):
    city = mdb.rab_read(stock)
    # IG_KAIGAN502 numbers HD before MODEL but streams MODEL before HD.
    # Preserve its member sequence and normalize only the folder indices so
    # insert_member places every new model after its LODs, before HD data.
    if city.folders == ['TEXTURE', 'HD-TEXTURE', 'MODEL']:
        city.folders = ['TEXTURE', 'MODEL', 'HD-TEXTURE']
        for member in city.files:
            member.folder = (0, 2, 1)[member.folder]
    if not mdb.folder_order_ok(city):
        raise ValueError('unsupported overlay archive load order')
    available = {(city.folders[f.folder], f.name.casefold()) for f in city.files}
    extra = mdb.rab_read(overlay)
    for f in extra.files:
        folder = extra.folders[f.folder]
        if (folder, f.name.casefold()) in available:
            if f.name == map_build.WIRE_TEXTURE:
                continue
            raise ValueError(f'overlay replaces a stock RAB member: {folder}/{f.name}')
        f.folder = city.folders.index(folder)
        mdb.insert_member(city, f)
    return mdb.rab_write(city)

def check(name, files, hashes, models):
    """Read back the city MAC and each added MDB and body, and authenticate complete native files."""
    import map_underlay

    errors = [f'{fn}: file digest differs from build' for fn, data in files.items()
              if hashlib.sha256(data).hexdigest() != hashes[fn]]
    mac_bytes = files[f'{name}.MAC']
    errors.extend(bigmap.verify(mac_bytes))
    mb = bigmap.MapB(bigmap.Marc.parse(mac_bytes).get('map.mapb'))
    placed = {mb.def_name(mb.def_index(i)) for i in range(mb.rec_n)}
    rab = mdb.rab_read(files[f'{name}.RAB'])
    by_name = {f.name: f for f in rab.files}
    if not mdb.folder_order_ok(rab):
        errors.append('stock RAB folder load order changed')
    hkt = bigmap.Marc.parse(files[f'{name}.MAD']).get('collision.hkt')
    bodies = {n for n, *_ in map_underlay.Shapes(hkt).bodies}
    for model in models:
        if model + '.mdx' not in placed or f'{model}.{model}' not in bodies:
            errors.append(f'{model}: missing placement or collision body')
        fn = model + '.mdb'
        if fn not in by_name:
            errors.append(f'{model}: missing model')
            continue
        for tex in mdb.mdb_read(by_name[fn].data).textures:
            if tex.filename not in by_name or tex.filename[:-4] + '.lod.dds' not in by_name:
                errors.append(f'{model}: missing texture {tex.filename}')
    return errors
