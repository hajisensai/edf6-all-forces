"""Read bounded byte ranges from the public Copernicus / ESA raster archives.

Same raw/ layout as worldmap_hires.Net. An offline request never opens a
network connection. The only values sent upstream are public COG object
names, byte ranges and optional object version checks.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import tempfile
import threading
import time
import urllib.error
import urllib.request

_DEM = re.compile(
    r"https://copernicus-dem-(30|90)m\.s3(?:\.eu-central-1)?\.amazonaws\.com/"
    r"(Copernicus_DSM_COG_(10|30)_[NS][0-9]{2}_00_[EW][0-9]{3}_00_DEM)/\2\.tif")
_COVER = re.compile(
    r"https://esa-worldcover\.s3\.eu-central-1\.amazonaws\.com/v200/2021/map/"
    r"ESA_WorldCover_10m_2021_v200_[NS][0-9]{2}[EW][0-9]{3}_Map\.tif")
_MAX_RANGE = 20 * 1024**2
_MAX_FILE = 2**32


class MissingTile(ValueError):
    """A public sheet is absent or inaccessible, not a zero-height measurement."""


class CacheMiss(FileNotFoundError):
    """The requested range is not in the local cache."""


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def _allowed(url: str) -> bool:
    m = _DEM.fullmatch(url)
    return bool(m and int(m[1]) == 3 * int(m[3]) or _COVER.fullmatch(url))


def atomic_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    stage = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=path.name+".", suffix=".part", delete=False) as out:
            stage = Path(out.name)
            out.write(data)
        os.replace(stage, path)
    finally:
        if stage is not None:
            stage.unlink(missing_ok=True)


class RangeCache:
    """Single-flight reads. A failed or incomplete response is never indexed."""

    def __init__(self, root: Path, online: bool = False, max_bytes: int = 64*1024**2, *, timeout: int = 20):
        if type(online) is not bool or not 0 <= max_bytes <= _MAX_FILE or not 0 < timeout <= 120:
            raise ValueError("invalid raster network limits")
        self.root = Path(root)
        self.online, self.max_bytes, self.timeout = online, max_bytes, timeout
        self.lock = threading.Lock()
        self.bytes_down = self.requests = self.reserved = 0
        self._next = 0.
        self._net = None
        self._manifest = self.root / 'manifest.jsonl'
        self._known: dict[tuple[str, int, int], tuple[str, str]] = {}
        self._versions: dict[str, str] = {}
        self._absent: set[str] = set()
        if self._manifest.is_file():
            with self._manifest.open(encoding='utf-8') as stream:
                for line in stream:
                    try:
                        r = json.loads(line)
                        url = r['url']
                        if isinstance(url,str) and _allowed(url) and r.get('missing_sheet') is True:
                            self._absent.add(url)
                            continue
                        off, size = r['off'], r['size']
                        if (isinstance(url,str) and type(off) is int and type(size) is int and _allowed(url)
                                and re.fullmatch(r'[a-f0-9]{64}', r['sha256'])):
                            tag = r.get('etag','')
                            if re.fullmatch(r'("[0-9a-fA-F-]{1,96}")?',tag):
                                self._known[url, off, size] = (r['sha256'], tag)
                                if off == 0:
                                    self._absent.discard(url)
                    except (KeyError, TypeError, ValueError):
                        continue

    def _check_version(self, url: str, tag: str) -> None:
        if tag and self._versions.setdefault(url,tag) != tag:
            raise ValueError("raster changed between ranges, use a fresh cache")

    def _download(self, url: str, off: int, size: int) -> tuple[bytes, str]:
        end = off + size - 1
        headers = {'User-Agent':'EDF6-worldmap/1', 'Range':f'bytes={off}-{end}', 'Accept-Encoding':'identity'}
        if url in self._versions:
            headers['If-Match'] = self._versions[url]
        req = urllib.request.Request(url, headers=headers)
        if self._net is None:
            self._net = urllib.request.build_opener(_NoRedirect)
        for attempt in range(3):
            if self.reserved + size > self.max_bytes:
                raise ValueError('raster download budget exhausted')
            self.reserved += size
            self.requests += 1
            delay = self._next-time.monotonic()
            if delay > 0:
                time.sleep(delay)
            self._next = time.monotonic()+.08
            try:
                with self._net.open(req, timeout=self.timeout) as r:
                    interval = re.fullmatch(r'bytes (\d+)-(\d+)/(\d+)', r.headers.get('Content-Range',''))
                    if (r.status != 206 or not interval or int(interval[1]) != off or int(interval[2]) != end
                            or not end < int(interval[3]) <= _MAX_FILE or r.headers.get('Content-Length') != str(size)
                            or r.headers.get('Content-Encoding','identity') != 'identity'):
                        raise ValueError('wrong or incomplete byte range from raster server')
                    tag = r.headers.get('ETag','')
                    if not re.fullmatch(r'("[0-9a-fA-F-]{1,96}")?',tag):
                        raise ValueError('invalid raster version')
                    self._check_version(url,tag)
                    data = r.read(size)
                    self.bytes_down += len(data)
                    if len(data) != size:
                        raise ValueError('truncated raster response')
                    return data, tag
            except urllib.error.HTTPError as error:
                error.close()
                if error.code in (403,404):
                    raise MissingTile(f'raster unavailable (HTTP {error.code}) {url}') from error
                if error.code not in (429,500,502,503,504) or attempt == 2:
                    raise
            except (TimeoutError, ConnectionError, urllib.error.URLError):
                if attempt == 2:
                    raise
            time.sleep(2**attempt)
        raise OSError("raster unavailable")

    def range(self, url: str, off: int, size: int) -> bytes:
        if (not _allowed(url) or type(off) is not int or type(size) is not int or not 0 < size <= _MAX_RANGE
                or off < 0 or off+size > _MAX_FILE):
            raise ValueError('unexpected public raster URL or range')
        key = url,off,size
        folder = hashlib.sha1(url.encode()).hexdigest()[:10]+'_'+url.rsplit('/',1)[1][:60]
        path = self.root / 'raw' / folder / f'{off}_{size}.bin'
        with self.lock:
            if key in self._known and path.is_file():
                want,tag = self._known[key]
                if path.stat().st_size != size:
                    raise ValueError(f'wrong cached raster size {path.name}')
                data = path.read_bytes()
                if hashlib.sha256(data).hexdigest() != want:
                    raise ValueError(f'cached raster checksum mismatch {path.name}')
                self._check_version(url,tag)
                return data
            if not self.online and off == 0 and url in self._absent:
                raise MissingTile('no public sheet at last online request')
            if not self.online:
                raise CacheMiss(f'offline, missing {url.rsplit("/",1)[1]} bytes {off}+{size}')
            try:
                data,tag = self._download(url,off,size)
            except MissingTile:
                if off == 0 and url not in self._absent:
                    self._manifest.parent.mkdir(parents=True,exist_ok=True)
                    with self._manifest.open('a',encoding='utf-8',newline='\n') as stream:
                        stream.write(json.dumps(dict(url=url,missing_sheet=True,t=int(time.time())))+'\n')
                    self._absent.add(url)
                raise
            if off == 0:
                self._absent.discard(url)
            sha = hashlib.sha256(data).hexdigest()
            atomic_bytes(path,data)
            record = dict(url=url,off=off,size=size,sha256=sha,etag=tag,t=int(time.time()))
            with self._manifest.open('a',encoding='utf-8',newline='\n') as stream:
                stream.write(json.dumps(record)+'\n')
            self._known[key] = sha,tag
            return data
