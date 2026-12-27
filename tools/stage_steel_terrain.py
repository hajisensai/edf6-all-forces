"""Prepare a temporary Steel Tide MAC from an installed, fully streamed map.

    python tools/stage_steel_terrain.py --map-dir "<Mods>/MAP" --out build/steel/AF_STEELTIDE.MAC

Read-only toward the installation. The candidate belongs in the benchmark's
temporary overlay only. For durable installation rebuild the existing terrain
overlay from the original map using install_streamworld, which owns the
checksum ledger and undo bytes. No FRINGE, STREAM, collision, navigation,
DESTRUCT or FMB rebuild is needed to test this MAC.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

import _paths  # noqa: F401
import bigmap
import install_streamworld
import map_resources
import streamworld as sw
import streamworld_extend as ext
import streamworld_manifest as manifest


def _checked(mac: bytes) -> bigmap.Marc:
    problems = bigmap.verify(mac)
    if problems:
        raise ValueError('; '.join(problems[:5]))
    return bigmap.Marc.parse(mac)


def candidate(mac: bytes, collision: dict, stream: bytes, fringe: bytes,
              fingerprints: dict[str, str]) -> tuple[bytes, dict]:
    """Check all four files agree. Only the MAPB model links and obsolete preload entries may change."""
    meta = manifest.inspect(sw.STEEL_MAP, fringe)
    pool = sw.default_stream(sw.STEEL_POOL)
    if (meta['kind'] != 2 or not meta['streamed_core'] or
            stream != manifest.bind_pool(sw.pack_stream(pool), fringe)):
        raise ValueError('requires the complete Steel Tide plain with its matching streaming pool')
    archive = _checked(mac)
    before = list(archive.files)
    mb = bigmap.MapB(archive.get('map.mapb'))
    first = mb.rec_n - pool.count
    if first <= 0:
        raise ValueError('missing original map placements')
    for k, slot in enumerate(pool.slots):
        i = first + k
        name = slot.model + '.fmep'
        body = collision.get(sw.fmex_key(name), ())
        if (mb.def_name(mb.def_index(i)) != name or mb.pos(i) != (slot.x, slot.y, slot.z) or
                len(body) != 1 or body[0].name != slot.body):
            raise ValueError(f'unmatched streaming placement or collision at slot {k}')

    fields = {i: mb.def_name(mb.def_index(i)) for i in range(first)}
    fields = {i: n for i, n in fields.items() if n.lower().endswith('.fmep')}
    absent = {sw.fmex_key(n) for n in fields.values()} - collision.keys()
    resources = map_resources._externals(archive)
    families = ext.plain_copies(archive)
    removed = ext.share_retired_plain(archive, set(fields), absent, fingerprints)
    if not removed:
        raise ValueError('no complete retired plain without live placements or collision groups')
    data = archive.build()
    result = _checked(data)
    if ([n for n, _ in result.files] != [n for n, _ in before] or
            any(result.get(n) != b for n, b in before if n not in ('map.mapb', map_resources.EXTERNALS))):
        raise ValueError('unexpected change outside the model and external tables')
    if map_resources._externals(result) != [r for r in resources if r not in removed]:
        raise ValueError('external resource order changed')
    check = bigmap.MapB(result.get('map.mapb'))
    permitted = bytearray(mb.raw)
    changed = set()
    dropped = {n.lower() for n in removed}
    links = {}
    for i, name in fields.items():
        k = mb.def_index(i)
        if check.def_name(k) == name:
            continue
        old = name[:-5].lower() + '.fmb'
        new = check.def_name(k)[:-5].lower() + '.fmb'
        if (old not in dropped or new in dropped or old not in families or families[old] != families.get(new) or
                old not in fingerprints or fingerprints[old] != fingerprints.get(new)):
            raise ValueError(f'unverified geometry or plant data at record {i}')
        links[old] = dict(source=new, sha256=fingerprints[old])
        at = mb.def_off + k * bigmap.DEF + 0x0c
        permitted[at:at + 4] = check.raw[at:at + 4]
        changed.add(k)
    if check.raw != permitted or set(links) != dropped:
        raise ValueError('a placement, transform, index, GUID or other definition field changed')
    return data, dict(records=mb.rec_n, slots=pool.count, definitions=len(changed),
                      removed=removed, retained=len(resources) - len(removed), identical=links,
                      source_sha256=hashlib.sha256(mac).hexdigest(),
                      candidate_sha256=hashlib.sha256(data).hexdigest())


def stage(folder: Path, out: Path) -> dict:
    source = folder.resolve(strict=True)
    out = out.resolve()
    if out.is_relative_to(source.parent) or out.name.upper() != sw.STEEL_MAP + '.MAC':
        raise ValueError('write AF_STEELTIDE.MAC to a separate staging directory outside Mods')

    def read(suffix: str) -> bytes:
        return (source / f'{sw.STEEL_MAP}.{suffix}').read_bytes()

    mac = read('MAC')
    hashes = install_streamworld.plain_fingerprints(mac, source, source.parent.parent)
    groups = map_resources.collision_groups(read('MAD'))
    data, report = candidate(mac, groups, read('STREAM'), read('FRINGE'), hashes)
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        if out.read_bytes() != data:
            raise FileExistsError(f'refusing to overwrite a different staging file: {out}')
    else:
        with out.open('xb') as f:
            f.write(data)
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--map-dir', required=True, type=Path)
    parser.add_argument('--out', required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(stage(args.map_dir, args.out), indent=2))
