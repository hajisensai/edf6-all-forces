"""The site props table (pylib/streamworld_props.py) and the test range's generator (tools/streamworld_props_gen.py):
the writer's bytes read back by Python and by the plugin's parser (src/streamworld_props_logic.h through
streamworld_props_check --file, when its path is given), the rules refused on both sides, the generator's districts and
scatter. With the game's Root.cpk: real templates out of NW_KITAGUNICITY, their fragments built by the C++ side.
Plain asserts: python tests/streamworld_props_test.py [path of streamworld_props_check.exe]"""
import math
import os
import struct
import subprocess
import sys
import tempfile

import bigmap
import map_pack_index
import sgo
import streamworld_props as swp
import streamworld_props_buildings as bld
import streamworld_props_gen as gen

failures = []
checks = 0


def check(ok, what):
    global checks
    checks += 1
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


CHECKER = sys.argv[1] if len(sys.argv) > 1 else None


def cpp(data: bytes) -> tuple[int, list[str]]:
    """streamworld_props_check --file on `data`: exit code and output lines."""
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, 'T.PROPS')
        with open(p, 'wb') as f:
            f.write(data)
        r = subprocess.run([CHECKER, '--file', p], capture_output=True, text=True)
    return r.returncode, r.stdout.splitlines()


def expected_lines(data: bytes) -> list[str]:
    """What the C++ --file mode prints for a valid table, from the Python reader."""
    t = swp.read(data)
    lines = [f'templates={len(t.templates)} buckets={len(t.buckets)} props={sum(len(v) for v in t.buckets.values())}']
    for tp in t.templates:
        r = swp.resources(tp)
        hull = sum(struct.unpack('<f', struct.pack('<f', c))[0] for v in tp.hull for c in v)
        lines.append(f'template {tp.name} parts={len(tp.parts)} sgo={len(tp.sgo)} '
                     f'structure={len(tp.structure)}/{len(tp.parts) if tp.structure else 0} needs={len(r["mb"]) + len(r["hkt"])} fragment=1 '
                     f'hull={len(tp.hull)}/{hull:.3f}')
    for k in sorted(t.buckets):
        lines.append(f'bucket {k[0]} {k[1]} ' + ' '.join(str(p.id) for p in t.buckets[k]))
    props = list(t.props())
    for i, f in enumerate(t.fars):
        ids = [p.id for p in props if p.far == i]
        b = swp.block_of(f.x, f.z)
        lines.append(f'far {i} {b[0]} {b[1]} {t.templates[f.template].name} {len(ids)} ' + ' '.join(str(n) for n in ids))
    return lines


def record() -> bytes:
    r = bytearray(swp.RECORD)
    struct.pack_into('<3f', r, 0x10, 0.0, 90.0, 0.0)
    r[0x20] = 3
    return bytes(r)


def part(model: str, hkt: str = '', v3=True) -> swp.Part:
    names = [''] * 6
    names[swp.P_MDB] = f'{model}.mdb'
    names[swp.P_HKT] = hkt
    names[swp.P_LOD1] = f'{model}_lod.mdb'
    return swp.Part(kind=2, names=tuple(names), v3=(0.0, 0.0, 16.0) if v3 else None, v4=(1.0, 1.0, 1.0, 0.0))


BOX = tuple((x, y, z) for y in (0.0, 12.0) for x, z in ((-4.0, -3.0), (4.0, -3.0), (4.0, 3.0), (-4.0, 3.0)))


def template(name: str, models: list[str], gr: str = '', sgo: bytes = b'SGO\0' + bytes(28), hull=BOX) -> swp.Template:
    return swp.Template(name=name, def_name=f'{name}.mosb', def_type=1, durability=300.0, record=record(),
                        entry_names=(f'{gr}.mdb' if gr else '', f'{gr}.hkt' if gr else '', ''), entry_c=1000.0,
                        parts=tuple(part(m, f'{m}.hkt') for m in models), sgo=sgo, hull=hull)


TEMPLATES = [template('a_tower', ['tw_main', 'tw_top'], 'tw_gr'), template('b_shop', ['sh_main'], hull=()),
             template('c_block', ['bl_main', 'bl_side', 'tw_top'], 'bl_gr')]
PROPS = [swp.Prop(5, 100.0, 0.0, 100.0, 0.5, 0), swp.Prop(2, 200.0, 1.5, 300.0, -1.0, 1),
         swp.Prop(9, -10.0, 0.0, 5.0, 3.1, 2), swp.Prop(7, 1500.0, 0.0, -20.0, 0.0, 1), swp.Prop(3, 1600.0, -2.0, -900.0, 0.0, 0)]

