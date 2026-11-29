"""pylib/maptexpool.py without the game: a fake Mods/MAP of ledger-owned map archives.
  - a texture two archives' models name, byte for byte the same (entry words aside), goes into MAP/_SHARED.RAB once: a `.lod.` + HD pair
    stays a pair (`_POOL_<H>.lod.dds` in TEXTURE, `_POOL_<H>.dds` in HD-TEXTURE), the archives lose their copies, their
    models name `_POOL_<H>.dds`, the members keep folder order (both folder orders the maps use);
  - not pooled: a texture only one archive has, one a container (MAC) names, one no model names, an archive without
    models, the smallest key of an archive with an empty filename, an archive no tool of ours owns;
  - every slot resolves (problems), a slot naming a pool texture the pool lacks is reported;
  - the ledger and every writer's check see the original (modfiles.sha256_file), a writer's new bytes are taken as
    they are next run, a second run with nothing changed does nothing;
  - remove (and MapTexturePool=0) puts every archive back byte for byte and deletes the pool and the manifest.
Exit code 1 on a failure."""
from __future__ import annotations

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'pylib'))
import ledger  # noqa: E402
import maptexpool as mp  # noqa: E402
import modfiles  # noqa: E402
from mdb import Mdb, Rab, RabFile, Texture, cmpl_compress, folder_order_ok, insert_member, mdb_read, mdb_write, rab_read, rab_write  # noqa: E402

failures = 0


def expect(ok: bool, what: str) -> None:
    global failures
    print(('ok    ' if ok else 'FAIL  ') + what)
    failures += 0 if ok else 1


def model(*textures: str, cmpl: bool = True) -> bytes:
    raw = mdb_write(Mdb(0x20, ['mdl'], [], [], [], [Texture(k, t.replace('.', '_'), t, 0) for k, t in enumerate(textures)]))
    return cmpl_compress(raw) if cmpl else raw


STOCK = ['TEXTURE', 'HD-TEXTURE', 'MODEL']
XM = ['TEXTURE', 'MODEL', 'HD-TEXTURE']


def archive(folders: list[str], pairs: dict[str, bytes], singles: dict[str, bytes], models: dict[str, bytes],
            unk: tuple[int, int] = (0, 0)) -> bytes:
    rab = Rab(0x200, list(folders), [])
    for name, data in models.items():
        insert_member(rab, RabFile(name, folders.index('MODEL'), 0, data, unk))
    for name, data in pairs.items():
        if 'HD-TEXTURE' in folders:
            insert_member(rab, RabFile(name, folders.index('HD-TEXTURE'), 1, data + b'-hd', unk))
        insert_member(rab, RabFile(name.replace('.dds', '.lod.dds'), folders.index('TEXTURE'), 0, data + b'-lod', unk))
    for name, data in singles.items():
        insert_member(rab, RabFile(name, folders.index('TEXTURE'), 0, data, unk))
    assert folder_order_ok(rab)
    return rab_write(rab)


def filenames(data: bytes) -> list[str]:
    rab = rab_read(data)
    return [t.filename for f in rab.files if rab.folders[f.folder] == 'MODEL' for t in mdb_read(f.stored).textures]


def names(data: bytes) -> list[str]:
    return [f.name for f in rab_read(data).files]


def read(path: str) -> bytes:
    with open(path, 'rb') as f:
        return f.read()


SHARED = b'shared-texture' * 50
FLAT = b'flat-texture' * 40
TREE = b'tree-texture' * 30


