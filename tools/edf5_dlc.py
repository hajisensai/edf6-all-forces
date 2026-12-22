"""EDF5 Mission Pack 1's own content EDF6 lacks (two maps, the DLC fortress), installed into Mods under EDF5's names from
what tools/make_edf5_dlc.py pre-generated (edf5port/dlc/): no EDF5 is needed on the player's machine. Without it four
of the pack's missions cannot load: DM015 (OBJECT/E510_DLC_FORTRESS.SGO), DM018 / DM020 (MAP/IG_DESERT508.MAC),
DM019 (MAP/NG_DLC_EDFROOM03.MAC).

    build(root) -> (files, skipped)    files: {Mods path: bytes}, assembled when read; skipped: [(group, why)]
    install(root, files) -> paths      written as OWNER's (pylib/ledger.py); what it wrote before and not now released
    remove(root) -> (deleted, kept)
    unavailable(root) -> [(group, why)]
    offered(root) -> (map files, object files, {group: why})   for the campaign planner (make_edf5_campaign.plan)

The data (edf5port/dlc/, make_edf5_dlc.py writes it):
  registry.json       groups (a map by its name, the fortress by its root SGO: their Mods files, the missions they serve,
                      the EDF6 files they need), every file's final SHA-256 and where its bytes come from, the blobs
  <rel>.members.json  a RAB as pylib/rabpool.py stores one, each row [name, folder, flag, unk0, unk1, sha256, source]:
                      source null = the blob store, else [archive, RAB path, member index, member name] in the
                      player's EDF6 (the members EDF6 already ships are not committed), read and SHA-checked here
  blobs/<sha256>.<codec>.<NNN>   every other stored byte string (a whole file, a RAB member), once however many files
                      hold it, compressed (codec xz, or raw where that is not smaller), split under 50 MB per part
A file of kind 'edf6' is a whole file of the player's EDF6 (a donor map's weather and navmesh: tools/make_edf5_dlc.py).
A file of kind 'havok' is a map's MAD made here: EDF5's (Havok 2015 hkp, stored as the blob 'source') converted to EDF6's
Havok 2020 file on the player's EDF6 'donor' MAD (pylib/hkp_legacy.py convert_mad), so the dig's tools can work on it.

A group is left out, with the reason, when a file of it must be written and one of its EDF6 sources is missing or holds
other bytes (EDF6 updated: SHA-256 checked), when an EDF6 file it needs is gone, or when a file of the same name is in
Mods and is not ours (another mod's: never written over). A file already in Mods as ours with its final bytes needs no
source. The one place that decides it: build writes exactly the rest, and the campaign plan offers only the missions
whose groups are not left out.
"""
from __future__ import annotations

import hashlib
import json
import lzma
import os
import struct
import sys
from collections.abc import Callable, Iterator, Mapping

HERE = os.path.dirname(os.path.abspath(__file__))
import hkp_legacy  # noqa: E402
import ledger  # noqa: E402
from i18n import tr  # noqa: E402
import mdb  # noqa: E402
import rootcpk  # noqa: E402
from modfiles import sha256, sha256_file  # noqa: E402

OWNER = 'edf5dlc'   # pylib/ledger.py OWNERS
# The data: bundled next to the frozen installer (tools/build_release.py), else the source tree's.
DATA = sys._MEIPASS if getattr(sys, 'frozen', False) else os.path.join(HERE, '..')  # type: ignore[attr-defined]
DLC = os.path.join(DATA, 'edf5port', 'dlc')
REGISTRY = 'registry.json'
MEMBERS = '.members.json'
BLOBS = 'blobs'
PART = 45 * 1024 * 1024   # a blob part's largest size: every committed file under 50 MB
ARCHIVES = ('Root.cpk', 'Chunk01.cpk', 'Chunk02.cpk', 'DX11.cpk')


# ------------------------------------------------------------------------------------------- the stored data
def blob_name(sha: str, codec: str, part: int) -> str:
    return f'{BLOBS}/{sha}.{codec}.{part:03d}'


