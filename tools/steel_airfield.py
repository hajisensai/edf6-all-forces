"""Steel Tide's rear air station. EDF metres, north is +Z.
The surface mesh is also the source for Havok and both navigation grids.
Markings are paint, never collision triangles or destructible building parts.
"""
from __future__ import annotations

import math
from collections import defaultdict
from types import SimpleNamespace

HEIGHT = 16.0
REAR_SHIFT = -6000
LIMIT = 10000
FORWARD_STRIP = (265, 375, -3400, -2600)
RUNWAY = (268, 372, -3180, -1580)
OVERRUN = 200
APRON = (55, 555, -3540, -3180)
PAD = (120, -3260)
# The lead fighter is on the runway axis. Two inner aircraft can roll straight
# out. The other stands have a curved exit to the same departure threshold.
STANDS = {
    'air_fighter_1': (320, -3390), 'air_fighter_2': (366, -3390),
    'air_strike_1': (270, -3390), 'air_strike_2': (218, -3390),
    'air_gunship_1': (435, -3390), 'air_csar_heli': PAD,
}
COLOURS = {
    'asphalt': (35, 38, 41), 'slab': (62, 64, 65), 'earth': (54, 49, 33),
    'paint': (147, 148, 139), 'yellow': (183, 110, 17), 'red': (164, 27, 20),
    'green': (21, 180, 69), 'blue': (15, 77, 210), 'steel': (40, 45, 48),
    'roof': (60, 69, 68), 'glass': (15, 32, 41), 'door': (32, 37, 40),
    'stripe': (164, 67, 19),
}


def textures():
    import numpy as np
    from PIL import Image
    from xm_map import Tex
    rng = np.random.default_rng(36)
    result = {}
    for material, rgb in COLOURS.items():
        side = 512 if material in ('asphalt', 'slab', 'earth') else 64
        grain = rng.normal(0, 7 if side == 512 else 2, (side, side))
        if material in ('asphalt', 'slab'):
            grain[0:2] -= 36
            grain[:, :2] -= 36
            grain[2] += 10
            grain[:, 2] += 10
            grain += np.repeat(np.repeat(rng.normal(0, 3, (32, 32)), 16, 0), 16, 1)
        if material in ('roof', 'door'):
            grain[:, ::8] -= 24
            grain[:, 1::8] += 12
        colour = np.clip(grain[:, :, None] + np.array(rgb), 0, 255).astype('u1')
        result[material] = Tex('st36_' + material, Image.fromarray(colour).convert('RGBA'), 'opaque')
    return result


class Mesh:
    def __init__(self):
        self.faces = defaultdict(list)
        self.collision = []

    def quad(self, mat, a, b, c, d, *, solid=False):
        self.faces[mat].append((a, b, c, d))
        if solid:
            self.collision.extend(((a, b, c), (a, c, d)))

    def top(self, mat, x0, x1, z0, z1, y=0., *, solid=False):
        self.quad(mat, (x0, y, z0), (x0, y, z1), (x1, y, z1), (x1, y, z0), solid=solid)

    def box(self, mat, x, z, w, depth, bottom, top, *, solid=False):
        a, b = x - w/2, x + w/2
        c, d = z - depth/2, z + depth/2
        self.top(mat, a, b, c, d, top, solid=solid)
        outline = [(a, c), (a, d), (b, d), (b, c), (a, c)]
        for (u, v), (s, t) in zip(outline, outline[1:]):
            self.quad(mat, (u, bottom, v), (s, bottom, t), (s, top, t), (u, top, v), solid=solid)

    def stroke(self, mat, x, z, u, v, width, height=.045):
        scale = width / (2 * math.hypot(u-x, v-z))
        dx, dz = (v-z)*scale, (x-u)*scale
        self.quad(mat, (x-dx, height, z-dz), (u-dx, height, v-dz),
                  (u+dx, height, v+dz), (x+dx, height, z+dz))

    def finish(self, name, origin):
        import numpy as np
        from xm_map import Model, Part
        parts = []
        for mat, quads in self.faces.items():
            xyz = np.array(quads, dtype='f4') - np.array(origin, dtype='f4')
            e, f = xyz[:, 1]-xyz[:, 0], xyz[:, 3]-xyz[:, 0]
            n = np.cross(e, f)
            n /= np.linalg.norm(n, axis=1, keepdims=True)
            uv = np.zeros((len(xyz), 4, 2), 'f4')
            repeat = 12 if mat in ('slab', 'earth', 'asphalt') else 4
            uv[:, 2:, 0] = np.linalg.norm(f, axis=1)[:, None] / repeat
            uv[:, 1:3, 1] = np.linalg.norm(e, axis=1)[:, None] / repeat
            tris = np.arange(len(xyz), dtype='i4')[:, None, None] * 4 + np.array([[0, 1, 2], [0, 2, 3]])
            parts.append(Part(mat, xyz.reshape(-1, 3), n.repeat(4, axis=0), uv.reshape(-1, 2), tris.reshape(-1, 3)))
        tri = np.asarray(self.collision, dtype='f4').reshape(-1, 3, 3) - np.asarray(origin)
        return Model(name, parts, tri, True, 'Steel Tide')


