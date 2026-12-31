"""Rebuild the stable installer's exact models/ tree from its checked-in release input manifest."""
from __future__ import annotations

import argparse
import bisect
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import errno
import hashlib
from http.client import HTTPException
import io
import json
import os
from pathlib import Path, PureWindowsPath
import re
import tempfile
import time
import urllib.error
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
SPEC = ROOT / 'data/release-model-inputs.json'
SITE = 'https://edf6.fushi.moe'
HASH = re.compile(r'[0-9a-f]{64}')
OVERLAY_LIMIT = 250_000_000     # a private ZIP: wrangler, which uploads them, refuses an object over 300 MB


def overlay_url(digest: str) -> str:
    return f'/api/ci/release-models/{digest}.zip'


def safe_path(name: str) -> list[str]:
    components = name.split('/')
    if (any(p in ('', '.', '..') or p.endswith(('.', ' ')) or PureWindowsPath(p).is_reserved() for p in components)
            or re.search(r'[\\:<>"|?*\x00-\x1f]', name)):
        raise ValueError(f'invalid model path {name!r}')
    return components


def check_file(src, size: int, digest: str, dest=None) -> None:
    """Stream the pinned length, and reject extra, truncated or different bytes."""
    h = hashlib.sha256()
    left = size
    while left:
        block = src.read(min(left, 1 << 20))
        if not block:
            raise ValueError('truncated model input')
        if dest is not None:
            dest.write(block)
        h.update(block)
        left -= len(block)
    if src.read(1) or h.hexdigest() != digest:
        raise ValueError('model input size or SHA-256 mismatch')


TRIES = 8      # requests of one file before its download is given up, 0 to PAUSE_MAX seconds apart (a minute in all)
PAUSE_MAX = 15


def fetch(url: str, target: Path, size: int, digest: str, *, private=False):
    """`url`'s pinned bytes into `target`. A connection that drops is asked again from where it stopped, and so are the
    bytes an earlier run left in `target`. All of the file is checked against `digest` before this returns, whichever
    requests it came in: ValueError when they are other bytes, OSError when the site did not send them all."""
    if not url.startswith('/'):
        raise ValueError('expected a testhub path')
    headers = {'User-Agent': 'EDF6-release-CI', 'Accept-Encoding': 'identity'}
    token = ''
    if private:
        token = os.environ.get('EDF6_MODEL_INPUT_TOKEN', '')
        if not token:
            raise ValueError('EDF6_MODEL_INPUT_TOKEN required to read the private model input')
        if not re.fullmatch('/api/ci/release-models/[0-9a-f]{64}\\.zip', url):
            raise ValueError('unrecognized private model input path')
    class NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, req, fp, code, msg, headers, newurl):
            return None
    opener = urllib.request.build_opener(NoRedirect())

    def receive(dst, have: int) -> bool:
        """Append the bytes after `have` to `dst`; whether the file is whole. False: the body ended early."""
        req = urllib.request.Request(SITE + url, headers=headers)
        if have:
            req.add_header('Range', f'bytes={have}-')
        if token:
            req.add_unredirected_header('Authorization', 'Bearer ' + token)
        with opener.open(req, timeout=60) as response:
            if response.geturl() != req.full_url:
                raise ValueError(f'{url}: unexpected model input redirect')
            if have and response.status == 206:
                if response.headers.get('Content-Range') != f'bytes {have}-{size - 1}/{size}':
                    raise ValueError(f"{url}: asked for the bytes from {have}, got {response.headers.get('Content-Range')}")
            else:   # the whole file (the private inputs' route has no ranges)
                have = 0
                dst.seek(0)
                dst.truncate()
            while have < size:
                block = response.read(min(size - have, 1 << 16))
                if not block:
                    return False
                dst.write(block)
                have += len(block)
            if response.read(1):
                raise ValueError(f'{url}: model input size mismatch: more than {size:,} bytes')
            return True

    with target.open('a+b') as dst:
        if dst.tell() > size:
            dst.truncate(0)
        for attempt in range(1, TRIES + 1):
            have = dst.seek(0, os.SEEK_END)
            try:
                whole = have == size or receive(dst, have)
                why = 'the connection closed early'
            except urllib.error.HTTPError as e:
                e.close()
                if e.code not in (408, 429, 500, 502, 503, 504):
                    raise OSError(f'{url}: HTTP {e.code}') from e
                whole, why = False, f'HTTP {e.code}'
            except (OSError, HTTPException) as e:
                if getattr(e, 'errno', None) == errno.ENOSPC:   # this machine's disk, not the line
                    raise
                whole, why = False, f'{type(e).__name__}: {e}'
            if whole:
                dst.seek(0)
                try:
                    return check_file(dst, size, digest)
                except ValueError as e:
                    dst.truncate(0)
                    if not have:   # one answer, whole and wrong: the site holds other bytes
                        raise ValueError(f'{url}: {e}') from e
                    why = str(e)   # the bytes left before this request may be the damaged ones: all of it again
            if attempt < TRIES:
                print(f'  {url}: {why}; going on from byte {dst.seek(0, os.SEEK_END):,} of {size:,} '
                      f'(request {attempt + 1} of {TRIES})', flush=True)
                time.sleep(min(2 ** (attempt - 1), PAUSE_MAX))
        raise OSError(f'{url}: download stopped at byte {dst.seek(0, os.SEEK_END):,} of {size:,}, '
                      f'given up after {TRIES} requests ({why})')