# --- the format, Python both ways ---
data = swp.write(TEMPLATES, PROPS)
table = swp.read(data)
check(swp.problems(data) == [], 'the written table has no problems')
check(table.templates == tuple(TEMPLATES), 'the templates read back equal')
check(sorted(table.buckets) == [(-1, 0), (0, 0), (1, -1)], 'buckets by block (negative x in block -1)')
check([p.id for p in table.buckets[(0, 0)]] == [2, 5] and [p.id for p in table.buckets[(1, -1)]] == [3, 7], 'a bucket by id')
check(sorted(table.props(), key=lambda p: p.id) == sorted(
    [swp.Prop(p.id, p.x, p.dy, p.z, struct.unpack('<f', struct.pack('<f', p.yaw))[0], p.template) for p in PROPS],
    key=lambda p: p.id), 'the props read back (yaw as f32)')
check(swp.resources(TEMPLATES[0]) == {'mb': ['tw_main.mdb', 'tw_main_lod.mdb', 'tw_top.mdb', 'tw_top_lod.mdb', 'tw_gr.mdb'],
                                       'hkt': ['tw_main.hkt', 'tw_top.hkt', 'tw_gr.hkt']},
      'resources: the parts\' models and LODs, the _gr; the collision keys')


def refused(fn, what):
    try:
        fn()
    except ValueError:
        check(True, what)
    else:
        check(False, what)


refused(lambda: swp.write(TEMPLATES, PROPS + [swp.Prop(5, 0.0, 0.0, 0.0, 0.0, 0)]), 'write refuses an id twice')
refused(lambda: swp.write(TEMPLATES, [swp.Prop(1, 0.0, 0.0, 0.0, 0.0, 3)]), 'write refuses a template past the table')
refused(lambda: swp.write(TEMPLATES, [swp.Prop(1, 0.0, 0.0, 0.0, 4.0, 0)]), 'write refuses a yaw past pi')
refused(lambda: swp.write(TEMPLATES, [swp.Prop(1, 0.0, 0.0, 0.0, 0.0, 0, 2.0)]), 'write refuses scale 2')
refused(lambda: swp.write([TEMPLATES[0], TEMPLATES[0]], []), 'write refuses two templates with one name')
refused(lambda: swp.write([template('bad name', ['x'])], []), 'write refuses a name with a space')
refused(lambda: swp.write([swp.Template(**{**TEMPLATES[0].__dict__, 'def_name': 'x.mdx'})], []), 'write refuses a .mdx def')
check(swp.problems(swp.write([template('no_gr', ['plain'])], [swp.Prop(1, 0.0, 0.0, 0.0, 0.0, 0)])) == [],
      'a template without a _gr ground (no entry names) is valid')
refused(lambda: swp.write([template('h2', ['x'], hull=BOX[:2])], []), 'write refuses a hull of 2 points')
refused(lambda: swp.write([template('h17', ['x'], hull=BOX * 3)], []), 'write refuses 17+ hull points')
refused(lambda: swp.write([template('hfar', ['x'], hull=((0.0, 0.0, 0.0), (2000.0, 0.0, 0.0), (0.0, 0.0, 1.0)))], []),
        'write refuses a hull point past 1000 m')
check(swp.read(swp.write([template('h16', ['x'], hull=BOX * 2)], [])).templates[0].hull == BOX * 2, '16 hull points read back')
check(struct.unpack_from('<I', data, swp.HEAD.size + 24)[0] == 8 and struct.unpack_from('<I', data, 4)[0] == 7,
      'version 7; the hull count at the template header +24')
for old in (2, 3, 4, 5):
    v2 = bytearray(data)
    v2[4:8] = struct.pack('<I', old)
    check(swp.problems(bytes(v2)) != [], f'read refuses version {old} (v5: no part rotation, v4: the parts\' offsets misread, v3: no structure, v2: no far groups)')
refused(lambda: swp.write(TEMPLATES, [swp.Prop(1 << 63 | 5, 0.0, 0.0, 0.0, 0.0, 0)]), 'write refuses an id with its top bit set')

# --- a storey structure (§9) ---
def storeys(n, kind=0, edit=0):
    sts = [((-5.0, 4.0 * k, -5.0), (5.0, 4.0 * k + 4, 5.0), (0.0, 4.0 * k + 2, 0.0), 100.0) for k in range(n)]
    cs = [((0.0, 4.0 * k + 4, 0.0), [(-5.0, -5.0), (5.0, -5.0), (5.0, 5.0), (-5.0, 5.0)], 100.0) for k in range(n - 1)]
    blob = bytearray(swp.storey_structure(sts, cs, [kind] * n))
    if edit == 1:      # contact 0 upside down
        struct.pack_into('<I', blob, 16 + n * swp.S_PART.size + 24, 2)
    return bytes(blob)


