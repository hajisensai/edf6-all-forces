"""Compress model folders internally so the outer release index still addresses stored bytes."""
import os
import shutil
import tempfile
import threading
import zipfile
from collections import defaultdict
from pathlib import Path

SUFFIX = '.afmodels'
_lock = threading.Lock()
_cache = {}


def write(release, files):
    groups = defaultdict(list)
    for source, arc in files:
        prefix, name, relative = arc.split('/', 2)
        if prefix != 'models':
            raise ValueError(arc)
        groups[name].append((source, relative))
    with tempfile.TemporaryDirectory(prefix='edf6-model-pack-') as tmp:
        for name, group in groups.items():
            packed = Path(tmp) / (name + SUFFIX)
            raw = sum(os.path.getsize(src) for src, _ in group)
            with zipfile.ZipFile(packed, 'w', zipfile.ZIP_DEFLATED) as z:
                for src, rel in sorted(group, key=lambda item: item[1]):
                    # Reproducible local headers: changing a checkout timestamp must not invalidate a download.
                    info = zipfile.ZipInfo(rel)
                    info.compress_type = zipfile.ZIP_DEFLATED
                    info.file_size = os.path.getsize(src)
                    with open(src, 'rb') as f, z.open(info, 'w') as target:
                        shutil.copyfileobj(f, target, 1 << 20)
            size = packed.stat().st_size
            if size < raw * .99:
                release.write(packed, 'models/' + packed.name)
                print(f'{name}: {raw} -> {size}', flush=True)
            else:
                for src, rel in group:
                    release.write(src, f'models/{name}/{rel}')


def unpack(path):
    """One private expansion per installer process. Preserve the original model filenames and bytes."""
    stat = os.stat(path)
    key = (os.path.abspath(path), stat.st_size, stat.st_mtime_ns)
    with _lock:
        if key not in _cache:
            tmp = tempfile.TemporaryDirectory(prefix='edf6-models-')
            try:
                with zipfile.ZipFile(path) as z:
                    for item in z.infolist():
                        parts = item.filename.split('/')
                        if any(part in ('', '.', '..') or part.rstrip(' .') != part or ':' in part or
                               chr(92) in part or Path(part).is_reserved() for part in parts):
                            raise ValueError(f'Invalid model member: {item.filename}')
                        dst = Path(tmp.name).joinpath(*parts)
                        dst.parent.mkdir(parents=True, exist_ok=True)
                        with z.open(item) as source, dst.open('xb') as target:
                            shutil.copyfileobj(source, target, 1 << 20)
            except BaseException:
                tmp.cleanup()
                raise
            _cache[key] = tmp
        return _cache[key].name