class PinnedZip(io.BufferedIOBase):
    """A seekable view of an immutable multipart archive. Only materialize parts used by ZIP or selected members."""

    def __init__(self, archive, base, cache: Path, *, resume=False):
        self.size = archive['size_bytes']
        self.parts = archive['parts']
        self.ends = []
        at = 0
        for index, part in enumerate(self.parts):
            if (part['name'] != f'part-{index:03d}' or part['offset'] != at or part['length'] <= 0
                    or not HASH.fullmatch(part['sha256'])):
                raise ValueError('invalid public model ZIP part')
            at += part['length']
            self.ends.append(at)
        if at != self.size or not self.parts or not HASH.fullmatch(archive['sha256']):
            raise ValueError('incomplete public model ZIP')
        if archive['part_base_urls'] != [base]:
            raise ValueError('unexpected public model ZIP URL')
        self.base = base
        self.cache = cache
        self.pos = 0
        cache.mkdir(exist_ok=resume)
        self.checked: set[int] = set()

    def _part(self, i: int) -> Path:
        part = self.parts[i]
        path = self.cache / part['name']
        if i in self.checked:
            return path
        # A previous installer may have stopped halfway through this ZIP. Verify old bytes
        # once before even the ZIP parser sees them. The caller owns an exclusive cache.
        if path.is_file():
            try:
                with path.open('rb') as src:
                    check_file(src, part['length'], part['sha256'])
                self.checked.add(i)
                return path
            except ValueError:
                pass
        staging = path.with_suffix('.partial')
        fetch(f"{self.base}/{part['name']}", staging, part['length'], part['sha256'])
        staging.replace(path)
        self.checked.add(i)
        return path

    def open_zip(self) -> zipfile.ZipFile:
        """The archive. Its end records are fetched before zipfile asks: that turns an OSError there (the line dropped,
        fetch says where) into BadZipFile 'File is not a zip file'."""
        self.seek(max(0, self.size - 98))   # the end record, the ZIP64 locator and record: 22 + 20 + 56 bytes
        self.read()
        return zipfile.ZipFile(self)

    def prefetch(self, entries, *, progress=None):
        needed = set()
        for info in entries:
            start = info.header_offset
            end = min(self.size, start + 30 + info.compress_size + len(info.filename.encode('utf-8')))
            needed.update(range(bisect.bisect_right(self.ends, start), bisect.bisect_left(self.ends, end) + 1))
        # Extra local header fields are resolved on demand by read().
        with ThreadPoolExecutor(4) as pool:
            for count, _ in enumerate(pool.map(self._part, sorted(needed)), 1):
                if progress:
                    progress(count, len(needed))

    def seekable(self):
        return True

    def tell(self):
        return self.pos

    def seek(self, offset, whence=0):
        position = {0: 0, 1: self.pos, 2: self.size}[whence] + offset
        if position < 0:
            raise OSError('seek before archive')
        self.pos = position
        return position

    def read(self, size=-1):
        end = self.size if size < 0 else min(self.size, self.pos + size)
        out = bytearray()
        while self.pos < end:
            i = bisect.bisect_right(self.ends, self.pos)
            count = min(end, self.ends[i]) - self.pos
            with self._part(i).open('rb') as src:
                src.seek(self.pos - self.parts[i]['offset'])
                data = src.read(count)
            if len(data) != count:
                raise OSError('cached model ZIP part truncated')
            out.extend(data)
            self.pos += count
        return bytes(out)


