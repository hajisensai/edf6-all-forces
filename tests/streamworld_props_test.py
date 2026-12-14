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

import map_pack_index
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
        lines.append(f'template {tp.name} parts={len(tp.parts)} sgo={len(tp.sgo)} needs={len(r["mb"]) + len(r["hkt"])} fragment=1 '
                     f'hull={len(tp.hull)}/{hull:.3f}')
    for k in sorted(t.buckets):
        lines.append(f'bucket {k[0]} {k[1]} ' + ' '.join(str(p.id) for p in t.buckets[k]))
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
check(struct.unpack_from('<I', data, swp.HEAD.size + 24)[0] == 8 and struct.unpack_from('<I', data, 4)[0] == 2,
      'version 2; the hull count at the template header +24')
v1 = bytearray(data)
v1[4:8] = struct.pack('<I', 1)
check(swp.problems(bytes(v1)) != [], 'read refuses version 1')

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
check(gen._stems(TEMPLATES[0]) == ['tw_gr', 'tw_main', 'tw_main_lod', 'tw_top', 'tw_top_lod'] and
      gen._collided(TEMPLATES[0]) == {'tw_gr', 'tw_main', 'tw_top'}, 'cut stems: LODs bodiless, the _gr its own')
check(map_pack_index.fold('ktg_yy_TVTower.mdb') == 'ktg_yy_tvtower.mdb' and
      map_pack_index.answers([('mb', 'ktg_yy_TVTower.mdb')], 'mb', 'ktg_yy_tvtower.mdb'), 'index names match case-folded')

# --- the real buildings' table (tools/worldmap_buildings.py) as props ---
donor_t = template('donor', ['dn_main'], 'dn_gr', hull=())
site = {'format': bld.FORMAT, 'block_m': 1024.0, 'packs': ['P'],
        'models': {f'bm_{i}': {'pack': 'P', 'mdb': f'bm_{i}.mdb', 'lod': f'bm_{i}_lod.mdb', 'hkt': f'bm_{i}.hkt',
                               'size': [10.0 + i, 20.0, 8.0]} for i in range(3)},
        'blocks': [{'cx': 0, 'cz': -1, 'objects': [
            {'id': '00000000000000a1', 'model': 'bm_0', 'pos': [10.0, 5.0, -20.0], 'yaw_deg': 90.0, 'durability': 500.0},
            {'id': 'ffffffff00000002', 'model': 'bm_1', 'pos': [30.0, 0.0, -40.0], 'yaw_deg': -270.0, 'durability': 600.0},
            {'id': '00000000000000a3', 'model': 'bm_0', 'pos': [50.0, 0.0, -60.0], 'yaw_deg': 180.0, 'durability': 500.0},
            {'id': '00000000000000a4', 'model': 'bm_0', 'pos': [70.0, 0.0, -80.0], 'yaw_deg': 0.0, 'durability': 700.0}]},
                   {'cx': -1, 'cz': 0, 'objects': [
            {'id': '00000000000000b1', 'model': 'bm_2', 'pos': [-5.0, 0.0, 5.0], 'yaw_deg': 359.0, 'durability': 800.0}]}]}
bts, bps = bld.convert(site, donor_t)
check([t.name for t in bts] == ['bm_0', 'bm_1', 'bm_0.d2', 'bm_2'], 'a template per (model, durability), names unique')
check(all(t.entry_names == ('', '', '') and len(t.parts) == 1 and t.sgo == donor_t.sgo and t.record == donor_t.record
          for t in bts), 'no _gr, one part, the donor\'s SGO and record')
check(swp.resources(bts[0]) == {'mb': ['bm_0.mdb', 'bm_0_lod.mdb'], 'hkt': ['bm_0.hkt']}, 'the part names the model, LOD, key')
check(bts[1].hull[2] == (5.5, 0.0, 4.0) and bts[1].hull[4][1] == 20.0, 'the hull the size box round the origin')
check([p.id for p in bps] == [0xa1, 0xffffffff00000002, 0xa3, 0xa4, 0xb1], 'ids the hex')
check(abs(bps[0].yaw - math.pi / 2) < 1e-9 and abs(bps[1].yaw - math.pi / 2) < 1e-9 and abs(abs(bps[2].yaw) - math.pi) < 1e-9
      and abs(bps[4].yaw + math.radians(1)) < 1e-9, 'yaw in radians, wrapped into [-pi, pi]')
check(all(p.dy == 0.0 for p in bps), 'dy 0: on the streamed ground')
bdata = swp.write(bts, bps)
check(swp.problems(bdata) == [] and sorted(swp.read(bdata).buckets) == [(-1, 0), (0, -1)], 'a valid table, by block')
refused(lambda: bld.convert({**site, 'block_m': 512}, donor_t), 'convert refuses another block size')
cap = bld.capacity(bts, bps)
check(cap[1].startswith('  block (0, -1): 4 props, 3 templates, 1 attach frames'), 'capacity per block')
if CHECKER:
    rc, out = cpp(bdata)
    check(rc == 0 and out == expected_lines(bdata), 'C++ reads the converted table the same')

# --- real templates (Root.cpk) ---
import gamedir  # noqa: E402

game = gamedir.find()
if game is None:
    print('streamworld_props: no game here, the stock templates skipped')
else:
    real = gen.templates(game)
    dn = bld.donor(game)
    check(len(dn.parts) == 1 and dn.def_name.lower().endswith('.mosb'), f'the buildings\' donor: {dn.def_name}, one part')
    check(len(real) == len(gen.TEMPLATES) and all(1 <= len(t.parts) <= swp.MOST_PARTS for t in real),
          f'{len(real)} stock templates, 1..{swp.MOST_PARTS} parts each')
    check(all(t.sgo[:4] == b'SGO\0' and t.entry_names[0] for t in real), 'each has its SGO and a _gr ground')
    rdata = swp.write(real, gen.scatter(gen.districts(real), 120, 1))
    check(swp.read(rdata).templates == tuple(real), 'the stock templates read back equal')
    if CHECKER:
        rc, out = cpp(rdata)
        check(rc == 0 and out == expected_lines(rdata), 'C++ reads them and builds every template\'s fragment')

print(f'streamworld_props: {checks} checks, {len(failures)} failed')
sys.exit(1 if failures else 0)
