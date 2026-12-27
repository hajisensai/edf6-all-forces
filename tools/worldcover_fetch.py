"""Preload the native ESA WorldCover v200 tiles intersecting a geographic disk.

  python -B tools/worldcover_fetch.py OUTPUT LAT LON [--cache RAW] [--online]
      [--also LAT LON] [--radius-km 6] [--max-mib 8] [--base EDF6VehicleCrew.worldcover.bin]

Default operation only reads a local cache or base EDWC v1. With --online,
the public ESA server receives sheet names and byte ranges, which can reveal
the approximate area. Nothing is sent from the game. No image or whole sheet
is required. Missing remote sheets around the centre are listed explicitly.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import zlib

import _paths  # noqa: F401
import cogread
from earth_ranges import MissingTile, RangeCache
import worldcover_cache as wc
from worldsurface import COVER_CLASS

RADIUS_KM = 6371.0088
WIDTH, HEIGHT = 360 * wc.DENSITY, 180 * wc.DENSITY
MAX_TILES = 512
MAX_BYTES = 8 * 1024**2


def _first(pixel: int) -> int:
    # TIFFs restart their 1024-wide grids at each 3-degree boundary.
    return pixel - (pixel % wc.SHEET) % wc.SIDE


def _spans(low: int, high: int):
    start = _first(low)
    while start <= high:
        end = start + min(wc.SIDE, wc.SHEET - start % wc.SHEET)
        yield start, end
        start = end


def _pixel(lat: float, lon: float) -> tuple[int, int]:
    if abs(lat) == 90:
        lon = -180.0
    return min(int((90 - lat) * wc.DENSITY), HEIGHT - 1), int((lon + 180) * wc.DENSITY) % WIDTH


def _intersects(phi: float, lon: float, angle: float, y: int, bottom: int, x: int, right: int) -> bool:
    # Use the nearest point on the spherical tile, not its centre. Taking
    # the horizontal distance at the centre latitude misses high-latitude
    # corner crossings. x and right are unwrapped about the request.
    west, east = x / wc.DENSITY - 180, right / wc.DENSITY - 180
    dl = math.radians(max(0., west - lon, lon - east))
    north = math.radians(90 - y / wc.DENSITY)
    south = math.radians(90 - bottom / wc.DENSITY)
    closest = math.atan2(math.sin(phi), math.cos(phi) * math.cos(dl))
    p = min(north, max(south, closest))
    hav = math.sin((p - phi) / 2)**2 + math.cos(p) * math.cos(phi) * math.sin(dl / 2)**2
    return hav <= math.sin(angle / 2)**2 + 1e-18


def plan(lat: float, lon: float, radius_km: float) -> tuple[tuple[int, int], list]:
    """Return the centre pixel and tile starts (row, column) in read order."""
    if not (-90 <= lat <= 90 and -180 <= lon <= 180 and 0 <= radius_km <= 128):
        raise ValueError("latitude, longitude or radius outside geographic limits")
    cy, cx = _pixel(lat, lon)
    middle = _first(cy), _first(cx)
    hits = {middle}
    if radius_km:
        phi, angle = math.radians(lat), radius_km / RADIUS_KM
        dy = math.degrees(angle)
        dx = 180. if abs(lat) + dy >= 90 else math.degrees(math.asin(min(1., math.sin(angle) / math.cos(phi))))
        y0, y1 = max(0, int((90 - lat - dy) * wc.DENSITY)), min(HEIGHT - 1, int((90 - lat + dy) * wc.DENSITY))
        x0, x1 = math.floor((lon + 180 - dx) * wc.DENSITY), math.floor((lon + 180 + dx) * wc.DENSITY)
        for y, bottom in _spans(y0, y1):
            for x, right in _spans(x0, x1):
                if _intersects(phi, lon, angle, y, bottom, x, right):
                    hits.add((y, x % WIDTH))
                    if len(hits) > MAX_TILES:
                        raise ValueError("too many WorldCover tiles, reduce the requested radius")
    return (cy, cx), [middle, *sorted(hits - {middle})]


def _source(y: int, x: int) -> tuple[str, int, int]:
    north = 90 - 3 * (y // wc.SHEET)
    west = 3 * (x // wc.SHEET) - 180
    name = (f"ESA_WorldCover_10m_2021_v200_{'N' if north >= 3 else 'S'}{abs(north - 3):02}"
            f"{'E' if west >= 0 else 'W'}{abs(west):03}_Map.tif")
    return wc.BASE + name, north, west


def _decode(data: bytes) -> bytes:
    dec = zlib.decompressobj()
    try:
        raw = dec.decompress(data, wc.SIDE**2 + 1)
    except zlib.error as exc:
        raise ValueError("bad WorldCover compressed data") from exc
    if not dec.eof or dec.unconsumed_tail or dec.unused_data or len(raw) != wc.SIDE**2:
        raise ValueError("bad WorldCover tile length or trailing data")
    return raw


def _base(src) -> tuple[dict, dict]:
    """Reuse only files produced by this EDWC writer. Verify each CRC on copy."""
    total = src.seek(0, 2)
    src.seek(0)
    if total < wc.HEADER.size:
        raise ValueError("truncated EDWC header")
    h = wc.HEADER.unpack(src.read(wc.HEADER.size))
    count, size = h[5], h[7]
    pos = wc.HEADER.size + count * wc.ENTRY.size + size
    if (h[:5] != (b'EDWC', 1, wc.SIDE, wc.DENSITY, wc.SHEET) or h[6] != wc.ENTRY.size
            or h[8:10] != (wc.HEADER.size, total) or h[12:] != (2021, 200) or pos >= total
            or not 0 < count <= 120 * 60 * ((wc.SHEET + wc.SIDE - 1) // wc.SIDE)**2
            or not 0 < size <= 1 << 23):
        raise ValueError("invalid EDWC header")
    index, credit = src.read(count * wc.ENTRY.size), src.read(size)
    if (zlib.crc32(index), zlib.crc32(credit)) != h[10:12]:
        raise ValueError("bad EDWC directory or attribution checksum")
    note = json.loads(credit)
    if (not isinstance(note, dict) or note.get("attribution") != wc.CREDIT
            or not isinstance(note.get("sources"), dict) or note.get("tiles") != count):
        raise ValueError("EDWC origin is not verifiable")
    rows, counts = {}, {}
    previous = (-1, -1)
    for x, y, off, length, checksum in wc.ENTRY.iter_unpack(index):
        if (x >= WIDTH or y >= HEIGHT or _first(x) != x or _first(y) != y or previous >= (y, x)
                or off != pos or not 0 < length <= 2 * wc.SIDE**2 or off + length > total):
            raise ValueError("invalid EDWC entry")
        url = _source(y, x)[0]
        counts[url] = counts.get(url, 0) + 1
        previous = y, x
        rows[previous] = off, length, checksum
        pos += length
    if pos != total:
        raise ValueError("unexpected EDWC trailing data")
    sources = {}
    for url, number in counts.items():
        saved = note["sources"].get(url)
        if (not isinstance(saved, dict) or saved.get("tiles") != number
                or not isinstance(saved.get("header_sha256"), str)
                or not re.fullmatch("[0-9a-f]{64}", saved["header_sha256"])):
            raise ValueError("invalid EDWC source list")
        sources[url] = dict(header_sha256=saved["header_sha256"], tiles=number)
    return rows, sources


def build(cache: Path, output: Path, lat: float, lon: float, radius_km: float = 6.0,
          *, online: bool = False, max_bytes: int = MAX_BYTES, base: Path | None = None,
          extra: tuple[tuple[float, float], ...] = ()) -> dict:
    """Publish a combined EDWC only after verifying each centre and every copied block."""
    if len(extra) >= 128:
        raise ValueError("too many WorldCover centres")
    centers, wanted = [], set()
    for a, b in ((lat, lon), *extra):
        point, keys = plan(a, b, radius_km)
        centers.append((point, keys[0]))
        wanted.update(keys)
        if len(wanted) > MAX_TILES:
            raise ValueError("too many WorldCover tiles, reduce the requested radius")
    required = {key for _, key in centers}
    net = RangeCache(cache, online, max_bytes)
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    target = output / wc.PACK
    rows, sources = {}, {}
    if base is not None:
        with Path(base).open("rb") as src:
            rows, sources = _base(src)
    old = len(rows)
    grids, missing = {}, set()
    for y, x in sorted(wanted, key=lambda k: (k not in required, k)):
        if (y, x) in rows:
            continue
        url, north, west = _source(y, x)
        if url in missing:
            continue
        if url not in grids:
            try:
                head = net.range(url, 0, cogread.HEADER_BYTES)
            except MissingTile:
                if (y, x) in required:
                    raise
                missing.add(url)
                continue
            grids[url] = wc.raster(head, url.rsplit("/", 1)[1], north, west)
            digest = hashlib.sha256(head).hexdigest()
            ref = sources.setdefault(url, dict(header_sha256=digest, tiles=0))
            if ref["header_sha256"] != digest:
                raise ValueError("WorldCover sheet changed since the base was created")
        off, size = grids[url].tile_range((x % wc.SHEET) // wc.SIDE, (y % wc.SHEET) // wc.SIDE)
        if type(off) is not int or type(size) is not int or off < 8 or not 0 < size <= 2 * wc.SIDE**2:
            raise ValueError("bad WorldCover tile range")
        rows[y, x] = (url, off), size, None
        sources[url]["tiles"] += 1

    def read(ref, size, checksum):
        if checksum is None:
            url, off = ref
            return net.range(url, off, size)
        # Opening only for this block allows the output to replace the base
        # on Windows and keeps the working set independent of the archive.
        with Path(base).open("rb") as src:
            src.seek(ref)
            data = src.read(size)
        if len(data) != size or zlib.crc32(data) != checksum:
            raise ValueError("bad EDWC block checksum")
        return data

    values = {}
    for (cy, cx), (y, x) in centers:
        if (cy, cx) in values:
            continue
        value = _decode(read(*rows[y, x]))[(cy - y) * wc.SIDE + (cx - x)]
        if value == 0 or value not in COVER_CLASS:
            raise ValueError("WorldCover has no valid classification at a requested centre")
        values[cy, cx] = value

    def checked(ref, size, checksum):
        data = read(ref, size, checksum)
        if checksum is None:
            _decode(data)
        return data

    tiles = [(y, x, *row) for (y, x), row in sorted(rows.items())]
    report = wc.write(tiles, sources, output, checked)
    with target.open("rb") as result:
        sha256 = hashlib.file_digest(result, "sha256").hexdigest()
    codes = [values[point] for point, _ in centers]
    classes = [COVER_CLASS[code] for code in codes]
    report.update(file=str(target), sha256=sha256, center_esa=codes[0], center_class=classes[0],
                  esa_codes=codes, classes=classes,
                  added=len(rows) - old, requested=len(wanted), matched=sum(key in rows for key in wanted),
                  missing_sheets=sorted(missing), downloaded_bytes=net.bytes_down, requests=net.requests)
    return report


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("output", type=Path)
    p.add_argument("lat", type=float)
    p.add_argument("lon", type=float)
    p.add_argument("--also", metavar=("LAT", "LON"), type=float, nargs=2, action="append", default=[])
    p.add_argument("--cache", type=Path)
    p.add_argument("--radius-km", type=float, default=6.)
    budget = p.add_mutually_exclusive_group()
    budget.add_argument("--max-bytes", type=int, default=MAX_BYTES)
    budget.add_argument("--max-mib", type=int)
    p.add_argument("--base", type=Path)
    p.add_argument("--online", action="store_true", help="allow public ESA sheet names and ranges to leave this PC")
    args = p.parse_args()
    try:
        report = build(args.cache or args.output / "cache", args.output, args.lat, args.lon, args.radius_km,
                       online=args.online, base=args.base, extra=tuple(tuple(p) for p in args.also),
                       max_bytes=args.max_bytes if args.max_mib is None else args.max_mib * 1024**2)
    except (ValueError, OSError) as exc:
        p.error(str(exc))
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