def originals() -> dict[str, bytes]:
    return {
        'A.RAB': archive(STOCK, {'shared.dds': SHARED, 'only_a.dds': b'a' * 300, 'tree.dds': TREE},
                         {'flat.dds': FLAT}, {'a.mdb': model('shared.dds', 'ONLY_A.DDS', 'flat.dds', 'tree.dds')}),
        'B.RAB': archive(XM, {'Shared.dds': SHARED, 'tree.dds': TREE}, {'flat.dds': FLAT},
                         {'b.mdb': model('SHARED.DDS', 'flat.dds', 'tree.dds', cmpl=False), 'b2.mdb': model('shared.dds')},
                         unk=(877936289, 30419775)),   # a repacker's write time in the entry words: still the same
        'C_FINE.RAB': archive(['TEXTURE', 'HD-TEXTURE'], {'shared.dds': SHARED}, {}, {}),       # weather: no models
        'D.RAB': archive(STOCK, {'shared.dds': SHARED, 'd.dds': b'd' * 100}, {}, {'d.mdb': model('d.dds')}),
        # an empty filename binds the smallest key ('AAA.DDS' here): that one stays even though B and A share it
        'E.RAB': archive(STOCK, {'aaa.dds': SHARED, 'flat2.dds': FLAT}, {}, {'e.mdb': model('', 'aaa.dds')}),
    }


CONTAINERS = {'A.MAC': b'MAC\0terrain stuff', 'B.MAC': b'MAC\0' + 'tree\0'.encode('utf-16le'), 'C_FINE.MAE': b'MAE\0',
              'D.MAC': b'MAC\0', 'E.MAC': b'MAC\0', 'F.MAC': b'MAC\0'}


def setup(root: str) -> dict[str, bytes]:
    led = ledger.Ledger(root)
    orig = originals()
    for name, data in orig.items():
        led.put('edf41maps' if name != 'B.RAB' else 'xmmaps', f'MAP/{name}', data)
    for name, data in CONTAINERS.items():
        led.put('edf41maps', f'MAP/{name}', data)
    # another mod's archive with the same texture: never touched
    other = archive(STOCK, {'shared.dds': SHARED}, {}, {'f.mdb': model('shared.dds')})
    modfiles.atomic_write(os.path.join(root, 'Mods', 'MAP', 'F.RAB'), other)
    orig['F.RAB'] = other
    return orig


def mapfile(root: str, name: str) -> str:
    return os.path.join(root, 'Mods', 'MAP', name)


