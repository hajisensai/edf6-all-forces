"""Original EDF6 leaves, pair cache and mass getter on private test inputs."""
import ctypes as c
import hashlib
import math
import struct

import hkfile
import hkshape
import primer_momentum as momentum


def verify(test, dll, control, trial, distance):
    """Load only the local code image. Never initialize the game or the Havok world."""
    kernel = c.WinDLL('kernel32')
    kernel.LoadLibraryExW.argtypes = [c.c_wchar_p, c.c_void_p, c.c_uint32]
    kernel.LoadLibraryExW.restype = c.c_void_p
    kernel.FreeLibrary.argtypes = [c.c_void_p]
    image = kernel.LoadLibraryExW(str(dll.resolve()), None, 1)  # DONT_RESOLVE_DLL_REFERENCES
    test.assertTrue(image)
    try:
        nt = struct.unpack('<I', c.string_at(image + 0x3c, 4))[0]
        test.assertEqual(struct.unpack('<I', c.string_at(image + nt + 8, 4))[0], 0x678CCB46)
        test.assertEqual(struct.unpack('<I', c.string_at(image + nt + 80, 4))[0], 0x22CE000)
        for start, end, digest in [
            (0x1484C40, 0x1488037, '8a26b744e5246b9c94fd1019ea4d63bbfc1f6cf18eb8a2c8f5c9aac89b9ef132'),
            (0xED7130, 0xED71FA, '37a04ab69f9f0b0d85221e170f6510ba931db25137c4454d8fde8c568cfa118c'),
            (0x11B13D0, 0x11B1456, '052dbcb37ef3b7ea5afcf80e9164ef681f763c872a986e0d5962737bb2733562'),
            (0xDAB170, 0xDAB183, 'a3720879120c0835c1f94c9f743190c811979de7f5e8bea1a16c17162c59fd48'),
            (0xDABA20, 0xDABA2F, '5013d89f236a75e44014130fde7f1b06f8de113c35216c8ca2811bbc387a5337'),
            (0xDF6A50, 0xDF6B12, 'fdffd5bbe152d59a10205f68f39c2ac5f3a42a51f68f6ee3f726233c2f2f888f'),
            (0x11BAA10, 0x11BABE2, 'b72c3dd9dbe42e4d449a752b197f8620cd9c1c747ba165a082e4fa6feaf40cda'),
        ]:
            test.assertEqual(hashlib.sha256(c.string_at(image + start, end - start)).hexdigest(), digest)
        before, after = (_exercise(test, image, hkfile.Physics.read(raw).systems[0]) for raw in (control, trial))
        test.assertEqual(before['rays'], after['rays'])
        test.assertEqual(before['mass'], after['mass'])
        test.assertEqual(before['impacts'], after['impacts'])
        test.assertEqual(before['buckets'][1:], after['buckets'][1:])
        test.assertEqual(after['buckets'][0] - before['buckets'][0], int(distance * 1024))
        verify_point_speeds(test, image)
    finally:
        kernel.FreeLibrary(image)


def verify_point_speeds(test, image):
    ptr = c.c_void_p
    native = c.CFUNCTYPE(None, ptr, ptr, ptr)(image + 0xDF6A50)
    body = c.create_string_buffer(0x80)
    com, v, w = (22., -1.25, 8.5), (34., -22., 4.), (3., -2., 1.)
    point = (c.c_float*4)(22.25, 2.5, 7., 0.)
    out = (c.c_float*4)()
    struct.pack_into('<3d', body, 0x10, *com)
    struct.pack_into('<3f', body, 0x60, *v)
    struct.pack_into('<3f', body, 0x70, *w)
    for axis in ((1, 0, 0), (0, 1, 0), (0, 0, 1), (.36, .48, .8)):
        for angle in (-2.6, 0., 1.4, math.pi):
            q = (*[a*math.sin(angle*.5) for a in axis], math.cos(angle*.5))
            struct.pack_into('<4f', body, 0, *q)
            state = momentum.Motion(1, 1, 1, 2, 1/60, com, q, (1.,)*4, v, w, v, w)
            native(body, point, out)
            test.assertLess(math.dist(state.point_velocity(point[:3]), out[:3]), 2e-5)


