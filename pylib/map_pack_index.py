"""The index of an extra map pack (src/map_packs.h; docs/streamworld-objects-re.md §5.7): every name the pack answers,
by the lookup that finds it, so the plugin opens packs by the names its records ask for (mappacks::Ensure) and no
caller names a pack.

Format: <pack>.IDX beside <pack>.MAC / .RAB / .MAD in Mods/MAP. UTF-8, LF lines. The first line is MAGIC; every other
line `<kind>\\t<name>`, unique, sorted by kind then name; names exactly as the game asks for them (the lookups compare the
UTF-16 text as it is). Kinds:
  mb    a RAB "MODEL" member (`<x>.mdb`): 0x18DD30 type L"mb" (the cache builds it from the pack's Model group)
  hkt   a collision key of the MAD's collision.hkt (map_resources.collision_key: the body name up to its first '.' and
        '.hkt'): 0x18DD30 type L"hkt"
  tex   a RAB "TEXTURE" member: bound by name inside the same archive when the RAB opens (never asked by a Preload)
  mac   a MAC member other than map.mapo / map.mapb (a terrain block's `<stem>.fmb`): 0x1198D0 on the pack's MAC, the
        fallback of 0x1169B0's terrain lookup
The plugin reads every Mods/MAP/*.IDX once at load; a name two indexes have is the first one's (logged).

  entries(mac, rab, mad) -> [(kind, name)]     write(entries) -> bytes     read(bytes) -> [(kind, name)]
"""
from __future__ import annotations

MAGIC = 'EDF6 map pack index 1'
KINDS = ('mb', 'hkt', 'tex', 'mac')
STRUCTURE = frozenset({'map.mapo', 'map.mapb'})   # MAC members the open reads itself, never looked up by name


def entries_of(models: list[str], textures: list[str], hkt_keys: list[str], members: list[str]) -> list[tuple[str, str]]:
    """The index entries of a pack's names, unique and in index order."""
    out = {('mb', n) for n in models} | {('tex', n) for n in textures} | {('hkt', n) for n in hkt_keys}
    out |= {('mac', n) for n in members if n.lower() not in STRUCTURE}
    for kind, name in out:
        if not name or '\t' in name or '\n' in name or '\r' in name:
            raise ValueError(f'{kind} name {name!r} cannot be indexed')
    return sorted(out, key=lambda e: (KINDS.index(e[0]), e[1]))


def entries(mac: bytes, rab: bytes, mad: bytes) -> list[tuple[str, str]]:
    """The entries of a pack's three files."""
    import bigmap
    import map_resources
    import mdb
    r = mdb.rab_read(rab)
    folder = {n: i for i, n in enumerate(r.folders)}
    models = [f.name for f in r.files if f.folder == folder.get('MODEL') and f.name.lower().endswith('.mdb')]
    textures = [f.name for f in r.files if f.folder == folder.get('TEXTURE')]
    return entries_of(models, textures, list(map_resources.collision_groups(mad)), [n for n, _ in bigmap.Marc.parse(mac).files])


def write(items: list[tuple[str, str]]) -> bytes:
    for kind, _ in items:
        if kind not in KINDS:
            raise ValueError(f'unknown kind {kind!r}')
    return ('\n'.join([MAGIC, *(f'{k}\t{n}' for k, n in items)]) + '\n').encode('utf-8')


def read(data: bytes) -> list[tuple[str, str]]:
    lines = data.decode('utf-8').split('\n')
    if lines[0] != MAGIC:
        raise ValueError('not a map pack index')
    out = []
    for i, line in enumerate(lines[1:], 2):
        if not line:
            continue
        kind, tab, name = line.partition('\t')
        if not tab or kind not in KINDS or not name:
            raise ValueError(f'line {i}: not "<kind>\\t<name>"')
        out.append((kind, name))
    return out
