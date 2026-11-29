"""pylib/texshare.py without the game: merging archives keeps one copy of each texture, renames what clashes, rewrites
the models' filenames, keeps TEXTURE -> MODEL -> HD-TEXTURE; SGOs are redirected with their LOD tables; and the ledger
(pylib/ledger.py) moves from the separate archives to the merged one on an incremental install, keeps a file another
owner still needs, and deletes everything on uninstall. Exit code 1 on a failure."""
from __future__ import annotations

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'pylib'))
import ledger  # noqa: E402
import sgo  # noqa: E402
import texshare  # noqa: E402
from mdb import Mdb, Rab, RabFile, Texture, folder_order_ok, insert_member, mdb_read, mdb_write, rab_read, rab_write  # noqa: E402

failures = 0


def expect(ok: bool, what: str) -> None:
    global failures
    print(('ok    ' if ok else 'FAIL  ') + what)
    failures += 0 if ok else 1


def raises(fn, what: str) -> None:  # noqa: ANN001
    try:
        fn()
    except texshare.TexShareError as e:
        expect(True, f'{what} ({e})')
    else:
        expect(False, what)


def model(*textures: str) -> bytes:
    return mdb_write(Mdb(0x20, ['mdl'], [], [], [], [Texture(k, t.replace('.', '_'), t, 0) for k, t in enumerate(textures)]))


def archive(textures: dict[str, bytes], models: dict[str, bytes]) -> bytes:
    """An archive in the stock layout: each texture a lod (TEXTURE) and an HD (HD-TEXTURE) member, then `models`."""
    rab = Rab(0x200, list(texshare.FOLDERS), [])
    for name, data in models.items():
        insert_member(rab, RabFile(name, texshare.MODEL, 0, data))
    for name, data in textures.items():
        insert_member(rab, RabFile(name, texshare.HD, 1, data + b'-hd'))
        insert_member(rab, RabFile(name.replace('.dds', '.lod.dds'), texshare.TEXTURE, 0, data + b'-lod'))
    assert folder_order_ok(rab)
    return rab_write(rab)


def textures_of(rab: Rab, name: str) -> list[str]:
    return [t.filename for t in mdb_read(next(f for f in rab.files if f.name == name).data).textures]


def vehicle(arc: str, mdb: str, lods: list[str]) -> bytes:
    return sgo.write(2, {'xgs_scene_object_class': 'Vehicle506_Helicopter',
                         'animation_model': [[f'app:/object/{arc.lower()}', mdb, [[n, 100.0 * (k + 1)] for k, n in enumerate(lods)]],
                                             'app:/object/v506_heli.cas']})



def unified(arc: str, mdb: str, lods: list[str], menu_arc: str | None = None) -> bytes:
    """vehicle() as a unified model file (pylib/menu_model.py vehicle_menu_keys): the menu's model reference a copy of
    the battle's [archive, model] (`menu_arc` another archive), as pylib/vcobjects.py jet_sgo writes it before the merge."""
    _, m = sgo.read(vehicle(arc, mdb, lods))
    m['menu_animation_model'] = [[f'app:/object/{(menu_arc or arc).lower()}', mdb],
                                 'app:/menuobject/edf6vc_menu_v506_heli.cas', 'app:/object/v506_heli.mab']
    return sgo.write(2, m)

A = archive({'body.dds': b'BODY', 'a_paint.dds': b'PAINT-A', 'glass.dds': b'GLASS'},
            {'a.mdb': model('body.dds', 'a_paint.dds', 'glass.dds'), 'a_lod1.mdb': model('body.dds', 'a_paint.dds')})
# body under another name, its own paint, glass of other content under the same name
B = archive({'edf6vc_b_body.dds': b'BODY', 'b_paint.dds': b'PAINT-B', 'glass.dds': b'GLASS-B'},
            {'b.mdb': model('edf6vc_b_body.dds', 'b_paint.dds', 'glass.dds'), 'b_lod1.mdb': model('edf6vc_b_body.dds')})


