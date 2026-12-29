"""Exercise the original single-world broadphase allocation and handoff.

Only file bytes are mapped, entirely inside Unicorn. The fixture supplies the
heap, thread scratch, locks, three configuration callbacks and query sink.
EDF builds each SIMD tree, moves each body and handles queries, including
map-ray occlusion and a true finite-radius projectile sweep.
This is not a live-world replacement or a damage simulation.
"""
from __future__ import annotations

from pathlib import Path
import struct
import sys

try:
    import pefile
    import unicorn
    from unicorn import x86_const as reg
except ImportError as error:
    print(f'SKIP: {error.name} unavailable')
    raise SystemExit(77)

HEAP = 0x73000000
STACK = 0x72000000
EXTERNAL = 0x74000000
DONE = EXTERNAL + 0xff0
PARAMS = (reg.UC_X86_REG_RCX, reg.UC_X86_REG_RDX, reg.UC_X86_REG_R8, reg.UC_X86_REG_R9)
SP, IP, VALUE = reg.UC_X86_REG_RSP, reg.UC_X86_REG_RIP, reg.UC_X86_REG_RAX
CELLS, PER_CELL = 3, 7
ROWS = CELLS * PER_CELL


def check(condition, message):
    if not condition:
        raise AssertionError(message)


class Memory:
    """Isolated native storage. Check both the original sizes and ownership."""

    def __init__(self, image):
        self.base = base = image.OPTIONAL_HEADER.ImageBase
        self.m = m = unicorn.Uc(unicorn.UC_ARCH_X86, unicorn.UC_MODE_64)
        code = image.get_memory_mapped_image()
        m.mem_map(base, (len(code)+4095) & ~4095)
        m.mem_write(base, bytes(code))
        m.mem_map(STACK, 0x100000)
        m.mem_map(HEAP, 0x800000)
        m.mem_map(EXTERNAL, 0x1000)
        m.mem_write(EXTERNAL, b'\xc3'*0x1000)
        self.top = HEAP
        self.blocks = {}
        self.failure = None
        self.external(base+0x12da786, self.clear)
        self.external(base+0x9931c0, self.copy)
        self.external(base+0x97c890, self.resize)
        self.external(base+0x97b150, self.release)
        self.external(base+0x9d96e0, lambda *_: 0)   # section init
        self.external(base+0x9d9720, lambda *_: 0)   # section teardown
        # Simulated game thread only. The real Windows thread and all
        # code bytes of the input image remain untouched.
        thread, indices, local = self.alloc(512), self.alloc(256), self.alloc(256)
        m.reg_write(reg.UC_X86_REG_GS_BASE, thread)
        self.q(thread+0x58, indices)
        self.q(indices, local)
        self.b(local+0x24, 1)
        self.d(base+0x213e670, 0)
        router, pool = self.alloc(64), self.alloc(512)
        obj, table = self.alloc(256), self.alloc(256)
        self.q(local+8, router)
        self.q(router, pool)
        self.q(pool+0x58, obj)
        self.q(obj, table)
        self.q(table+8, EXTERNAL)
        self.q(table+16, EXTERNAL+16)
        self.external(EXTERNAL, lambda _obj, n, *_: self.alloc(n & 0xffffffff))
        self.external(EXTERNAL+16, self.free)
        self.pool = pool
        self.scratch = start = self.alloc(0x80000)
        self.q(pool+0x10, 0x80000)
        self.q(pool+0x18, start)
        self.q(pool+0x20, start+0x80000)
        self.q(base+0x1f826e0, obj)
        self.q(base+0x20b8470, self.alloc(256))  # ordinary SSE path

    def q(self, at, value=None):
        if value is None:
            return struct.unpack('<Q', self.m.mem_read(at, 8))[0]
        self.m.mem_write(at, struct.pack('<Q', value))

    def d(self, at, value=None):
        if value is None:
            return struct.unpack('<I', self.m.mem_read(at, 4))[0]
        self.m.mem_write(at, struct.pack('<I', value & 0xffffffff))

    def b(self, at, value=None):
        if value is None:
            return self.m.mem_read(at, 1)[0]
        self.m.mem_write(at, bytes([value]))

    def arguments(self):
        get = self.m.reg_read
        return tuple(get(r) for r in PARAMS) + (self.q(get(SP)+0x28), self.q(get(SP)+0x30))

    def external(self, address, fn):
        def run(cpu, _address, _size, _data):
            try:
                result = fn(*self.arguments())
                if result is not None:
                    cpu.reg_write(VALUE, result)
                sp = cpu.reg_read(SP)
                cpu.reg_write(SP, sp+8)
                cpu.reg_write(IP, self.q(sp))
            except Exception as error:
                self.failure = error
                cpu.emu_stop()

        self.m.hook_add(unicorn.UC_HOOK_CODE, run, begin=address, end=address)

    def call(self, entry, *args, limit=200000):
        sp = STACK+0xff008
        self.q(sp, DONE)
        for i, r in enumerate(PARAMS):
            self.m.reg_write(r, args[i] if i<len(args) else 0)
        for i, value in enumerate(args[4:]):
            self.q(sp+0x28+8*i, value)
        self.m.reg_write(SP, sp)
        self.m.emu_start(self.base+entry, DONE, count=limit)
        if self.failure:
            raise self.failure
        check(self.m.reg_read(IP)==DONE, f'{entry:#x} did not complete')
        return self.m.reg_read(VALUE)

    def alloc(self, size):
        check(0 < size < 0x300000, f'unexpected allocation {size}')
        result = self.top
        self.top += (size+127) & ~127
        check(self.top < HEAP + 0x800000, 'emulated heap exhausted')
        self.blocks[result] = size
        return result

    def resize(self, _obj, n, stride, old, used, capacity):
        n, stride, used = (v & 0xffffffff for v in (n, stride, used))
        block = self.alloc(n*stride)
        if old:
            check(used<=n and self.blocks.get(old, 0)>=used*stride, 'invalid old capacity')
            self.copy(block, old, used*stride)
            if not self.d(capacity) & 0x80000000:
                self.blocks.pop(old)
        self.d(capacity, n)
        return block

    def release(self, _obj, data, stride, n, *_):
        if data:
            check(self.blocks.pop(data)==(n & 0xffffffff)*(stride & 0xffffffff), 'array size changed')

    def copy(self, dst, src, n, *_):
        if n:
            self.m.mem_write(dst, bytes(self.m.mem_read(src, n)))
        return dst

    def clear(self, dst, c, n, *_):
        check(n<=0x800000, 'unexpected clear size')
        self.m.mem_write(dst, bytes([c & 255])*n)
        return dst

    def free(self, _obj, data, size, *_):
        if data:
            check(self.blocks.pop(data)==size, 'allocation size changed')


