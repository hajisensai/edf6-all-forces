"""pylib/maptexpool.py without the game: a fake Mods/MAP of ledger-owned map archives.
  - a texture two archives' models name, byte for byte the same (entry words aside), goes into a pool group
    MAP/_SHARED_<KK>.RAB once: a `.lod.` + HD pair stays a pair (`_POOL_<KK>_<H>.lod.dds` in TEXTURE,
    `_POOL_<KK>_<H>.dds` in HD-TEXTURE), the archives lose their copies, their models name `_POOL_<KK>_<H>.dds`, the
    members keep folder order (both folder orders the maps use);
  - groups follow the set of archives that use a texture, MAX_GROUPS caps them (merging the cheapest), the index
    MAP/_SHARED.IDX names each archive's groups; regrouping renames the members, the archives follow, the groups left
    empty go;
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
        'C_FINE.RAB': archive(['TEXTURE', 'HD-TEXTURE'], {'sky.dds': b'unique-sky' * 20}, {}, {}),   # weather, nothing shared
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


X, Y, Z = b'x-texture' * 70, b'y-texture' * 60, b'z-texture' * 500


def groups_case() -> None:
    """Three maps: X in P and Q, Y in Q and R, Z in all three: three groups, each map opens its own; capped at one
    group, everything renamed into it; removed, everything back."""
    g = mp.group_units({'x': frozenset('PQ'), 'y': frozenset('QR'), 'z': frozenset('PQR'), 'w': frozenset('PQ')},
                       {'x': 10, 'y': 1000, 'z': 50, 'w': 5}, 2)
    expect(g['x'] == g['w'] and len(set(g.values())) == 2 and g['x'] in (g['y'], g['z']),
           f'capped: one set per group, the smallest group joins the cheapest ({g})')
    expect(mp.group_units({'x': frozenset('PQ'), 'y': frozenset('QR')}, {'x': 1, 'y': 1}, 8) == {'x': 0, 'y': 1},
           'numbered by their archives')
    with tempfile.TemporaryDirectory() as root:
        led = ledger.Ledger(root)
        orig = {'P.RAB': archive(STOCK, {'x.dds': X, 'z.dds': Z}, {}, {'p.mdb': model('x.dds', 'z.dds')}),
                'Q.RAB': archive(STOCK, {'x.dds': X, 'y.dds': Y, 'z.dds': Z}, {}, {'q.mdb': model('x.dds', 'y.dds', 'z.dds')}),
                'R.RAB': archive(STOCK, {'y.dds': Y, 'z.dds': Z}, {}, {'r.mdb': model('y.dds', 'z.dds')})}
        for name, data in orig.items():
            led.put('edf41maps', f'MAP/{name}', data)
            led.put('edf41maps', f'MAP/{name[0]}.MAC', b'MAC\0')
        r = mp.run(root, log=lambda s: None)
        mapdir = mapfile(root, '')
        index = mp.read_index(mapfile(root, mp.INDEX_FILE))
        expect(r['groups'] == 3 and mp.groups_in(mapdir) == [0, 1, 2], f'three groups ({r["groups"]})')
        expect(index is not None and len(index['Q.RAB']) == 3 and len(index['P.RAB']) == 2 and len(index['R.RAB']) == 2
               and set(index['P.RAB']) & set(index['R.RAB']) == {next(k for k in index['P.RAB'] if k in index['R.RAB'])},
               f'each map opens its own groups, Z\'s group by all ({index})')
        o = r['open']
        expect(o['max'] == o['single_pool'] == o['per_archive']['Q.RAB'][0] and o['per_archive']['P.RAB'][0] < o['single_pool']
               and all(v[0] == v[1] for v in o['per_archive'].values()), f'a map opens no byte it does not use ({o})')
        expect(mp.problems(root) == [], 'every slot resolves through its groups')
        idx = mapfile(root, mp.INDEX_FILE)
        good = read(idx)
        modfiles.atomic_write(idx, good.replace(b'\nP.RAB ' + f'{index["P.RAB"][0]:02X} '.encode(), b'\nP.RAB '))
        found = mp.problems(root)
        expect(any(p.startswith('P.RAB:') and 'is not in the pool' in p for p in found),
               f'a map whose index lacks a group it names: reported ({found[:1]})')
        modfiles.atomic_write(idx, good)
        os.utime(mapfile(root, 'P.MAC'))
        saved = mp.MAX_GROUPS
        mp.MAX_GROUPS = 1
        try:
            r = mp.run(root, log=lambda s: None)
        finally:
            mp.MAX_GROUPS = saved
        members = sorted(f.name for f in rab_read(read(mapfile(root, mp.pool_file(0)))).files)
        expect(mp.groups_in(mapdir) == [0] and r['groups'] == 1 and all(n.startswith('_POOL_00_') for n in members)
               and len(members) == 6, f'regrouped into one: renamed, the empty groups gone ({members})')
        expect(mp.read_index(idx) == {'P.RAB': [0], 'Q.RAB': [0], 'R.RAB': [0]}
               and all(n.startswith('_POOL_00_') for n in filenames(read(mapfile(root, 'R.RAB')))),
               'the index and the models follow')
        expect(mp.problems(root) == [], 'still every slot resolves')
        mp.remove(root)
        expect(all(read(mapfile(root, n)) == d for n, d in orig.items()) and not mp.groups_in(mapdir)
               and not os.path.exists(idx), 'removed: every archive back byte for byte, no group, no index')


SKY1, SKY2, SUN, ENV_A, ENV_B = b'sky-one' * 200, b'sky-two' * 200, b'sun-texture' * 40, b'env-a' * 100, b'env-b' * 100


def weather_case() -> None:
    """Weather archives (textures, no models): a texture two of them carry stays out of both, in a pool group, and the
    index answers each lost key with an ALIAS line (the plugin looks weather textures up by name); unique ones stay;
    regrouping and a changed archive keep the aliases right; the check finds a missing alias; removed, all back."""
    with tempfile.TemporaryDirectory() as root:
        led = ledger.Ledger(root)
        weather = ['TEXTURE', 'HD-TEXTURE']
        orig = {'M_FINE.RAB': archive(weather, {'LocalEnv_m_fine.dds': ENV_A}, {'cube_sky_sun01_BC7.dds': SKY1, 'Sun02.dds': SUN}, {}),
                'M_CLOUDY.RAB': archive(weather, {'LocalEnv_m_cloudy.dds': ENV_B}, {'cube_sky_sun01_BC7.dds': SKY1, 'Sun02.dds': SUN,
                                                                                   'cube_sky_sun16_BC7.dds': SKY2}, {}),
                'N_FINE.RAB': archive(weather, {'LocalEnv_n_fine.dds': ENV_A}, {'cube_sky_sun01_BC7.dds': SKY2, 'Sun02.dds': SUN}, {})}
        # The shared HD member in M_FINE is removed; the one in M_CLOUDY
        # stays. Both original offsets must survive pooling and uninstall.
        import struct
        for name in ('M_FINE.RAB', 'M_CLOUDY.RAB'):
            padded = bytearray(orig[name])
            index = len(rab_read(padded).files) - 1
            field = 40 + 32 * index + 24
            offset = struct.unpack_from('<Q', padded, field)[0]
            padded[offset:offset] = bytes(429)
            struct.pack_into('<Q', padded, field, offset + 429)
            orig[name] = bytes(padded)
            padded[offset] = 1
            expect(not mp.analyse(name, bytes(padded), set()).units, 'opaque gap stays unpooled')
            padded[offset] = 0
            padded[offset:offset] = bytes(2048)
            struct.pack_into('<Q', padded, field, offset + 429 + 2048)
            expect(not mp.analyse(name, bytes(padded), set()).units, 'oversized gap stays unpooled')
        for name, data in orig.items():
            led.put('edf41maps', f'MAP/{name}', data)
            led.put('edf41maps', f'MAP/{name[:-4]}.MAE', b'MAE\0 cube_sky_sun01_BC7.dds')   # names the texture: still pooled
        r = mp.run(root, log=lambda s: None)
        mapdir = mapfile(root, '')
        idx = mapfile(root, mp.INDEX_FILE)
        groups, aliases = mp.read_index_full(idx)
        expect(r['archives'] == 3 and r['after'] < r['before'] and mp.groups_in(mapdir), f'weather archives pooled ({r["archives"]})')
        expect(set(groups) == set(orig) and all(a for a in aliases.values()) and set(aliases) == set(orig),
               f'every weather archive has groups and aliases ({sorted(aliases)})')
        a = rab_read(read(mapfile(root, 'M_FINE.RAB')))
        expect([f.name for f in a.files] == [], f'M_FINE lost all three (Sun02 and the sky and the env are shared) ({names(read(mapfile(root, "M_FINE.RAB")))})')
        c = names(read(mapfile(root, 'M_CLOUDY.RAB')))
        expect(c == ['LocalEnv_m_cloudy.lod.dds', 'LocalEnv_m_cloudy.dds'], f'what only one archive has stays ({c})')
        keys = {k for k, _ in aliases['M_FINE.RAB']}
        expect(keys == {'LOCALENV_M_FINE.DDS', 'CUBE_SKY_SUN01_BC7.DDS', 'SUN02.DDS'}
               and all(pk.startswith('_POOL_') and pk.endswith('.DDS') for _, pk in aliases['M_FINE.RAB']),
               f'aliases: the original key (upper case) to a pool key ({sorted(aliases["M_FINE.RAB"])})')
        sky = {pk for k, pk in aliases['M_FINE.RAB'] if k == 'CUBE_SKY_SUN01_BC7.DDS'}
        expect(sky == {pk for k, pk in aliases['M_CLOUDY.RAB'] if k == 'CUBE_SKY_SUN01_BC7.DDS'}
               and sky != {pk for k, pk in aliases['N_FINE.RAB'] if k == 'CUBE_SKY_SUN01_BC7.DDS'},
               'the same name with the same bytes shares one pool texture, other bytes another')
        env = {pk for k, pk in aliases['M_FINE.RAB'] if k == 'LOCALENV_M_FINE.DDS'}
        expect(env == {pk for k, pk in aliases['N_FINE.RAB'] if k == 'LOCALENV_N_FINE.DDS'},
               'a differently named texture of the same bytes: one pool texture, two aliases')
        expect(mp.problems(root) == [], 'every lost key answers through an alias, every archive restores')
        # a missing alias, a missing pool texture: reported
        good = read(idx)
        lines = good.decode('ascii').split(chr(10))
        broken = chr(10).join(l for l in lines if not l.startswith('ALIAS M_FINE.RAB SUN02.DDS')).encode('ascii')
        expect(broken != good, 'the fixture has that alias line')
        modfiles.atomic_write(idx, broken)
        found = mp.problems(root)
        expect(any(p.startswith('M_FINE.RAB:') and 'SUN02.DDS has no alias' in p for p in found), f'a missing alias is reported ({found[:1]})')
        modfiles.atomic_write(idx, good)
        # a second run with a container touched: the same index; regrouped into one group: aliases follow
        os.utime(mapfile(root, 'N_FINE.MAE'))
        mp.run(root, log=lambda s: None)
        expect(read(idx) == good, 'looked again: the same index')
        saved = mp.MAX_GROUPS
        mp.MAX_GROUPS = 1
        try:
            os.utime(mapfile(root, 'M_FINE.MAE'))
            mp.run(root, log=lambda s: None)
        finally:
            mp.MAX_GROUPS = saved
        groups, aliases = mp.read_index_full(idx)
        expect(mp.groups_in(mapdir) == [0] and all(pk.startswith('_POOL_00_') for a in aliases.values() for _, pk in a)
               and mp.problems(root) == [], 'regrouped into one group: the aliases follow')
        # a version-1 manifest (before weather): looked again, not skipped
        man_path = os.path.join(root, 'Mods', mp.MANIFEST)
        man = mp.load_manifest(man_path)
        man['version'] = 1
        modfiles.save_json(man_path, man)
        expect(not mp.run(root, log=lambda s: None)['skipped'], 'an older manifest: the pool is looked at again')
        mp.remove(root)
        expect(all(read(mapfile(root, n)) == d for n, d in orig.items()) and not mp.groups_in(mapdir) and not os.path.exists(idx),
               'removed: every weather archive back byte for byte')


def dotted_case() -> None:
    """A stock name with a dot before `.lod.` (IG_EDFROOM01.RAB: rubble_04.1.lod.dds + HD rubble_04.1.dds, its
    ya_antHole.mdb names rubble_04.1.dds): the slot binds before pooling, the pair is pooled as a pair, still binds."""
    rubble = b'rubble-texture' * 40
    with tempfile.TemporaryDirectory() as root:
        led = ledger.Ledger(root)
        orig = {n: archive(STOCK, {'rubble_04.1.dds': rubble}, {}, {f'{n[0].lower()}.mdb': model('rubble_04.1.dds')})
                for n in ('P.RAB', 'Q.RAB')}
        expect('rubble_04.1.lod.dds' in names(orig['P.RAB']), 'the fixture carries rubble_04.1.lod.dds')
        for n, d in orig.items():
            led.put('edf41maps', f'MAP/{n}', d)
            led.put('edf41maps', f'MAP/{n[0]}.MAC', CONTAINERS['D.MAC'])
        expect(mp.problems(root) == [], f'before pooling: rubble_04.1.dds binds rubble_04.1.lod.dds ({mp.problems(root)})')
        r = mp.run(root, log=lambda s: None)
        pool = rab_read(read(mapfile(root, mp.pool_file(0))))
        lods = [f for f in pool.files if f.folder == 0]
        hds = [f for f in pool.files if f.folder == 1]
        expect(r['pool'] == 2 and len(lods) == 1 and lods[0].name.endswith('.lod.dds') and lods[0].stored == rubble + b'-lod'
               and len(hds) == 1 and hds[0].name == lods[0].name.replace('.lod.', '.') and hds[0].stored == rubble + b'-hd',
               f'pooled as a lod + HD pair ({[f.name for f in pool.files]})')
        named = {n: filenames(read(mapfile(root, n))) for n in orig}
        expect(all([f.upper() for f in fs] == [mp.key_of(lods[0].name)] for fs in named.values())
               and mp.problems(root) == [], f'both models name the pool key, every slot binds ({named}, {mp.problems(root)})')
        mp.remove(root)
        expect(all(read(mapfile(root, n)) == d for n, d in orig.items()), 'removed: back byte for byte')


def reference_tokens(blobs: list[bytes]) -> set[str]:
    """The containers' tokens as the runs before 2026-12-02 took them (every name-like run's every tail of 4 or more,
    lower case): container_matches answers `q in` this set."""
    import re
    tokens: set[str] = set()
    for b in blobs:
        found = {s.decode('ascii').lower() for s in re.findall(rb'[A-Za-z0-9_.\-]{4,}', b)}
        found |= {s.decode('utf-16le').lower() for s in re.findall(rb'(?:[A-Za-z0-9_.\-]\x00){4,}', b)}
        tokens.update(t[i:] for t in found for i in range(len(t) - 3))
    return tokens


def tokens_case() -> None:
    import random
    rnd = random.Random(5)
    alphabet = b'abcXYZ019_.-\0 \xff'
    blobs = list(CONTAINERS.values()) + [b'MAC\0' + 'Grass.Merge.dds\0'.encode('utf-16le') + b'xxFLAT.dds\0ab.c',
                                         bytes(rnd.choice(alphabet) for _ in range(4000))]
    ref = reference_tokens(blobs)
    queries = set(sorted(ref)[:300]) | {'flat', 'flat.dds', 'lat.dds', 'tree', 'ctree', 'merge.dds', 'abc', 'zzzz', 'ab.c'}
    queries |= {''.join(chr(rnd.choice(b'abcxyz01_.')) for _ in range(rnd.randint(3, 8))) for _ in range(500)}
    got = set().union(*(mp.container_matches(b, queries) for b in blobs))
    wrong = sorted(q for q in queries if (q in ref) != (q in got))
    expect(not wrong and got <= queries and len(got) > 300,
           f'container_matches answers exactly the old token set\'s `in` ({len(got)} found, wrong {wrong[:5]})')
    expect(mp.token_queries(['FLAT.DDS', 'AB.C', 'X.DDS']) == {'flat.dds', 'flat', 'ab.c', 'x.dds'},
           'the queries: each key and its stem, lower case, 4 or more long')


def snapshot(root: str, skip: tuple[str, ...] = ()) -> dict[str, tuple[bytes, int]]:
    """Every file under `root`: its bytes and mtime (nothing written = the same snapshot)."""
    out = {}
    for folder, _dirs, files in os.walk(root):
        for fn in files:
            path = os.path.join(folder, fn)
            if fn not in skip:
                out[os.path.relpath(path, root)] = (read(path), os.stat(path).st_mtime_ns)
    return out


class Counting:
    """How often a run restores, transforms, analyses an archive and scans a container."""
    NAMES = ('restore', 'transform', 'candidates', 'container_matches')

    def __enter__(self) -> dict[str, int]:
        import threading
        lock = threading.Lock()                     # a run works its archives and containers on threads
        self.calls = dict.fromkeys(self.NAMES, 0)
        self.saved = {n: getattr(mp, n) for n in self.NAMES}
        for n, f in self.saved.items():
            def wrap(*a, _n=n, _f=f, **k):  # noqa: ANN202
                with lock:
                    self.calls[_n] += 1
                return _f(*a, **k)
            setattr(mp, n, wrap)
        return self.calls

    def __exit__(self, *exc) -> None:  # noqa: ANN002
        for n, f in self.saved.items():
            setattr(mp, n, f)


def map_bytes(root: str) -> dict[str, bytes]:
    """Mods/MAP's archives, pool groups and index."""
    folder = mapfile(root, '')
    return {fn: read(os.path.join(folder, fn)) for fn in sorted(os.listdir(folder)) if fn.upper().endswith(('.RAB', '.IDX'))}