def merging() -> None:
    m = rab_read(texshare.merge([('EDF6VC_A.MRAB', A), ('EDF6VC_B.MRAB', B)]))
    folders = [f.folder for f in m.files]
    expect(folders == sorted(folders) and m.folders == texshare.FOLDERS, 'members TEXTURE -> MODEL -> HD-TEXTURE')
    names = sorted(f.name for f in m.files if f.folder == texshare.HD)
    expect(names == ['a_paint.dds', 'b_paint.dds', 'body.dds', 'edf6vc_b_glass.dds', 'glass.dds'],
           f'one HD texture per content, a clashing name prefixed: {names}')
    lods = sorted(texshare.tex_key(f.name) for f in m.files if f.folder == texshare.TEXTURE)
    expect(lods == names, 'each HD texture its lod')
    expect([f.name for f in m.files if f.folder == texshare.MODEL] == ['a.mdb', 'a_lod1.mdb', 'b.mdb', 'b_lod1.mdb'],
           'every model of every source, in order')
    expect(next(f for f in m.files if f.name == 'a.mdb').stored == next(f for f in rab_read(A).files if f.name == 'a.mdb').stored,
           "the first source's models untouched")
    expect(textures_of(m, 'b.mdb') == ['body.dds', 'b_paint.dds', 'edf6vc_b_glass.dds'], f"b.mdb's filenames: {textures_of(m, 'b.mdb')}")
    expect(textures_of(m, 'b_lod1.mdb') == ['body.dds'], "its LOD's too")
    total, dup, groups = texshare.duplicates({'A': A, 'B': B})
    expect(dup == len(b'BODY-hd') + len(b'BODY-lod') and groups[0][2] == ('A', 'B'), f'duplicates: {dup} bytes {groups}')
    apart, merged = texshare.merged_size({'A': A, 'B': B})
    expect(apart - merged == dup, f'merged size: {apart} -> {merged}')
    raises(lambda: texshare.merge([('EDF6VC_A.MRAB', A), ('EDF6VC_A2.MRAB', A)]), 'a model name in two sources refused')
    stray = archive({'x.dds': b'X'}, {'c.mdb': model('x.dds', 'glass.dds')})
    raises(lambda: texshare.merge([('EDF6VC_A.MRAB', A), ('EDF6VC_C.MRAB', stray)]),
           "a filename bound to nothing at home never binds another source's texture")