def main() -> int:
    expect(mp.wanted('') and mp.wanted('[VehicleCrew]\nMapTexturePool=1\n'), 'MapTexturePool missing or 1: on')
    expect(not mp.wanted('[VehicleCrew]\nmaptexturepool = 0 ; off\nMapTexturePool=1\n'), 'the first key, any case: 0 is off')
    expect(mp.wanted('[Other]\nMapTexturePool=0\n[VehicleCrew]\nMapTexturePool=x\n'), 'another section / not a number: on')
    expect(mp.parse('a.lod.dds') == (True, 'a.dds', '.dds') and mp.parse('a.dds') == (False, 'a.dds', '.dds')
           and mp.key_of('X.y.lod.dds') == 'X.Y.LOD.DDS', 'names split at the first dot, as the engine does')

    with tempfile.TemporaryDirectory() as root:
        orig = setup(root)
        led = ledger.Ledger(root)
        r = mp.run(root, log=lambda s: None)
        pool_path = mapfile(root, mp.POOL_FILE)
        expect(os.path.isfile(pool_path) and led.owners(mp.POOL_REL) == [] and
               ledger.Ledger(root).owners(mp.POOL_REL) == [mp.OWNER], 'the pool is written, owned by mappool')
        pool = rab_read(read(pool_path))
        expect(pool.folders == ['TEXTURE', 'HD-TEXTURE'] and folder_order_ok(pool), 'pool: TEXTURE then HD-TEXTURE')
        by = {f.name: f for f in pool.files}
        lods = [f for f in pool.files if f.name.endswith('.lod.dds')]
        expect(len(pool.files) == 3 and len(lods) == 1, f'pool: the shared pair and the flat texture ({sorted(by)})')
        lod = lods[0]
        hd = by.get(lod.name.replace('.lod.', '.'))
        expect(lod.folder == 0 and lod.stored == SHARED + b'-lod' and lod.name.startswith('_POOL_')
               and len(lod.name) == len('_POOL_') + 16 + len('.lod.dds') and lod.name[6:22] == lod.name[6:22].upper(),
               f'the lod is _POOL_<16 HEX>.lod.dds in TEXTURE ({lod.name})')
        expect(hd is not None and hd.folder == 1 and hd.flag == 1 and hd.stored == SHARED + b'-hd',
               'its HD is _POOL_<same>.dds in HD-TEXTURE, flag 1 (the engine pairs them in the pool)')
        flat = next(f for f in pool.files if f is not lod and f is not hd)
        expect(flat.folder == 0 and flat.stored == FLAT and flat.name.endswith('.dds') and '.lod.' not in flat.name,
               'a texture without an HD goes alone')
        pair_key = hd.name
        a, b = read(mapfile(root, 'A.RAB')), read(mapfile(root, 'B.RAB'))
        expect(not any('shared' in n.lower() or n == 'flat.dds' for n in names(a) + names(b)),
               'A and B lose their copies')
        expect('only_a.lod.dds' in names(a) and 'only_a.dds' in names(a), 'a texture only one archive has stays')
        expect('tree.lod.dds' in names(a) and 'tree.dds' in names(b), 'a texture a MAC names (UTF-16 too) stays')
        expect(filenames(a) == [pair_key, 'ONLY_A.DDS', flat.name, 'tree.dds'],
               f'A\'s model names the pool ({filenames(a)})')
        expect(filenames(b) == [pair_key, flat.name, 'tree.dds', pair_key], 'B\'s models (CMPL or not) too')
        expect(folder_order_ok(rab_read(a)) and folder_order_ok(rab_read(b)) and rab_read(b).folders == XM,
               'folder order kept, both layouts')
        expect(read(mapfile(root, 'C_FINE.RAB')) == orig['C_FINE.RAB'], 'an archive without models is not touched')
        expect(read(mapfile(root, 'D.RAB')) == orig['D.RAB'], 'a texture no model of that archive names stays')
        e = read(mapfile(root, 'E.RAB'))
        expect('aaa.lod.dds' in names(e) and 'flat2.dds' in names(e), 'E: the smallest key stays (empty filename)')
        expect(read(mapfile(root, 'F.RAB')) == orig['F.RAB'], 'another mod\'s archive is not touched')
        expect(r['archives'] == 2 and r['pool'] == 3 and r['after'] < r['before'], f'report {r}')
        expect(mp.problems(root) == [], 'every slot resolves, every pooled archive restores')

        led = ledger.Ledger(root)
        for n in ('A.RAB', 'B.RAB'):
            rel = f'MAP/{n}'
            expect(modfiles.sha256_file(mapfile(root, n)) == modfiles.sha256(orig[n]) and not led.changed(rel)
                   and led.files[ledger.key(rel)]['sha'] == modfiles.sha256(orig[n]),
                   f'{n}: the ledger and its writer see the original')
        expect(modfiles.sha256_file(mapfile(root, 'D.RAB')) == modfiles.sha256(orig['D.RAB']), 'an untouched file: its own')

        stamp = os.stat(mapfile(root, 'A.RAB')).st_mtime_ns
        expect(mp.run(root, log=lambda s: None)['skipped'], 'nothing changed: nothing done')
        os.utime(mapfile(root, 'D.MAC'))
        r2 = mp.run(root, log=lambda s: None)
        expect(not r2['skipped'] and os.stat(mapfile(root, 'A.RAB')).st_mtime_ns == stamp and r2['archives'] == 2,
               'a container touched: looked again, the same pool, A not rewritten')

        # a writer's new bytes: taken as they are, pooled again
        a2 = archive(STOCK, {'shared.dds': SHARED, 'new.dds': b'n' * 80}, {}, {'a.mdb': model('shared.dds', 'new.dds')})
        ledger.Ledger(root).put('edf41maps', 'MAP/A.RAB', a2)
        expect(not ledger.Ledger(root).changed('MAP/A.RAB'), 'the writer\'s new file is its own')
        mp.run(root, log=lambda s: None)
        a = read(mapfile(root, 'A.RAB'))
        expect(names(a) == ['new.lod.dds', 'new.dds', 'a.mdb'] and filenames(a) == [pair_key, 'new.dds'],
               f'A rewritten by its writer is pooled again ({names(a)})')
        pool = rab_read(read(pool_path))
        b = read(mapfile(root, 'B.RAB'))
        expect(len(pool.files) == 2 and 'flat.dds' in names(b) and filenames(b) == [pair_key, 'flat.dds', 'tree.dds', pair_key],
               'the flat texture only B has now: back in B, out of the pool')
        expect(mp.problems(root) == [], 'still every slot resolves')

        # a slot naming a pool texture the pool lacks
        good = read(pool_path)
        bad = rab_read(good)
        bad.files = [f for f in bad.files if f.folder == 1 or not f.name.endswith('.lod.dds')]
        modfiles.atomic_write(pool_path, rab_write(bad))
        found = mp.problems(root)
        expect(any('is not in the pool' in p for p in found), f'a missing pool texture is reported ({found[:1]})')
        modfiles.atomic_write(pool_path, good)

        # an archive naming a pool texture of its own: refused
        bad_arc = archive(STOCK, {'_POOL_0123456789ABCDEF.dds': SHARED}, {}, {'x.mdb': model('_POOL_0123456789ABCDEF.dds')})
        try:
            mp.analyse('X.RAB', bad_arc, set())
        except mp.PoolError:
            expect(True, 'an archive with a _POOL_ texture of its own is refused')
        else:
            expect(False, 'an archive with a _POOL_ texture of its own is refused')

        # MapTexturePool=0 / uninstall: everything back
        out = mp.install(root, False)
        want = dict(orig, **{'A.RAB': a2})
        for n, data in want.items():
            expect(read(mapfile(root, n)) == data, f'{n}: back byte for byte')
        expect(not os.path.exists(pool_path) and not os.path.exists(os.path.join(root, 'Mods', mp.MANIFEST))
               and mp.POOL_REL not in ledger.Ledger(root).files and out, 'pool, manifest and its ledger entry gone')
        expect(mp.remove(root) == [], 'remove twice: nothing to do')
        expect(not any(ledger.Ledger(root).changed(f'MAP/{n}') for n in want if n != 'F.RAB'), 'the ledger agrees')

    with tempfile.TemporaryDirectory() as root:   # the writers remove their archives first (uninstall 1)
        orig = setup(root)
        mp.run(root, log=lambda s: None)
        deleted, kept = ledger.Ledger(root).release('edf41maps')
        expect(mapfile(root, 'A.RAB') in deleted and not kept, 'release sees the pooled archive as its writer\'s')
        mp.remove(root)
        expect(not os.path.exists(mapfile(root, mp.POOL_FILE)) and read(mapfile(root, 'B.RAB')) == orig['B.RAB'],
               'then remove: the pool gone, the other writer\'s archive back')

    with tempfile.TemporaryDirectory() as root:   # nothing shared (or no maps at all): nothing written
        r = mp.run(root, log=lambda s: None)
        expect(r['archives'] == 0 and not os.path.exists(os.path.join(root, 'Mods')), 'no Mods/MAP: nothing written')
        ledger.Ledger(root).put('edf41maps', 'MAP/A.RAB', originals()['A.RAB'])
        ledger.Ledger(root).put('edf41maps', 'MAP/A.MAC', CONTAINERS['A.MAC'])
        mp.run(root, log=lambda s: None)
        expect(not os.path.exists(mapfile(root, mp.POOL_FILE)) and not os.path.exists(os.path.join(root, 'Mods', mp.MANIFEST)),
               'one archive: no pool, no manifest')

    print(f'{failures} failures')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