def runway(mesh):
    # Flat top with no overlapping physical faces across the slab joints.
    for z in range(-3180, -1580, 50):
        for a, b, surface in ((230, 268, 'slab'), (268, 372, 'asphalt'), (372, 410, 'slab'),
                              (410, 460, 'asphalt'), (460, 490, 'slab')):
            mesh.top(surface, a, b, z, z+50, solid=True)
    for x in (271, 369):
        mesh.top('paint', x-.55, x+.55, -3176, -1584, .05)
    for z in range(-3050, -1709, 40):
        mesh.top('paint', 319, 321, z, z+21, .055)
    for end, direction, numbers in ((-3180, 1, '36'), (-1580, -1, '18')):
        for i in range(12):
            x = 279 + i * 7
            mesh.stroke('paint', x, end+direction*9, x, end+direction*44, 3.5)
        for side in (-1, 1):
            for dist, length, width in ((130, 42, 8), (215, 24, 3), (275, 24, 3)):
                x = 320 + side*29
                mesh.stroke('paint', x, end+direction*dist, x, end+direction*(dist+length), width)
        # Large reciprocal runway numerals, readable from the arriving plane.
        segments = [(0, 2, 1, 2), (1, 2, 1, 1), (1, 1, 1, 0), (0, 0, 1, 0),
                    (0, 0, 0, 1), (0, 1, 0, 2), (0, 1, 1, 1)]
        for index, digit in enumerate(numbers):
            for s in {'3': '01236', '6': '023456', '1': '12', '8': '0123456'}[digit]:
                a, b, c, d = segments[int(s)]
                base = 320 + direction * (15 - index*18)
                mesh.stroke('paint', base-a*12*direction, end+(63+b*15)*direction,
                            base-c*12*direction, end+(63+d*15)*direction, 2.8)
    for z in range(-3180, -1579, 40):
        for x in (264, 376, 405, 466):
            lamp = 'blue' if x in (405, 466) else 'paint'
            if x in (264, 376) and z in (-3180, -1580):
                lamp = 'green' if z == -3180 else 'red'
            mesh.box('steel', x, z, .9, .9, 0, .42)
            mesh.box(lamp, x, z, 1, 1, .42, .8)
    mesh.stroke('yellow', 435, -3180, 435, -1640, .6)
    for z in (-3130, -2390, -1640):
        mesh.top('asphalt', 372, 410, z-16, z+16, .025)
        mesh.stroke('yellow', 376, z, 435, z, .75, .07)
        for x in (394, 398):
            mesh.stroke('yellow', x, z-15, x, z+15, .9, .075)
    # Clear paved overrun beyond the marked northern threshold. Heavy aircraft
    # get another 200 m before the slope, on both the strip and parallel lane.
    end = RUNWAY[3]
    for z in range(end, end+OVERRUN, 50):
        mesh.top('asphalt', 230, 490, z, z+50, solid=True)
        for x, half in ((320, 47), (435, 22)):
            for side in (-1, 1):
                mesh.stroke('yellow', x+side*half, z+36, x, z+9, 2.3)


