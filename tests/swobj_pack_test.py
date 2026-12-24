"""tools/swobj_pack.py: the extra map pack of one stock city model (RAB with the model's MDBs and every texture they bind,
MAD with only its bodies, MAC with only a map.mapo whose hkt table names the model). Needs the game's Root.cpk; skips
without it (CI has none).
Plain asserts: python tests/swobj_pack_test.py"""
import os
import struct
import tempfile

import bigmap
import gamedir
import hkfile
import map_pack_index
import map_resources
import map_underlay
import mdb
import swobj_pack as sp

failures = []
checks = 0


def check(ok, what):
    global checks
    checks += 1
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


game = gamedir.find()
if game is None:
    print('swobj_pack: no game here, skipped')
    raise SystemExit(0)

model = sp.MODEL
files = sp.build(game)
check(set(files) == {f'{sp.NAME}.{e}' for e in ('MAC', 'RAB', 'MAD', 'IDX')}, 'three files and the index')

rab = mdb.rab_read(files[f'{sp.NAME}.RAB'])
names = {f.name.lower(): f for f in rab.files}
check(f'{model}.mdb' in names and f'{model}_lod.mdb' in names, 'RAB: main and lod model')
check(mdb.folder_order_ok(rab), 'RAB: folder order')
bound = set()
for f in rab.files:
    if f.name.lower().endswith('.mdb'):
        check(f.name.lower().startswith(model), f'RAB: {f.name} is the model\'s')
        bound |= {t.filename.lower() for t in mdb.mdb_read(f.stored).textures}
lods = {n.replace('.lod.', '.') for n in names if '.lod.' in n}
check(bool(bound) and bound <= lods, 'RAB: every bound texture has its lod member')
check(bound <= {n for n in names if '.lod.' not in n and n.endswith('.dds')}, 'RAB: and its HD member')

mad = bigmap.Marc.parse(files[f'{sp.NAME}.MAD'])
check([n for n, _ in mad.files] == ['collision.hkt'], 'MAD: only collision.hkt')
_, cinfos = map_underlay._cinfos(hkfile.read(mad.get('collision.hkt')))
stems = {cinfos[j]['name'].string().partition('.')[0].lower() for j in range(cinfos.count)}
check(cinfos.count > 0 and stems <= {model, model + '_hk'} and model in stems, f'MAD: {cinfos.count} bodies of the model')

mac = bigmap.Marc.parse(files[f'{sp.NAME}.MAC'])
check([n for n, _ in mac.files] == ['map.mapo'], 'MAC: only map.mapo')
mapo = mac.get('map.mapo')
check(mapo[:4] == b'MAPO', 'mapo: magic')
hdr = struct.unpack_from('<24i', mapo, 0)
off, n = hdr[22], hdr[23]
check(n > 0 and all(hdr[i] == 0 for i in range(2, 18)) and hdr[20] == 0 and hdr[21] == 0, 'mapo: other tables empty')
table = sp.donor_table(mapo, model)
check(len(table) == n and all(name.lower().startswith(model) and kids for name, kids in table),
      'mapo: every +0x58 entry is the model\'s and has children')
check(all(0 <= struct.unpack_from('<i', mapo, off + i * 12 + 8)[0] + off + i * 12 <= len(mapo) for i in range(n)), 'mapo: child arrays inside')

idx = map_pack_index.read(files[f'{sp.NAME}.IDX'])
kinds = {k: {n for kk, n in idx if kk == k} for k in map_pack_index.KINDS}
check(kinds['mb'] == {f.name for f in rab.files if f.name.lower().endswith('.mdb')}, 'IDX: every model of the RAB')
check(kinds['hkt'] == set(map_resources.collision_groups(files[f'{sp.NAME}.MAD'])) and f'{model}.hkt' in kinds['hkt'],
      'IDX: every collision key of the MAD, the model\'s among them')
check(not kinds['mac'], 'IDX: no MAC member but map.mapo')
check(kinds['tex'] and all(n in names for n in {x.lower() for x in kinds['tex']}), 'IDX: the RAB textures')
need = [n for n in (f'{model}.mdb', f'{model}_lod.mdb', f'{model}.hkt')]
check(all(n in kinds['mb'] | kinds['hkt'] for n in need), 'IDX: the Preload ctor\'s names (PreloadNeeds) all answered')

with tempfile.TemporaryDirectory(prefix='swobj-') as d:
    paths = sp.install(d, files)
    check(len(paths) == 4 and all(p.replace('\\', '/').find('/Mods/MAP/') > 0 for p in paths), 'install paths')
    sp.remove(paths)
    check(not any(os.path.exists(p) for p in paths), 'remove')

print(f'swobj_pack: {checks} checks, {len(failures)} failed')
raise SystemExit(1 if failures else 0)
