"""Developer tool: hi-res surroundings of the mission places for the streaming world (docs/notes/streamworld-data.md).

  python -B tools/worldmap_hires.py plan                       the sites (overlapping places merged), blocks, estimates
  python -B tools/worldmap_hires.py coarse                     download ETOPO 2022 (60 arc-second) and cut the coarse heights
  python -B tools/worldmap_hires.py build SITE_OR_PLACE ...    download + project one site: Sentinel-2 cloud-free
                                                               composite (10 m) and Copernicus DEM GLO-30 (-> 32 m nodes)
  python -B tools/worldmap_hires.py ground SITE ... | all      the surface heights of built sites filtered to the ground
                                                               (pylib/dsm_filter.py), their rim bias (after coarse)
  python -B tools/worldmap_hires.py pack [OUT]                 the model pack's folder (default hires_pack.MODEL_DIR beside
                                                               --dir's parent): every site's imagery and ground heights + the
                                                               coarse layer in one file, a STREAM a place, their index
  python -B tools/worldmap_hires.py preview SITE [DIR]         a PNG: imagery with contour lines

Sources (no account, no key; licences in docs/notes/streamworld-data.md):
  Sentinel-2 L2A COGs   https://sentinel-cogs.s3.us-west-2.amazonaws.com/  (STAC: earth-search.aws.element84.com/v1)
  Copernicus DEM GLO-30 https://copernicus-dem-30m.s3.amazonaws.com/
  ETOPO 2022 60 arcsec  https://www.ngdc.noaa.gov/mgg/global/relief/ETOPO2022/
Raw downloads (only the byte ranges read, each hashed into manifest.jsonl) and products live OUTSIDE the repository
under DEFAULT_DIR, like the base map. Everything downloaded is untrusted data: parsed as a raster, nothing else.
Requests carry a generic client name only.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import math
import os
import sys
import threading
import time
import urllib.error
import urllib.request
from concurrent.futures import ThreadPoolExecutor

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import cogread  # noqa: E402
import dsm_filter  # noqa: E402
import geoproj  # noqa: E402
import hires_format as hf  # noqa: E402
import streamworld  # noqa: E402
import worldhires_pack  # noqa: E402
import worldmap  # noqa: E402

DEFAULT_DIR = r'D:\APP\edf6-models\worldmap\hires'
UA = 'worldmap-fetch/1 (python-urllib)'
STAC = 'https://earth-search.aws.element84.com/v1/search'
DEM_URL = ('https://copernicus-dem-30m.s3.amazonaws.com/Copernicus_DSM_COG_10_{ns}{lat:02d}_00_{ew}{lon:03d}_00_DEM/'
           'Copernicus_DSM_COG_10_{ns}{lat:02d}_00_{ew}{lon:03d}_00_DEM.tif')
ETOPO_URL = ('https://www.ngdc.noaa.gov/mgg/global/relief/ETOPO2022/data/60s/60s_surface_elev_gtif/'
             'ETOPO_2022_v1_60s_N90W180_surface.tif')
ETOPO_SIZE = 465969062
CREDIT = ('Contains modified Copernicus Sentinel data (Sentinel-2 L2A, ESA / European Union). '
          'Heights: produced using Copernicus WorldDEM-30 (c) DLR e.V. 2010-2014 and (c) Airbus Defence and Space GmbH 2014-2018 '
          'provided under COPERNICUS by the European Union and ESA; all rights reserved. The organisations in charge of the '
          'Copernicus programme by law or by delegation do not incur any liability for any use of the Copernicus WorldDEM-30. '
          'NOAA National Centers for Environmental Information. 2022: ETOPO 2022 60 Arc-Second Global Relief Model. '
          'DOI: 10.25921/fd45-gt74. The heights are altered: resampled, buildings and trees filtered out of the surface model, '
          'rounded.')
SCL_VALID = (2, 4, 5, 6, 11)       # dark area, vegetation, bare soil, water, snow
MAX_SCENES = 5
TILE_WORKERS = 4
MIN_INTERVAL = 0.05                # s between request starts (polite)


class NotFound(Exception):
    pass


# ------------------------------------------------------------------------------------------------- network
class Net:
    """Range requests with a polite rate, bounded retries, an on-disk cache and a hash manifest."""

    def __init__(self, root: str):
        self.root = root
        self.raw = os.path.join(root, 'raw')
        os.makedirs(self.raw, exist_ok=True)
        self.manifest_path = os.path.join(root, 'manifest.jsonl')
        self.known: dict[tuple[str, int, int], str] = {}
        if os.path.isfile(self.manifest_path):
            for line in open(self.manifest_path, encoding='utf-8'):
                try:
                    r = json.loads(line)
                    self.known[(r['url'], r['off'], r['size'])] = r['sha256']
                except (ValueError, KeyError):
                    pass
        self.lock = threading.Lock()
        self.last = 0.0
        self.bytes_down = 0
        self.requests = 0

    def _throttle(self) -> None:
        with self.lock:
            wait = self.last + MIN_INTERVAL - time.monotonic()
            self.last = max(self.last, time.monotonic()) + (MIN_INTERVAL if wait <= 0 else wait)
        if wait > 0:
            time.sleep(wait)

    def _open(self, req: urllib.request.Request, attempts: int = 5) -> bytes:
        err: Exception | None = None
        for k in range(attempts):
            self._throttle()
            try:
                with urllib.request.urlopen(req, timeout=120) as r:
                    data = r.read()
                with self.lock:
                    self.bytes_down += len(data)
                    self.requests += 1
                return data
            except urllib.error.HTTPError as e:
                if e.code in (403, 404):
                    raise NotFound(f'{req.full_url}: HTTP {e.code}') from e
                err = e
                if e.code == 416:
                    raise NotFound(f'{req.full_url}: range not satisfiable') from e
            except (urllib.error.URLError, TimeoutError, ConnectionError, OSError) as e:
                err = e
            time.sleep(2 ** k)
        raise RuntimeError(f'{req.full_url}: giving up after {attempts} attempts ({err})')

    def _path(self, url: str, off: int, size: int) -> str:
        d = os.path.join(self.raw, hashlib.sha1(url.encode()).hexdigest()[:10] + '_' + url.rsplit('/', 1)[1][:60])
        os.makedirs(d, exist_ok=True)
        return os.path.join(d, f'{off}_{size}.bin')

    def _record(self, url: str, off: int, size: int, data: bytes) -> None:
        sha = hashlib.sha256(data).hexdigest()
        with self.lock:
            self.known[(url, off, size)] = sha
            with open(self.manifest_path, 'a', encoding='utf-8', newline='\n') as f:
                f.write(json.dumps({'url': url, 'off': off, 'size': size, 'sha256': sha, 't': int(time.time())}) + '\n')

    def range(self, url: str, off: int, size: int) -> bytes:
        """The bytes [off, off + size) of url, from the cache when its file still matches the manifest's hash."""
        path = self._path(url, off, size)
        want = self.known.get((url, off, size))
        if want and os.path.isfile(path):
            data = open(path, 'rb').read()
            if hashlib.sha256(data).hexdigest() == want:
                return data
        req = urllib.request.Request(url, headers={'User-Agent': UA, 'Range': f'bytes={off}-{off + size - 1}'})
        data = self._open(req)
        if len(data) > size:        # a server that ignores Range sends the whole file
            data = data[off:off + size]
        with open(path, 'wb') as f:
            f.write(data)
        self._record(url, off, size, data)
        return data

    def json_post(self, url: str, body: dict) -> dict:
        req = urllib.request.Request(url, json.dumps(body).encode(),
                                     {'Content-Type': 'application/json', 'User-Agent': UA})
        return json.loads(self._open(req))


