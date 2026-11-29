"""Model archives that are always loaded together, merged into one archive with one copy of each texture (mem-2).

The engine builds a texture map per archive and a model binds its material textures by filename in its own archive's
map only (docs/mdb-format.md §1: EDF.dll 0x110b03b hands the loader the archive's own TEXTURE map, 0x110f640 looks the
filename up there, a miss is a null texture; there is no lookup in another archive's map). So two models can share a
texture only by living in the same archive: one archive with several models and one copy of the textures, each SGO
naming its own model in it (as the stock BOMBER501.MRAB: bomber501.mdb and bomber501_2.mdb, or MOB.MRAB's five people).

SHARED lists the merges: each target's sources are what a generator builds (and what its checks measure), and `apply`
is the generator's last step, so what is written has the target only:

  * every TEXTURE / HD-TEXTURE pair of the same content once, under the first source's name (a name another source
    uses for other content gets the source's stem in front); a model whose texture is renamed has its filename
    rewritten;
  * every MODEL member of every source (their names must not collide: a source built on a host model whose name the
    other sources' carry too, OWN_MODELS, has its models renamed to its own stem first, and every SGO that draws from
    it names them so);
  * members in folder-table order, TEXTURE -> MODEL -> HD-TEXTURE (mdb.insert_member: the load-order contract);
  * every SGO in the output that drew from a source draws from the target (its model and LOD table as they were),
    the battle's model and a unified file's menu model alike (menu_animation_model: the room / HQ preview's).

Only sources one generator builds together are merged (one ledger owner, pylib/ledger.py, one build cache group): the
jets' four (tools/make_jets.py), the C-130's two (tools/make_c130.py) and the Dreadnought's three secondary-turret
emplacements (tools/make_emp.py). Another writer of an SGO on one of these
models (testrange/gen.py) asks `installed` which archive is there and `redirect`s its SGO to it.

Not merged, by measure (2026-11-29, the installed archives, members uncompressed; a merge pays only where its archives
are always resident together, src/preload_set_logic.h decides what a mission loads):
  * the Dreadnought and its four fighters (tools/make_dreadnought.py, EDF6VC_DN_*.MRAB): the ship carries a copy of each
    fighter's textures for the fighters parked in its bays (10.9 MB of its 59.1). But the fighters' models are also the
    four support aircraft's (vcobjects.SUPPORT_JETS, Body::sup*), whose bodies every mission with the support bar on
    preloads (SupportPreloadCatalog; SupportConfig.disabled is 0 by default), while the Dreadnought is loaded only when
    a member equips its call. One archive for all five: +48.5 MB in every mission without the Dreadnought. The ship
    with the fighters and the supports on the fighter archives apart: +1.4 MB when both are loaded (the default with
    the Dreadnought equipped: the fighters' models twice), -10.9 MB only without the support bar. Neither is a gain.
  * the Dreadnought with its emplacements (EDF6VC_EMP.MRAB wears the hull's 33.7 MB plating): the emplacements are
    calls of their own (src/calls.inc), the Dreadnought's turrets fire their rounds, not their models.
  * the rest (`python pylib/texshare.py <Mods/OBJECT> <every EDF6VC_*.MRAB>`: 582 MB of texture copies among 135
    archives): the largest groups are one vehicle's colour variants (EDF6VC_OPTIC_V515_RETROBALAM*, _V504_BEGARUTA*,
    _V612_NIX_*: the optics generator's per-variant cockpit archives, one per vehicle variant a mission spawns), stock
    hulls a generated vehicle shares with an optics archive (V505 / V403 / V404 tanks, the 410 heli), or vehicles of
    different calls (VULCAN / QUADVULCAN, KATYUSHA / V607): none of them is loaded as a set, so one archive would load
    every member's models for any one of them.

  python pylib/texshare.py [Mods/OBJECT dir] [A,B,...]...   duplicate texture bytes across the given archives
"""
from __future__ import annotations

import collections
import hashlib
import os
import sys
from typing import Callable, Iterable

from mdb import Rab, RabFile, _raw_size, cmpl_compress, folder_order_ok, mdb_read, mdb_write, rab_read, rab_write