def tower(n, blob=None, kind=0):
    return swp.Template(name='gen_tower', def_name='gen_tower.mosb', def_type=1, durability=300.0, record=record(),
                        entry_names=('', '', ''), entry_c=1000.0, sgo=b'SGO\0' + bytes(28),
                        parts=tuple(swp.Part(kind, ('s.hkt', 's_hk.mdb', 's_hk.hkt', 's.mdb', '', '')) for _ in range(n)),
                        structure=storeys(n, kind) if blob is None else blob)


sdata = swp.write([tower(6)], [swp.Prop(11, 10.0, 0.0, 10.0, 0.0, 0)])
check(swp.problems(sdata) == [] and swp.read(sdata).templates[0].structure == storeys(6), 'a 6-storey structure reads back')
check(struct.unpack_from('<I', sdata, swp.HEAD.size + 28)[0] == len(storeys(6)), 'its size at the template header +28')
refused(lambda: swp.write([tower(6, storeys(5))], []), 'write refuses a structure of other parts than the template')
refused(lambda: swp.write([tower(4, storeys(4, edit=1))], []), 'write refuses a contact that is not k carrying k + 1')
refused(lambda: swp.write([tower(4, storeys(4, kind=2), kind=0)], []), 'write refuses a mode not the part kind')
refused(lambda: swp.write([tower(4, storeys(4, kind=2), kind=2)], []), 'write refuses a type-2 storey (not a shell)')
refused(lambda: swp.write([tower(4, storeys(4) + b'\0')], []), 'write refuses a byte past the model')
if CHECKER:
    rc, out = cpp(sdata)
    check(rc == 0 and out == expected_lines(sdata), 'C++ reads the structure the same (its size, its 6 parts)')
    if out != expected_lines(sdata):
        print('  C++:   ', out, '\n  Python:', expected_lines(sdata))

# --- far groups (§8) ---
FAR_T = swp.Template(name='far_a', def_name='far_a.mosb', def_type=1, durability=1000.0, record=record(),
                     entry_names=('', '', ''), entry_c=0.0, parts=(part('far_a'),), sgo=b'SGO\0' + bytes(28))
FT = [*TEMPLATES, FAR_T]
FI = len(TEMPLATES)
# two groups given out of block order: group 0 in block (1, -1), group 1 in (0, 0)
FARS = [swp.Far(1600.0, 0.0, -500.0, 0.25, FI), swp.Far(150.0, 0.0, 200.0, 0.0, FI)]
FPROPS = [swp.Prop(**{**p.__dict__, 'far': {5: 1, 2: 1, 3: 0}.get(p.id, -1)}) for p in PROPS]
fdata = swp.write(FT, FPROPS, FARS)
ft = swp.read(fdata)
check(swp.problems(fdata) == [] and ft.fars == (FARS[1], FARS[0]), 'far groups written by block (renumbered)')
check({p.id: p.far for p in ft.props()} == {5: 0, 2: 0, 3: 1, 7: -1, 9: -1}, 'the members follow their group')
check(struct.unpack_from('<I', fdata, 24)[0] == 2 and len(fdata) == len(swp.write(FT, PROPS)) + 2 * swp.FAR.size - 0,
      'the header counts the groups, 40 bytes each')


def far_refused(edit, what):
    t, ps, fs = list(FT), list(FPROPS), list(FARS)
    edit(t, ps, fs)
    refused(lambda: swp.write(t, ps, fs), what)


far_refused(lambda t, ps, fs: t.__setitem__(FI, swp.Template(**{**FAR_T.__dict__, 'hull': BOX})), 'write refuses a far template with a hull')
far_refused(lambda t, ps, fs: t.__setitem__(FI, swp.Template(**{**FAR_T.__dict__, 'stems': ((0.0, 0.0, 0.3),)})), 'write refuses a far template with trunks')
far_refused(lambda t, ps, fs: t.__setitem__(FI, swp.Template(**{**FAR_T.__dict__, 'parts': (part('far_a', 'far_a.hkt'),)})),
            'write refuses a far template with collision')
far_refused(lambda t, ps, fs: t.__setitem__(FI, swp.Template(**{**FAR_T.__dict__, 'entry_names': ('g.mdb', '', '')})),
            'write refuses a far template with a _gr ground')