def pack_blob(data: bytes) -> tuple[dict, dict[str, bytes]]:
    """`data` as the store keeps it: ({'size', 'codec', 'parts'}, {stored path: bytes}). xz unless that is not smaller."""
    sha = sha256(data)
    packed = lzma.compress(data, preset=6)
    codec, body = ('xz', packed) if len(packed) < len(data) else ('raw', data)
    parts = [body[i:i + PART] for i in range(0, len(body), PART)] or [b'']
    return ({'size': len(data), 'codec': codec, 'parts': len(parts)},
            {blob_name(sha, codec, i): p for i, p in enumerate(parts)})


def unpack_blob(sha: str, entry: dict, read: Callable[[str], bytes]) -> bytes:
    """A blob's bytes from its stored parts; ValueError when they are not the bytes its name says."""
    body = b''.join(read(blob_name(sha, entry['codec'], i)) for i in range(entry['parts']))
    data = lzma.decompress(body) if entry['codec'] == 'xz' else body
    if len(data) != entry['size'] or sha256(data) != sha:
        raise ValueError(f'blob {sha}: the stored parts do not give its bytes (a damaged install of the tools)')
    return data


def pack(groups: dict[str, dict], made: Mapping[str, bytes], whole: Mapping[str, dict],
         sources: Mapping[str, list], notes: list[str] | None = None,
         havok: Mapping[str, tuple[dict, bytes]] | None = None) -> tuple[dict[str, bytes], dict[str, int]]:
    """The data to commit ({path under DLC: bytes}, {'shared', 'own'}: RAB member bytes read from EDF6 / stored) from
    `made` (Mods path -> the final bytes this data holds), `whole` (Mods path -> its 'edf6' entry) and `sources` (a
    member's SHA-256 -> [archive, RAB path, index, name] of the same stored bytes in EDF6). RAB members with a source
    are not stored. `havok`: Mods path -> (the donor's 'edf6' entry, the final bytes) of a MAD in `made` held as its
    EDF5 bytes and converted at install (kind 'havok'). ValueError for an archive mdb.rab_write would not lay out again
    byte for byte."""
    files: dict[str, dict] = dict(whole)
    blobs: dict[str, dict] = {}
    stored: dict[str, bytes] = {}
    stats = {'shared': 0, 'own': 0}

    def keep(data: bytes) -> str:
        sha = sha256(data)
        if sha not in blobs:
            blobs[sha], parts = pack_blob(data)
            stored.update(parts)
        return sha

    for rel, data in made.items():
        if havok and rel in havok:
            donor, final = havok[rel]
            files[rel] = {'kind': 'havok', 'source': keep(data), 'donor': {k: donor[k] for k in ('archive', 'path', 'sha')},
                          'sha': sha256(final), 'size': len(final)}
            continue
        if not rel.upper().endswith('.RAB'):
            files[rel] = {'kind': 'blob', 'sha': keep(data), 'size': len(data)}
            continue
        rab = mdb.rab_read(data)
        if mdb.rab_write(rab) != data:
            raise ValueError(f'{rel}: mdb.rab_write does not rebuild it byte for byte')
        rows = []
        for f in rab.files:
            sha = sha256(f.stored)
            src = sources.get(sha)
            stats['shared' if src else 'own'] += len(f.stored)
            if not src:
                keep(f.stored)
            rows.append([f.name, f.folder, f.flag, f.unk[0], f.unk[1], sha, list(src) if src else None])
        m = {'version': rab.version, 'folders': rab.folders, 'files': rows}
        stored[rel + MEMBERS] = (json.dumps(m, ensure_ascii=False, indent=0) + '\n').encode('utf-8')
        files[rel] = {'kind': 'rab', 'sha': sha256(data), 'size': len(data)}
    missing = sorted(rel for g in groups.values() for rel in g['files'] if rel not in files)
    if missing:
        raise ValueError(f'group files with no data: {missing}')
    reg = {'version': 1, 'groups': groups, 'files': dict(sorted(files.items())), 'blobs': dict(sorted(blobs.items())),
           'notes': list(notes or [])}
    stored[REGISTRY] = (json.dumps(reg, ensure_ascii=False, indent=1) + '\n').encode('utf-8')
    return stored, stats