FOLDERS = ['TEXTURE', 'MODEL', 'HD-TEXTURE']
TEXTURE, MODEL, HD = range(3)

# target archive -> the archives merged into it, in order (the first one's texture names win)
SHARED: dict[str, tuple[str, ...]] = {
    # tools/make_jets.py: the elevon bomber (strike / fighter jets), the interceptor's and the multirole's bombers and
    # the transport heli; all preloaded every mission (src/jet_spawn.cpp PreloadJets), sharing the 410's
    # helicopter_body_* and the F-16 cockpit (cockpits.graft_files)
    'EDF6VC_AIRCRAFT.MRAB': ('EDF6VC_JET.MRAB', 'EDF6VC_INTERCEPTOR.MRAB', 'EDF6VC_MULTIROLE.MRAB',
                             'EDF6VC_HELI_TRANSPORT.MRAB'),
    # tools/make_c130.py: the AC-130 and the paratroop plane, one airframe's textures twice
    'EDF6VC_C130.MRAB': ('EDF6VC_C130_GUNSHIP.MRAB', 'EDF6VC_C130_TRANSPORT.MRAB'),
    # tools/make_emp.py: the Dreadnought's secondary turrets on their bases (pylib/emplacement_model.py), each plated
    # with the Dreadnought hull's four 4K maps (VH_DreadH_ID01_Inst, 33.7 MB) and its own gun's. Measured on the
    # 2026-11 install, members uncompressed: 19.1 + 19.3 + 19.5 = 57.7 MB apart, 24.1 MB merged. Each is its own call
    # (src/calls.inc), preloaded by the mission's set (src/preload_set_logic.h): one of them alone loads 4.8 MB more
    # than before, two 14.5 MB less, all three 33.6 MB less.
    'EDF6VC_EMP.MRAB': ('EDF6VC_EMP_MID.MRAB', 'EDF6VC_EMP_SHORT.MRAB', 'EDF6VC_EMP_LONG.MRAB'),
}
SHARED_IN: dict[str, str] = {src: target for target, srcs in SHARED.items() for src in srcs}
# A source whose models are named after the host model it was built on (and so are the other sources'): source ->
# that host stem. Its MODEL members `<host>*.mdb` (the model, its LODs: model_lod.lod_name) are `<source stem>*.mdb`
# in the target. The emplacements are each built on the stock V603 (pylib/tracked_combat_model.py HOST_MDB).
OWN_MODELS: dict[str, str] = {src: 'v603_flak' for src in SHARED['EDF6VC_EMP.MRAB']}


class TexShareError(ValueError):
    pass


def _req(ok: bool, what: str) -> None:
    if not ok:
        raise TexShareError(what)


def tex_key(name: str) -> str:
    """The name a TEXTURE member is mapped under (`x.lod.dds` -> `x.dds`, EDF.dll 0x110b182), an HD member's own."""
    return name.replace('.lod.', '.', 1)


def _digest(stored: bytes) -> str:
    return hashlib.sha1(stored).hexdigest()


def _textures(rab: Rab) -> dict[str, list[RabFile]]:
    """Texture map name (lowercase) -> its members (the TEXTURE lod, the HD-TEXTURE one), archive order."""
    out: dict[str, list[RabFile]] = collections.defaultdict(list)
    for f in rab.files:
        if f.folder in (TEXTURE, HD):
            out[tex_key(f.name).lower()].append(f)
    return out


def model_name(src: str, name: str) -> str:
    """A MODEL member `name` of source archive `src` as the target holds it (OWN_MODELS), else as it was."""
    host = OWN_MODELS.get(src.upper())
    if host is None or not name.lower().startswith(host):
        return name
    return src.rsplit('.', 1)[0].lower() + name[len(host):]


def own_models(src: str, data: bytes) -> bytes:
    """Source archive `src`'s bytes with its MODEL members named model_name (unchanged bytes when none is)."""
    rab = rab_read(data)
    renamed = [RabFile(model_name(src, f.name), f.folder, f.flag, f.stored, f.unk) if f.folder == MODEL else f
               for f in rab.files]
    if all(a.name == b.name for a, b in zip(rab.files, renamed)):
        return data
    return rab_write(Rab(rab.version, rab.folders, renamed))