far_refused(lambda t, ps, fs: fs.append(swp.Far(0.0, 0.0, 0.0, 0.0, FI)), 'write refuses a far group with no members')
far_refused(lambda t, ps, fs: fs.__setitem__(1, swp.Far(900.0, 0.0, 1500.0, 0.0, FI)), 'write refuses a group outside its members\' block')
far_refused(lambda t, ps, fs: fs.__setitem__(1, swp.Far(150.0, 0.0, 200.0, 0.0, 0)), 'write refuses a group on a prop\'s template')
far_refused(lambda t, ps, fs: ps.__setitem__(0, swp.Prop(**{**ps[0].__dict__, 'far': 7})), 'write refuses a prop naming no group')
fb = bytearray(fdata)
struct.pack_into('<I', fb, len(fdata) - swp.FAR.size + 32, 5)
check(swp.problems(bytes(fb)) != [], 'read refuses a member count that is not the props naming the group')

broken = bytearray(data)
broken[len(data) - swp.PROP.size + 8:len(data) - swp.PROP.size + 16] = struct.pack('<d', 5000.0)
check(swp.problems(bytes(broken)) != [], 'read refuses a prop moved out of its bucket\'s block')
check(swp.problems(data + b'\0') != [], 'read refuses a byte past the counts')

# --- the plugin's parser on the same bytes ---
if CHECKER:
    rc, out = cpp(data)
    check(rc == 0 and out == expected_lines(data), 'C++ reads the Python bytes the same (templates, needs, buckets, ids)')
    if out != expected_lines(data):
        print('  C++:   ', out)
        print('  Python:', expected_lines(data))
    rc, out = cpp(bytes(broken))
    check(rc == 1 and out and out[0].startswith('refused:'), 'C++ refuses the moved prop too')
    check(cpp(swp.write(TEMPLATES, []))[0] == 0, 'C++ reads a table without props')
    rc, out = cpp(fdata)
    check(rc == 0 and out == expected_lines(fdata), 'C++ reads the far groups the same (block, template, members)')
    if out != expected_lines(fdata):
        print('  C++:   ', out)
        print('  Python:', expected_lines(fdata))
    check(cpp(bytes(fb))[0] == 1, 'C++ refuses the wrong member count too')
else:
    print('streamworld_props: no checker path given, the C++ comparison skipped')

# --- the generator, without the game ---
fake = [template(f't{i}', [f'm{i}_a', f'm{i}_b', 'shared_x' if i in (1, 4) else f'm{i}_c'], f'g{i}') for i in range(8)]
ds = gen.districts(fake, 3)
check(sorted(i for d in ds for i in d) == list(range(8)), 'every template in exactly one district')
check(any(1 in d and 4 in d for d in ds), 'templates sharing a model in one district')
props = gen.scatter(ds, 300, 7)
check(props == gen.scatter(ds, 300, 7) and props != gen.scatter(ds, 300, 8), 'the scatter is the seed\'s alone')
check([p.id for p in props] == list(range(1, 301)), 'ids 1..count')
check(all(not (x0 + gen.JITTER < p.x < x1 - gen.JITTER and z0 + gen.JITTER < p.z < z1 - gen.JITTER)
          for p in props for x0, z0, x1, z1 in gen.CLEAR), 'nothing inside the runway / spawn clearings')
check(min(math.hypot(a.x - b.x, a.z - b.z) for i, a in enumerate(props) for b in props[i + 1:]) >= gen.CELL - 2 * gen.JITTER - 1e-6,
      'props at least a cell less the jitter apart')
check(swp.problems(swp.write(fake, props)) == [], 'the scatter writes a valid table')
gts = list(fake)
far_of = []
for d_, members_ in enumerate(ds):
    far_of.append(len(gts))
    gts.append(gen.far_template(fake[members_[0]], d_))
gps, gfs = gen.far_groups(ds, props, far_of)
check(all(t.hull == () and t.entry_names == ('', '', '') and len(t.parts) == 1 and len(swp.resources(t)['mb']) == 1
          and swp.resources(t)['hkt'] == [] for t in gts[len(fake):]), 'a district\'s far template: one model, nothing else')
check(swp.resources(gts[len(fake)])['mb'][0] in swp.resources(fake[ds[0][0]])['mb'], 'its model one its district already asks for')
check(all((p.far == -1) == (p.id % gen.FAR_LONE == 0) for p in gps), 'every FAR_LONE-th prop lone, the rest grouped')
check(all(swp.block_of(gfs[p.far].x, gfs[p.far].z) == swp.block_of(p.x, p.z) for p in gps if p.far != -1),
      'a group in its members\' block')
check(max(math.hypot(a.x - b.x, a.z - b.z) for a in gps for b in gps if a.far == b.far != -1) <= gen.FAR_CELL * math.sqrt(2),
      'a group within one cell')
