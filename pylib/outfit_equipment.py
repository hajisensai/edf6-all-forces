"""EDF4.1 equipment in the EDF6 actor's own animation model."""
import struct

import numpy as np
import mab_legacy as mab
import mdb


def locators(key, legacy, stock, source, target):
    """Keep event tables and record order. Give each changed locator private vectors,
    since stock vec4s can be shared with non-equipment records and event keyframes."""
    from scipy.spatial.transform import Rotation
    if key not in ('wingdiver', 'fencer'):
        return stock
    selected = ({'booster_l', 'booster_r', 'booster_core', 'hair_l', 'hair_r'} |
                {'streamer_'+s for s in ('l', 'r', 'lt', 'rt', 'lb', 'rb', 'ltail', 'rtail')}
                if key == 'wingdiver' else {'ブースター'+s for s in ('L1', 'L2', 'R1', 'R2')})
    donor = {l.name: l for i, l in mab.mab_locators(legacy) if i == 0 and l.name in selected}
    if set(donor) != selected:
        raise ValueError('incomplete EDF4.1 equipment')
    layout, records = mab._records(stock)
    if layout.flag != mab.RELATIVE:
        raise ValueError('expected EDF6 MAB')
    def world(md, name):
        index = next(b.index for b in md.bones if md.name_of(b.name) == name)
        return np.array(mdb.bind_world(md)[index]).reshape(4, 4)
    changes = {}
    values = {}
    for (_, at), (group, loc) in zip(records, mab.mab_locators(stock)):
        if group or loc.name not in donor:
            continue
        src = donor.pop(loc.name)
        if loc.kind != 2 or src.kind != 2:
            raise ValueError('unexpected equipment locator type')
        a, c, node = src.a, src.c, src.node
        if node == 'kubi':
            node = 'head'
            change = world(source, 'kubi') @ np.linalg.inv(world(target, node))
            a = np.array(a) @ change
            r = Rotation.from_euler('xyz', c[:3]).as_matrix()
            c = (*Rotation.from_matrix(change[:3, :3].T @ r).as_euler('xyz'), 1.)
        world(target, node)
        changes[at+4] = node
        for i, vec in enumerate((a, src.b, c)):
            values[at+12+i*4] = at, vec
    if donor:
        raise ValueError(f'missing stock locators {sorted(donor)}')
    count, = struct.unpack_from('<H', stock, 16)
    vecs, strings = struct.unpack_from('<II', stock, 28)
    end = vecs+16*count
    extra = 16*len(values)
    out = bytearray(stock[:end])+bytes(extra)+stock[end:]
    struct.pack_into('<H', out, 16, count+len(values))
    struct.pack_into('<I', out, 32, strings+extra)
    for field, base, to in layout.offsets:
        if to >= end:
            struct.pack_into('<i', out, field, to+extra-base)
    for i, (field, (at, vec)) in enumerate(values.items()):
        struct.pack_into('<i', out, field, end+i*16-at)
        struct.pack_into('<4f', out, end+i*16, *vec)
    result = mab.mab_set_strings(bytes(out), changes)
    if mab.mab_events(result) != mab.mab_events(stock):
        raise ValueError('equipment rewrite changed events')
    return result

def energy_roots(target, source, legacy, settings):
    """Only anchors belong in the mesh. The original energy trails are simulated at runtime."""
    from scipy.spatial.transform import Rotation
    if len(settings) != 3 or settings[0] != 15 or any(len(row) != 12 for row in settings[1:]):
        raise ValueError('unknown PaleWing trail settings')
    neck = mdb.bone_named(source, 'kubi')
    bind = np.array(mdb.bind_world(source)[neck]).reshape(4, 4)
    roots = {l.name: l for i, l in mab.mab_locators(legacy) if not i and l.name in ('hair_l', 'hair_r')}
    for side in ('l', 'r'):
        loc = roots['hair_'+side]
        pos = np.eye(4)
        pos[:3, :3] = Rotation.from_euler('xyz', loc.c[:3]).as_matrix().T
        pos[3] = loc.a
        world = pos @ bind
        at = mdb.insert_bone(target, 'e41_arc_'+side, 'head')
        b = target.bones[at]
        parent = np.array(mdb.bind_world(target)[b.parent]).reshape(4, 4)
        b.local = (world @ np.linalg.inv(parent)).flatten().tolist()
        b.inv_bind = mdb.inverse_affine(world.flatten().tolist())
    target.names = [target.name_of(b.name) for b in target.bones]
    for i, b in enumerate(target.bones):
        b.name = i