def _content(members: list[RabFile]) -> tuple:
    return tuple(sorted((f.folder, _digest(f.stored)) for f in members))


def merge(archives: list[tuple[str, bytes]]) -> bytes:
    """`archives` ([(file name, bytes)], each with the stock folders TEXTURE, MODEL, HD-TEXTURE) as one archive."""
    _req(len(archives) >= 2, 'nothing to merge')
    seen: dict[tuple, str] = {}             # texture content -> its name in the target
    taken: dict[str, tuple] = {}            # name (lowercase) in the target -> its content
    tex: list[RabFile] = []
    models: list[RabFile] = []
    hd: list[RabFile] = []
    version = None
    for file, data in archives:
        rab = rab_read(data)
        _req(rab.folders == FOLDERS, f'{file}: folders {rab.folders}, not {FOLDERS}')
        _req(folder_order_ok(rab), f'{file}: members not in folder order')
        version = rab.version if version is None else version
        _req(rab.version == version, f'{file}: archive version {rab.version} != {version}')
        stem = file.rsplit('.', 1)[0].lower()
        rename: dict[str, str] = {}         # this source's texture map name (lowercase) -> its name in the target
        for key, members in _textures(rab).items():
            content = _content(members)
            if content in seen:
                rename[key] = seen[content]
                continue
            name, prefix = tex_key(members[0].name), ''
            if name.lower() in taken:
                prefix = f'{stem}_'
                name = prefix + name
                _req(name.lower() not in taken, f'{file}: {name} taken twice')
            seen[content] = name
            taken[name.lower()] = content
            rename[key] = name
            for f in members:
                (tex if f.folder == TEXTURE else hd).append(RabFile(prefix + f.name, f.folder, f.flag, f.stored, f.unk))
        own = set(rename)
        for f in rab.files:
            if f.folder != MODEL:
                continue
            _req(all(f.name.lower() != m.name.lower() for m in models), f'{file}: model {f.name} is in another source')
            md = mdb_read(f.data)
            changed = False
            for t in md.textures:
                key = t.filename.lower()
                if key not in own:
                    # bound to nothing in its own archive: it must not start binding another source's texture
                    _req(key not in taken, f'{file} {f.name}: {t.filename} unbound at home, another source has it')
                    continue
                if rename[key] != t.filename:
                    t.filename = rename[key]
                    changed = True
            stored = f.stored
            if changed:
                raw = mdb_write(md)
                stored = cmpl_compress(raw) if f.stored[:4] == b'CMPL' else raw
            models.append(RabFile(f.name, MODEL, f.flag, stored, f.unk))
    out = Rab(version, list(FOLDERS), tex + models + hd)
    _req(folder_order_ok(out), 'merged members out of folder order')
    return rab_write(out)


def _object_path(file: str) -> str:
    return f'app:/object/{file.lower()}'


def _file(path: str) -> str:
    """An archive path (app:/object/x.mrab) as a file name under OBJECT (X.MRAB)."""
    return path.split('/')[-1].upper()


def _refs(doc) -> list[tuple[str, str, list[str]]]:  # noqa: ANN001 - model_lod._Sgo
    """Every model reference an SGO makes: (key, archive path, [model, its LOD table's models]): the battle's
    animation_model[0] and a unified file's menu_animation_model[0] (pylib/menu_model.py; the room / HQ preview's)."""
    out = []
    ref = doc.model()
    if ref is not None:
        out.append(('animation_model', ref[0], [ref[1], *(n for n, _d in doc.table() or [])]))
    menu = doc.menu_model()
    if menu is not None:
        out.append(('menu_animation_model', menu[0], [menu[1]]))
    return out


