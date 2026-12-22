"""Build and verify EDF6 CPKs with shared HD texture ranges. Never edit the source in place."""
import argparse
import hashlib
import os
from pathlib import Path
import struct
import sys
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
import cpk

LIMIT = 1900 << 20
MAGIC = b'HDPOOL01'


def align(n):
    return (n + 2047) & ~2047


def read(f, at, n):
    f.seek(at)
    b = f.read(n)
    if len(b) != n:
        raise ValueError(f'short read at {at}')
    return b


def patch(buf, at, changes):
    size = struct.unpack_from('<Q', buf, at + 8)[0]
    at += 16
    block = buf[at:at + size]
    masked = block[:4] != b'@UTF'
    data = bytearray(cpk._unmask(block) if masked else block)
    _, columns, count, _ = cpk.parse_utf(bytes(data))
    rows = 8 + struct.unpack_from('>H', data, 10)[0]
    width = struct.unpack_from('>H', data, 26)[0]
    fields = {}
    pos = 0
    for name, kind, storage, _ in columns:
        if storage == 0x50:
            fmt = {'str': '>I', 'data': '>Q'}.get(kind, '>' + kind)
            fields[name] = (pos, fmt)
            pos += struct.calcsize(fmt)
    if pos != width or len(changes) != count:
        raise ValueError('unexpected UTF layout')
    for i, change in enumerate(changes):
        for key, value in change.items():
            offset, fmt = fields[key]
            struct.pack_into(fmt, data, rows + i * width + offset, value)
    buf[at:at + size] = cpk._unmask(data) if masked else data


def scan(b):
    start = struct.unpack_from('<I', b, 8)[0]
    cursor = start
    refs = []
    for field, size, flag, off in cpk.members(b):
        if off != cursor or flag not in (0, 1) or (refs and not flag):
            raise ValueError('expected contiguous stock RAB with trailing HD members')
        cursor += size
        if flag:
            refs.append((field, off, size, hashlib.sha256(memoryview(b)[off:cursor]).digest()))
    if cursor != len(b):
        raise ValueError('unexpected RAB length')
    return refs[0][1] if refs else cursor, refs


def groups(items):
    """Greedy overlap per added byte, then move archives when that saves more (Spark)."""
    base = {k: p + sum(h.values()) for k, (p, h) in items.items()}
    remaining = set(items)
    result = []
    while remaining:
        seed = max(remaining, key=lambda k: (sum(items[k][1].values()), base[k], -k))
        remaining.remove(seed)
        batch = [seed]
        counts = dict.fromkeys(items[seed][1], 1)
        size = base[seed]
        if size >= LIMIT:
            raise ValueError('oversize RAB')
        while remaining and counts:
            best = (0, 0, 0)
            for k in remaining:
                overlap = sum(n for h, n in items[k][1].items() if h in counts)
                delta = base[k] - overlap
                if overlap and size + delta < LIMIT:
                    best = max(best, (overlap / (delta + 1), overlap, k))
            _, overlap, k = best
            if not overlap:
                break
            remaining.remove(k)
            batch.append(k)
            size += base[k] - overlap
            for h in items[k][1]:
                counts[h] = counts.get(h, 0) + 1
        result.append((batch, counts, size))

    for _ in range(10):
        moved = False
        for i, (batch, counts, size) in enumerate(result):
            for k in batch.copy():
                prefix, hd = items[k]
                remove = prefix + sum(n for h, n in hd.items() if counts[h] == 1)
                if remove == prefix:
                    continue
                target, gain = None, 0
                for j, (_, other, used) in enumerate(result):
                    if i == j or not other:
                        continue
                    cost = prefix + sum(n for h, n in hd.items() if h not in other)
                    if remove - cost > gain and used + cost < LIMIT:
                        target, gain = j, remove - cost
                if target is None:
                    continue
                dest, other, used = result[target]
                batch.remove(k)
                dest.append(k)
                for h in hd:
                    counts[h] -= 1
                    if not counts[h]:
                        del counts[h]
                    other[h] = other.get(h, 0) + 1
                size -= remove
                result[i] = batch, counts, size
                result[target] = dest, other, used + remove - gain
                moved = True
        if not moved:
            break
    return [batch for batch, _, _ in result if batch]