def _exercise(test, image, system):
    ptr = c.c_void_p
    cast = c.CFUNCTYPE(c.c_bool, ptr, c.c_uint, ptr, c.c_uint, ptr, ptr, ptr)(image + 0x1484C40)
    bucket = c.CFUNCTYPE(c.c_uint, ptr, ptr, ptr, ptr)(image + 0xED7130)
    mass = c.CFUNCTYPE(c.c_float, ptr)(image + 0x11B13D0)
    impact = c.CFUNCTYPE(c.c_float, ptr, ptr, ptr)(image + 0x11BAA10)
    buf, addr = c.create_string_buffer, c.addressof
    vtable, world, wrapper, actor = buf(0x100), buf(0x180), buf(0x60), buf(0x110)
    body, motion = buf(2 * 0xB0), buf(2 * 0x80)
    quality, params, ctx = buf(14*0x30), buf(0xC0), buf(0x20)
    src, target = ptr(addr(body)), ptr(addr(body) + 0xB0)
    # World read slots 16/31, single-element test arrays. 0x6E6016
    # uses this same mass getter when it applies the post-death impulse.
    for dest, off, value in [
        (vtable, 16*8, image + 0xDAB170), (vtable, 31*8, image + 0xDABA20),
        (world, 0x20, addr(vtable)), (world, 0x38, addr(body)), (world, 0x178, addr(motion)),
        (wrapper, 0x58, addr(world)), (actor, 0x100, addr(wrapper)), (ctx, 0x10, addr(quality)),
    ]:
        struct.pack_into('<Q', dest, off, value)
    struct.pack_into('<I', body, 0x54, 2)
    struct.pack_into('<I', body, 0xB0 + 0x54, 1)
    struct.pack_into('<I', body, 0xB0 + 0x80, 1)
    struct.pack_into('<B', body, 0x89, 13)
    struct.pack_into('<4f', params, 0x90, *([1024.] * 4))
    struct.pack_into('<4f', params, 0xB0, *([.01] * 4))
    owner, event, count, contacts = ptr(addr(world)), buf(0x40), buf(4), buf(0x80)
    struct.pack_into('<IIQ', event, 8, 0, 1, addr(count))
    struct.pack_into('<f', motion, 0x0C, 1.)
    struct.pack_into('<f', motion, 0x80 + 0x0C, 1.)
    struct.pack_into('<f', contacts, 0x14, 1.)  # upward normal
    struct.pack_into('<f', contacts, 0x40, 1.)  # point one metre along X
    masses, buckets, rays, impacts = [], [], [], []
    for item in system.bodies:
        struct.pack_into('<f', body, 0x3C, item.value['collisionLookAheadDistance'].f32())
        bits = struct.unpack('<I', struct.pack('<f', 1. / item.mass))[0] >> 16
        struct.pack_into('<H', motion, 0x46, bits)
        actual = mass(actor)
        test.assertTrue(math.isclose(actual, item.mass, rel_tol=.01))
        masses.append((actual, item.filter_info, item.material_id))
        buckets.append(bucket(ctx, params, c.byref(src), c.byref(target)))
        # 0x6EC4BD uses this impact score. Hold the manifold fixed and
        # vary contact presence, impulse, approach direction and spin.
        for n, vy, wz, impulse, expected in [(0, -20, 0, 10, 0), (1, -20, 0, 0, 0), (1, -20, 0, 10, 150),
                                             (1, 20, 0, 10, 0), (1, -20, 2, 10, 135), (1, -20, -2, 10, 165)]:
            struct.pack_into('<B', count, 3, n)
            struct.pack_into('<f', motion, 0x64, vy)
            struct.pack_into('<f', motion, 0x78, wz)
            struct.pack_into('<f', event, 0x20, impulse)
            impacts.append(impact(c.byref(owner), event, contacts))
            test.assertEqual(impacts[-1], expected)
        for _, _, _, leaf in hkshape.instances(item.shape):
            radius, points, _ = hkshape.convex_hull(leaf)
            # Test both directions in each leaf's own frame. Start
            # outside even the enlarged envelope. No penetration recovery
            # (it would require a live world's thread-local storage).
            target_points = (c.c_float * (3*len(points)+4))(*(x for p in points for x in p))
            center = [sum(column)/len(column) for column in zip(*points)]
            for axis in range(3):
                side = (axis + 1) % 3
                extent = max(abs(p[axis] - center[axis]) for p in points) + radius + 2.
                for direction in (-1, 1):
                    for miss in (False, True):
                        point, query, result = (c.c_float * 4)(), (c.c_float * 44)(), (c.c_float * 20)()
                        query[0:3] = center
                        query[axis] -= direction * extent
                        query[4 + axis] = direction * 2. * extent
                        if miss:
                            # 10 cm outside geometry, inside the experimental margin.
                            query[side] = max(v[side] for v in points) + radius + .1
                        query[8] = query[13] = query[18] = 1.
                        query[24:28] = [.001] * 4
                        query[36:40] = [radius] * 4
                        struct.pack_into('<I', query, 160, 256)
                        result[0] = 1.
                        hit = cast(point, 1, target_points, len(points), query, result, None)
                        test.assertEqual(hit, not miss)
                        rays.append((hit, result[0], bytes(result)))
    test.assertEqual(len(rays), 58 * 3 * 2 * 2)
    return dict(mass=masses, buckets=buckets, rays=rays, impacts=impacts)