def _read_data(rel: str) -> bytes:
    if getattr(sys, 'frozen', False):
        import install_assets
        return install_assets.read('edf5port/dlc/' + rel)
    with open(os.path.join(DLC, *rel.split('/')), 'rb') as f:
        return f.read()


def registry() -> dict:
    """The registry; {} when the data is not there (not generated: nothing is offered)."""
    path = os.path.join(DLC, REGISTRY)
    if not os.path.isfile(path):
        return {}
    with open(path, encoding='utf-8') as f:
        return json.load(f)


def manifest(rel: str) -> dict:
    """RAB `rel`'s member manifest (rabpool's layout, with a source column)."""
    return json.loads(_read_data(rel + MEMBERS).decode('utf-8'))


# ------------------------------------------------------------------------------------------- the player's EDF6
class Edf6:
    """The player's EDF6 archives, read on demand (nothing written). An archive that is missing or unreadable is
    recorded with why: whatever needs it is unavailable, said so."""

    def __init__(self, root: str) -> None:
        self.games: dict[str, rootcpk.Game] = {}
        self.broken: dict[str, str] = {}
        self.where: dict[str, str] = {}   # Mods-style path (upper case) -> the first archive holding it
        self.keys: dict[str, dict[str, tuple[str, str]]] = {}   # archive -> {upper-case path: its index key}
        for name in ARCHIVES:
            path = os.path.join(root, name)
            if not os.path.isfile(path):
                self.broken[name] = f'没有 {name}'
                continue
            try:
                game = rootcpk.Game(root, name)
            except (OSError, ValueError, struct.error) as e:
                self.broken[name] = f'{name} 读不了（{type(e).__name__}: {e}）'
                continue
            self.games[name] = game
            self.keys[name] = {f'{d}/{n}'.upper(): (d, n) for d, n in game.cpk.index}
            for rel in self.keys[name]:
                self.where.setdefault(rel, name)

    def missing(self, archive: str, rel: str) -> str | None:
        """Why `rel` cannot be read from `archive`, None when it can."""
        if archive in self.broken:
            return self.broken[archive]
        if archive not in self.games:
            return f'没有 {archive}'
        if rel.upper() not in self.keys[archive]:
            return f'EDF6 的 {archive} 里没有 {rel}'
        return None

    def read(self, archive: str, rel: str) -> bytes:
        return self.games[archive].read(*self.keys[archive][rel.upper()])

    def stamp(self, archive: str) -> tuple[str, int, int]:
        path = self.games[archive].cpk.path
        st = os.stat(path)
        return path, st.st_mtime_ns, st.st_size


# What was read and hashed in this process, by the archive file's identity: the plan and the install of one installer
# run read each source once (the archives are hundreds of MB).
_FILE_SHA: dict[tuple, str] = {}
_MEMBER_SHA: dict[tuple, list[tuple[str, str]]] = {}


def _whole_file(e6: Edf6, src: dict) -> tuple[bytes, str]:
    """The registry pins the compact RAB, while some CPKs pad the HD section.
    Never accept different members: the assembled bytes must match the same digest."""
    raw = e6.read(src['archive'], src['path'])
    digest = sha256(raw)
    if digest != src['sha'] and src['path'].upper().endswith('.RAB'):
        try:
            compact = mdb.rab_write(mdb.rab_read(raw))
        except (AssertionError, ValueError, IndexError, struct.error, UnicodeDecodeError):
            return raw, digest
        return compact, sha256(compact)
    return raw, digest


def _file_sha(e6: Edf6, src: dict) -> str:
    key = (*e6.stamp(src['archive']), src['path'].upper(), src['sha'])
    if key not in _FILE_SHA:
        _FILE_SHA[key] = _whole_file(e6, src)[1]
    return _FILE_SHA[key]


def _member_shas(e6: Edf6, archive: str, rel: str) -> list[tuple[str, str]]:
    """[(name, sha256 of the stored bytes)] of RAB `rel`'s members, in order."""
    key = (*e6.stamp(archive), rel.upper())
    if key not in _MEMBER_SHA:
        rab = mdb.rab_read(e6.read(archive, rel))
        _MEMBER_SHA[key] = [(f.name, sha256(f.stored)) for f in rab.files]
    return _MEMBER_SHA[key]


