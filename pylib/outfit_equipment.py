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

def tails(md, source, settings, legacy, detail):
    """Skin a pair of tapered locks to the existing EDF6 secondary hair bodies.
    The original locators and strand dimensions come from PaleWing, not P506."""
    names = [md.name_of(b.name) for b in md.bones]
    head, rear, tip = (names.index(n) for n in ('head', 'hair_rear0', 'hair_rear1'))
    mesh, = [me for me in md.objects[0].meshes if md.name_of(md.materials[me.material].name) == 'hair']
    layout = [(e.fmt, e.offset) for e in mesh.elems]
    if layout != [(7, 0), (7, 8), (7, 16), (7, 24), (12, 32), (1, 40), (21, 56)] or mesh.vsize != 60:
        raise ValueError('unexpected PaleWing hair format')
    neck = next(b for b in source.bones if source.name_of(b.name) == 'kubi')
    bind = np.array(mdb.bind_world(source)[neck.index]).reshape(4, 4)
    roots = {l.name: (np.array(l.a) @ bind)[:3] for i, l in mab.mab_locators(legacy)
             if not i and l.name in ('hair_l', 'hair_r')}
    count, _, strand = settings
    length = count*strand[0]
    rings, sides = ((count, 10), (9, 7), (6, 5))[detail]
    vertices, indices = bytearray(mesh.vdata), bytearray(mesh.indices)
    for sign, name in ((1, 'hair_l'), (-1, 'hair_r')):
        root = roots[name]
        def centre(t):
            return root + length*np.array([sign*(0.15*t+0.065*np.sin(t*np.pi)),
                                           -0.74*t*t, -0.62*t-0.12*np.sin(t*np.pi)])
        for j in range(rings+1):
            t = j/rings
            tangent = centre(t+0.001)-centre(t-0.001)
            tangent /= np.linalg.norm(tangent)
            width = np.cross(tangent, [0, 1, 0])
            width /= np.linalg.norm(width)
            depth = np.cross(tangent, width)
            radius = (strand[1][0]*(1-t)+strand[1][1]*t)*0.5
            radius *= (0.54+0.46*min(1., t*6))*min(1., (1-t)*6+0.07)
            w0 = max(0., 1-3*t)
            w2 = max(0., (3*t-1)/2)
            for k in range(sides+1):
                theta = 2*np.pi*k/sides
                normal = width*np.cos(theta)+depth*np.sin(theta)
                across = np.cross(tangent, normal)
                position = centre(t)+normal*radius
                n = len(vertices)//mesh.vsize
                vertices.extend(struct.pack('<16e2f4f4B', *position, 1, *normal, 1, *tangent, 1,
                                            *across, 1, 0.05+0.20*k/sides, 0.02+0.9*t,
                                            w0, 1-w0-w2, w2, 0, head, rear, tip, 0))
                if j and k:
                    a = n-sides-2
                    indices.extend(struct.pack('<6H', a, a+1, n, a, n, n-1))
    mesh.vdata, mesh.indices = bytes(vertices), bytes(indices)