def ordered(entries):
    return sorted(range(len(entries)), key=lambda i: entries[i]['FileOffset'])


def build(path, out):
    a = cpk.Cpk(path)
    header = a.header
    start = header['ContentOffset']
    end = header['EtocOffset']
    if header['Align'] != 2048 or header['TocOffset'] != 2048 or start + header['ContentSize'] != end:
        raise ValueError('unsupported CPK')
    changes = [{} for _ in a.entries]
    refs, items, aliases, seen = {}, {}, {}, {}
    digest = hashlib.sha256()
    with path.open('rb') as f:
        original = read(f, 0, start)
        digest.update(original)
        cursor = start
        padding = bytearray()
        for i in ordered(a.entries):
            e = a.entries[i]
            if cursor != 2048 + e['FileOffset']:
                raise ValueError('expected stock CPK')
            data = read(f, cursor, e['FileSize'])
            digest.update(data)
            cursor += len(data)
            pad = read(f, cursor, align(cursor) - cursor)
            digest.update(pad)
            padding.extend(pad)
            cursor = align(cursor)
            if cpk.rab(e):
                key = hashlib.sha256(data).digest()
                if key in seen:
                    aliases[i] = seen[key]
                    continue
                seen[key] = i
                prefix, refs[i] = scan(data)
                items[i] = prefix, {h: n for _, _, n, h in refs[i]}
        if cursor != end:
            raise ValueError('bad content size')
        tail = f.read()
        digest.update(tail)
        batches = groups({i: (align(p), h) for i, (p, h) in items.items()})
        print(path.name, len(items), 'unique archives,', len(batches), 'groups', flush=True)
        out.seek(start)
        for batch in batches:
            offsets = {}
            for i in batch:
                offsets[i] = out.tell()
                out.seek(align(items[i][0]), 1)
            pool = {}
            for i in batch:
                e = a.entries[i]
                data = read(f, 2048 + e['FileOffset'], e['FileSize'])
                prefix = bytearray(memoryview(data)[:items[i][0]])
                at = offsets[i]
                length = len(prefix)
                for field, off, n, h in refs[i]:
                    if h not in pool:
                        pool[h] = out.tell()
                        out.write(memoryview(data)[off:off+n])
                    relative = pool[h] - at
                    struct.pack_into('<Q', prefix, field, relative)
                    length = max(length, relative + n)
                if length >= LIMIT:
                    raise ValueError('RAB seek overflow')
                last = out.tell()
                out.seek(at)
                out.write(prefix)
                out.seek(last)
                changes[i] = dict(FileOffset=at-2048, FileSize=length, ExtractSize=length)
            out.seek(align(out.tell()))
        for i, j in aliases.items():
            changes[i] = changes[j]
        for i in ordered(a.entries):
            if not changes[i]:
                e = a.entries[i]
                changes[i] = dict(FileOffset=out.tell()-2048)
                out.write(read(f, 2048 + e['FileOffset'], e['FileSize']))
                out.seek(align(out.tell()))
        etoc = out.tell()
        out.write(tail)
        meta = bytearray(original)
        delta = sum(c.get('FileSize', e['FileSize']) - e['FileSize'] for c, e in zip(changes, a.entries))
        patch(meta, 2048, changes)
        patch(meta, 0, [dict(ContentSize=etoc-start, EtocOffset=etoc, EnableFileCrc=0, EnableTocCrc=0,
                             EnabledDataSize=header['EnabledDataSize']+delta,
                             EnabledPackedSize=header['EnabledPackedSize']+delta)])
        out.seek(0)
        out.write(meta)
        return MAGIC + digest.digest() + zlib.compress(original + padding)


