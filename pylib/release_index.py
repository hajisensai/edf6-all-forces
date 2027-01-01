"""The installer ZIP's file index: what lets an update download only the bytes that changed.

The release ZIP stores every member uncompressed (ZIP_STORED), so each file's bytes sit contiguously in the ZIP at a
known data offset. Its last member, INDEX_NAME, lists every other file with its size, SHA-256, that data offset and its
content-defined chunks (boundaries chosen by the bytes themselves, so an insertion early in a 700 MB PyInstaller EXE
moves only the chunks around it). The public manifest points at the index member (`index`: offset, size, sha256).

An updater (tools/installer_update.py, tools/player_launcher/InstallerStore.cs) fetches and checks the index, takes
every chunk it can find, verified, in an installed folder's own copy of the index, and downloads only the remaining
chunks as byte ranges of the ZIP. Only the publisher cuts chunks; updaters just compare SHA-256s.
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import struct
import zipfile

from functools import lru_cache

INDEX_NAME = '.edf6-index.json'
WINDOW = 64                 # bytes the boundary hash looks at
MASK = (1 << 20) - 1        # ~1 MiB average chunk
MIN_CHUNK = 256 << 10
MAX_CHUNK = 4 << 20
_BLOCK = 64 << 20


@lru_cache(maxsize=1)
def _table():
    # The standalone mirror only reads an existing index. Only chunking needs NumPy.
    import numpy as np
    return np.random.default_rng(0x6564_6636).integers(0, 1 << 32, 256, dtype=np.uint32)


def _candidates(src, size: int):
    """Offsets (exclusive ends) after which the window sum of the last WINDOW bytes has its low bits clear."""
    import numpy as np
    table = _table()
    tail = np.zeros(0, dtype=np.uint8)
    at = 0
    while at < size:
        data = np.frombuffer(src.read(min(_BLOCK, size - at)), dtype=np.uint8)
        if not len(data):
            raise ValueError('truncated chunk source')
        buf = np.concatenate((tail, data))
        sums = np.cumsum(table[buf], dtype=np.uint32)
        window = sums.copy()
        window[WINDOW:] -= sums[:-WINDOW]
        hits = np.nonzero((window[WINDOW - 1:] & MASK) == 0)[0] + WINDOW  # index into buf of the byte after the window
        base = at - len(tail)
        for k in hits:
            yield base + int(k)
        tail = buf[-(WINDOW - 1):]
        at += len(data)


def chunk_lengths(src, size: int) -> list[int]:
    """Content-defined chunk lengths of `size` bytes read from `src` (MIN_CHUNK..MAX_CHUNK, the last may be shorter)."""
    out = []
    start = 0
    for cut in _candidates(src, size):
        while cut - start > MAX_CHUNK:
            out.append(MAX_CHUNK)
            start += MAX_CHUNK
        if cut - start >= MIN_CHUNK:
            out.append(cut - start)
            start = cut
    while size - start > MAX_CHUNK:
        out.append(MAX_CHUNK)
        start += MAX_CHUNK
    if size > start:
        out.append(size - start)
    return out


def data_offset(f, info: zipfile.ZipInfo) -> int:
    """Where a member's bytes start in the ZIP (after its own local header, whose extra field may differ)."""
    f.seek(info.header_offset)
    header = f.read(30)
    if header[:4] != b'PK\x03\x04':
        raise ValueError(f'{info.filename}: bad local header')
    name_len, extra_len = struct.unpack('<HH', header[26:30])
    return info.header_offset + 30 + name_len + extra_len


def build(zpath: Path) -> dict:
    """The index of every file member of an uncompressed release ZIP (it must not hold INDEX_NAME yet)."""
    members = []
    with zipfile.ZipFile(zpath) as z, open(zpath, 'rb') as f:
        for info in z.infolist():
            if info.is_dir():
                continue
            if info.filename == INDEX_NAME:
                raise ValueError(f'{zpath}: already indexed')
            if info.compress_type != zipfile.ZIP_STORED or info.compress_size != info.file_size:
                raise ValueError(f'{info.filename}: release ZIP members must be stored uncompressed')
            offset = data_offset(f, info)
            f.seek(offset)
            lengths = chunk_lengths(f, info.file_size)
            f.seek(offset)
            whole = hashlib.sha256()
            chunks = []
            for n in lengths:
                data = f.read(n)
                whole.update(data)
                chunks.append({'length': n, 'sha256': hashlib.sha256(data).hexdigest()})
            members.append({'name': info.filename, 'size': info.file_size, 'sha256': whole.hexdigest(),
                            'offset': offset, 'chunks': chunks})
    return {'members': members}


def append(zpath: Path) -> dict:
    """Index the ZIP and store the index as its last member (earlier members keep their offsets)."""
    index = build(zpath)
    with zipfile.ZipFile(zpath, 'a', zipfile.ZIP_STORED) as z:
        z.writestr(zipfile.ZipInfo(INDEX_NAME, (2000, 1, 1, 0, 0, 0)),
                   json.dumps(index, ensure_ascii=False, separators=(',', ':')).encode('utf-8'))
    return locate(zpath)


def locate(zpath: Path) -> dict:
    """The manifest's `index` pointer: the index member's data offset, size and SHA-256 in the ZIP, checked."""
    with zipfile.ZipFile(zpath) as z, open(zpath, 'rb') as f:
        infos = [i for i in z.infolist() if not i.is_dir()]
        if not infos or infos[-1].filename != INDEX_NAME or infos[-1].compress_type != zipfile.ZIP_STORED:
            raise ValueError(f'{zpath}: the last member must be the stored {INDEX_NAME}')
        info = infos[-1]
        offset = data_offset(f, info)
        f.seek(offset)
        raw = f.read(info.file_size)
    index = json.loads(raw.decode('utf-8'))
    listed = [m['name'] for m in index['members']]
    if listed != [i.filename for i in infos[:-1]]:
        raise ValueError(f'{zpath}: {INDEX_NAME} does not list the ZIP members in order')
    return {'offset': offset, 'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()}