gdata = swp.write(gts, gps, gfs)
check(swp.problems(gdata) == [] and len(swp.read(gdata).fars) == len(gfs) > 0, 'the generator\'s far table is valid')
if CHECKER:
    rc, out = cpp(gdata)
    check(rc == 0 and out == expected_lines(gdata), 'C++ reads the generator\'s far table the same')
check(gen._stems(TEMPLATES[0]) == ['tw_gr', 'tw_main', 'tw_main_lod', 'tw_top', 'tw_top_lod'] and
      gen._collided(TEMPLATES[0]) == {'tw_gr', 'tw_main', 'tw_top'}, 'cut stems: LODs bodiless, the _gr its own')
check(map_pack_index.fold('ktg_yy_TVTower.mdb') == 'ktg_yy_tvtower.mdb' and
      map_pack_index.answers([('mb', 'ktg_yy_TVTower.mdb')], 'mb', 'ktg_yy_tvtower.mdb'), 'index names match case-folded')

# --- a part's vec3 (its offset in the building's frame) and vec4 out of a stock map: their offsets count from the part's
# start, as its names' do (the Preload's constructor 0x157580: +0x10 at the part's base, +0xC the same) ---
def stock_map(vec3, vec4, rot, mode) -> bigmap.Marc:
    """A map of one `.mosb` record of one part, its rotation and two vectors one after the other with others' behind them."""
    mapb = bytearray(0x100)
    mapb[:4] = b'MAPB'
    for at, v in ((4, 2), (0x18, 0x30), (0x1C, 1), (0x20, 0x80), (0x24, 1), (0x30, 1), (0x3C, 0xD0 - 0x3C), (0x80, 0x30 - 0x80)):
        struct.pack_into('<i', mapb, at, v)
    mapb[0xD0:0xD0 + 14] = 'a.mosb\0'.encode('utf-16le')
    entry, ref, p, near = 0x60, 0x80, 0x90, 0xD0
    mapo = bytearray(0x140)
    mapo[:4] = b'MAPO'
    struct.pack_into('<2i', mapo, 8, entry, 1)
    struct.pack_into('<2i', mapo, entry + 4, ref - entry, 1)
    struct.pack_into('<i', mapo, ref, p - ref)
    struct.pack_into('<2i', mapo, p + 0xC, near - p, near + 12 - p)
    struct.pack_into('<11f', mapo, near, *vec3, *vec4, 16.0, 17.0, 18.0, 19.0)
    struct.pack_into('<i', mapo, p + 8, 0x120 - p if rot else 0)
    struct.pack_into('<4f', mapo, 0x120, *(rot or (9.0,) * 4))
    struct.pack_into('<i', mapo, p + 0x38, mode)
    return bigmap.Marc(1, [('map.mapb', bytes(mapb)), ('map.mapo', bytes(mapo))])


got = swp.template_of(stock_map((1.0, 2.0, 3.0), (4.0, 5.0, 6.0, 7.0), (0.0, 1.0, 0.0, 0.0), 6), 0, 'one').parts[0]
check(got.rot == (0.0, 1.0, 0.0, 0.0) and got.mode == 6, f'a stock part\'s rotation (+8, 0x157DB8) and +0x38 (0x157ED5) come along: {got}')
got = swp.Part(**{**got.__dict__, 'names': ('', '', '', 'a_main.mdb', '', '')})
turned_t = swp.Template(**{**template('t', ['a_main']).__dict__, 'parts': (got,)})
back = swp.read(swp.write([turned_t], [swp.Prop(1, 0.0, 0.0, 0.0, 0.0, 0)])).templates[0]
check(back == turned_t, f'a turned part written and read back: {back.parts}')
refused(lambda: swp.write([swp.Template(**{**turned_t.__dict__, 'parts': (swp.Part(**{**got.__dict__, 'rot': (0.0, 1.0, 0.0, 1.0)}),)})], []),
        'write refuses a rotation that is no unit quaternion')
box = gen.hull(swp.Template(**{**turned_t.__dict__, 'entry_names': ('', '', ''), 'parts': (swp.Part(**{**got.__dict__, 'rot': (0.0, math.sqrt(0.5), 0.0, math.sqrt(0.5))}),)}),
               lambda name: ((0.0, 10.0), (0.0, 5.0), (0.0, 2.0)))