class Remote:
    """A COG on the web read through the cache."""

    def __init__(self, net: Net, url: str):
        self.net, self.url = net, url
        self.tiff = cogread.Tiff.open(self._fetch)

    def _fetch(self, a: int, b: int) -> bytes:
        try:
            return self.net.range(self.url, a, b - a + 1)
        except NotFound:
            raise

    def read(self, x0: int, y0: int, x1: int, y1: int) -> np.ndarray:
        t = self.tiff
        x0, y0, x1, y1 = max(0, x0), max(0, y0), min(t.width, x1), min(t.height, y1)
        need = [(tx, ty) for ty in range(y0 // t.tile_h, (y1 - 1) // t.tile_h + 1)
                for tx in range(x0 // t.tile_w, (x1 - 1) // t.tile_w + 1)]
        blobs = {}
        with ThreadPoolExecutor(TILE_WORKERS) as ex:
            for (tx, ty), data in zip(need, ex.map(lambda k: self.net.range(self.url, *t.tile_range(*k)), need)):
                blobs[(tx, ty)] = data
        return t.read(x0, y0, x1, y1, lambda tx, ty, off, size: blobs[(tx, ty)])

    @property
    def utm(self) -> tuple[int, bool]:
        code = self.tiff.keys.get(3072, 0)
        if 32601 <= code <= 32660:
            return code - 32600, False
        if 32701 <= code <= 32760:
            return code - 32700, True
        raise ValueError(f'{self.url}: not a UTM raster (EPSG {code})')


# ---------------------------------------------------------------------------------------------- the sites
def place_table() -> dict[str, tuple[float, float]]:
    return {pid: (p.lat, p.lon) for pid, p in worldmap.PLACES.items()}


def find_site(plans: list[hf.SitePlan], key: str) -> hf.SitePlan:
    for p in plans:
        if p.id == key or any(m.place == key for m in p.members):
            return p
    raise SystemExit(f'no site or place called {key}')


def site_dir(root: str, plan: hf.SitePlan) -> str:
    return os.path.join(root, 'sites', plan.id)


def rect_grid(plan: hf.SitePlan, step: int, rows: tuple[int, int] | None = None):
    """(east, north) of the pixel centres of the rectangle at `step` x 10 m spacing (pixel rows [y0, y1) at 10 m)."""
    w, h = plan.nx * hf.IMG_BLOCK_PX, plan.ny * hf.IMG_BLOCK_PX
    y0, y1 = rows if rows else (0, h)
    xs = plan.e_min + (np.arange(step // 2, w, step) + 0.5) * hf.IMG_M
    ys = plan.n_max - (np.arange(y0 + step // 2, y1, step) + 0.5) * hf.IMG_M
    return np.meshgrid(xs, ys)


# ------------------------------------------------------------------------------------------------- imagery
def search_scenes(net: Net, plan: hf.SitePlan) -> list[dict]:
    corners_e = [plan.e_min, plan.e_min + plan.nx * hf.BLOCK_M]
    corners_n = [plan.n_min, plan.n_max]
    ee, nn = np.meshgrid(corners_e, corners_n)
    lat, lon = geoproj.tm_inverse(ee, nn, plan.lat0, plan.lon0)
    bbox = [float(lon.min()), float(lat.min()), float(lon.max()), float(lat.max())]
    now = time.gmtime()
    end = time.strftime('%Y-%m-%dT00:00:00Z', now)
    start = time.strftime('%Y-%m-%dT00:00:00Z', time.gmtime(time.time() - 20 * 30 * 86400))
    body = {'collections': ['sentinel-2-l2a'], 'bbox': bbox, 'datetime': f'{start}/{end}', 'limit': 100,
            'query': {'eo:cloud_cover': {'lt': 40}}, 'sortby': [{'field': 'properties.eo:cloud_cover', 'direction': 'asc'}]}
    feats = net.json_post(STAC, body)['features']
    # one product per tile and date; a high sun gives short shadows
    seen, out = set(), []
    for f in feats:
        p = f['properties']
        key = (p.get('grid:code'), p['datetime'][:10])
        if key in seen or 'visual' not in f['assets'] or 'scl' not in f['assets']:
            continue
        seen.add(key)
        out.append(f)
    high = [f for f in out if f['properties'].get('view:sun_elevation', 0) >= 35]
    return (high if len(high) >= 6 else out)[:24]


class Scene:
    def __init__(self, net: Net, feat: dict, plan: hf.SitePlan):
        self.id = feat['id']
        self.cloud = feat['properties']['eo:cloud_cover']
        self.net, self.plan = net, plan
        self.scl = Remote(net, feat['assets']['scl']['href'])
        self.tci_url = feat['assets']['visual']['href']
        self.zone, self.south = self.scl.utm
        self.tci: Remote | None = None
        self.scl_win: np.ndarray | None = None
        self.scl_off = (0, 0)
        self.tci_win: np.ndarray | None = None
        self.tci_off = (0, 0)

    def src_coords(self, ee, nn, remote: cogread.Tiff):
        """Fractional pixel coordinates (col, row) in a raster of this scene for site-frame east / north arrays."""
        lat, lon = geoproj.tm_inverse(ee, nn, self.plan.lat0, self.plan.lon0)
        e, n = geoproj.utm_forward(lat, lon, self.zone, self.south)
        ox, oy = remote.origin()
        return (e - ox) / remote.scale[0], (oy - n) / remote.scale[1]

    def read_scl(self) -> None:
        t = self.scl.tiff
        ee, nn = np.meshgrid(np.linspace(self.plan.e_min, self.plan.e_min + self.plan.nx * hf.BLOCK_M, 40),
                             np.linspace(self.plan.n_min, self.plan.n_max, 40))
        c, r = self.src_coords(ee, nn, t)
        c0, c1, r0, r1 = int(c.min()) - 4, int(c.max()) + 5, int(r.min()) - 4, int(r.max()) + 5
        if c1 <= 0 or r1 <= 0 or c0 >= t.width or r0 >= t.height:
            self.scl_win = None
            return
        c0, r0 = max(c0, 0), max(r0, 0)
        win = self.scl.read(c0, r0, c1, r1)
        ok = np.isin(win, SCL_VALID)
        bad = ~ok
        for _ in range(2):      # clouds' edges and shadows: grow the invalid area by two SCL pixels
            g = bad.copy()
            g[1:] |= bad[:-1]
            g[:-1] |= bad[1:]
            g[:, 1:] |= bad[:, :-1]
            g[:, :-1] |= bad[:, 1:]
            bad = g
        self.scl_win, self.scl_off = ~bad, (c0, r0)

    def valid_at(self, ee, nn) -> np.ndarray:
        """Cloud-free and inside the scene, at site-frame points (SCL, nearest)."""
        if self.scl_win is None:
            return np.zeros(ee.shape, bool)
        c, r = self.src_coords(ee, nn, self.scl.tiff)
        ci = np.floor(c + 0.5).astype(np.int64) - self.scl_off[0]
        ri = np.floor(r + 0.5).astype(np.int64) - self.scl_off[1]
        h, w = self.scl_win.shape
        inside = (ci >= 0) & (ci < w) & (ri >= 0) & (ri < h)
        out = np.zeros(ee.shape, bool)
        out[inside] = self.scl_win[ri[inside], ci[inside]]
        return out

    def read_tci(self) -> None:
        self.tci = Remote(self.net, self.tci_url)
        t = self.tci.tiff
        ee, nn = np.meshgrid(np.linspace(self.plan.e_min, self.plan.e_min + self.plan.nx * hf.BLOCK_M, 60),
                             np.linspace(self.plan.n_min, self.plan.n_max, 60))
        c, r = self.src_coords(ee, nn, t)
        c0, c1, r0, r1 = max(int(c.min()) - 4, 0), int(c.max()) + 6, max(int(r.min()) - 4, 0), int(r.max()) + 6
        self.tci_win, self.tci_off = self.tci.read(c0, r0, c1, r1), (c0, r0)

    def sample(self, ee, nn):
        """(rgb float32 (..., 3), valid bool) bilinear from the TCI window at site-frame points."""
        t = self.tci.tiff
        c, r = self.src_coords(ee, nn, t)
        c -= self.tci_off[0]
        r -= self.tci_off[1]
        h, w, _ = self.tci_win.shape
        inside = (c >= 0) & (c <= w - 1) & (r >= 0) & (r <= h - 1)
        c0 = np.clip(np.floor(c).astype(np.int64), 0, w - 2)
        r0 = np.clip(np.floor(r).astype(np.int64), 0, h - 2)
        fx = np.clip(c - c0, 0, 1).astype(np.float32)[..., None]
        fy = np.clip(r - r0, 0, 1).astype(np.float32)[..., None]
        img = self.tci_win
        top = img[r0, c0] * (1 - fx) + img[r0, c0 + 1] * fx
        bot = img[r0 + 1, c0] * (1 - fx) + img[r0 + 1, c0 + 1] * fx
        rgb = top * (1 - fy) + bot * fy
        nodata = (img[r0, c0].sum(axis=-1) == 0) | (img[r0 + 1, c0 + 1].sum(axis=-1) == 0)
        return rgb, inside & ~nodata


def choose_scenes(net: Net, plan: hf.SitePlan, log) -> list[Scene]:
    feats = search_scenes(net, plan)
    log(f'  {len(feats)} candidate scenes')
    ee, nn = rect_grid(plan, 8)
    scenes, masks = [], []
    for f in feats:
        s = Scene(net, f, plan)
        try:
            s.read_scl()
        except NotFound:
            continue
        m = s.valid_at(ee, nn)
        if m.mean() > 0.02:
            scenes.append(s)
            masks.append(m)
    count = np.zeros(ee.shape, np.int32)
    chosen: list[int] = []
    while len(chosen) < MAX_SCENES:
        gains = [(np.minimum(count + m, 2) - np.minimum(count, 2)).sum() / count.size if i not in chosen else -1.0
                 for i, m in enumerate(masks)]
        best = int(np.argmax(gains)) if gains else -1
        if best < 0 or gains[best] < 0.01:
            break
        chosen.append(best)
        count += masks[best]
        if (count >= 2).mean() >= 0.99:
            break
    log(f'  chosen {len(chosen)}: ' + ', '.join(f'{scenes[i].id} (cloud {scenes[i].cloud:.1f}%, valid {masks[i].mean():.0%})'
                                                for i in chosen) + f'; pixels seen >= 2 times: {(count >= 2).mean():.1%}, '
                                                                   f'never: {(count == 0).mean():.2%}')
    return [scenes[i] for i in chosen]


def composite(plan: hf.SitePlan, scenes: list[Scene], log) -> np.ndarray:
    """The site's RGB image (uint8 (H, W, 3)): per pixel the median of the cloud-free observations."""
    w, h = plan.nx * hf.IMG_BLOCK_PX, plan.ny * hf.IMG_BLOCK_PX
    out = np.zeros((h, w, 3), np.uint8)
    strip = 256
    lat_step = 32
    for s in scenes:
        s.read_tci()
    for y0 in range(0, h, strip):
        y1 = min(h, y0 + strip)
        ee, nn = rect_grid(plan, 1, (y0, y1))
        # one expensive projection per 32 px lattice cell would do; the exact one is fast enough at strip size
        obs = np.full((len(scenes), y1 - y0, w, 3), np.nan, np.float32)
        fallback = np.zeros((y1 - y0, w, 3), np.float32)
        have = np.zeros((y1 - y0, w), bool)
        for k, s in enumerate(scenes):
            rgb, ok = s.sample(ee, nn)
            good = ok & s.valid_at(ee, nn)
            obs[k][good] = rgb[good]
            fill = ok & ~have
            fallback[fill] = rgb[fill]
            have |= ok
        obs.sort(axis=0)        # NaN last
        n = np.sum(~np.isnan(obs[..., 0]), axis=0)
        lo = np.take_along_axis(obs, np.maximum((n - 1) // 2, 0)[None, ..., None].repeat(3, -1), 0)[0]
        hi = np.take_along_axis(obs, np.maximum(n // 2, 0)[None, ..., None].repeat(3, -1), 0)[0]
        med = np.where((n > 0)[..., None], (lo + hi) / 2, fallback)
        out[y0:y1] = np.clip(med + 0.5, 0, 255).astype(np.uint8)
        log(f'  composite rows {y1}/{h}')
    return out


def jpeg(block: np.ndarray) -> bytes:
    from PIL import Image
    buf = io.BytesIO()
    Image.fromarray(block).save(buf, 'JPEG', quality=hf.JPEG_QUALITY, subsampling=2, optimize=True)
    return buf.getvalue()


# ------------------------------------------------------------------------------------------------ heights
class Dem:
    """Copernicus DEM GLO-30 tiles read on demand; a missing tile (open sea) is 0 m."""

    def __init__(self, net: Net):
        self.net = net
        self.tiles: dict[tuple[int, int], Remote | None] = {}

    def tile(self, lat: int, lon: int) -> Remote | None:
        k = (lat, lon)
        if k not in self.tiles:
            url = DEM_URL.format(ns='N' if lat >= 0 else 'S', lat=abs(lat), ew='E' if lon >= 0 else 'W', lon=abs(lon))
            try:
                self.tiles[k] = Remote(self.net, url)
            except NotFound:
                self.tiles[k] = None
        return self.tiles[k]

    def sample(self, lat: np.ndarray, lon: np.ndarray) -> np.ndarray:
        out = np.zeros(lat.shape, np.float32)
        tl, tn = np.floor(lat).astype(int), np.floor(lon).astype(int)
        for (la, lo) in sorted({(int(a), int(b)) for a, b in zip(tl.ravel(), tn.ravel())}):
            sel = (tl == la) & (tn == lo)
            t = self.tile(la, lo)
            if t is None:
                continue
            tf = t.tiff
            ox, oy = tf.origin()
            c = (lon[sel] - ox) / tf.scale[0]
            r = (oy - lat[sel]) / tf.scale[1]
            c0, c1 = max(int(np.floor(c.min())), 0), int(np.floor(c.max())) + 3
            r0, r1 = max(int(np.floor(r.min())), 0), int(np.floor(r.max())) + 3
            win = t.read(c0, r0, min(c1, tf.width), min(r0 + (r1 - r0), tf.height)).astype(np.float32)
            if tf.nodata is not None:
                win[win == tf.nodata] = 0.0
            # the gap before the next tile's first row / column: replicate the edge (at most one 30 m pixel)
            ci = np.clip(c - c0, 0, win.shape[1] - 1)
            ri = np.clip(r - r0, 0, win.shape[0] - 1)
            ca = np.minimum(np.floor(ci).astype(int), win.shape[1] - 2) if win.shape[1] > 1 else np.zeros(ci.shape, int)
            ra = np.minimum(np.floor(ri).astype(int), win.shape[0] - 2) if win.shape[0] > 1 else np.zeros(ri.shape, int)
            fx, fy = ci - ca, ri - ra
            cb, rb = np.minimum(ca + 1, win.shape[1] - 1), np.minimum(ra + 1, win.shape[0] - 1)
            top = win[ra, ca] * (1 - fx) + win[ra, cb] * fx
            bot = win[rb, ca] * (1 - fx) + win[rb, cb] * fx
            out[sel] = top * (1 - fy) + bot * fy
        return out


def height_nodes(plan: hf.SitePlan, dem: Dem) -> np.ndarray:
    """u16 q of every 32 m node from one before the rectangle to two after it: shape (ny * 160 + 3, nx * 160 + 3)."""
    cols, rows = plan.nx * hf.BLOCK_CELLS + 3, plan.ny * hf.BLOCK_CELLS + 3
    e = plan.e_min + (np.arange(cols) - 1) * hf.CELL_M
    out = np.zeros((rows, cols), np.uint16)
    for y0 in range(0, rows, 256):
        y1 = min(rows, y0 + 256)
        n = plan.n_max - (np.arange(y0, y1) - 1) * hf.CELL_M
        ee, nn = np.meshgrid(e, n)
        lat, lon = geoproj.tm_inverse(ee, nn, plan.lat0, plan.lon0)
        out[y0:y1] = hf.quantize_height(dem.sample(lat, lon))
    return out


# --------------------------------------------------------------------------------------------- coarse
def etopo_path(root: str) -> str:
    return os.path.join(root, 'raw', 'etopo', 'ETOPO_2022_v1_60s_N90W180_surface.tif')


def etopo_open(root: str) -> cogread.Tiff:
    path = etopo_path(root)
    if not os.path.isfile(path) or os.path.getsize(path) != ETOPO_SIZE:
        raise SystemExit(f'{path} is not the complete ETOPO file ({ETOPO_SIZE} bytes): run `coarse` first')
    f = open(path, 'rb')

    def fetch(a: int, b: int) -> bytes:
        f.seek(a)
        return f.read(b - a + 1)
    return cogread.Tiff.open(fetch)


def etopo_download(root: str, log) -> None:
    path = etopo_path(root)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    have = os.path.getsize(path) if os.path.isfile(path) else 0
    h = hashlib.sha256()
    while have < ETOPO_SIZE:
        req = urllib.request.Request(ETOPO_URL, headers={'User-Agent': UA, 'Range': f'bytes={have}-'})
        try:
            with urllib.request.urlopen(req, timeout=120) as r, open(path, 'ab') as f:
                while True:
                    b = r.read(1 << 20)
                    if not b:
                        break
                    f.write(b)
                    have += len(b)
        except (urllib.error.URLError, TimeoutError, ConnectionError, OSError) as e:
            log(f'  etopo: {e}; retrying from {have}')
            time.sleep(5)
    if os.path.getsize(path) != ETOPO_SIZE:
        raise SystemExit('ETOPO download size mismatch')
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 22), b''):
            h.update(b)
    with open(os.path.join(root, 'manifest.jsonl'), 'a', encoding='utf-8', newline='\n') as m:
        m.write(json.dumps({'url': ETOPO_URL, 'off': 0, 'size': ETOPO_SIZE, 'sha256': h.hexdigest(), 't': int(time.time())}) + '\n')
    log(f'  etopo sha256 {h.hexdigest()}')


def coarse_transform(m: np.ndarray) -> np.ndarray:
    """What the coarse layer stores (the land is what matters between the places): metres, the sea floor clamped to
    -100 m (it is a flat sea in the game and deep-ocean noise is most of the file), floor to 4 m steps."""
    return (np.maximum(np.rint(m).astype(np.int32), -100) // 4 * 4).astype(np.int16)


def build_coarse(root: str, log) -> hf.Coarse:
    t = etopo_open(root)
    cols, rows = t.width, t.height
    chunks = {}
    for cy in range(t.tiles_down):
        for cx in range(t.tiles_across):
            off, size = t.tile_range(cx, cy)
            tile = t.decode_tile(t.fetch(off, off + size - 1))
            c = min(hf.COARSE_CHUNK, cols - cx * hf.COARSE_CHUNK)
            r = min(hf.COARSE_CHUNK, rows - cy * hf.COARSE_CHUNK)
            m = coarse_transform(np.clip(tile[:r, :c], -32768, 32767))
            chunks[(cx, cy)] = hf.encode_coarse(m)
    return hf.Coarse(cols, rows, 60, chunks)


def save_coarse(root: str, c: hf.Coarse) -> None:
    d = os.path.join(root, 'coarse')
    os.makedirs(d, exist_ok=True)
    for (cx, cy), blob in c.chunks.items():
        with open(os.path.join(d, f'{cx}_{cy}.bin'), 'wb') as f:
            f.write(blob)
    with open(os.path.join(d, 'coarse.json'), 'w', encoding='utf-8') as f:
        json.dump({'cols': c.cols, 'rows': c.rows, 'arcsec': c.arcsec}, f)


def load_coarse(root: str) -> hf.Coarse | None:
    d = os.path.join(root, 'coarse')
    if not os.path.isfile(os.path.join(d, 'coarse.json')):
        return None
    info = json.load(open(os.path.join(d, 'coarse.json'), encoding='utf-8'))
    c = hf.Coarse(info['cols'], info['rows'], info['arcsec'], {})
    for k in hf.coarse_grid(c):
        c.chunks[k] = open(os.path.join(d, f'{k[0]}_{k[1]}.bin'), 'rb').read()
    return c


# --------------------------------------------------------------------------------------------- commands
def build_site(root: str, net: Net, plan: hf.SitePlan, log) -> dict:
    t0 = time.time()
    b0, r0 = net.bytes_down, net.requests
    d = site_dir(root, plan)
    os.makedirs(os.path.join(d, 'img'), exist_ok=True)
    log(f'site {plan.id}: {plan.nx} x {plan.ny} blocks ({plan.nx * 5.12:.1f} x {plan.ny * 5.12:.1f} km), '
        f'places {[m.place for m in plan.members]}')
    scenes = choose_scenes(net, plan, log)
    if not scenes:
        raise SystemExit(f'no usable Sentinel-2 scene for {plan.id}')
    img = composite(plan, scenes, log)
    t1 = time.time()
    img_bytes = 0
    for by in range(plan.ny):
        for bx in range(plan.nx):
            blk = img[by * 512:(by + 1) * 512, bx * 512:(bx + 1) * 512]
            data = jpeg(blk)
            img_bytes += len(data)
            with open(os.path.join(d, 'img', f'{bx}_{by}.jpg'), 'wb') as f:
                f.write(data)
    log(f'  imagery: {img_bytes / 1e6:.1f} MB JPEG')
    dem = Dem(net)
    q = height_nodes(plan, dem)
    np.save(os.path.join(d, 'nodes.npy'), q)
    np.save(os.path.join(d, 'preview_rgb.npy'), np.asarray(
        __import__('PIL.Image', fromlist=['Image']).fromarray(img).resize((img.shape[1] // 4, img.shape[0] // 4), 1)))
    info = dict(id=plan.id, lat0=plan.lat0, lon0=plan.lon0, e_min=plan.e_min, n_min=plan.n_min, nx=plan.nx, ny=plan.ny,
                members=[m.__dict__ for m in plan.members], scenes=[s.id for s in scenes],
                img_bytes=img_bytes, dem_tiles=sorted(
                    k for k, v in dem.tiles.items() if v is not None), dem_missing=sorted(
                    k for k, v in dem.tiles.items() if v is None),
                downloaded_bytes=net.bytes_down - b0, requests=net.requests - r0, seconds=round(time.time() - t0, 1),
                imagery_seconds=round(t1 - t0, 1))
    with open(os.path.join(d, 'site.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(info, f, indent=1)
    log(f'  surface heights done (next: ground {plan.id}); downloaded {info["downloaded_bytes"] / 1e6:.1f} MB in '
        f'{info["requests"]} requests, {info["seconds"]} s; DEM tiles {info["dem_tiles"]} missing {info["dem_missing"]}')
    return info


def rim_bias(coarse: hf.Coarse, plan: hf.SitePlan, q: np.ndarray) -> int:
    """Mean (ground - coarse) round the rectangle's edge, q units: against the very heights the game blends to there."""
    site = dict(e_min=plan.e_min, n_min=plan.n_min, nx=plan.nx, ny=plan.ny, lat0=plan.lat0, lon0=plan.lon0)
    grid = dict(cols=coarse.cols, rows=coarse.rows, chunk=hf.COARSE_CHUNK, arcsec=coarse.arcsec)
    col, row = hf.fit_geo(site, grid)
    x0, y0, x1, y1 = hf.coarse_rect(col, row, site, grid)
    k = hf.COARSE_CHUNK
    m = np.concatenate([np.concatenate([hf.decode_coarse(coarse.chunks[(cx, cy)], min(k, coarse.rows - cy * k), min(k, coarse.cols - cx * k))
                                        for cx in range(x0, x1 + 1)], axis=1) for cy in range(y0, y1 + 1)]).astype(np.int64)
    m = np.maximum(m, 0)      # the sea's surface, as hires_format.SiteGround has it
    rows, cols = q.shape
    rim = np.zeros((rows, cols), bool)
    rim[1, 1:-1] = rim[-2, 1:-1] = True
    rim[1:-1, 1] = rim[1:-1, -2] = True
    rr, cc = np.nonzero(rim)
    c16 = hf.coarse_bilinear16(m, x0 * k, y0 * k, col, row, (plan.e_min + (cc - 1) * hf.CELL_M).astype(np.float64),
                               (plan.n_max - (rr - 1) * hf.CELL_M).astype(np.float64))
    return int(round(float(np.mean(hf.dequantize_height(q[rr, cc]) - c16 / 65536.0)) / hf.H_STEP))


def build_ground(root: str, coarse: hf.Coarse, plan: hf.SitePlan, log) -> None:
    """sites/ID/ground.npy, gnd/*.bin and ground.json from the surface nodes `build` saved."""
    d = site_dir(root, plan)
    surface = np.load(os.path.join(d, 'nodes.npy'))
    if plan.id in dsm_filter.BARE_SITES:
        q = surface
    else:
        q = hf.quantize_height(dsm_filter.ground(hf.dequantize_height(surface)))
    os.makedirs(os.path.join(d, 'gnd'), exist_ok=True)
    size = 0
    for by in range(plan.ny):
        for bx in range(plan.nx):
            data = hf.encode_heights(q[by * 160:by * 160 + 163, bx * 160:bx * 160 + 163])
            size += len(data)
            with open(os.path.join(d, 'gnd', f'{bx}_{by}.bin'), 'wb') as f:
                f.write(data)
    np.save(os.path.join(d, 'ground.npy'), q)
    bias = rim_bias(coarse, plan, q)
    cut = (surface.astype(np.float64) - q) * hf.H_STEP
    info = dict(rim_bias_q=bias, hgt_bytes=size, filtered=plan.id not in dsm_filter.BARE_SITES,
                cut_mean_m=round(float(cut.mean()), 2), cut_p99_m=round(float(np.percentile(cut, 99)), 1))
    with open(os.path.join(d, 'ground.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(info, f, indent=1)
    log(f'{plan.id}: {info}')


def load_site(root: str, plan: hf.SitePlan) -> hf.SiteData | None:
    d = site_dir(root, plan)
    if not os.path.isfile(os.path.join(d, 'site.json')):
        return None
    with open(os.path.join(d, 'ground.json'), encoding='utf-8') as f:      # no ground yet: run `ground` first
        info = json.load(f)
    imgs, hgts = {}, {}
    for by in range(plan.ny):
        for bx in range(plan.nx):
            imgs[(bx, by)] = open(os.path.join(d, 'img', f'{bx}_{by}.jpg'), 'rb').read()
            hgts[(bx, by)] = open(os.path.join(d, 'gnd', f'{bx}_{by}.bin'), 'rb').read()
    return hf.SiteData(plan, imgs, hgts, info['rim_bias_q'])


def preview(root: str, plan: hf.SitePlan, out_dir: str, name: str | None = None) -> str:
    from PIL import Image
    d = site_dir(root, plan)
    q = np.load(os.path.join(d, 'nodes.npy'))
    small = np.load(os.path.join(d, 'preview_rgb.npy'))          # 1/4: 40 m pixels
    h, w = small.shape[:2]
    # heights on the same 40 m pixel centres, bilinear from the 32 m nodes
    e = plan.e_min + (np.arange(w) + 0.5) * 40.0
    n = plan.n_max - (np.arange(h) + 0.5) * 40.0
    gx = (e - plan.e_min) / hf.CELL_M + 1
    gy = (plan.n_max - n) / hf.CELL_M + 1
    x0, y0 = np.clip(np.floor(gx).astype(int), 0, q.shape[1] - 2), np.clip(np.floor(gy).astype(int), 0, q.shape[0] - 2)
    fx, fy = (gx - x0)[None, :], (gy - y0)[:, None]
    qf = q.astype(np.float64)
    hh = (qf[y0][:, x0] * (1 - fx) + qf[y0][:, x0 + 1] * fx) * (1 - fy) + \
         (qf[y0 + 1][:, x0] * (1 - fx) + qf[y0 + 1][:, x0 + 1] * fx) * fy
    hm = hh * hf.H_STEP + hf.H_OFFSET
    img = small.astype(np.float32)
    for step, strength in ((20.0, 0.35), (100.0, 0.75)):
        lv = np.floor(hm / step)
        edge = np.zeros(lv.shape, bool)
        edge[:, :-1] |= lv[:, :-1] != lv[:, 1:]
        edge[:-1] |= lv[:-1] != lv[1:]
        edge &= hm > 0.5
        img[edge] = img[edge] * (1 - strength) + np.array([255, 235, 120], np.float32) * strength
    img = img.astype(np.uint8)
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, (name or plan.id) + '.png')
    big = Image.fromarray(img)
    if max(big.size) > 2048:
        big = big.resize((2048, int(2048 * big.size[1] / big.size[0])) if big.size[0] >= big.size[1] else
                         (int(2048 * big.size[0] / big.size[1]), 2048), Image.Resampling.LANCZOS)
    big.save(path)
    return path


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cmd', choices=('plan', 'coarse', 'build', 'ground', 'pack', 'preview'))
    ap.add_argument('args', nargs='*')
    ap.add_argument('--dir', default=DEFAULT_DIR)
    a = ap.parse_args(argv)
    root = a.dir
    os.makedirs(root, exist_ok=True)

    def log(s: str) -> None:
        print(s, flush=True)
    plans = hf.plan_sites(place_table())
    if a.cmd == 'plan':
        blocks = 0
        for p in plans:
            blocks += p.nx * p.ny
            print(f'{p.id:16s} {p.nx:2d} x {p.ny:2d} blocks  places: {", ".join(m.place for m in p.members)}')
        print(f'{len(plans)} sites, {blocks} blocks ({blocks * 5.12 * 5.12:.0f} km2) for {len(worldmap.PLACES)} places')
        return 0
    if a.cmd == 'coarse':
        etopo_download(root, log)
        c = build_coarse(root, log)
        save_coarse(root, c)
        log(f'coarse: {sum(len(v) for v in c.chunks.values()) / 1e6:.1f} MB in {len(c.chunks)} chunks')
        return 0
    if a.cmd == 'build':
        net = Net(root)
        for key in a.args:
            build_site(root, net, find_site(plans, key), log)
        return 0
    if a.cmd == 'ground':
        coarse = load_coarse(root)
        if coarse is None:
            raise SystemExit('no coarse layer: run `coarse` first')
        built = [p for p in plans if os.path.isfile(os.path.join(site_dir(root, p), 'nodes.npy'))]
        for plan in (built if a.args == ['all'] else [find_site(plans, key) for key in a.args]):
            build_ground(root, coarse, plan, log)
        return 0
    if a.cmd == 'preview':
        out = a.args[1] if len(a.args) > 1 else os.path.join(root, 'preview')
        print(preview(root, find_site(plans, a.args[0]), out))
        return 0
    if a.cmd == 'pack':
        sites = [s for s in (load_site(root, p) for p in plans) if s]
        coarse = load_coarse(root)
        if coarse is None:
            raise SystemExit('no coarse layer: run `coarse` first')
        out = a.args[0] if a.args else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(root))), worldhires_pack.MODEL_DIR)
        os.makedirs(out, exist_ok=True)
        path = os.path.join(out, worldhires_pack.PACK_FILE)
        with open(path, 'wb') as f:
            f.write(hf.pack(sites, coarse, CREDIT))
        pack = hf.Pack(path)
        try:
            for place in sorted(pack.places):
                p = streamworld.place_of(pack, place)
                with open(os.path.join(out, streamworld.place_map(place) + '.STREAM'), 'wb') as f:
                    f.write(streamworld.pack_place(p))
                log(f'  {place}: site {p.site}, origin ({p.e0}, {p.n0}) y {p.origin_y:.0f}, data {p.data_hash:016X}')
        finally:
            pack.close()
        worldhires_pack.write_index(out)
        log(f'{out}: {os.path.getsize(path) / 1e6:.1f} MB, {len(sites)} sites')
        return 0
    return 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