def restore(path, record, output=None):
    if not record.startswith(MAGIC):
        raise ValueError('bad recovery record')
    a = cpk.Cpk(path)
    meta = zlib.decompress(record[40:])
    start = a.header['ContentOffset']
    size = struct.unpack_from('<Q', meta, 2056)[0]
    entries = list(cpk.parse_utf(meta[2064:2064+size])[3]())
    digest = hashlib.sha256()

    def emit(data):
        digest.update(data)
        if output is not None:
            output.write(data)

    emit(meta[:start])
    with path.open('rb') as f:
        for i in ordered(entries):
            e = entries[i]
            current = a.entries[i]
            for key, value in e.items():
                if key != 'FileOffset' and (not cpk.rab(e) or key not in ('FileSize', 'ExtractSize')):
                    if current[key] != value:
                        raise ValueError(f'changed {key} in {i}')
            if cpk.rab(e) and not cpk.rab(current):
                raise ValueError('compressed RAB')
            data = cpk.read_shared(f, current)
            if len(data) != e['FileSize']:
                raise ValueError(e['FileName'])
            emit(data)
            n = align(len(data)) - len(data)
            emit(meta[start:start+n])
            start += n
        f.seek(a.header['EtocOffset'])
        emit(f.read())
    if digest.digest() != record[8:40]:
        raise ValueError('restored SHA-256 mismatch')
    print(path.name, 'verified', len(entries), digest.hexdigest(), flush=True)


ARCHIVES = ('Chunk01.cpk', 'Chunk02.cpk', 'Root.cpk')


def allocated(path):
    """Physical bytes including WOF, whose ordinary file length stays unchanged."""
    if os.name != 'nt':
        return path.stat().st_size
    import ctypes
    from ctypes import wintypes
    size = ctypes.WinDLL('kernel32', use_last_error=True).GetCompressedFileSizeW
    size.argtypes = (wintypes.LPCWSTR, ctypes.POINTER(wintypes.DWORD))
    size.restype = wintypes.DWORD
    high = wintypes.DWORD()
    ctypes.set_last_error(0)
    low = size(str(path), ctypes.byref(high))
    if low == 0xffffffff and ctypes.get_last_error():
        raise ctypes.WinError(ctypes.get_last_error())
    return low + (high.value << 32)