check(all(abs(a - b) < 1e-6 for a, b in zip(box[0] + box[6], (1.0, 0.0, -7.0, 3.0, 7.0, 3.0))), f'the hull takes a turned part turned (x to -z), then its offset: {box}')
got = swp.template_of(stock_map((1.0, 2.0, 3.0), (4.0, 5.0, 6.0, 7.0), None, 0), 0, 'one').parts[0]
check(got.rot is None and got.mode == 0, 'an unturned one: none')
check(got.v3 == (1.0, 2.0, 3.0) and got.v4 == (4.0, 5.0, 6.0, 7.0), f'a stock part\'s vec3 / vec4 are at the part\'s start plus their offsets: {got.v3} {got.v4}')

# --- the real buildings' table (tools/worldmap_buildings.py) as props ---
donor_t = template('donor', ['dn_main'], 'dn_gr', hull=())
donor_t = swp.Template(**{**donor_t.__dict__, 'parts': (swp.Part(**{**donor_t.parts[0].__dict__, 'kind': 0, 'rot': (0.0, 1.0, 0.0, 0.0), 'mode': 6}),)})   # the stock donor's kind: a type-0 shell


def building_row(stem, slabs, w=10.0, d=8.0, storey=3.0):
    """A JSON v3 model row: a part a slab (names, y range) and, from two slabs, the storeys / contacts."""
    parts = [{'mdb': f'{stem}_s{k}.mdb', 'hkt': f'{stem}_s{k}.hkt', 'hk_mdb': f'{stem}_s{k}_hk.mdb',
              'hk_hkt': f'{stem}_s{k}_hk.hkt', 'y0': k * storey, 'y1': (k + 1) * storey} for k in range(slabs)]
    st = {'storeys': [{'lo': [-w / 2, k * storey, -d / 2], 'hi': [w / 2, (k + 1) * storey, d / 2],
                       'centre': [0.0, (k + 0.5) * storey, 0.0], 'mass': w * d * storey} for k in range(slabs)],
          'contacts': [{'spot': [0.0, (k + 1) * storey, 0.0], 'poly': [[-w / 2, -d / 2], [w / 2, -d / 2], [w / 2, d / 2], [-w / 2, d / 2]],
                        'area': w * d} for k in range(slabs - 1)]}
    return {'pack': 'P', 'lod': '', 'parts': parts, 'structure': st if slabs > 1 else None,
            'size': [w, slabs * storey, d]}


site = {'format': bld.FORMAT, 'version': bld.VERSION, 'block_m': 1024.0, 'packs': ['P'],
        'models': {'bm_0': building_row('bm_0', 3, 10.0), 'bm_1': building_row('bm_1', 1, 11.0),
                   'bm_2': building_row('bm_2', 2, 12.0)},
        'blocks': [{'cx': 0, 'cz': -1, 'objects': [
            {'id': '00000000000000a1', 'model': 'bm_0', 'pos': [10.0, 5.0, -20.0], 'yaw_deg': 90.0, 'dy': 1.25, 'durability': 500.0},
            {'id': '7fffffff00000002', 'model': 'bm_1', 'pos': [30.0, 0.0, -40.0], 'yaw_deg': -270.0, 'dy': 0.0, 'durability': 600.0},
            {'id': '00000000000000a3', 'model': 'bm_0', 'pos': [50.0, 0.0, -60.0], 'yaw_deg': 180.0, 'dy': 0.0, 'durability': 500.0},
            {'id': '00000000000000a4', 'model': 'bm_0', 'pos': [70.0, 0.0, -80.0], 'yaw_deg': 0.0, 'dy': 0.0, 'durability': 700.0}]},
                   {'cx': -1, 'cz': 0, 'objects': [
            {'id': '00000000000000b1', 'model': 'bm_2', 'pos': [-5.0, 0.0, 5.0], 'yaw_deg': 359.0, 'dy': 0.0, 'durability': 800.0}]}]}
small_t = swp.Template(**{**donor_t.__dict__, 'def_type': bld.SMALL_TYPES[0], 'sgo': donor_t.sgo + b'small'})
donors = bld.Donors(donor_t, small_t)
wood = {**site, 'models': {k: {**m, 'small': True, 'trunks': [[1.0, -2.0, 0.3], [0.5, 4.0, 0.25]]} for k, m in site['models'].items()}}
check(all(t.def_type == small_t.def_type and t.sgo == small_t.sgo for t in bld.convert(wood, donors)[0]), 'a small object\'s row: the small donor\'s type and SGO')
wts, wps, _ = bld.convert(wood, donors)
back = swp.read(swp.write(wts, wps)).templates
check(all([[round(v, 5) for v in s] for s in t.stems] == [[1.0, -2.0, 0.3], [0.5, 4.0, 0.25]] for t in back) and all(t.structure == w.structure for t, w in zip(back, wts)),
      'its trunks are in the table')