def _installed_sha(path: str) -> str | None:
    """SHA-256 of a file in Mods as modfiles.sha256_file sees it (a pooled map archive: its original's; cached by its
    stat: the installed maps are hundreds of MB)."""
    if not os.path.isfile(path):
        return None
    st = os.stat(path)
    key = (os.path.normcase(os.path.abspath(path)), st.st_mtime_ns, st.st_size)
    if key not in _FILE_SHA:
        _FILE_SHA[key] = sha256_file(path)
    return _FILE_SHA[key]


def source_problems(e6: Edf6, rel: str, entry: dict) -> list[str]:
    """Why file `rel` (registry entry) cannot be put together from the player's EDF6 and the store: [] when it can."""
    out: list[str] = []
    if entry['kind'] in ('edf6', 'havok'):
        src = entry['donor'] if entry['kind'] == 'havok' else entry
        why = e6.missing(src['archive'], src['path'])
        if why is None and _file_sha(e6, src) != src['sha']:
            why = f"EDF6 的 {src['path']} 不是生成时的那份（游戏更新过？）"
        return [why] if why else []
    if entry['kind'] != 'rab':
        return out
    rows = manifest(rel)['files']
    for src in sorted({tuple(row[6][:2]) for row in rows if row[6]}):
        why = e6.missing(*src)
        if why is None:
            try:
                have = _member_shas(e6, *src)
            except (AssertionError, ValueError, IndexError, struct.error, UnicodeDecodeError) as e:
                why = f'EDF6 的 {src[1]} 不再是可读的 RAB（{type(e).__name__}: {e}）'
        if why:
            out.append(why)
            continue
        for row in rows:
            if not row[6] or tuple(row[6][:2]) != src:
                continue
            index, name = row[6][2], row[6][3]
            if index >= len(have) or have[index] != (name, row[5]):
                out.append(f'EDF6 的 {src[1]} 里 {name} 不是生成时的那份（游戏更新过？）')
                break
    return out


# ------------------------------------------------------------------------------------------- deciding
def _not_ours(led: ledger.Ledger, rel: str, sha: str) -> bool:
    """A file in Mods this install must not write over (Ledger.blocked, but a file it shares with another of our tools
    is fine while that one holds the same bytes): bytes no writer of ours ever wrote there (refused: the installer
    reports it), or the current file of another of our tools with other bytes."""
    if not led.blocked(OWNER, rel):
        return False
    return led.state(rel) == ledger.FOREIGN or _installed_sha(led.disk(rel)) != sha


Underlaid = Callable[[str, ledger.Ledger, dict[str, str]], set[str]]


def _in_place(led: ledger.Ledger, rel: str, sha: str, over: set[str] | frozenset[str] = frozenset()) -> bool:
    """Ours already, with its final bytes (or `over`: as the map underlay, which runs after this step, left them over
    these bytes): nothing to write (install skips it alike), no source needed."""
    if OWNER not in led.owners(rel):
        return False
    if rel in over or _installed_sha(led.disk(rel)) == sha:
        return True
    # The final installer pass replaces the template with a bake of the installed
    # MAC/MAD. Only that pass may reuse it and validate its key after the map changes.
    import rebuild_navigation
    return rebuild_navigation.finalized(led, rel)