def lzx(path):
    import subprocess
    exe = Path(os.environ['SystemRoot']) / 'System32' / 'compact.exe'
    result = subprocess.run([str(exe), '/C', '/EXE:LZX', str(path.resolve())],
                            creationflags=subprocess.CREATE_NO_WINDOW, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode or allocated(path) >= path.stat().st_size:
        raise OSError(f'{path.name}: Windows LZX / NTFS: {result.stdout.decode("mbcs", "replace")[-300:]}')


def layout(path):
    """Only inspect the header. Steam can replace a CPK but leave its recovery file."""
    with path.open('rb') as f:
        block = f.read(2048)
    if block[:4] != b'CPK ':
        raise ValueError(f'{path.name}: invalid CPK')
    header = next(cpk.parse_utf(block[16:])[3]())
    if header['EnableFileCrc'] and header['EnableTocCrc']:
        return False, 0
    recovery = path.with_suffix('.cpk.recovery')
    record = recovery.read_bytes()
    if not record.startswith(MAGIC):
        raise ValueError(f'{recovery.name}: invalid recovery file')
    original = zlib.decompress(record[40:])
    stock = next(cpk.parse_utf(original[16:2048])[3]())
    if header['Files'] != stock['Files'] or header['EtocOffset'] >= stock['EtocOffset']:
        raise ValueError(f'{path.name}: recovery file does not match')
    extra = max(0, path.stat().st_size - allocated(path))
    return True, stock['EtocOffset'] - header['EtocOffset'] - len(record) + extra


def status(game):
    if not game:
        return {}
    try:
        paths = [Path(game) / name for name in ARCHIVES]
        rows = [layout(path) for path in paths]
        pending = os.name == 'nt' and any(flag and allocated(p) >= p.stat().st_size
                                          for p, (flag, _) in zip(paths, rows))
    except (OSError, ValueError, KeyError, IndexError, StopIteration, struct.error, zlib.error) as exc:
        return {'error': str(exc) or 'CPK'}
    return {'pending': pending, 'count': sum(flag for flag, _ in rows), 'total': len(rows), 'saved': sum(n for _, n in rows)}


def stamp(path):
    stat = path.stat()
    return stat.st_ino, stat.st_size, stat.st_mtime_ns


def sync(out):
    out.flush()
    os.fsync(out.fileno())


def optimize(game, enabled, idle, progress):
    """Publish one verified archive at a time. A stopped batch can resume from either direction."""
    import shutil
    import tempfile
    import gamelease

    with gamelease.lease(game, 'All Forces CPK', wait_max=1, say=lambda _: None):
        idle()
        paths = [Path(game) / name for name in ARCHIVES]
        todo = []
        for p in paths:
            shared, _ = layout(p)
            if shared != enabled or (enabled and os.name == 'nt' and allocated(p) >= p.stat().st_size):
                todo.append((p, shared))
        for i, (path, shared) in enumerate(todo, 1):
            idle()
            before = stamp(path)
            side = path.with_suffix('.cpk.recovery')
            old_side = stamp(side) if side.exists() else None
            if path.is_symlink() or side.is_symlink():
                raise ValueError(f'{path.name}: unexpected link')
            with tempfile.TemporaryDirectory(prefix='.af-cpk-', dir=game) as work:
                temp = Path(work) / path.name
                progress(i, len(todo), path.name, False)
                with temp.open('xb') as out:
                    if enabled and shared:
                        record = side.read_bytes()
                        with path.open('rb') as original:
                            shutil.copyfileobj(original, out, 4 << 20)
                    elif enabled:
                        record = build(path, out)
                    else:
                        record = side.read_bytes()
                        restore(path, record, out)
                    sync(out)
                if enabled and os.name == 'nt':
                    progress(i, len(todo), path.name + ' · LZX', False)
                    lzx(temp)
                progress(i, len(todo), path.name, True)
                if enabled:
                    restore(temp, record)
                    if allocated(temp) + (0 if shared else len(record)) >= before[1]:
                        raise ValueError(f'{path.name}: no savings')
                    backup = Path(work) / side.name
                    with backup.open('xb') as out:
                        out.write(record)
                        sync(out)
                    if backup.read_bytes() != record:
                        raise OSError(side.name)
                else:
                    digest = hashlib.sha256()
                    with temp.open('rb') as f:
                        for chunk in iter(lambda: f.read(4 << 20), b''):
                            digest.update(chunk)
                    if digest.digest() != record[8:40]:
                        raise ValueError(f'{path.name}: SHA-256 mismatch')
                idle()
                if before != stamp(path) or old_side != (stamp(side) if side.exists() else None):
                    raise ValueError(f'{path.name}: changed during processing')
                if enabled and not shared:
                    if old_side and not side.read_bytes().startswith(MAGIC):
                        raise ValueError(f'{side.name}: unknown file')
                    # If interrupted between renames, the original CPK still works and layout() ignores the sidecar.
                    os.replace(backup, side)
                os.replace(temp, path)
                if not enabled:
                    side.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['pack', 'verify', 'restore'])
    parser.add_argument('source', type=Path)
    parser.add_argument('dest', type=Path, nargs='?')
    args = parser.parse_args()
    src, dest = args.source, args.dest
    recovery = src.with_suffix('.cpk.recovery')
    if args.action == 'verify':
        restore(src, recovery.read_bytes())
        return
    if not dest or dest.exists() or dest.suffix.lower() != '.cpk':
        parser.error('provide a new destination file')
    temp = dest.with_suffix('.cpk.partial')
    if src.resolve() == temp.resolve() or (args.action == 'pack' and dest.with_suffix('.cpk.recovery').exists()):
        parser.error('temporary file conflicts with source or recovery record already exists')
    with temp.open('xb') as out:
        if args.action == 'pack':
            record = build(src, out)
        else:
            restore(src, recovery.read_bytes(), out)
        out.flush()
        os.fsync(out.fileno())
    if args.action == 'pack':
        restore(temp, record)
        if temp.stat().st_size + len(record) >= src.stat().st_size:
            raise ValueError('no savings')
        with dest.with_suffix('.cpk.recovery').open('xb') as side:
            side.write(record)
            side.flush()
            os.fsync(side.fileno())
    temp.rename(dest)
    print(src.stat().st_size, '->', dest.stat().st_size, flush=True)


if __name__ == '__main__':
    main()