def applying() -> dict[str, bytes]:
    texshare.SHARED['EDF6VC_AB.MRAB'] = ('EDF6VC_A.MRAB', 'EDF6VC_B.MRAB')
    texshare.SHARED_IN.update({'EDF6VC_A.MRAB': 'EDF6VC_AB.MRAB', 'EDF6VC_B.MRAB': 'EDF6VC_AB.MRAB'})
    files = {'OBJECT/EDF6VC_A.MRAB': A, 'OBJECT/EDF6VC_B.MRAB': B,
             'OBJECT/EDF6VC_A.SGO': vehicle('EDF6VC_A.MRAB', 'a.mdb', ['a_lod1.mdb']),
             'OBJECT/EDF6VC_B.SGO': vehicle('EDF6VC_B.MRAB', 'b.mdb', ['b_lod1.mdb']),
             'OBJECT/OTHER.SGO': vehicle('V506_HELI.MRAB', 'v506_heli.mdb', []),
             'OBJECT/EDF6VC_A_MENU.SGO': unified('EDF6VC_A.MRAB', 'a.mdb', ['a_lod1.mdb'])}
    out = texshare.apply(files, 'EDF6VC_AB.MRAB')
    expect(sorted(out) == ['OBJECT/EDF6VC_A.SGO', 'OBJECT/EDF6VC_AB.MRAB', 'OBJECT/EDF6VC_A_MENU.SGO', 'OBJECT/EDF6VC_B.SGO',
                           'OBJECT/OTHER.SGO'],
           f'the sources replaced by the target: {sorted(out)}')
    b = sgo.read(out['OBJECT/EDF6VC_B.SGO'])[1]['animation_model'][0]
    expect(b[0] == 'app:/object/edf6vc_ab.mrab' and b[1] == 'b.mdb' and b[2][0][0] == 'b_lod1.mdb',
           f'an SGO redirected, its model and LOD table kept: {b}')
    expect(out['OBJECT/OTHER.SGO'] == files['OBJECT/OTHER.SGO'], 'an SGO on another archive untouched')
    # the 整备 -> 载具 crash: the jets' unified files kept menu_animation_model on the merged-away archive
    # (EDF6VC_JET / EDF6VC_INTERCEPTOR.MRAB), the preview loaded no model and EDF.dll faulted at 0x1100303
    u = sgo.read(out['OBJECT/EDF6VC_A_MENU.SGO'])[1]
    expect(u['animation_model'][0][0] == 'app:/object/edf6vc_ab.mrab' and u['menu_animation_model'][0] == ['app:/object/edf6vc_ab.mrab', 'a.mdb']
           and u['menu_animation_model'][1:] == ['app:/menuobject/edf6vc_menu_v506_heli.cas', 'app:/object/v506_heli.mab'],
           f"a unified SGO's menu model redirected with its battle model, the menu CAS / MAB kept: {u['menu_animation_model']}")
    menu_only = texshare.redirect(unified('V506_HELI.MRAB', 'a.mdb', [], menu_arc='EDF6VC_A.MRAB'), {'EDF6VC_A.MRAB': 'EDF6VC_AB.MRAB'})
    m = sgo.read(menu_only)[1]
    expect(m['animation_model'][0][0] == 'app:/object/v506_heli.mrab' and m['menu_animation_model'][0][0] == 'app:/object/edf6vc_ab.mrab',
           'a menu model on a source redirected though the battle model is on another archive')
    expect(texshare.names(['OBJECT/EDF6VC_A.MRAB', 'OBJECT/X.SGO', 'OBJECT/EDF6VC_B.MRAB']) == ['OBJECT/EDF6VC_AB.MRAB', 'OBJECT/X.SGO'],
           'names: the sources one target')
    bad = dict(out)
    bad['OBJECT/STALE.SGO'] = vehicle('EDF6VC_A.MRAB', 'a.mdb', [])
    bad['OBJECT/WRONG.SGO'] = vehicle('EDF6VC_AB.MRAB', 'zz.mdb', [])
    got = texshare.problems(bad)
    expect(len(got) == 2 and 'STALE' in got[0] and 'WRONG' in got[1], f'problems: a stale and a wrong SGO: {got}')
    menu_bad = dict(out)
    menu_bad['OBJECT/MENU_STALE.SGO'] = unified('EDF6VC_AB.MRAB', 'a.mdb', [], menu_arc='EDF6VC_A.MRAB')
    menu_bad['OBJECT/MENU_WRONG.SGO'] = unified('V506_HELI.MRAB', 'zz.mdb', [], menu_arc='EDF6VC_AB.MRAB')
    got = texshare.problems(menu_bad)
    expect(len(got) == 2 and 'MENU_STALE' in got[0] and 'menu_animation_model' in got[0]
           and 'MENU_WRONG' in got[1] and 'menu_animation_model' in got[1],
           f'problems: a menu model left on a source, a menu model the target lacks: {got}')
    expect(texshare.installed('EDF6VC_A.MRAB', lambda f: f == 'EDF6VC_AB.MRAB') == 'EDF6VC_AB.MRAB'
           and texshare.installed('EDF6VC_A.MRAB', lambda f: False) == 'EDF6VC_A.MRAB', 'installed: the target when there')
    return files


def install(root: str, owner: str, files: dict[str, bytes]) -> None:
    """tools/make_jets.py install: put every file, release what this owner wrote before and not now."""
    led = ledger.Ledger(root)
    before = set(led.owned_by(owner))
    for rel, data in files.items():
        led.put(owner, rel, data)
    led.release(owner, sorted(before - {ledger.key(rel) for rel in files}))


def range_install(root: str, sources: list[str]) -> None:
    """testrange/gen.py _write_derived for vehicles on `sources`: needs the archive each is in on disk (installed),
    writes its SGO redirected (moved), releases what it needed before and not now."""
    led = ledger.Ledger(root)
    before = set(led.owned_by('testrange'))
    exists = lambda f: os.path.isfile(led.disk(f'OBJECT/{f}'))  # noqa: E731
    held = set()
    for src in sources:
        rel = f'OBJECT/{texshare.installed(src, exists)}'
        led.need('testrange', rel)
        held.add(ledger.key(rel))
        sgo_rel = f'OBJECT/EDF6TR_{src.removeprefix("EDF6VC_").removesuffix(".MRAB")}.SGO'
        mdb = src.removeprefix('EDF6VC_').removesuffix('.MRAB').lower() + '.mdb'
        led.put('testrange', sgo_rel, texshare.redirect(vehicle(src, mdb, []), texshare.moved(exists)))
        held.add(ledger.key(sgo_rel))
    led.release('testrange', sorted(before - held))