check(not any(t.stems for t in bld.convert(site, donors)[0]), 'a building has none')
refused(lambda: bld.convert({**site, 'models': {k: {**m, 'small': True} for k, m in site['models'].items()}}, donors), 'convert refuses a small object without trunks')
refused(lambda: swp.write([swp.Template(**{**TEMPLATES[0].__dict__, 'stems': ((0.0, 0.0, 0.0),)})], []), 'write refuses a trunk of no width')
bts, bps, bfs = bld.convert(site, donors)
check(all(t.def_type == donor_t.def_type for t in bts), 'a building\'s row: the building donor\'s type')
check([t.name for t in bts] == ['bm_0', 'bm_1', 'bm_0.d2', 'bm_2'], 'a template per (model, durability), names unique')
check(all(t.entry_names == ('', '', '') and t.sgo == donor_t.sgo and t.record == donor_t.record for t in bts),
      'no _gr, the donor\'s SGO and record')
check([len(t.parts) for t in bts] == [3, 1, 3, 2], 'a part a slab')
check([bool(t.structure) for t in bts] == [True, False, True, True], 'a structure from two slabs, none for one')
check(all(swp.structure_problems(t.structure, t.parts) == [] for t in bts if t.structure), 'the structures are valid')
check(all(p.v3 == (0.0, 0.0, 0.0) and p.v4 == donor_t.parts[0].v4 and not p.names[swp.P_LOD1] and not p.names[swp.P_LOD2] for t in bts for p in t.parts),
      'every slab stands where its mesh has it, whatever the donor\'s offset; the donor\'s v4 kept, no LOD')
check(swp.resources(bts[0]) == {'mb': [f'bm_0_s{k}{h}.mdb' for k in range(3) for h in ('', '_hk')],
                                'hkt': [f'bm_0_s{k}{h}.hkt' for k in range(3) for h in ('', '_hk')]}
      or sorted(swp.resources(bts[0])['mb']) == sorted(f'bm_0_s{k}{h}.mdb' for k in range(3) for h in ('', '_hk')),
      'each part names its slab\'s model, key and _hk debris pair')
check(bts[1].hull[2] == (5.5, 0.0, 4.0) and bts[1].hull[4][1] == 3.0, 'the hull the size box round the origin')
check([p.id for p in bps] == [0xa1, 0x7fffffff00000002, 0xa3, 0xa4, 0xb1] and all(p.id < swp.ID_TOP for p in bps),
      'ids the hex, the top bit clear')
refused(lambda: bld.convert({**site, 'models': {**site['models'], 'bm_0': {**site['models']['bm_0'], 'lod': 'bm_0_lod.mdb'}}}, donors),
        'convert refuses a LOD on a slab model')
refused(lambda: bld.convert({**site, 'models': {**site['models'], 'bm_0': {**site['models']['bm_0'], 'structure': None}}}, donors),
        'convert refuses a many-slab model without structure')
refused(lambda: bld.convert({**site, 'version': 2}, donors), 'convert refuses an older table')
check(abs(bps[0].yaw - math.pi / 2) < 1e-9 and abs(bps[1].yaw - math.pi / 2) < 1e-9 and abs(abs(bps[2].yaw) - math.pi) < 1e-9
      and abs(bps[4].yaw + math.radians(1)) < 1e-9, 'yaw in radians, wrapped into [-pi, pi]')
check([p.dy for p in bps] == [1.25, 0.0, 0.0, 0.0, 0.0], 'dy the object\'s own')
bdata = swp.write(bts, bps)
check(swp.problems(bdata) == [] and sorted(swp.read(bdata).buckets) == [(-1, 0), (0, -1)], 'a valid table, by block')
refused(lambda: bld.convert({**site, 'block_m': 512}, donors), 'convert refuses another block size')
cap = bld.capacity(bts, bps)
check(cap[1].startswith('  block (0, -1): 4 props, 3 templates, 0 far groups, 4 props with none'), 'capacity per block')
check(bfs == [], 'no far list: no far groups')
far_site = {**site, 'models': {**site['models'], 'fm_0': {'pack': 'P', 'mdb': 'fm_0.mdb', 'lod': '', 'hkt': ''}},
            'far': [{'id': 'f1', 'model': 'fm_0', 'pos': [40.0, 0.0, -50.0], 'yaw_deg': 0.0, 'dy': 0.0,
                     'members': ['00000000000000a1', '7fffffff00000002', '00000000000000a3']}]}