def validate(spec):
    if spec.get('schema') != 2 or not re.fullmatch('[0-9a-f]+', spec['base_version']):
        raise ValueError('unrecognized release model input manifest')
    overlays = {}
    for overlay in spec['overlays']:
        if (not re.fullmatch('[a-z0-9-]+', overlay['name']) or overlay['name'] in overlays
                or not HASH.fullmatch(overlay['sha256']) or overlay['url'] != overlay_url(overlay['sha256'])
                or type(overlay['size_bytes']) is not int or not 0 < overlay['size_bytes'] <= OVERLAY_LIMIT):
            raise ValueError(f"invalid or duplicate private model ZIP {overlay['name']}")
        overlays[overlay['name']] = overlay['sha256']
    if len(set(overlays.values())) != len(overlays):
        raise ValueError('the same private model ZIP is listed twice')
    seen = set()
    used = set()
    for row in spec['files']:
        path = row['path']
        components = safe_path(path)
        if (len(components) < 3 or components[0] != 'models' or path.casefold() in seen
                or not HASH.fullmatch(row['sha256']) or type(row['size_bytes']) is not int or row['size_bytes'] < 0):
            raise ValueError(f'invalid or duplicate release model {path}')
        seen.add(path.casefold())
        if row['source'] == 'shared':
            if not (type(row['archive']) is int and 0 <= row['archive'] < len(spec['archives'])):
                raise ValueError(f'unknown shared ZIP for {path}')
            safe_path(row['entry'])
        elif row['source'] == 'overlay':
            if row.get('overlay') not in overlays:
                raise ValueError(f'unknown private ZIP for {path}')
            used.add(row['overlay'])
        elif row['source'] != 'repo':
            raise ValueError(f'unknown source for {path}')
    if used != set(overlays):
        raise ValueError(f'private model ZIPs without files: {sorted(set(overlays) - used)}')


def copy_member(src, dest: Path, row):
    dest.parent.mkdir(parents=True, exist_ok=True)
    with dest.open('xb') as dst:
        try:
            check_file(src, row['size_bytes'], row['sha256'], dst)
        except ValueError as e:
            raise ValueError(f"{row['path']}: {e}") from e


def extract(z: zipfile.ZipFile, rows, entries, staged: Path):
    for row, info in zip(rows, entries):
        with z.open(info) as src:
            copy_member(src, staged / row['path'], row)