def unavailable(root: str, underlaid: Underlaid | None = None) -> list[tuple[str, str]]:
    """The groups build leaves out, [(group, why)]: map groups by map name ('IG_DESERT508'), object groups by their
    root SGO ('OBJECT/E510_DLC_FORTRESS.SGO'), the keys make_edf5_campaign's skip texts use. `underlaid` (the map
    underlay runs after this step: tools/make_map_underlay.py underlaid_files): a map Mods holds as the underlay left it
    over these files' bytes is in place too, as install takes it: its EDF6 sources are not read and hashed (they were,
    at every install: 3 s of a reinstall, 2026-12-02)."""
    reg = registry()
    if not reg:
        return []
    led = ledger.Ledger(root)
    e6 = Edf6(root)
    over = underlaid(root, led, {rel: entry['sha'] for rel, entry in reg['files'].items()
                                 if OWNER in led.owners(rel)}) if underlaid else set()
    out: list[tuple[str, str]] = []
    for name, group in reg['groups'].items():
        why: list[str] = []
        foreign = [rel for rel in group['files'] if _not_ours(led, rel, reg['files'][rel]['sha'])]
        if foreign:
            why.append(f"Mods 里已有别的 MOD 的文件：{', '.join(foreign)}")
        gone = [rel for rel in group['needs'] if rel.upper() not in e6.where]
        if gone:
            why.append(f"EDF6 里没有 {', '.join(gone)}")
        for rel in group['files']:
            if rel in foreign or _in_place(led, rel, reg['files'][rel]['sha'], over):
                continue
            why += source_problems(e6, rel, reg['files'][rel])
        if why:
            out.append((name, '；'.join(dict.fromkeys(why))))
    return out


def offered(root: str, underlaid: Underlaid | None = None) -> tuple[set[str], set[tuple[str, str]], dict[str, str]]:
    """For make_edf5_campaign.plan: (the map names 'X.MAC' and the (folder, name) files the install will write, and
    {group: why} for those it leaves out); `underlaid`: unavailable's."""
    reg = registry()
    why = dict(unavailable(root, underlaid))
    maps = {f'{g}.MAC' for g, group in reg.get('groups', {}).items() if group['kind'] == 'map' and g not in why}
    names = {tuple(rel.upper().split('/', 1)) for g, group in reg.get('groups', {}).items()
             if group['kind'] == 'object' and g not in why for rel in group['files']}
    return maps, names, why   # type: ignore[return-value]


# ------------------------------------------------------------------------------------------- putting together
def assemble(rel: str, entry: dict, e6: Edf6, blobs: Mapping[str, dict]) -> bytes:
    """File `rel`'s final bytes; ValueError when they are not the ones the registry names."""
    kind = entry['kind']
    if kind == 'edf6':
        data, _ = _whole_file(e6, entry)
    elif kind == 'blob':
        data = unpack_blob(entry['sha'], blobs[entry['sha']], _read_data)
    elif kind == 'havok':
        donor = entry['donor']
        data = hkp_legacy.convert_mad(unpack_blob(entry['source'], blobs[entry['source']], _read_data),
                                      e6.read(donor['archive'], donor['path']))
    elif kind == 'rab':
        m = manifest(rel)
        stored: dict[int, bytes] = {}
        by_src: dict[tuple[str, str], list[int]] = {}
        for i, row in enumerate(m['files']):
            if row[6]:
                by_src.setdefault((row[6][0], row[6][1]), []).append(i)
            else:
                stored[i] = unpack_blob(row[5], blobs[row[5]], _read_data)
        for (archive, path), rows in by_src.items():   # each EDF6 archive read once, dropped after
            src = mdb.rab_read(e6.read(archive, path)).files
            for i in rows:
                f = src[m['files'][i][6][2]]
                if f.name != m['files'][i][6][3] or sha256(f.stored) != m['files'][i][5]:
                    raise ValueError(f'{rel}: EDF6 {path} member {f.name} is not the one recorded')
                stored[i] = f.stored
        data = mdb.rab_write(mdb.Rab(m['version'], m['folders'],
                                     [mdb.RabFile(r[0], r[1], r[2], stored[i], (r[3], r[4]))
                                      for i, r in enumerate(m['files'])]))
    else:
        raise ValueError(f'{rel}: unknown kind {kind}')
    if hashlib.sha256(data).hexdigest() != entry['sha']:
        raise ValueError(f'{rel}: not the file the registry lists (a damaged install of the tools)')
    return data