def verify_rays(vm, phase, bodies, identifiers, region, stale):
    """The same complete world and targeted entry points as the observer."""
    m, base, call = vm.m, vm.base, vm.call
    q, d, b = vm.q, vm.d, vm.b
    fixture = {}

    def allocate(size):
        block = vm.alloc(size)
        fixture[block] = size
        return block

    def scalar(at, value=None):
        if value is None:
            return struct.unpack('<f', m.mem_read(at, 4))[0]
        m.mem_write(at, struct.pack('<f', value))

    # Only the allocator and destructor of the temporary scratch
    # objects are supplied. The original 0xDD1590 builds each copy.
    template, table = allocate(0x1000), allocate(32)
    q(base+0x20f1d00, template)
    q(template+0x8a0, table)
    q(template+0x8a8, 0x110)
    q(template+0x8b0, 1)
    q(table+0x10, EXTERNAL+0x400)

    def reclaim(obj, *_):
        check(vm.blocks.pop(obj)==0x110, 'unexpected scratch size')

    vm.external(EXTERNAL+0x400, reclaim)
    shapes = allocate(0x10040)
    q(base+0x20f1930, shapes)
    call(0xd9e510, shapes+0x18)
    check(q(shapes+0x2c0)==base+0xd98cd0, 'native capsule dispatcher missing')
    owner, world, group, shape = allocate(512)+0x10, allocate(0x1000), allocate(256), allocate(128)
    q(owner+0x58, world)
    q(world+0x20, base+0x18bc9c0)
    q(world+0x38, bodies)
    d(world+0x40, 8)
    q(world+0x4d8, group)
    q(world+0x4e0, phase)
    # Exact original layer lookup, including class-11 projectile
    # contact versus class-12 world occlusion.
    holder = allocate(32)

    def make_filter(size, *_):
        check(size==0xb0, 'unexpected native filter allocation')
        return group

    vm.external(base+0x97a6b0, make_filter)
    call(0x105510, holder)
    check(q(holder+8)==group and q(group)==base+0x18bbfc0, 'wrong original group')
    b(shape+0x18, 2)
    scalar(shape+0x20, .22)
    d(shape+0x40, 16)
    scalar(shape+0x54, -.5)
    scalar(shape+0x60, .5)
    for slot in identifiers:
        p = bodies+slot*0xb0
        for off in (0, 0x14, 0x28):
            scalar(p+off, 1.)
        scalar(p+0x30, .02*slot)
        scalar(p+0x34, 1.)
        q(p+0x78, shape)
        d(p+0x8c, 7 if slot in (1, 2, 5) else 15)
    ids, ray, sink = allocate(48), allocate(48), allocate(160)
    q(sink, base+0x1768b78)
    before = dict(vm.blocks)

    def cast(layer, chosen, z=0.):
        m.mem_write(ray, struct.pack('<8fII', -1.,1.,z,1.,1.,1.,z,1.,layer,0))
        call(0xfdf00, sink)
        if chosen is None:
            call(0x11a7ee0, owner, sink, ray)
        else:
            for i, ident in enumerate(chosen):
                d(ids+4*i, ident)
            call(0x11a7480, owner, sink, ray, ids, len(chosen))
        check(before==vm.blocks and q(vm.pool+0x18)==vm.scratch, 'ray scratch leak')
        ident = d(sink+0x78)
        if ident!=0xffffff:
            expected = .02*(ident & 0xffffff)-.22
            check(abs(scalar(sink+0x30)-expected)<1.e-5 and
                  abs(scalar(sink+0x50)-(expected+1.)/2.)<1.e-5 and scalar(sink+0x40)<-.999,
                  'incorrect position, flight fraction or normal')
        return ident

    check(cast(13, None)==identifiers[1], 'unfiltered mixed-island control')
    for area in (0, 1):
        selected = [i for s,i in identifiers.items() if region[s]==area]
        check(cast(13, selected)==identifiers[area+1], 'incorrect attack owner')
        check(cast(22, selected)==identifiers[area+3], 'map ray hit a person')
        check(cast(13, selected, .24)==0xffffff, 'capsule near miss')
        flag = bodies+0xb0*(area+1)+0x88
        b(flag, 0)
        check(cast(13, selected)==identifiers[area+1], 'unregistered group member missing')
        b(flag, 1)
    # Deliberate negative control. The raw native list reader chooses
    # by slot. Querying a retired generation without first validating
    # the supplied ID would silently select its replacement.
    check(not call(0xdac200, world+0x20, stale) and call(0xdac200, world+0x20, identifiers[5]),
          'the original generation check did not distinguish the replacement')
    check(cast(13, [stale])==identifiers[5], 'unchecked list no longer behaves as expected')
    print('WorldRay, RayToBodies, unregistered child, nearest hit and stale generation verified')

    # Build the real projectile commands, including the native sphere
    # constructor. Only the supplied process-local scratch and inputs are
    # synthetic. No game-side code or damage function is installed.
    dispatcher = allocate(0x36b8)
    call(0xe5ae60, dispatcher, 0, limit=2000000)
    q(world+0x520, dispatcher)
    request = allocate(32)
    q(request, dispatcher)
    q(request+8, group)
    # The inline sphere's vertices are relative to shape+0x40. Keep
    # the complete extra storage, separate from the command's targets.
    core, command, ball, targets = allocate(0xc00), allocate(0xb0), allocate(0x180), allocate(64)
    q(base+0x20b2958, owner-0x10)
    q(core+0x990, sink)
    q(core+0x20, ball)
    scalar(core+0xbe0, .1)
    q(core+0x8d8, ids)
    d(core+0x894, 11)   # original actor mask
    q(core+0x8f0, base+0x1768b78)
    b(core+0x8c0, 1)
    q(core+0x8c8, ids)
    d(core+0x890, 12)   # original world mask
    q(command+0x30, targets)
    d(command+0x3c, 0x80000008)
    d(shape+0x44, 2)
    # The type-4 opposing wall consists of two actual EDF triangle
    # intersections, with their common diagonal on the centre line.
    wall = allocate(0x180)
    b(wall+0x18, 4)
    d(wall+0x40, 16)
    d(wall+0x44, 4)
    m.mem_write(wall+0x50, struct.pack('<12f', 0.,-1.,-1., 0.,-1.,1., 0.,1.,1., 0.,1.,-1.))
    before = dict(vm.blocks)

    def narrow(chosen, start, stop, z):
        # This is a targeted cast on a previously resolved batch.
        # The body transforms here are in the selected chart's frame.
        for i, ident in enumerate(chosen):
            check(call(0xdac200, world+0x20, ident), 'invalid generation before sweep')
            d(ids+i*4, ident)
        d(core+0x8e0, len(chosen))
        d(core+0x8d0, len(chosen))
        d(core+0xaf4, 0)
        m.mem_write(core+0x8a0, struct.pack('<8f', start,1.,z,1.,stop,1.,z,1.))
        check(call(0x231840, core, command)&255==1, 'ray command not built')
        call(0x11a77c0, request, core+0x8f0, command+0x40, targets, len(chosen))
        call(0x234d20, core)
        check(d(core+0xaf4)&4 and d(core+0x8fc)==1, 'wall did not shorten the shape cast')
        check(call(0x231720, core, command)&255==1 and q(command+0x40)==ball and
              b(ball+0x18)==1 and d(command+0xa0)==11 and d(command+0xa4)==50 and
              d(command+0x38)==len(chosen), 'shape command not built')
        call(0x11a8a90, request, sink, command+0x40, targets, len(chosen))
        check(before==vm.blocks and q(vm.pool+0x18)==vm.scratch, 'sweep scratch leak')
        return d(core+0x968), d(sink+0x78)

    maximum = 0.
    total = 0
    for area in (0, 1):
        actor, surface = area+1, area+3
        p, fixed = bodies+actor*0xb0, bodies+surface*0xb0
        foreign = 4-area
        other = bodies+foreign*0xb0
        q(fixed+0x78, wall)
        q(other+0x78, wall)
        selected = [i for s,i in identifiers.items() if region[s]==area]
        for shift in (-258048., 0., 258048.):
            scalar(p+0x30, shift+.02*actor)
            centre = scalar(p+0x30)
            for direction in (-1., 1.):
                start, stop = shift-direction, shift+direction
                for z in (0., .24, .33):
                    for blocked in (False, True):
                        scalar(fixed+0x30, shift+(-.6 if blocked else .6)*direction)
                        boundary = scalar(fixed+0x30)
                        w, hit = narrow(selected, start, stop, z)
                        total += 1
                        check(w==identifiers[surface] and scalar(core+0x8b0)==boundary,
                              'wrong wall generation or endpoint')
                        if blocked or z>.32:
                            check(hit==0xffffff, 'penetrated the wall or exceeded combined radius')
                            continue
                        check(hit==identifiers[actor], 'wrong actor on swept contact')
                        side = (.32**2-z*z)**.5
                        t = (centre-direction*side-start)/(boundary-start)
                        error = abs(scalar(sink+0x30)-(centre-direction*side*.22/.32))
                        maximum = max(maximum,error)
                        check(error<=.008 and abs(scalar(sink+0x50)-t)<.0001 and
                              abs(scalar(sink+0x40)+direction*side/.32)<.001,
                              'sphere time, projected position or normal changed')
                        # The other island has a wall in front at the same
                        # local pose. Passing it through as an ordinary
                        # slot incorrectly blocks this close hit.
                        scalar(other+0x30, shift-.6*direction)
                        stray = narrow(selected+[identifiers[foreign]], start, stop, z)
                        check(stray==(identifiers[foreign],0xffffff), 'cross-layer control did not block')
    print(f'{total} stock ray/triangle/ball sweeps, maximum projected error {maximum*1000:.4f} mm')

    # One ray-only clearance must not suppress the following sphere
    # sweep. Exercise the actual built task entry, postprocessing and
    # clamp, with a previously hitting command and the same allocator.
    d(core+0x8d0, 1)
    d(core+0x8e0, 1)
    q(core+0x8d8, ids+4)
    d(ids, identifiers[3])
    d(ids+4, identifiers[1])
    scalar(bodies+0xb0+0x30, .02)
    temporary = allocate(256)
    suppress = False
    fills = 0

    def before_load(cpu, _address, _size, _data):
        nonlocal fills
        fills += 1
        if suppress:
            cpu.reg_write(reg.UC_X86_REG_R9, 0)

    m.hook_add(unicorn.UC_HOOK_CODE, before_load, begin=base+0x2318b6, end=base+0x2318b6)

    def built(blocked, empty):
        nonlocal suppress
        scalar(bodies+3*0xb0+0x30, -.6 if blocked else 5.)
        d(core+0xaf4, 0)
        m.mem_write(core+0x8a0, struct.pack('<8f', -1.,1.,.24,1.,1.,1.,.24,1.))
        suppress = empty
        check(call(0x231840, core, command)&255, 'ray command not built')
        suppress = False
        check(d(command+0x38)==int(not empty), 'wrong asynchronous row count')
        check(d(core+0x8d0)==1 and q(core+0x8c8)==ids and d(ids)==identifiers[3], 'original list mutated')
        if empty:
            q(targets, 0)  # invalid stale pointer would fault if the task read it
        vm.copy(command+0x18, request, 24)
        call(0x11aa7d0, command)
        check(d(core+0x8fc)==int(blocked), 'stale collector or missing obstruction')
        if not blocked:
            call(0x238700, temporary, owner, core+0x8f0)
        call(0x234d20, core)
        check(bool(d(core+0xaf4)&4)==blocked and (scalar(core+0x8b0)<0)==blocked,
              'empty command changed the flight endpoint')
        check(call(0x231720, core, command)&255, 'no subsequent shape command')
        vm.copy(command+0x18, request, 24)
        call(0x11aa800, command)
        return d(sink+0x78), scalar(sink+0x50), bytes(m.mem_read(sink+0x30,12))

    check(built(True, False)[0]==0xffffff, 'the wall did not block')
    expected = built(False, False)
    check(expected[0]==identifiers[1], 'the reference sphere lost its hit')
    check(built(True, False)[0]==0xffffff, 'the second wall did not block')
    check(built(False, True)==expected and fills==4, 'empty task lost a target or loaded twice')
    print('native empty ray: stale hit cleared, following actor sweep bit-exact, single loader call')
    return fixture