def incremental_case() -> None:
    """A second run of the same Mods/MAP writes nothing and works nothing out again; a writer's same bytes again
    (the installer's map writers before the underlay, every install) pool that archive alone, from what the first run
    worked out; a changed container or archive pools again from there, the same as a run from scratch."""
    quiet = lambda s: None  # noqa: E731
    with tempfile.TemporaryDirectory() as root:
        orig = setup(root)
        mp.run(root, log=quiet)
        memo = os.path.join(root, 'Mods', mp.MEMO)
        expect(os.path.isfile(memo), 'the first run remembers what it worked out (Mods/MEMO)')
        snap = snapshot(root)
        with Counting() as calls:
            r = mp.run(root, log=quiet)
        expect(r['skipped'] and r['current'] == 2 and snapshot(root) == snap and not any(calls.values()),
               f'nothing changed: nothing restored, analysed, scanned, transformed or written ({calls})')
        expect(bool(mp.install(root, True)) and snapshot(root) == snap, 'the installer\'s step says so, writes nothing')

        pooled_a, b_stamp = read(mapfile(root, 'A.RAB')), os.stat(mapfile(root, 'B.RAB')).st_mtime_ns
        ledger.Ledger(root).put('edf41maps', 'MAP/A.RAB', orig['A.RAB'])   # its writer: the same bytes again
        with Counting() as calls:
            r = mp.run(root, log=quiet)
        expect(read(mapfile(root, 'A.RAB')) == pooled_a and os.stat(mapfile(root, 'B.RAB')).st_mtime_ns == b_stamp
               and r['current'] == 1 and calls == {'restore': 1, 'transform': 1, 'candidates': 0, 'container_matches': 0},
               f'A written again as it was: A pooled again (verified), B left, nothing analysed or scanned ({calls})')
        expect(modfiles.sha256_file(mapfile(root, 'A.RAB')) == modfiles.sha256(orig['A.RAB']),
               'the writer sees its original again')

        snap = snapshot(root, (mp.MEMO,))
        os.remove(memo)
        with Counting() as calls:
            r = mp.run(root, log=quiet)
        expect(r['skipped'] and snapshot(root, (mp.MEMO,)) == snap and calls['candidates'] == 5
               and calls['container_matches'] == len(set(CONTAINERS.values())) and calls['transform'] == 0,
               f'no memo: worked out again from the pooled archives, the same pool, nothing written ({calls})')

        ledger.Ledger(root).put('edf41maps', 'MAP/A.MAC', b'MAC\0' + 'flat\0'.encode('utf-16le'))   # A names flat.dds
        with Counting() as calls:
            mp.run(root, log=quiet)
        a, b = read(mapfile(root, 'A.RAB')), read(mapfile(root, 'B.RAB'))
        expect('flat.dds' in names(a) and 'flat.dds' in names(b) and calls['container_matches'] == 1
               and calls['candidates'] == 0 and mp.problems(root) == [],
               f'a container now names a pooled texture: back in its archives, that container alone scanned ({calls})')
        a3 = archive(STOCK, {'shared.dds': SHARED, 'tree.dds': TREE, 'more.dds': b'm' * 90}, {'flat.dds': FLAT},
                     {'a.mdb': model('shared.dds', 'flat.dds', 'tree.dds', 'more.dds')})
        ledger.Ledger(root).put('edf41maps', 'MAP/A.RAB', a3)
        with Counting() as calls:
            mp.run(root, log=quiet)
        expect(calls['candidates'] == 1 and mp.problems(root) == [], f'A changed: A alone analysed ({calls})')
        incremental = map_bytes(root)

        with tempfile.TemporaryDirectory() as fresh:   # the same Mods/MAP pooled at once
            setup(fresh)
            ledger.Ledger(fresh).put('edf41maps', 'MAP/A.MAC', b'MAC\0' + 'flat\0'.encode('utf-16le'))
            ledger.Ledger(fresh).put('edf41maps', 'MAP/A.RAB', a3)
            mp.run(fresh, log=quiet)
            expect(map_bytes(fresh) == incremental, 'the runs one after another give what one run from scratch gives')

        mp.remove(root)
        expect(not os.path.exists(memo) and read(mapfile(root, 'A.RAB')) == a3 and read(mapfile(root, 'B.RAB')) == orig['B.RAB'],
               'remove: the memo gone too, every archive back')