def redirect(data: bytes, moved: dict[str, str]) -> bytes:
    """An SGO's bytes with each model reference (animation_model[0], menu_animation_model[0]) whose archive is one of
    `moved`'s keys (file names under OBJECT) drawn from its target, its model and LOD table rows as that target names
    them (model_name); anything else as it was. Unchanged bytes when it draws from none of them. The menu's reference is
    a copy of the battle's (pylib/menu_model.py vehicle_menu_keys) made before the merge: left on the source, the
    preview loads an archive that is not installed, gets no model and crashes (EDF.dll 0x1100303, 整备 -> 载具)."""
    import model_lod
    if data[:4] not in (b'DSGO', b'SGO\0'):
        return data
    doc = model_lod._Sgo(data)
    if not any(_file(path) in moved for _k, path, _m in _refs(doc)):
        return data
    return doc.with_moved(lambda path: _object_path(moved[_file(path)]) if _file(path) in moved else None,
                          lambda path, name: model_name(_file(path), name))


def apply(files: dict[str, bytes], target: str) -> dict[str, bytes]:
    """`files` (a generator's output, Mods path -> bytes, holding every source of SHARED[target]) with them merged
    into OBJECT/<target> and every SGO in it redirected there. Checked (problems) before it returns."""
    srcs = SHARED[target]
    rels = {s: f'OBJECT/{s}' for s in srcs}
    missing = [r for r in rels.values() if r not in files]
    _req(not missing, f'{target}: sources not built: {missing}')
    _req(f'OBJECT/{target}' not in files, f'{target} already in the output')
    out = {rel: data for rel, data in files.items() if rel not in rels.values()}
    out[f'OBJECT/{target}'] = merge([(s, own_models(s, files[rels[s]])) for s in srcs])
    moved = {s: target for s in srcs}
    for rel, data in out.items():
        if rel.upper().startswith('OBJECT/') and rel.upper().endswith('.SGO'):
            out[rel] = redirect(data, moved)
    bad = problems(out)
    _req(not bad, '; '.join(bad))
    return out


def names(rels: Iterable[str]) -> list[str]:
    """A generator's output paths (its sources') as written: each SHARED source's path its target's, once."""
    out: list[str] = []
    for rel in rels:
        head, _, file = rel.rpartition('/')
        if head.upper() == 'OBJECT' and file.upper() in SHARED_IN:
            rel = f'{head}/{SHARED_IN[file.upper()]}'
        if rel not in out:
            out.append(rel)
    return out


def installed(file: str, exists: Callable[[str], bool]) -> str:
    """The archive (file name under OBJECT) a model built as `file` is in on disk: its SHARED target when that
    `exists`, else `file`."""
    target = SHARED_IN.get(file.upper())
    return target if target is not None and exists(target) else file


def moved(exists: Callable[[str], bool]) -> dict[str, str]:
    """Every SHARED source -> its target, for the targets that `exists` (file names under OBJECT)."""
    return {s: t for s, t in SHARED_IN.items() if exists(t)}


def problems(files: dict[str, bytes]) -> list[str]:
    """In `files`: no SGO draws from a SHARED source when its target is there; every SHARED target is in folder order,
    holds each model an SGO in `files` names in it, every texture its models name, and no texture twice."""
    import model_lod
    bad: list[str] = []
    up = {rel.upper(): rel for rel in files}
    for target in SHARED:
        rel = up.get(f'OBJECT/{target}')
        if rel is None:
            continue
        rab = rab_read(files[rel])
        if rab.folders != FOLDERS or not folder_order_ok(rab):
            bad.append(f'{target}: folders {rab.folders} / members not in TEXTURE, MODEL, HD-TEXTURE order')
        maps = {tex_key(f.name).lower() for f in rab.files if f.folder == TEXTURE}
        contents = collections.Counter(_content(m) for m in _textures(rab).values())
        bad += [f'{target}: a texture {n} times' for n in contents.values() if n > 1]
        for f in rab.files:
            if f.folder == MODEL:
                lost = sorted({t.filename for t in mdb_read(f.data).textures if t.filename.lower() not in maps})
                if lost:
                    bad.append(f'{target} {f.name}: textures not in the archive: {lost}')
        for src in SHARED[target]:
            if f'OBJECT/{src}' in up:
                bad.append(f'{target}: its source {src} written too')
    for rel in sorted(files):
        data = files[rel]
        if not rel.upper().endswith('.SGO') or data[:4] not in (b'DSGO', b'SGO\0'):
            continue
        for key, path, models in _refs(model_lod._Sgo(data)):
            file = _file(path)
            if file in SHARED_IN and f'OBJECT/{SHARED_IN[file]}' in up:
                bad.append(f'{rel}: {key} draws from {file}, merged into {SHARED_IN[file]}')
            if file in SHARED and f'OBJECT/{file}' in up:
                members = {f.name.lower() for f in rab_read(files[up[f'OBJECT/{file}']]).files if f.folder == MODEL}
                lost = [n for n in models if n.lower() not in members]
                if lost:
                    bad.append(f'{rel}: {key}: {file} has no {lost}')
    return bad