def verify(image):
    vm = Memory(image)
    m, base, alloc, call = vm.m, vm.base, vm.alloc, vm.call
    q, d, b = vm.q, vm.d, vm.b
    check(ROWS<=32 and call(0x1063f0)==PER_CELL, 'unexpected BroadPhaseConfig')
    original = alloc(16*PER_CELL)
    for i in range(PER_CELL):
        call(0x1062a0, 0, i, original+16*i)
    assigned = {1:0, 2:1, 3:0, 4:1, 5:0}
    expected_layers = {1:0, 2:0, 3:4, 4:4, 5:0}
    identifiers = {i:((0xab+i)<<24)|i for i in assigned}

    def describe(_config, layer, out, *_):
        index = layer & 255
        check(index<ROWS, 'bad layer index')
        vm.copy(out, original+16*(index%PER_CELL), 10)
        mask = d(out+4)
        check(mask<1<<PER_CELL, 'unknown original layer mask')
        d(out+4, mask << (PER_CELL*(index//PER_CELL)))

    # Delegate slot 5 to the real assignment function, then adjust
    # only the region after verifying the full body generation.
    request = None

    def classify(cpu, _address, _size, _data):
        nonlocal request
        request = vm.arguments()
        cpu.reg_write(IP, base+0x106370)

    def distribute(cpu, _address, _size, _data):
        try:
            _config, entries, count, bodies, out, _ = request
            for i in range(count):
                ident = d(entries+4*i)
                slot = ident & 0xffffff
                check(d(bodies+0xb0*slot+0x50)==ident==identifiers[slot], 'generation mismatch')
                check(b(out+i)==expected_layers[slot], 'unexpected native assignment')
                b(out+i, expected_layers[slot]+PER_CELL*assigned[slot])
        except Exception as error:
            vm.failure = error
            cpu.emu_stop()

    vm.external(EXTERNAL+32, lambda *_: ROWS)
    vm.external(EXTERNAL+48, describe)
    m.hook_add(unicorn.UC_HOOK_CODE, classify, begin=EXTERNAL+64, end=EXTERNAL+64)
    m.hook_add(unicorn.UC_HOOK_CODE, distribute, begin=base+0x1063e9, end=base+0x1063e9)
    config, methods = alloc(32), alloc(64)
    q(config, methods)
    q(config+8, 0xffffffff)
    q(config+16, 1)
    q(methods+24, EXTERNAL+32)
    q(methods+32, EXTERNAL+48)
    q(methods+40, EXTERNAL+64)
    phase, manager, bodies = alloc(512), alloc(256), alloc(8*0xb0)
    q(manager+0x10, bodies)
    d(manager+0x18, 8)
    d(manager+0x34, 5)
    q(manager+0x58, alloc(8*24))
    roster = alloc(32)
    collector, receiver = alloc(160), alloc(48)
    q(collector, receiver)
    q(receiver+0x18, EXTERNAL+80)
    b(collector+8, 1)
    picked = []
    vm.external(EXTERNAL+80, lambda _who, ident, *_: picked.append(ident & 0xffffffff))
    policy, tests, query = alloc(48), alloc(64), alloc(128)
    q(policy, tests)
    q(tests+0x38, EXTERNAL+96)
    q(tests+0x30, EXTERNAL+112)
    vm.external(EXTERNAL+96, lambda _who, _kind, layer, region, *_: int((layer & 255)//PER_CELL==region))
    # No additional filtering by slot or desired membership. Stale
    # returns and duplicates must be visible to the checks below.
    vm.external(EXTERNAL+112, lambda *_: 1)
    q(query+8, policy)
    b(query+0x22, 0xff)
    m.mem_write(query+0x30, struct.pack('<8f', -1.,0.,-1.,0.,1.,2.,1.,0.))

    def visible(region):
        q(query+0x18, region)
        picked.clear()
        call(0x1606300, phase, query, collector)
        return sorted(picked)

    def check_visibility(published):
        for region in range(CELLS):
            expected = sorted(ident for slot,ident in identifiers.items() if published[slot]==region)
            check(visible(region)==expected, f'wrong query result for region {region}')
        check(q(vm.pool+0x18)==vm.scratch, 'scratch state not restored')

    def fill(slot):
        address = bodies+0xb0*slot
        d(address+0x50, identifiers[slot])
        d(address+0x54, 1 if expected_layers[slot]==4 else 10)
        d(address+0x58, 0x10)
        d(address+0x80, slot)
        b(address+0x88, 1)
        x = slot*.02
        m.mem_write(address+0x60, struct.pack('<6f', x+.25,1.5,.25,-.25,x-.25,.5))

    before = dict(vm.blocks)
    call(0x15ffe10, phase, manager, config)
    check(q(phase)==base+0x1c21450 and d(phase+0x18)==ROWS, 'wrong native broadphase')
    check(d(phase+0x1c)&0x3fffffff==32 and q(config+16)==2, 'capacity or configuration refcount')
    layers = [q(q(phase+0x10)+8*i) for i in range(ROWS)]
    check(len(set(layers))==ROWS, 'aliased tree')
    for i, page in enumerate(layers):
        check(vm.blocks[page]==0x1c00, 'unexpected tree page size')
        check(d(page+0x1ae4)==d(original+(i%PER_CELL)*16+4)<<((i//PER_CELL)*PER_CELL), 'bad contact mask')

    def check_roster():
        actual = {}
        for index, page in enumerate(layers):
            for i in range(d(page+0x50)):
                slot = d(q(page+0x48)+16*i+12)&0xffffff
                check(slot in identifiers and slot not in actual, 'absent or duplicate slot')
                check(d(q(phase+0x130)+slot*4)==(i<<5)|index, 'stale reverse index')
                check(d(bodies+0xb0*slot+0x50)==identifiers[slot], 'body id changed')
                actual[slot] = index
        expected = {s:PER_CELL*assigned[s]+expected_layers[s] for s in identifiers}
        check(actual==expected, 'incomplete native roster')
        check(q(vm.pool+0x18)==vm.scratch, 'temporary scratch not released')

    for slot in identifiers:
        d(roster+4*(slot-1), identifiers[slot])
        fill(slot)
    call(0x1600920, phase, roster, len(identifiers), 0)
    check_roster()
    call(0x16076a0, phase, 255)
    check_visibility(assigned)
    # Moving the middle slots also exercises the layer's swap-delete
    # reverse indices. Slot 5 moves through an empty transit region.
    moves = 0
    for slot in (5,1,2,3,4):
        start = assigned[slot]
        for target in (2,1-start,2,start):
            published = assigned.copy()
            assigned[slot] = target
            call(0x1604e00, phase, roster+4*(slot-1), 1, 4)
            check_roster()
            check_visibility(published)   # NOT yet moved for readers
            call(0x16076a0, phase, 255)
            check_visibility(assigned)
            moves += 1
    call(0x16071b0, phase, roster+16, 1)
    gone = identifiers.pop(5)
    call(0x16076a0, phase, 255)
    check_roster()
    check_visibility(assigned)
    identifiers[5] = gone^(1<<24)
    d(roster+16, identifiers[5])
    fill(5)
    assigned[5] = 2
    call(0x1600920, phase, roster+16, 1, 0)
    call(0x16076a0, phase, 255)
    check_roster()
    check_visibility(assigned)
    check(gone not in visible(2), 'old generation survived')
    before.update(verify_rays(vm, phase, bodies, identifiers, assigned, gone))
    call(0x16001d0, phase)
    check(q(config+16)==1 and vm.blocks==before, 'teardown did not restore ownership')
    print(f'streamworld islands: {ROWS} native trees, {moves} transfers checked before and after sync, '
          f'{gone:08X} -> {identifiers[5]:08X}, all allocations released')


def main():
    if len(sys.argv)<2 or not sys.argv[1] or not Path(sys.argv[1]).is_file():
        print('SKIP: pass the supported EDF.dll file as the argument')
        return 77
    image = pefile.PE(sys.argv[1], fast_load=True)
    if image.FILE_HEADER.TimeDateStamp != 0x678ccb46:
        print('SKIP: unsupported EDF.dll')
        return 77
    verify(image)
    return 0


if __name__=='__main__':
    raise SystemExit(main())