def apron(mesh):
    a, b, c, d = APRON
    for z in range(c, d, 60):
        for x in range(a, b, 50):
            mesh.top('slab', x, x+50, z, z+60, solid=True)
    # Graded embankment. The airfield sits above the rolling grassland.
    end = RUNWAY[3] + OVERRUN
    edge = [(a,c), (a,d), (230,d), (230,end), (490,end), (490,d), (b,d), (b,c)]
    skirt = [(-30,-3630), (-30,-3080), (135,-3080), (135,end+140),
             (580,end+140), (580,-3080), (645,-3080), (645,-3630)]
    for i in range(len(edge)):
        j = (i+1) % len(edge)
        def at(ps, k, y):
            return (ps[k][0], y, ps[k][1])
        mesh.quad('earth', at(edge, i, 0), at(skirt, i, -49), at(skirt, j, -49),
                  at(edge, j, 0), solid=True)
    for x, z in list(STANDS.values())[:-1]:
        mesh.stroke('yellow', x, z-34, x, z+54, .55)
        mesh.stroke('yellow', x-8, z+12, x+8, z+12, .6)
        for sign in (-1, 1):
            mesh.stroke('paint', x+sign*19, z-22, x+sign*19, z+19, .4)
        # Gradually fan taxi lanes into the runway, without a U-turn.
        prev = x, z+54
        for i in range(1, 13):
            t = i / 12
            cur = x + (320-x)*t*t*(3-2*t), z+54 + 151*t
            mesh.stroke('yellow', *prev, *cur, .7)
            prev = cur
    mesh.stroke('yellow', 435, -3336, 435, -3180, .7)
    for z in (-3215, -3212):
        mesh.stroke('yellow', 265, z, 378, z, .85)
    x, z = PAD
    for i in range(48):
        def circle(k):
            return x+29*math.cos(k*math.tau/48), z+29*math.sin(k*math.tau/48)
        mesh.stroke('paint', *circle(i), *circle(i+1), 1.5)
    for u in (x-7, x+7):
        mesh.stroke('yellow', u, z-11, u, z+11, 3)
    mesh.stroke('yellow', x-7, z, x+7, z, 3)


def buildings(m):
    # Ribbed shelters, control tower, maintenance bays and signal mast.
    for x in (137, 224, 311, 398, 485):
        z = -3494
        m.box('steel', x, z, 80, 61, 0, 16, solid=True)
        m.box('door', x, z+30.6, 67, .35, 0, 13.5)
        m.box('stripe', x, z+30.7, 80.2, .6, 14, 15)
        m.box('glass', x, z+30.9, 60, .35, 8, 10)
        for dx in range(-32, 33, 8):
            m.box('steel', x+dx, z+31.2, .55, .5, 0, 14)
        for side in (-1, 1):
            u, v = x + side*41, x
            if side > 0:
                u, v = v, u
            ha, hb = (16., 22.) if side < 0 else (22., 16.)
            m.quad('roof', (u,ha,z-32), (u,ha,z+32), (v,hb,z+32), (v,hb,z-32), solid=True)
        m.box('steel', x, z, 80, 61, 16, 18)
        m.box('red', x, z, 1, 1, 22, 23)
    x, z = 478, -2930
    m.box('slab', x, z, 20, 21, 0, 31, solid=True)
    for y in range(5, 31, 6):
        m.box('glass', x, z, 20.3, 21.3, y, y+1.7)
    for mat, w, y, h in [('steel', 31, 31, 2), ('stripe', 30, 33, 1), ('glass', 28, 34, 7),
                         ('steel', 32, 41, 1.3), ('paint', 30, 42.3, .9)]:
        m.box(mat, x, z, w, w, y, y+h, solid=True)
    for u in range(-14, 15, 7):
        m.box('steel', x+u, z, .6, 28.4, 34, 41)
        m.box('steel', x, z+u, 28.4, .6, 34, 41)
    for i in range(8):
        m.box('red' if i%2 else 'paint', x, z, 1.2, 1.2, 43+i*2, 45+i*2)
    m.box('red', x, z, 2, 2, 59, 60)
    for i in range(3):
        for j in range(6):
            m.box('red' if (i+j)%2 else 'paint', x-8.25+j*3.3, z-10.65, 3.3, .25, 8+i*3, 11+i*3)
    # Two banks of approach markers clear of the flight surfaces.
    for x in (240, 475):
        for z in (-3151, -2590, -2070, -1610):
            m.box('steel', x, z, .55, .55, 0, 7, solid=True)
            m.box('steel', x, z, 5, 1, 6.5, 7)
            for off in (-1.8, -.6, .6, 1.8):
                m.box('paint' if off<0 else 'red', x+off, z, 1.0, .9, 7, 8)
    for j in range(5):
        m.box('roof', 92, -3450+j*20, 33, 16, 0, 8, solid=True)
        m.box('door', 109, -3450+j*20, .5, 12, 0, 6)