def on_disk(root: str) -> set[str]:
    d = os.path.join(root, 'Mods', 'OBJECT')
    return set(os.listdir(d)) if os.path.isdir(d) else set()


def ledger_moves(files: dict[str, bytes]) -> None:
    with tempfile.TemporaryDirectory() as root:
        old = {k: v for k, v in files.items() if k != 'OBJECT/OTHER.SGO'}
        install(root, 'jets', old)
        range_install(root, ['EDF6VC_A.MRAB'])
        expect(ledger.Ledger(root).owners('OBJECT/EDF6VC_A.MRAB') == ['jets', 'testrange'], 'before: A the jets\' and the range\'s')
        install(root, 'jets', texshare.apply(old, 'EDF6VC_AB.MRAB'))   # the incremental install
        led = ledger.Ledger(root)
        expect('EDF6VC_AB.MRAB' in on_disk(root) and 'EDF6VC_B.MRAB' not in on_disk(root),
               'incremental install: the target written, a source nobody else needs deleted')
        expect('EDF6VC_A.MRAB' in on_disk(root) and led.owners('OBJECT/EDF6VC_A.MRAB') == ['testrange'],
               'a source the range still needs kept, the range its only owner')
        a = sgo.read(open(led.disk('OBJECT/EDF6VC_A.SGO'), 'rb').read())[1]['animation_model'][0][0]
        expect(a == 'app:/object/edf6vc_ab.mrab', f"the jets' SGO on the target: {a}")
        range_install(root, ['EDF6VC_A.MRAB'])
        led = ledger.Ledger(root)
        tr = sgo.read(open(led.disk('OBJECT/EDF6TR_A.SGO'), 'rb').read())[1]['animation_model'][0][0]
        expect(tr == 'app:/object/edf6vc_ab.mrab' and 'EDF6VC_A.MRAB' not in on_disk(root),
               f"the range again: its SGO on the target ({tr}), the old source released and gone")
        expect(led.owners('OBJECT/EDF6VC_AB.MRAB') == ['jets', 'testrange'], 'the target the jets\' and the range\'s')
        led.release('jets', sorted(set(led.owned_by('jets'))), writer=True)   # make_jets.py --remove
        expect('EDF6VC_AB.MRAB' in on_disk(root) and ledger.Ledger(root).owners('OBJECT/EDF6VC_AB.MRAB') == ['testrange'],
               'uninstalling the jets keeps the target the range needs')
        ledger.Ledger(root).release('testrange', sorted(set(ledger.Ledger(root).owned_by('testrange'))), writer=True)
        expect(on_disk(root) == set(), f'uninstalling both leaves nothing: {sorted(on_disk(root))}')
        expect(not os.path.isfile(os.path.join(root, 'Mods', ledger.MANIFEST)), 'and an empty ledger')