class Files(Mapping[str, bytes]):
    """{Mods path: bytes} of the groups build keeps, each file put together when read (hundreds of MB each: never all
    in memory at once). sha(rel) is its final SHA-256 without reading it."""

    def __init__(self, root: str, rels: list[str], reg: dict) -> None:
        self.root, self.rels, self.reg = root, rels, reg
        self._e6: Edf6 | None = None

    def __getitem__(self, rel: str) -> bytes:
        if rel not in self.rels:
            raise KeyError(rel)
        if self._e6 is None:
            self._e6 = Edf6(self.root)
        return assemble(rel, self.reg['files'][rel], self._e6, self.reg['blobs'])

    def for_install(self, rel: str) -> bytes:
        """Only cache generated Havok conversions. Raw game files and donor archives stay local.
        The packaged registry already pins every output byte, independent of a particular PC or release."""
        import prebuilt
        if rel not in self.rels:
            raise KeyError(rel)
        entry = self.reg['files'][rel]
        if entry['kind'] != 'havok' or not rel.startswith('MAP/') or not rel.endswith('.MAD') or not prebuilt.enabled():
            return self[rel]
        group = 'edf5dlc/' + rel
        key = sha256((group + ':' + entry['sha']).encode('ascii'))
        expected = (rel, entry['sha'], entry['size'])
        fetched = prebuilt.fetch(group, key, expected=expected)
        if fetched is not None:
            print(f'  [prebuilt] {rel} ({len(fetched[rel])} bytes)')
            return fetched[rel]
        data = self[rel]  # assemble verifies the final bytes against entry['sha']
        if prebuilt.seeding() and prebuilt.upload(group, key, {rel: data}) is False:
            prebuilt.seed_failed('edf5dlc', rel)
        return data

    def __iter__(self) -> Iterator[str]:
        return iter(self.rels)

    def __len__(self) -> int:
        return len(self.rels)

    def sha(self, rel: str) -> str:
        return self.reg['files'][rel]['sha']


def build(root: str, underlaid: Underlaid | None = None) -> tuple[Files, list[tuple[str, str]]]:
    """The files of every group but those unavailable() names (`underlaid`: its)."""
    reg = registry()
    skipped = unavailable(root, underlaid)
    left_out = {g for g, _ in skipped}
    rels = [rel for g, group in reg.get('groups', {}).items() if g not in left_out for rel in group['files']]
    return Files(root, list(dict.fromkeys(rels)), reg), skipped


def install(root: str, files: Files, underlaid: Underlaid | None = None) -> list[str]:
    """Writes `files` as OWNER's, one at a time, but a file it already holds with these bytes, or (`underlaid`: the map
    underlay runs after it, tools/make_map_underlay.py underlaid_files) as the underlay left them over these bytes; what
    it wrote before and does not now is released."""
    led = ledger.Ledger(root)
    before = set(led.owned_by(OWNER))
    over = underlaid(root, led, {rel: files.sha(rel) for rel in files if ledger.key(rel) in before}) if underlaid else set()
    paths = []
    for rel in files:
        if _in_place(led, rel, files.sha(rel), over):
            continue
        led.put(OWNER, rel, files.for_install(rel), written=paths)
    led.release(OWNER, sorted(before - {ledger.key(rel) for rel in files}))
    return paths


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def status(root: str) -> list[str]:
    """Lines for the installer's check (reading only): each group installed, or why it is not."""
    reg = registry()
    if not reg:
        return [tr('EDF5 任务包１的地图与要塞：安装包里没有这部分数据',
                   'EDF5 Mission Pack 1\'s maps and fortress: this package does not carry them')]
    import make_map_underlay
    led = ledger.Ledger(root)
    # Check against the same settled files as Install, including the underlaid
    # geometry. The installer checks the navigation geometry key separately.
    over = make_map_underlay.underlaid_files(root, led, {rel: entry['sha'] for rel, entry in reg['files'].items()
                                                        if OWNER in led.owners(rel)})
    why = dict(unavailable(root, lambda *_: over))
    out = []
    for g, group in reg['groups'].items():
        ok = all(_in_place(led, rel, reg['files'][rel]['sha'], over) for rel in group['files'])
        missions = tr('、', ', ').join(group['missions'])
        out.append(tr(f'EDF5 任务包１ {g}（{missions}）：', f'EDF5 Mission Pack 1 {g} ({missions}): ')
                   + (tr('已安装', 'installed') if ok else tr('未安装：', 'not installed: ') + why[g] if g in why
                      else tr('未安装（选 1 安装）', 'not installed (1 installs it)')))
    return out
