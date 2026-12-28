"""Read-only audit of external OBJECT and WEAPON model RAB HD texture duplicates.

Run with the game directory and optionally --mods Mods-AllForces. No graphics
device or game process. The result covers the entire installation, with no
claim that any mission loads every archive or that the device accepts every
candidate for sharing. Decode only repeated stored lengths. The project's
native CMPL library speeds this up when built, otherwise mdb uses its reference.
"""
from __future__ import annotations

import argparse
import collections
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
import cpk
import mdb

FOLDERS = ('TEXTURE', 'MODEL', 'HD-TEXTURE')


@dataclass(frozen=True)
class Member:
    path: Path
    offset: int
    size: int
    archive: str


def members(f, base, length, name):
    """Read the directory only. Offsets are valid even on shared local CPKs."""
    if length < 40:
        return
    magic, version, first, largest, _, count, table, _, folders, directory = struct.unpack(
        '<4s9I', cpk._exact(f, base, 40))
    if (magic != b'SSA\0' or version != 0x110 or folders != 3 or not largest or
            not 40 <= table <= table + count * 32 <= directory < directory + 12 <= first <= min(length, 16 << 20)):
        return
    data = cpk._exact(f, base, first)
    def label(pos):
        at = pos + struct.unpack_from('<I', data, pos)[0]
        if at % 2 or not directory + 12 <= at < first:
            raise ValueError(f'invalid name offset in {name}')
        return mdb._wstr(data, at)
    if tuple(label(directory + 4 * i) for i in range(3)) != FOLDERS:
        return
    for i in range(count):
        row = table + i * 32
        size, folder, flag = struct.unpack_from('<3I', data, row + 4)
        if folder != 2 or flag != 1 or not 8 <= size <= largest:
            continue
        key = label(row).upper()
        if (not 4 < len(key) < 256 or not key.endswith('.DDS') or '.LOD.' in key or
                key.startswith('_POOL_') or '/' in key or '\\' in key):
            continue
        offset = struct.unpack_from('<Q', data, row + 24)[0]
        if not first <= offset <= length - size:
            raise ValueError(f'invalid span in {name}')
        yield Member(Path(f.name), base + offset, size, name)


def inventory(game, mods):
    seen = set()
    for directory in ('OBJECT', 'WEAPON'):
        for path in sorted((mods / directory).glob('*.RAB')):
            if path.suffix.upper() != '.RAB':
                continue
            name = directory + '/' + path.name.upper()
            seen.add(name)
            with path.open('rb') as f:
                yield from members(f, 0, path.stat().st_size, name)
    for archive in ('Root.cpk', 'Chunk01.cpk', 'Chunk02.cpk'):
        package = cpk.Cpk(str(game / archive))
        with open(package.path, 'rb') as f:
            for entry in sorted(package.entries, key=lambda e: e['FileOffset']):
                folder, file = entry['DirName'].upper(), entry['FileName'].upper()
                name = folder + '/' + file
                if (folder not in ('OBJECT', 'WEAPON') or not file.endswith('.RAB') or
                        name in seen or not cpk.rab(entry)):
                    continue
                seen.add(name)
                yield from members(f, package.base + entry['FileOffset'], entry['FileSize'], name)


def payload(entry):
    with entry.path.open('rb') as f:
        raw = cpk._exact(f, entry.offset, entry.size)
    expected = struct.unpack_from('>I', raw, 4)[0] if raw.startswith(b'CMPL') else len(raw)
    if not 32768 <= expected <= 64 << 20:
        return None
    image = mdb.cmpl_decompress(raw)
    if (len(image) != expected or image[:4] != b'DDS ' or struct.unpack_from('<I', image, 4)[0] != 124 or
            struct.unpack_from('<I', image, 76)[0] != 32 or struct.unpack_from('<I', image, 112)[0] & 0x200200):
        return None
    code = image[84:88]
    if code == b'DX10':
        fmt, dimension, flags, slices = struct.unpack_from('<4I', image, 128)
        if dimension != 3 or flags or slices != 1 or fmt not in (71, 72, 74, 75, 77, 78, 80, 81, 83, 84, 95, 96, 98, 99):
            return None
    elif code not in (b'DXT1', b'DXT2', b'DXT3', b'DXT4', b'DXT5', b'ATI1', b'ATI2', b'BC4U', b'BC4S', b'BC5U', b'BC5S'):
        return None
    return image


def audit(items):
    cohorts = collections.defaultdict(list)
    for item in items:
        cohorts[item.size].append(item)
    groups = {}
    archive_names = set()
    hits = total = 0
    for cohort in cohorts.values():
        if len(cohort) < 2:
            continue
        for item in cohort:
            image = payload(item)
            if image is None:
                continue
            key = (len(image), hashlib.sha256(image).digest())
            first = groups.setdefault(key, item)
            if first is item:
                continue
            if payload(first) != image:
                raise ValueError('digest collision on decoded material')
            hits += 1
            total += len(image)
            archive_names.update((first.archive, item.archive))
    return dict(archives=len({item.archive for item in items}), hd_members=len(items),
                archives_with_duplicate_dds=len(archive_names), duplicate_members=hits,
                duplicate_dds_bytes_across_inventory=total)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path)
    parser.add_argument('--mods', default='Mods')
    args = parser.parse_args()
    print(json.dumps(audit(list(inventory(args.game, args.game / args.mods))), indent=2))