def own_named() -> None:
    """OWN_MODELS: sources whose models share one name (the Dreadnought's three emplacements, each v603_flak.mdb as the
    tracked builder writes it) merge with each model named after its source, every SGO following."""
    srcs = texshare.SHARED['EDF6VC_EMP.MRAB']
    expect(srcs == ('EDF6VC_EMP_MID.MRAB', 'EDF6VC_EMP_SHORT.MRAB', 'EDF6VC_EMP_LONG.MRAB')
           and all(texshare.SHARED_IN[s] == 'EDF6VC_EMP.MRAB' and texshare.OWN_MODELS[s] == 'v603_flak' for s in srcs),
           'the three emplacement archives one target, their models renamed')
    expect(texshare.model_name('EDF6VC_EMP_SHORT.MRAB', 'v603_flak_lod1.mdb') == 'edf6vc_emp_short_lod1.mdb'
           and texshare.model_name('EDF6VC_EMP_SHORT.MRAB', 'other.mdb') == 'other.mdb'
           and texshare.model_name('EDF6VC_A.MRAB', 'v603_flak.mdb') == 'v603_flak.mdb', 'model_name')
    hull = {'hull.dds': b'HULL'}
    files = {}
    for k, s in enumerate(srcs):
        files[f'OBJECT/{s}'] = archive({**hull, f'gun{k}.dds': b'GUN%d' % k},
                                        {'v603_flak.mdb': model('hull.dds', f'gun{k}.dds'), 'v603_flak_lod1.mdb': model('hull.dds')})
        files[f'OBJECT/{s.replace(".MRAB", ".SGO")}'] = vehicle(s, 'v603_flak.mdb', ['v603_flak.mdb', 'v603_flak_lod1.mdb'])
    raises(lambda: texshare.merge([(s, files[f'OBJECT/{s}']) for s in srcs]), 'unrenamed, one model name in three sources refused')
    expect(texshare.own_models('EDF6VC_A.MRAB', A) == A, 'own_models: an archive not in OWN_MODELS unchanged')
    out = texshare.apply(dict(files), 'EDF6VC_EMP.MRAB')
    m = rab_read(out['OBJECT/EDF6VC_EMP.MRAB'])
    got = [f.name for f in m.files if f.folder == texshare.MODEL]
    expect(got == ['edf6vc_emp_mid.mdb', 'edf6vc_emp_mid_lod1.mdb', 'edf6vc_emp_short.mdb', 'edf6vc_emp_short_lod1.mdb',
                   'edf6vc_emp_long.mdb', 'edf6vc_emp_long_lod1.mdb'], f'each model named after its source: {got}')
    hd = sorted(f.name for f in m.files if f.folder == texshare.HD)
    expect(hd == ['gun0.dds', 'gun1.dds', 'gun2.dds', 'hull.dds'], f'the hull plating once: {hd}')
    long = sgo.read(out['OBJECT/EDF6VC_EMP_LONG.SGO'])[1]['animation_model'][0]
    expect(long[0] == 'app:/object/edf6vc_emp.mrab' and long[1] == 'edf6vc_emp_long.mdb'
           and [r[0] for r in long[2]] == ['edf6vc_emp_long.mdb', 'edf6vc_emp_long_lod1.mdb'],
           f'an SGO on the target, its model and LOD rows renamed: {long}')
    expect(texshare.problems(out) == [], 'the merged output passes problems')
    stale = dict(out)
    stale['OBJECT/EDF6VC_EMP_MID.SGO'] = vehicle('EDF6VC_EMP.MRAB', 'v603_flak.mdb', [])
    expect(len(texshare.problems(stale)) == 1, 'an SGO on the target still naming v603_flak.mdb is a problem')


def emp_registry() -> None:
    """tools/make_emp.py: the three kinds one generator, one ledger owner, one build-cache group; the old per-kind
    tools gone from every registry."""
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
    import buildcache
    import make_emp
    import vcobjects
    expect(make_emp.KINDS == ('emp_mid', 'emp_short', 'emp_long') and make_emp.OWNER in ledger.OWNERS
           and make_emp.OWNER in buildcache.GROUPS and buildcache.tool(make_emp.OWNER) is make_emp, 'make_emp registered')
    old = {f'emp_{k}' for k in ('mid', 'short', 'long')}
    expect(not old & set(ledger.OWNERS) and not old & set(buildcache.GROUPS), 'the per-kind owners and groups retired')
    expect(all(vcobjects.GROUND_VEHICLES[k].tool == 'make_emp' for k in make_emp.KINDS), 'every emplacement built by make_emp')
    tools = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools')
    expect(not any(os.path.exists(os.path.join(tools, f'make_{k}.py')) for k in old), 'the per-kind generators deleted')
    names = make_emp.names()
    expect('OBJECT/EDF6VC_EMP.MRAB' in names and not any(n.endswith(('_MID.MRAB', '_SHORT.MRAB', '_LONG.MRAB')) for n in names),
           f'names: one archive for the three: {names}')


def main() -> int:
    merging()
    own_named()
    emp_registry()
    ledger_moves(applying())
    print(f'{failures} failure(s)')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