def forward_runway(mesh):
    a, b, c, d = FORWARD_STRIP
    mesh.top('asphalt', a, b, c, d, solid=True)
    for z in range(c + 20, d, 40):
        mesh.top('paint', 319, 321, z, z+18, .04)
    for x in (a+3, b-3):
        mesh.top('yellow', x, x+1, c, d, .04)
    for end in (c, d-20):
        for x in range(a+8, b-8, 8):
            mesh.top('paint', x, x+4, end, end+20, .04)
    for x, z, u, v in ((a,c,a,d), (a,d,b,d), (b,d,b,c), (b,c,a,c)):
        def skirt(px, pz):
            return (px + (80 if px == b else -80), -36, pz + (80 if pz == d else -80))
        mesh.quad('earth', (x, 0, z), skirt(x, z), skirt(u, v), (u, 0, v), solid=True)


def edge_profiles(mad):
    import bigmap
    import hkcms
    import hktag
    import numpy as np
    import seams

    raw = bigmap.Marc.parse(mad).get('collision.hkt')
    tag, buf = hktag.Tag(raw), bytearray(raw)
    edges = [hkcms.Compound(tag, buf, body).triangles().reshape(-1, 3)
             for name, body in hkcms.bodies(tag).items() if 'enkei' in name.lower() and 'underlay' not in name.lower()]
    return seams.Field(np.concatenate(edges))


OUTER = 'st36_outer'