fts, fps, ffs = bld.convert(far_site, donors)
check(len(fts) == len(bts) + 1 and fts[-1].name == 'fm_0' and swp.resources(fts[-1]) == {'mb': ['fm_0.mdb'], 'hkt': []}
      and fts[-1].hull == () and fts[-1].entry_names == ('', '', ''), 'a far model: a template of the model alone')
check([(p.v3, p.rot, p.mode) for t in fts for p in t.parts] == [((0.0, 0.0, 0.0), None, 0) for t in fts for p in t.parts],
      'our parts are not turned nor layered as the donor\'s was')
check([p.v3 for p in fts[-1].parts] == [(0.0, 0.0, 0.0)], 'a far model stands at its group\'s place, whatever the donor part\'s offset')
check([p.far for p in fps] == [0, 0, 0, -1, -1] and ffs == [swp.Far(40.0, 0.0, -50.0, 0.0, len(bts))], 'the group and its members')
fdata2 = swp.write(fts, fps, ffs)
check(swp.problems(fdata2) == [], 'the converted far table is valid')
check(bld.capacity(fts, fps, ffs)[1].startswith('  block (0, -1): 4 props, 3 templates, 1 far groups, 1 props with none'),
      'capacity counts the far groups')
refused(lambda: bld.convert({**far_site, 'models': {**far_site['models'], 'fm_0': {'mdb': 'fm_0.mdb', 'hkt': 'fm_0.hkt'}}}, donors),
        'convert refuses a far model with collision')
refused(lambda: bld.convert({**far_site, 'far': far_site['far'] * 2}, donors), 'convert refuses a member in two groups')
refused(lambda: bld.convert({**far_site, 'far': [{**far_site['far'][0], 'members': ['ab']}]}, donors),
        'convert refuses a member that is no object')
if CHECKER:
    rc, out = cpp(bdata)
    check(rc == 0 and out == expected_lines(bdata), 'C++ reads the converted table the same')
    rc, out = cpp(fdata2)
    check(rc == 0 and out == expected_lines(fdata2), 'C++ reads the converted far table the same')

# --- real templates (Root.cpk) ---
import gamedir  # noqa: E402

game = gamedir.find()
if game is None:
    print('streamworld_props: no game here, the stock templates skipped')
else:
    real = gen.templates(game)
    dn, sm = bld.donor(game)
    check(len(dn.parts) == 1 and dn.def_name.lower().endswith('.mosb') and dn.parts[0].kind == 0, f'the buildings\' donor: {dn.def_name}, its shell')
    # The def type picks the collision layer (EDF.dll 0x157BD3: 1 = a building, layer 15; 2, 4, 5, 6 = small objects, layer
    # 20, which debris (24) and layers 2, 3, 4, 9, 21 pass through) and the SGO the sounds and effects.
    check(dn.def_type == 1 and sgo.plain(sgo.read(dn.sgo)[1]['Type']) == 'ビル', f'the buildings\' donor is a building: type {dn.def_type}')
    check(len(sm.parts) == 1 and sm.def_type in bld.SMALL_TYPES, f'the trees\' donor: {sm.def_name}, a small object')
    turned = sum(p.rot is not None and abs(p.rot[3]) < 0.999 for t in real for p in t.parts)
    check(turned > 0, f'{turned} of the stock templates\' parts are turned: they are what +8 is carried for')
    check(len(real) == len(gen.TEMPLATES) and all(1 <= len(t.parts) <= swp.MOST_PARTS for t in real),
          f'{len(real)} stock templates, 1..{swp.MOST_PARTS} parts each')
    check(all(t.sgo[:4] == b'SGO\0' and t.entry_names[0] for t in real), 'each has its SGO and a _gr ground')
    rdata = swp.write(real, gen.scatter(gen.districts(real), 120, 1))
    check(swp.read(rdata).templates == tuple(real), 'the stock templates read back equal')
    rds = gen.districts(real)
    rts = list(real) + [gen.far_template(real[m[0]], d_) for d_, m in enumerate(rds)]
    rps, rfs = gen.far_groups(rds, gen.scatter(rds, 120, 1), list(range(len(real), len(rts))))
    rfdata = swp.write(rts, rps, rfs)
    check(swp.problems(rfdata) == [], 'the stock far templates (a root part\'s model alone) make a valid table')
    if CHECKER:
        rc, out = cpp(rdata)
        check(rc == 0 and out == expected_lines(rdata), 'C++ reads them and builds every template\'s fragment')
        rc, out = cpp(rfdata)
        check(rc == 0 and out == expected_lines(rfdata), 'C++ reads the stock far groups and builds their fragments')

print(f'streamworld_props: {checks} checks, {len(failures)} failed')
sys.exit(1 if failures else 0)