def isolated_read_case() -> None:
    with tempfile.TemporaryDirectory() as root:
        orig = setup(root)
        mp.run(root, log=lambda s: None)
        expect(read(mapfile(root, 'A.RAB')) != orig['A.RAB'], 'fixture uses a pooled archive')
        os.rename(os.path.join(root, 'Mods'), os.path.join(root, modfiles.AF_DIR))
        modfiles.atomic_write(mapfile(root, 'A.RAB'), b'other profile')
        isolated = os.path.join(root, modfiles.AF_DIR, 'MAP', 'A.RAB')
        expect(mp.read_original(root, isolated) == orig['A.RAB'], 'restore from the unmounted profile')
        expect(mp.read_original(root, mapfile(root, 'A.RAB')) == b'other profile', 'keep the active profile separate')


def main() -> int:
    isolated_read_case()
    expect(mp.wanted('') and mp.wanted('[VehicleCrew]\nMapTexturePool=1\n'), 'MapTexturePool missing or 1: on')
    expect(not mp.wanted('[VehicleCrew]\nmaptexturepool = 0 ; off\nMapTexturePool=1\n'), 'the first key, any case: 0 is off')
    expect(mp.wanted('[Other]\nMapTexturePool=0\n[VehicleCrew]\nMapTexturePool=x\n'), 'another section / not a number: on')
    expect(mp.parse('a.lod.dds') == (True, 'a.dds', '.dds') and mp.parse('a.dds') == (False, 'a.dds', '.dds'),
           'a.lod.dds is the lod of key A.DDS')
    # the engine's find(L".lod.") over the whole name (EDF.dll 0x110B16D..0x110B22D), not a test of the first '.'
    expect(mp.parse('rubble_04.1.lod.dds') == (True, 'rubble_04.1.dds', '.dds') and mp.key_of('X.y.lod.dds') == 'X.Y.DDS'
           and mp.parse('a.1.dds') == (False, 'a.1.dds', '.1.dds') and mp.parse('a.lod.b.lod.dds') == (True, 'a.b.lod.dds', '.b.lod.dds'),
           'a name with more dots: its first `.lod.` is cut, wherever it is (stock rubble_04.1.lod.dds is RUBBLE_04.1.DDS)')
    expect(mp._ambiguous('a.1.LOD.dds') and not mp._ambiguous('a.1.lod.dds') and not mp._ambiguous('a.1.dds'),
           '`.LOD.` without `.lod.` stays where it is')

    with tempfile.TemporaryDirectory() as root:
        orig = setup(root)
        led = ledger.Ledger(root)
        r = mp.run(root, log=lambda s: None)
        pool_path = mapfile(root, mp.pool_file(0))
        expect(os.path.isfile(pool_path) and led.owners(mp.pool_rel(0)) == [] and mp.groups_in(mapfile(root, '')) == [0]
               and ledger.Ledger(root).owners(mp.pool_rel(0)) == [mp.OWNER], 'one group (A and B share both), owned by mappool')
        expect(mp.read_index(mapfile(root, mp.INDEX_FILE)) == {'A.RAB': [0], 'B.RAB': [0]}
               and ledger.Ledger(root).owners(mp.INDEX_REL) == [mp.OWNER], 'the index: A and B open group 00')
        pool = rab_read(read(pool_path))
        expect(pool.folders == ['TEXTURE', 'HD-TEXTURE'] and folder_order_ok(pool), 'pool: TEXTURE then HD-TEXTURE')
        by = {f.name: f for f in pool.files}
        lods = [f for f in pool.files if f.name.endswith('.lod.dds')]
        expect(len(pool.files) == 3 and len(lods) == 1, f'pool: the shared pair and the flat texture ({sorted(by)})')
        lod = lods[0]
        hd = by.get(lod.name.replace('.lod.', '.'))
        expect(lod.folder == 0 and lod.stored == SHARED + b'-lod' and lod.name.startswith('_POOL_00_')
               and len(lod.name) == len('_POOL_00_') + 16 + len('.lod.dds') and lod.name[9:25] == lod.name[9:25].upper(),
               f'the lod is _POOL_00_<16 HEX>.lod.dds in TEXTURE ({lod.name})')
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
        expect(r2['skipped'] and r2['current'] == 2 and os.stat(mapfile(root, 'A.RAB')).st_mtime_ns == stamp
               and r2['archives'] == 2, 'a container touched, its bytes the same: the same pool, nothing written')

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
               and not os.path.exists(mapfile(root, mp.INDEX_FILE)) and mp.pool_rel(0) not in ledger.Ledger(root).files
               and out, 'pool, index, manifest and their ledger entries gone')
        expect(mp.remove(root) == [], 'remove twice: nothing to do')
        expect(not any(ledger.Ledger(root).changed(f'MAP/{n}') for n in want if n != 'F.RAB'), 'the ledger agrees')

    with tempfile.TemporaryDirectory() as root:   # the writers remove their archives first (uninstall 1)
        orig = setup(root)
        mp.run(root, log=lambda s: None)
        deleted, kept = ledger.Ledger(root).release('edf41maps')
        expect(mapfile(root, 'A.RAB') in deleted and not kept, 'release sees the pooled archive as its writer\'s')
        mp.remove(root)
        expect(not mp.groups_in(mapfile(root, '')) and read(mapfile(root, 'B.RAB')) == orig['B.RAB'],
               'then remove: the pool gone, the other writer\'s archive back')

    with tempfile.TemporaryDirectory() as root:   # nothing shared (or no maps at all): nothing written
        r = mp.run(root, log=lambda s: None)
        expect(r['archives'] == 0 and not os.path.exists(os.path.join(root, 'Mods')), 'no Mods/MAP: nothing written')
        ledger.Ledger(root).put('edf41maps', 'MAP/A.RAB', originals()['A.RAB'])
        ledger.Ledger(root).put('edf41maps', 'MAP/A.MAC', CONTAINERS['A.MAC'])
        mp.run(root, log=lambda s: None)
        expect(not mp.groups_in(mapfile(root, '')) and not os.path.exists(os.path.join(root, 'Mods', mp.MANIFEST))
               and not os.path.exists(mapfile(root, mp.INDEX_FILE)), 'one archive: no pool, no index, no manifest')
    groups_case()
    weather_case()
    dotted_case()
    tokens_case()
    incremental_case()

    print(f'{failures} failures')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