def outer_ground(mesh, edge):
    """One low-poly annulus, with identical triangles in the render and collision."""
    import seams
    half = int(seams.HALF)
    # A 250 m outer step. Sample the original perimeter every 50 m and
    # retain the same subdivision in each successive ring to avoid T junctions.
    def ring(radius):
        pts = []
        for side in range(4):
            for t in range(-half, half, 50):
                x, z = ((-half, t), (t, half), (half, -t), (-t, -half))[side]
                if radius == half:
                    y = edge.px[x // half](z) if abs(x) == half else edge.pz[z // half](x)
                else:
                    y = -7 + 3 * math.sin(x*radius/half/680) * math.cos(z*radius/half/470)
                pts.append((x*radius/half, float(y)-HEIGHT, z*radius/half))
        return pts

    inside = ring(half)
    for distance in range(half+250, LIMIT+1, 250):
        outside = ring(distance)
        for i in range(len(inside)):
            j = (i+1) % len(inside)
            mesh.quad('earth', inside[i], outside[i], outside[j], inside[j], solid=True)
        inside = outside


# Placement is part of the mission contract. Earlier packages used
# the same map basename with the field 2100 m farther south.
def field_models(wide=False):
    shift = REAR_SHIFT if wide else 0
    return (('st36_strip', runway, 320, -2380+shift),
            ('st36_apron', apron, 320, -3370+shift),
            ('st36_tower', buildings, 320, -3360+shift))


def aligned(mac, wide=False):
    """The actual MAPB ground records must match this generator, not just the file name."""
    import bigmap
    import struct
    mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
    expect = {name+'.mdx': (x, HEIGHT, z) for name, _, x, z in field_models(wide)}
    found = set()
    for i in range(mb.rec_n):
        definition = mb.def_index(i)
        name = mb.def_name(definition).lower()
        if name not in expect:
            continue
        if (name in found or mb.def_type(definition) != 3 or mb.pos(i) != expect[name]
                or any(struct.unpack_from('<3f', mb.record(i), 16))):
            return False
        found.add(name)
    return found == expect.keys()


def surface(field):
    """World triangles of the field's solid ground: what lies under them is buried."""
    import numpy as np
    return np.concatenate([field.models[pl.model].collision.astype('f8') + np.asarray(pl.pos) for pl in field.placements])


def buried(tris, x, y, z):
    """Which of the points (x, y, z) have one of the triangles above them."""
    import numpy as np
    out = np.zeros(len(x), bool)
    if not len(x):
        return out
    low, high = tris.min(axis=1), tris.max(axis=1)
    near_by = ((low[:, 0] <= x.max()) & (high[:, 0] >= x.min()) & (low[:, 2] <= z.max()) & (high[:, 2] >= z.min())
               & (high[:, 1] > y.min()))
    for a, b, c in tris[near_by]:
        at = np.flatnonzero((x >= min(a[0], b[0], c[0])) & (x <= max(a[0], b[0], c[0]))
                            & (z >= min(a[2], b[2], c[2])) & (z <= max(a[2], b[2], c[2])))
        det = (b[0]-a[0])*(c[2]-a[2]) - (c[0]-a[0])*(b[2]-a[2])
        if not len(at) or abs(det) < 1e-9:    # a wall covers nothing
            continue
        u = ((x[at]-a[0])*(c[2]-a[2]) - (c[0]-a[0])*(z[at]-a[2])) / det
        v = ((b[0]-a[0])*(z[at]-a[2]) - (x[at]-a[0])*(b[2]-a[2])) / det
        top = a[1] + u*(b[1]-a[1]) + v*(c[1]-a[1])
        out[at[(u >= 0) & (v >= 0) & (u+v <= 1) & (top > y[at])]] = True
    return out


def clear_plants(scene, plain, tris):
    """Empty the plant cells the airfield buries. The field stands 16 m over the grassland: the plain's 20-35 m trees
    under it stuck out of the runway as cut-off crowns, and kept their trunks' collision there. Only a ground piece the
    map owns alone may change; the plants' heights in the mapo go with the cells."""
    import struct
    import bigmap
    import fmex
    import numpy as np
    mac = bigmap.Marc.parse(scene[f'MAP/{plain}.MAC'])
    mb, raw = bigmap.MapB(mac.get('map.mapb')), bytearray(mac.get('map.mapo'))
    mo = bigmap.MapO(bytes(raw))
    names = [mb.def_name(mb.def_index(i)).lower() for i in range(mb.rec_n)]
    total = {}
    for i, name in enumerate(names):
        at = mo.ent_off + i * bigmap.ENT
        rel = struct.unpack_from('<i', raw, at)[0]
        if not name.endswith('.fmep') or not rel:
            continue
        count, data = struct.unpack_from('<2i', raw, at + rel)
        if not count:
            continue
        pos = mb.pos(i)
        if any(struct.unpack_from('<3f', mb.record(i), 16)):
            raise ValueError(f'{name}: a rotated ground piece')
        heights = np.frombuffer(bytes(raw), '<f4', count, at + rel + data)
        local = tris - np.array([pos[0], 0., pos[2]])       # the heights are the world's
        key = f'MAP/{name[:-5].upper()}.FMB'
        if key not in scene:
            # A background tile shares its piece; the field must not reach it.
            half = 1250
            near_by = ((tris[:, :, 0].max(1) > pos[0]-half) & (tris[:, :, 0].min(1) < pos[0]+half)
                       & (tris[:, :, 2].max(1) > pos[2]-half) & (tris[:, :, 2].min(1) < pos[2]+half))
            if near_by.any():
                raise ValueError(f'{name} at {pos}: the airfield covers a shared ground tile')
            continue
        fmb, left, lost = fmex.clear_plants(scene[key], heights, lambda x, y, z: buried(local, x, y, z))
        if not any(lost.values()):
            continue
        if names.count(name) != 1:
            raise ValueError(f'{name}: plants to clear on a piece placed more than once')
        scene[key] = fmb
        raw.extend(bytes(-len(raw) % 16))
        struct.pack_into('<i', raw, at, len(raw) - at)
        raw += struct.pack('<2i', len(left), 8) + left.astype('<f4').tobytes()
        for group, n in lost.items():
            total[group] = total.get(group, 0) + n
    mac.put('map.mapo', bytes(raw))
    scene[f'MAP/{plain}.MAC'] = mac.build()
    return total


def overlay(scene, maps, plain, wide=False):
    import bigmap
    import city_overlay
    import make_bigmap
    import map_build
    import rmpa_legacy
    import struct

    field = SimpleNamespace(edf_name=plain, xm=SimpleNamespace(prefix='st36'), textures=textures(), models={}, placements=[],
                            draw_distance=20000 if wide else 4000)
    for name, fn, x, placed_z in field_models(wide):
        mesh = Mesh()
        fn(mesh)
        model = mesh.finish(name, (x, 0, placed_z - (REAR_SHIFT if wide else 0)))
        field.models[name] = model
        field.placements.append(SimpleNamespace(model=name, pos=(x, HEIGHT, placed_z), node=name, yaw=0.0))
    if wide:
        for name, fn, origin in [('st36_forward', forward_runway, (320, 0, -3000)),
                                 (OUTER, lambda m: outer_ground(m, edge_profiles(scene[f'MAP/{plain}.MAD'])), (0, 0, 0))]:
            mesh = Mesh()
            fn(mesh)
            field.models[name] = mesh.finish(name, origin)
            field.placements.append(SimpleNamespace(model=name, pos=(origin[0], HEIGHT, origin[2]), node=name, yaw=0.0))
    template = bigmap.MapB(bigmap.Marc.parse(maps.read_stock(map_build.TEMPLATE_MAC)).get('map.mapb'))
    # Overlay before tiling: only terrain gets repeated, and both stock
    # string pools are still terminal at this point.
    mac = city_overlay.mac(maps.read_stock(make_bigmap.MAP_FILE), field, map_build.ground_template(template))
    # The first vehicle update clamps to the map's own bounds, before the
    # BigWorld expansion. Set the bounds in the map file itself.
    if wide:
        _, ring = make_bigmap.pieces(mac)
        if ring is not None:
            mac = make_bigmap.sink(mac, ring)
    else:
        mac = make_bigmap.tile_map(mac, 1)
    container = bigmap.Marc.parse(mac)
    rmpa, _ = rmpa_legacy.decode6(container.get('map.rmpa'))
    limits = [shape for section in rmpa['shapes']['list'] for group in section['items']
              for shape in group['items'] if group['name'] == 'move_limit' and shape['type'] == 'Rectangle']
    if len(limits) != 1:
        raise ValueError('Expected a single plain movement rectangle')
    bounds = (LIMIT, 620., LIMIT, 0.) if wide else (2400., 620., 3800., 0.)
    limits[0]['data'][0]['v1'] = tuple(struct.pack('>f', x) for x in bounds)
    container.put('map.rmpa', rmpa_legacy.encode6(rmpa))
    scene[f'MAP/{plain}.MAC'] = container.build()
    if not aligned(scene[f'MAP/{plain}.MAC'], wide):
        raise ValueError('Generated airfield placement does not match the Steel Tide mission')
    scene[f'MAP/{plain}.MAD'] = city_overlay.mad(scene[f'MAP/{plain}.MAD'], field)
    scene[f'MAP/{plain}.RAB'] = city_overlay.rab(scene[f'MAP/{plain}.RAB'], map_build.rab(field))
    files = {p[4:]: data for p, data in scene.items()}
    import hashlib
    hashes = {key: hashlib.sha256(value).hexdigest() for key, value in files.items()}
    problems = city_overlay.check(plain, files, hashes, field.models)
    if problems:
        raise ValueError(problems[:5])
    return surface(field)