def hydrate(spec, repo: Path, output: Path, local: Path | None = None, local_overlays: Path | None = None):
    validate(spec)
    if output.exists():
        raise ValueError(f'{output} already exists; a fresh release staging directory is required')
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix='.release-models-') as tmp:
        scratch = Path(tmp)
        staged = scratch / 'tree'
        for row in spec['files']:
            if row['source'] == 'repo':
                with (repo / row['path']).open('rb') as src:
                    copy_member(src, staged / row['path'], row)
        for i, archive in enumerate(spec['archives']):
            rows = [r for r in spec['files'] if r['source'] == 'shared' and r['archive'] == i]
            if not rows:
                continue
            with ExitStack() as opened:
                if local:
                    source = opened.enter_context(local.joinpath(*safe_path(archive['name'])).open('rb'))
                    check_file(source, archive['size_bytes'], archive['sha256'])
                    source.seek(0)
                else:
                    source = opened.enter_context(PinnedZip(archive, f"/share/models/{spec['base_version']}/{i}", scratch / str(i)))
                z = opened.enter_context(source.open_zip() if isinstance(source, PinnedZip) else zipfile.ZipFile(source))
                entries = [z.getinfo(row['entry']) for row in rows]
                if isinstance(source, PinnedZip):
                    source.prefetch(entries)
                extract(z, rows, entries, staged)
        for overlay in spec['overlays']:
            rows = [r for r in spec['files'] if r['source'] == 'overlay' and r['overlay'] == overlay['name']]
            path = (local_overlays or scratch) / f"{overlay['sha256']}.zip"
            if not local_overlays:
                fetch(overlay['url'], path, overlay['size_bytes'], overlay['sha256'], private=True)
            with path.open('rb') as source:
                check_file(source, overlay['size_bytes'], overlay['sha256'])
                source.seek(0)
                with zipfile.ZipFile(source) as z:
                    # Exactly its own files: with the manifest's paths unique, no path is in two private ZIPs.
                    if sorted(z.namelist()) != sorted(r['path'] for r in rows):
                        raise ValueError(f"private model ZIP {overlay['name']} does not hold exactly its manifest files")
                    extract(z, rows, [z.getinfo(r['path']) for r in rows], staged)
            if not local_overlays:
                path.unlink()
        (staged / 'models').rename(output)


def check_zip(spec, archive: Path):
    validate(spec)
    remaining = {r['path']: r for r in spec['files']}

    def verify(name, z, info):
        row = remaining.pop(name, None)
        if row is None:
            raise ValueError(f'unexpected or duplicate release model: {name}')
        with z.open(info) as src:
            check_file(src, row['size_bytes'], row['sha256'])

    with zipfile.ZipFile(archive) as z:
        seen = set()
        for info in z.infolist():
            if not info.filename.startswith('models/') or info.is_dir():
                continue
            if info.filename in seen:
                raise ValueError(f'duplicate release entry: {info.filename}')
            seen.add(info.filename)
            if info.filename.endswith('.afmodels'):
                folder = info.filename.removesuffix('.afmodels')
                if len(safe_path(folder)) != 2 or info.compress_type != zipfile.ZIP_STORED:
                    raise ValueError(f'invalid model bundle: {info.filename}')
                with z.open(info) as source, zipfile.ZipFile(source) as bundle:
                    if not bundle.infolist():
                        raise ValueError(f'empty model bundle: {info.filename}')
                    for inner in bundle.infolist():
                        safe_path(inner.filename)
                        verify(folder + '/' + inner.filename, bundle, inner)
            else:
                verify(info.filename, z, info)
    if remaining:
        raise ValueError('installer ZIP models differ from the release model manifest')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument('--output', type=Path, help='new models/ directory used as EDF6VC_MODELS for packaging')
    action.add_argument('--check-zip', type=Path, help='verify the final release ZIP before publishing')
    parser.add_argument('--archives', type=Path, help='optional local copies of the pinned public ZIPs')
    parser.add_argument('--overlays', type=Path, help='optional folder with local copies (<sha256>.zip) of the pinned private ZIPs')
    args = parser.parse_args()
    spec = json.loads(SPEC.read_bytes())
    import build_release
    if {r['path'].split('/')[1] for r in spec['files']} != set(build_release.RELEASE_MODELS):
        raise SystemExit('release model folders differ from build_release.RELEASE_MODELS; update the input manifest')
    if args.check_zip:
        check_zip(spec, args.check_zip)
    else:
        hydrate(spec, ROOT, args.output, args.archives, args.overlays)
    print(f"Verified {len(spec['files'])} model files ({sum(r['size_bytes'] for r in spec['files']):,} bytes)")
