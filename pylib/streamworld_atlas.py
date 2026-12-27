"""A single private pair of streaming terrain arrays shared by all extended maps.

The original map's FIELD materials and its RAB are never changed. Only these
four locally generated texture arrays are needed, independent of the map's
native format, number of layers and whether it originally had any FMEX.
"""
from __future__ import annotations

import os
from pathlib import Path
import struct

import mdb
import streamworld_layers as layers

REL = 'MAP/STREAM/FIELD.RAB'
STEM = 'afswtex'
SOURCE = 'af_stream_range'
# The game first loads the low-resolution members under their logical names
# and schedules the corresponding HD members out of this same archive.
SUFFIXES = {
    '_color.lod.dds': (layers.COLOR_LOD, layers.COLOR_SLICES),
    '_normal.lod.dds': (layers.NORMAL_LOD, layers.CLASSES),
    '_color.dds': (layers.COLOR_SIZE, layers.COLOR_SLICES),
    '_normal.dds': (layers.NORMAL_SIZE, layers.CLASSES),
}


def _valid(suffix: str, data: bytes) -> bool:
    if len(data) < 148 or data[:4] != b'DDS ' or data[84:88] != b'DX10':
        return False
    side, count = SUFFIXES[suffix]
    if struct.unpack_from('<II', data, 12) != (side, side):
        return False
    if struct.unpack_from('<5I', data, 128) != (layers.DXGI_BC1_UNORM, 3, 0, count, 0):
        return False
    levels = side.bit_length()
    stride = 8 * sum(max(1, (side >> shift) // 4) ** 2 for shift in range(levels))
    return struct.unpack_from('<I', data, 28)[0] == levels and len(data) == 148 + stride * count


def _reuse(archive: mdb.Rab) -> dict[str, bytes]:
    """Copy only complete generated arrays. Never bring models or unrelated textures into the shared atlas."""
    result: dict[str, bytes] = {}
    for entry in archive.files:
        key = entry.name.lower()
        if not key.startswith(SOURCE):
            continue
        suffix = key[len(SOURCE):]
        if suffix not in SUFFIXES:
            continue
        if suffix in result or not _valid(suffix, entry.data):
            return {}
        result[suffix] = entry.stored
    return result if result.keys() == SUFFIXES.keys() else {}


def build(root: str | os.PathLike, *, mods: str | os.PathLike | None = None) -> dict[str, bytes]:
    """Files relative to the active Mods folder. The caller owns ledger / rollback decisions."""
    directory = Path(root) / (mods if mods is not None else 'Mods')
    path = directory / 'MAP' / 'AF_STREAM_RANGE.RAB'
    try:
        records = _reuse(mdb.rab_read(path.read_bytes()))
    except (OSError, ValueError, IndexError, struct.error):
        records = {}
    if not records:
        generated = layers.textures()
        if generated.keys() != SUFFIXES.keys() or not all(_valid(s, d) for s, d in generated.items()):
            raise ValueError('streamworld_atlas: generated texture arrays and FMB layer contract disagree')
        records = {s: mdb.cmpl_compress(d) for s, d in generated.items()}
    files = []
    for suffix in SUFFIXES:
        hd = int('.lod.' not in suffix)
        files.append(mdb.RabFile(STEM + suffix, hd, hd, records[suffix]))
    archive = mdb.Rab(0x110, ['TEXTURE', 'HD-TEXTURE'], files)
    return {REL: mdb.rab_write(archive)}