# ------------------------------------------------------------------------------------------------- report


def duplicates(archives: dict[str, bytes]) -> tuple[int, int, list[tuple[int, int, tuple[str, ...]]]]:
    """Texture members (TEXTURE / HD-TEXTURE) of `archives` (name -> bytes) of the same stored bytes: (texture bytes
    in all, bytes a single copy each would save, [(bytes saved, textures, the archives sharing them)] largest first).
    Sizes are uncompressed (CMPL raw size)."""
    by: dict[str, list[tuple[str, int]]] = collections.defaultdict(list)
    total = 0
    for name, data in archives.items():
        rab = rab_read(data)
        for f in rab.files:
            if rab.folders[f.folder] in ('TEXTURE', 'HD-TEXTURE'):
                size = _raw_size(f.stored)
                by[_digest(f.stored)].append((name, size))
                total += size
    groups: dict[tuple[str, ...], list[int]] = collections.defaultdict(lambda: [0, 0])
    dup = 0
    for hits in by.values():
        if len(hits) > 1:
            extra = sum(s for _n, s in hits[1:])
            dup += extra
            g = groups[tuple(sorted({n for n, _s in hits}))]
            g[0] += extra
            g[1] += 1
    return total, dup, sorted(((b, n, k) for k, (b, n) in groups.items()), reverse=True)


def merged_size(archives: dict[str, bytes]) -> tuple[int, int]:
    """(bytes of `archives` apart, bytes merged with one copy of each texture), members uncompressed."""
    apart = 0
    seen: dict[tuple, int] = {}
    for data in archives.values():
        rab = rab_read(data)
        for f in rab.files:
            size = _raw_size(f.stored)
            apart += size
            key = (TEXTURE if f.folder != MODEL else MODEL, _digest(f.stored), f.name.lower() if f.folder == MODEL else '')
            seen[key] = size
    return apart, sum(seen.values())


def main(argv: list[str]) -> int:
    if argv:
        folder = argv[0]
    else:
        import gamedir
        game = gamedir.find()
        if game is None:
            print('no game found: python pylib/texshare.py <Mods/OBJECT folder>')
            return 2
        folder = os.path.join(game, 'Mods', 'OBJECT')
    sets = [s.split(',') for s in argv[1:]] or [[s for s in SHARED_IN]] + [list(s) for s in SHARED.values()]

    def read(name: str) -> bytes | None:
        p = os.path.join(folder, name)
        return open(p, 'rb').read() if os.path.isfile(p) else None
    for names_ in sets:
        got = {n: read(n) for n in names_}
        missing = [n for n, d in got.items() if d is None]
        have = {n: d for n, d in got.items() if d is not None}
        if missing:
            print(f'not in {folder}: {" ".join(missing)}')
        if len(have) < 2:
            continue
        total, dup, groups = duplicates(have)
        apart, merged = merged_size(have)
        print(f'{",".join(have)}: textures {total / 1e6:.1f} MB, duplicate {dup / 1e6:.1f} MB; '
              f'archives {apart / 1e6:.1f} MB apart, {merged / 1e6:.1f} MB merged')
        for b, n, k in groups:
            print(f'  {b / 1e6:7.2f} MB {n:4d} textures  {" ".join(k)}')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
